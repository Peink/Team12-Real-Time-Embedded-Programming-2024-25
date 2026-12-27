#include "data_echo_impl.hpp"

#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <iostream>

#include "echo_proximity.hpp"

namespace {
using team12::timing::Stage;
using namespace std::chrono;
using namespace std::chrono_literals;

microseconds nearThreshold() {
  // Provisional pulse width only. Calibrate with the installed transducer.
  if (const char* text = std::getenv("TEAM12_ECHO_NEAR_US")) {
    int value = 0;
    const auto end = text + std::strlen(text);
    const auto parsed = std::from_chars(text, end, value);
    if (parsed.ec == std::errc{} && parsed.ptr == end &&
        value > 0 && microseconds(value) < echo::timeout)
      return microseconds(value);
    std::cerr << "Invalid TEAM12_ECHO_NEAR_US (expected 1..29999).\n";
  }
  std::cerr << "Echo threshold uncalibrated: using provisional 600 us.\n";
  return 600us;
}

nanoseconds timestamp(const timespec& ts) {
  return seconds(ts.tv_sec) + nanoseconds(ts.tv_nsec);
}

nanoseconds monotonicNow() {
#ifdef _WIN32
  // Offline GPIO simulation only.
  return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch());
#else
  timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return timestamp(ts);
#endif
}
}  // namespace

dataEchoImpl::~dataEchoImpl() { stop(); }

void dataEchoImpl::stop() {
  std::lock_guard<std::mutex> lock(lifecycle_);
  shutdown();
}

void dataEchoImpl::shutdown() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    running_ = false;
  }
  wake_.notify_all();
  if (feedbackThread_.joinable()) feedbackThread_.join();
  if (sensorThread_.joinable()) sensorThread_.join();
  if (buzzer_) gpiod_line_release(buzzer_);
  if (trigger_) gpiod_line_release(trigger_);
  if (echo_) gpiod_line_release(echo_);
  if (chip_) gpiod_chip_close(chip_);
  buzzer_ = trigger_ = echo_ = nullptr;
  chip_ = nullptr;
}

void dataEchoImpl::onInit() {
  std::lock_guard<std::mutex> lock(lifecycle_);
  if (chip_) return;
  const auto chipName = team12::runtime::gpioChipName();
  if (chipName.empty()) {
    std::cerr << "Invalid TEAM12_GPIO_CHIP. Expected gpiochipN or /dev/gpiochipN.\n";
    return;
  }
  chip_ = gpiod_chip_open_by_name(chipName.c_str());
  if (!chip_) {
    perror("Open GPIO chip");
    return;
  }
  auto output = [&](unsigned pin, int initial) -> gpiod_line* {
    auto* line = gpiod_chip_get_line(chip_, pin);
    if (!line || gpiod_line_request_output(line, "echo", initial) < 0)
      return nullptr;
    return line;
  };
  buzzer_ = output(BING_PIN, 1);  // active low
  trigger_ = output(TRIG_PIN, 0);
  auto* input = gpiod_chip_get_line(chip_, ECHO_PIN);
  if (!buzzer_ || !trigger_ || !input ||
      gpiod_line_request_both_edges_events(input, "echo") < 0) {
    perror("Configure echo GPIO");
    shutdown();
    return;
  }
  echo_ = input;
  // Do not accept a synchronous request until its worker exists.
  std::unique_lock<std::mutex> state(mutex_);
  alarm_ = feedback_ = cancelled_ = fault_ = false;
  silentUntil_ = {};
  running_ = true;
  try {
    feedbackThread_ = std::thread(&dataEchoImpl::feedbackLoop, this);
    sensorThread_ = std::thread(&dataEchoImpl::monitor, this);
  } catch (...) {
    running_ = false;
    state.unlock();
    shutdown();
    throw;
  }
}

