#include "data_echo_impl.hpp"

#include <unistd.h>
#include <cstdint>

using namespace std::chrono_literals;

static echoEventInterFace echoEventInterFace_;
static uint8_t distance = 0;
static dataEchoImpl *dataEchoImpl_ = nullptr;
static bool echo_trig_flag = false;
static bool echo_end_flag = false;
static uint16_t distance_count = 0;

dataEchoImpl::dataEchoImpl() { dataEchoImpl_ = this; }

dataEchoImpl::~dataEchoImpl() {
  running_ = false;
  if (echoDataCheckThread_.joinable()) echoDataCheckThread_.join();
  closeGpio();
}

void dataEchoImpl::closeGpio() {
  if (buzzer_) gpiod_line_release(buzzer_);
  if (trigger_) gpiod_line_release(trigger_);
  if (echo_) gpiod_line_release(echo_);
  if (chip_) gpiod_chip_close(chip_);
  buzzer_ = trigger_ = echo_ = nullptr;
  chip_ = nullptr;
}

void dataEchoImpl::onInit() {
  std::lock_guard<std::mutex> lock(buzzerMutex_);
  if (chip_) return;
  chip_ = gpiod_chip_open_by_name(CHIP_NAME);
  if (!chip_) {
    perror("Open GPIO chip");
    return;
  }

  // Request once and hold the output levels. Active-low buzzer starts silent.
  auto output = [&](unsigned pin, int initial) -> gpiod_line * {
    auto *line = gpiod_chip_get_line(chip_, pin);
    if (!line || gpiod_line_request_output(line, CONSUMER, initial) < 0)
      return nullptr;
    return line;
  };
  buzzer_ = output(BING_PIN, 1);
  trigger_ = output(TRIG_PIN, 0);
  auto *input = gpiod_chip_get_line(chip_, ECHO_PIN);
  if (!buzzer_ || !trigger_ || !input ||
      gpiod_line_request_input(input, CONSUMER) < 0) {
    perror("Configure echo GPIO");
    closeGpio();
    return;
  }
  echo_ = input;
  registerCallback(&echoEventInterFace_);
  running_ = true;
  echoDataCheckThread_ = std::thread(&dataEchoImpl::echoDataCheckRun_, this);
}

void dataEchoImpl::hasEventCallback(lcy::mutex_event_with_param &e) {
  switch (e.event_type) {
    case KEY_PRESS_EVENT:
      if (!e.keyFeedbackHandled) pulseBuzzer(1, 500ms);
      break;
    case ERASE_WARNING_EVENT:
      if (e.param) *static_cast<bool *>(e.param) = pulseBuzzer(3, 90ms);
      break;
    default:
      break;
  }
}

// Called only with buzzerMutex_ held. A failed drive disables confirmations.
bool dataEchoImpl::driveBuzzer(int level) {
  if (buzzer_ && gpiod_line_set_value(buzzer_, level) == 0) return true;
  buzzerFault_ = true;
  return false;
}

bool dataEchoImpl::pulseBuzzer(int count, std::chrono::milliseconds duration) {
  std::unique_lock<std::mutex> lock(buzzerMutex_);
  if (!running_ || buzzerFault_ || alarmActive_ || pulsing_) return false;
  pulsing_ = true;
  cancelPulse_ = false;
  // Release the lock during each delay so a distance alarm can take priority.
  auto wait = [&](std::chrono::milliseconds delay) {
    return interrupted_.wait_for(lock, delay,
                                 [&] { return cancelPulse_ || !running_; });
  };
  int completed = 0;
  while (completed < count) {
    if (completed && wait(90ms)) break;
    if (!driveBuzzer(0) || wait(duration) || !driveBuzzer(1)) break;
    ++completed;
  }
  pulsing_ = false;
  if (completed == count && running_) return true;
  if (!alarmActive_) driveBuzzer(1);  // Best effort to restore silence.
  return false;
}

void dataEchoImpl::buzzerStart() {
  std::lock_guard<std::mutex> lock(buzzerMutex_);
  alarmActive_ = true;
  cancelPulse_ = true;
  driveBuzzer(0);
  interrupted_.notify_one();
}

void dataEchoImpl::buzzerEnd() {
  std::lock_guard<std::mutex> lock(buzzerMutex_);
  if (!alarmActive_) return;
  driveBuzzer(1);
  alarmActive_ = false;
}

void dataEchoImpl::echoDataCheckRun_() {
  while (running_) {
    if (!echo_trig_flag) {
      if (gpiod_line_set_value(trigger_, 1) < 0) break;
      usleep(200);
      if (gpiod_line_set_value(trigger_, 0) < 0) break;
      echo_trig_flag = true;
    }
    const int value = gpiod_line_get_value(echo_);
    if (value < 0) break;
    echo_event e{};
    e.event.event_type = value == 0 ? GPIOD_LINE_EVENT_FALLING_EDGE
                                    : GPIOD_LINE_EVENT_RISING_EDGE;
    echoEvent(e);
  }
  if (running_.exchange(false)) {
    perror("Read or trigger echo GPIO");
    interrupted_.notify_one();
  }
}

void dataEchoImpl::echoEvent(echo_event &e) {
  for (auto *cb : adsCallbackInterfaces) cb->hasEvent(e);
}

void echoEventInterFace::hasEvent(dataEchoImpl::echo_event &e) {
  switch (e.event.event_type) {
    case GPIOD_LINE_EVENT_FALLING_EDGE: {
      if (echo_end_flag) {
        echo_end_flag = false;               //End of the pulse detected
        // distance was built while echo was HIGH
       
        echo_trig_flag = false;              // Reset the trigger flag
        
        if (distance <= 10) {
          distance_count++;
          if (distance_count >= 10) {        // when the 10 hit alarm
            printf("stranger is out\r\n");
            dataEchoImpl_->buzzerStart();    //sound alarm
         
            if (start_catch_picture_flag) {  // one-shot camera
              start_catch_picture_flag = false;
              lcy::mutex_event_with_param e;
              e.event_type = ECHO_DISTANCE_DANGER_EVENT;
              dataEchoImpl_->eventLoop(e);
            }
          }
        } else {                             // safe distance
          start_catch_picture_flag = true;
          distance_count = 0;
          dataEchoImpl_->buzzerEnd();        // silence buzzer
        }
        distance = 0;                        // clear pulse
        sleep(1);                            // tiny delay
      }
    } break;
    case GPIOD_LINE_EVENT_RISING_EDGE: {
      echo_end_flag = true;                  //Begin of the pulse
      distance++;                            // Increment the distance counter
      usleep(2);
    } break;

    default:
      break;
  }
}