void dataEchoImpl::hasEventCallback(lcy::mutex_event_with_param& event) {
  if (event.event_type == ERASE_WARNING_EVENT && event.param) {
    *static_cast<bool*>(event.param) = warn();
  } else if (event.event_type == KEY_PRESS_EVENT) {
    if (event.keyFeedbackHandled) {
      if (timing_) timing_->mark(Stage::FeedbackSuppressed, event.eventId);
      return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (!running_ || alarm_ || fault_ || warning_) {
      if (timing_) timing_->mark(Stage::FeedbackSuppressed, event.eventId);
      return;
    }
    if (feedback_) {
      if (timing_) timing_->mark(Stage::FeedbackMerged, event.eventId);
      return;
    }
    feedbackId_ = event.eventId;
    if (timing_) timing_->mark(Stage::FeedbackQueued, feedbackId_);
    feedback_ = true;  // One pending or active pulse, never a queue of old keys.
    wake_.notify_all();
  }
}

bool dataEchoImpl::warn() {
  std::unique_lock<std::mutex> lock(mutex_);
  if (!running_ || alarm_ || fault_ || warning_) return false;
  feedback_ = cancelled_ = false;
  auto result = warning_.emplace().get_future();
  wake_.notify_all();
  lock.unlock();
  return result.get();  // Only this synchronous caller accesses the caller's bool*.
}

// All buzzer writes occur under mutex_. An alarm interrupts either pattern.
bool dataEchoImpl::drive(int level, team12::timing::EventId id) {
  const auto before = timing_ ? steady_clock::now() : steady_clock::time_point{};
  const int status = gpiod_line_set_value(buzzer_, level);
  if (timing_) {
    // GPIO call interval, not a measurement of the acoustic response.
    const auto stage = level == 0 ? Stage::BuzzerOn : Stage::BuzzerOff;
    timing_->record(status < 0 ? Stage::BuzzerError : stage, id, before, steady_clock::now());
  }
  if (status < 0) {
    fault_ = true;
    return false;
  }
  if (level == 1) silentUntil_ = steady_clock::now() + 90ms;
  return true;
}

void dataEchoImpl::feedbackLoop() {
  std::unique_lock<std::mutex> lock(mutex_);
  for (;;) {
    wake_.wait(lock, [&] { return !running_ || feedback_ || warning_; });
    if (!running_) break;
    if (warning_) {
      auto interrupted = [&] { return !running_ || cancelled_ || alarm_ || fault_; };
      bool success = !interrupted();
      for (int i = 0; i < 3 && success; ++i) {
        success = !wake_.wait_until(lock, silentUntil_, interrupted) &&
                  drive(0) && !wake_.wait_for(lock, 90ms, interrupted) && drive(1);
      }
      if (!success && !alarm_) drive(1);
      warning_->set_value(success);
      warning_.reset();
    } else {
      const auto id = feedbackId_;
      if (drive(0, id))
        wake_.wait_for(lock, 500ms, [&] { return !running_ || !feedback_; });
      if (!alarm_ && !drive(1, id)) drive(1, id);  // Best effort after a failed write.
      feedback_ = false;
    }
  }
  if (warning_) {
    warning_->set_value(false);
    warning_.reset();
  }
  if (alarm_ || fault_) drive(1);
}

void dataEchoImpl::buzzerStart() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!running_ || alarm_) return;
  alarm_ = cancelled_ = true;
  feedback_ = false;
  drive(0);
  wake_.notify_all();
}

void dataEchoImpl::buzzerEnd() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!running_ || !alarm_) return;
  drive(1);
  alarm_ = false;
}

std::optional<nanoseconds> dataEchoImpl::measurePulse() {
  const auto start = monotonicNow();
  if (gpiod_line_set_value(trigger_, 1) < 0) return std::nullopt;
  std::this_thread::sleep_for(200us);
  if (gpiod_line_set_value(trigger_, 0) < 0) {
    gpiod_line_set_value(trigger_, 0);  // Best effort to restore idle.
    return std::nullopt;
  }

  std::optional<nanoseconds> rise;
  // One absolute deadline bounds both edges. Cap noisy or stale event bursts.
  for (int n = 0; n < 32 && running_; ++n) {
    const auto remaining = start + echo::timeout - monotonicNow();
    if (remaining <= 0ns) break;
    const timespec wait{0, static_cast<long>(remaining.count())};
    if (gpiod_line_event_wait(echo_, &wait) <= 0) break;
    gpiod_line_event event{};
    if (gpiod_line_event_read(echo_, &event) < 0) break;
    const auto time = timestamp(event.ts);
    if (time < start) continue;
    if (time >= start + echo::timeout) break;
    if (event.event_type == GPIOD_LINE_EVENT_RISING_EDGE && !rise) {
      rise = time;
    } else if (event.event_type == GPIOD_LINE_EVENT_FALLING_EDGE &&
               rise && time > *rise) {
      return time - *rise;
    } else {
      break;  // Ambiguous edge order. Try again on the next trigger.
    }
  }
  return std::nullopt;
}

void dataEchoImpl::monitor() {
  echo::Proximity proximity(nearThreshold());
  while (running_) {
    const auto next = steady_clock::now() + 1s;
    const auto sample = measurePulse();
    if (!running_) return;
    const auto transition = proximity.sample(sample);
    if (transition == echo::Transition::Enter) {
      buzzerStart();
      lcy::mutex_event_with_param event;
      event.event_type = ECHO_DISTANCE_DANGER_EVENT;
      eventLoop(event);
    } else if (transition == echo::Transition::Leave) {
      buzzerEnd();
    }
    std::unique_lock<std::mutex> lock(mutex_);
    wake_.wait_until(lock, next, [&] { return !running_; });
  }
}
