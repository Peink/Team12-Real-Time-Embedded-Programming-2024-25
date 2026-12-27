#include "data_echo_impl.hpp"
#include "echo_proximity.hpp"

#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <future>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

// The scanner sees only these libgpiod v1 fakes, never a physical device.
struct gpiod_chip {};
struct gpiod_line { unsigned pin; };

namespace {
using namespace std::chrono;
using namespace std::chrono_literals;
gpiod_chip chip;
gpiod_line buzzer{BING_PIN}, trigger{TRIG_PIN}, echoInput{ECHO_PIN};
bool missingChip = false, missingBuzzer = false, failRequest = false;
int failWrite = 0;
std::mutex logMutex;
std::condition_variable changed;
std::vector<int> levels;
int attempts = 0, waits = 0, edge = 0, reads = 0, owned = 0;
bool valid = true;
nanoseconds pulseStart{};

void require(bool ok, const char* message) {
  if (!ok) throw std::runtime_error(message);
}

bool warn(dataEchoImpl& node) {
  bool success = false;
  lcy::mutex_event_with_param event;
  event.event_type = ERASE_WARNING_EVENT;
  event.param = &success;
  node.hasEventCallback(event);
  return success;
}

void expectLevels(const std::vector<int>& expected) {
  std::lock_guard<std::mutex> lock(logMutex);
  require(levels == expected, "Incorrect active-low buzzer pattern");
  levels.clear();
}

void waitForLow() {
  std::unique_lock<std::mutex> lock(logMutex);
  require(changed.wait_for(lock, 1s, [] { return !levels.empty(); }) &&
              levels == std::vector<int>{0}, "Expected one unfinished pulse");
}

void checkProximity() {
  using echo::Transition;
  echo::Proximity state(600us);
  for (int i = 0; i < 9; ++i)
    require(state.sample(600us) == Transition::None, "Alarm too early");
  require(state.sample(std::nullopt) == Transition::None, "Missing echo alarm");
  for (int i = 0; i < 9; ++i)
    require(state.sample(599us) == Transition::None, "Timeout retained near hits");
  require(state.sample(600us) == Transition::Enter, "No alarm on tenth hit");
  for (int i = 0; i < 70000; ++i)
    require(state.sample(100us) == Transition::None, "Repeated capture or overflow");
  for (auto invalid : {0us, -1us, 30000us})
    require(state.sample(invalid) == Transition::None, "Invalid sample cleared alarm");
  require(state.sample(601us) == Transition::Leave, "Valid far echo did not clear");
  require(state.sample(601us) == Transition::None, "Repeated clear");
  for (int i = 0; i < 9; ++i)
    require(state.sample(350us) == Transition::None, "Alarm rearmed too soon");
  require(state.sample(350us) == Transition::Enter, "Alarm did not rearm");
}

void checkFeedback() {
  for (auto* fault : {&missingChip, &missingBuzzer, &failRequest}) {
    *fault = true;
    dataEchoImpl disabled;
    disabled.onInit();
    require(!warn(disabled), "Warning succeeded without GPIO");
    expectLevels({});
    *fault = false;
  }

  team12::timing::Recorder trace("", 256);
  dataEchoImpl node;
  node.setTimingRecorder(&trace);
  node.onInit();
  lcy::mutex_event_with_param key;
  key.event_type = KEY_PRESS_EVENT;
  key.keyFeedbackHandled = true;
  node.hasEventCallback(key);
  require(warn(node), "Warning failed");
  expectLevels({0, 1, 0, 1, 0, 1});

  // Ordinary presses return before the pulse ends. A warning supersedes
  // the whole burst and still has to finish three distinct pulses.
  key.keyFeedbackHandled = false;
  for (unsigned i = 1; i <= 50; ++i) {
    key.eventId = i;
    node.hasEventCallback(key);
  }
  waitForLow();
  {
    std::unique_lock<std::mutex> lock(logMutex);
    require(changed.wait_for(lock, 1s, [] { return levels.size() >= 2; }),
            "Ordinary feedback did not finish");
    require(!changed.wait_for(lock, 50ms, [] { return levels.size() > 2; }),
            "A burst queued multiple pulses");
  }
  expectLevels({0, 1});
  key.eventId = 51;
  node.hasEventCallback(key);
  waitForLow();
  require(warn(node), "Warning could not preempt ordinary feedback");
  expectLevels({0, 1, 0, 1, 0, 1, 0, 1});

  auto warning = std::async(std::launch::async, [&] { return warn(node); });
  waitForLow();
  node.buzzerStart();
  require(!warning.get() && !warn(node), "Alarm did not revoke warning");
  key.eventId = 52;
  node.hasEventCallback(key);
  node.buzzerEnd();
  expectLevels({0, 0, 1});

  {
    std::lock_guard<std::mutex> lock(logMutex);
    failWrite = 4;  // Second pulse cannot turn off on its first attempt.
  }
  require(!warn(node) && !warn(node), "Failed GPIO write allowed confirmation");
  expectLevels({0, 1, 0, 1});

  // First trigger times out, second never falls, third has a stale edge
  // followed by a complete pulse. The worker must retry without busy polling.
  {
    std::unique_lock<std::mutex> lock(logMutex);
    require(changed.wait_for(lock, 3s, [] { return reads >= 4; }),
            "Sensor did not recover after absent or incomplete echoes");
    require(valid && attempts == 3 && waits == 6, "Unexpected GPIO retry sequence");
  }
  node.stop();
  node.stop();
  require(owned == 0 && !warn(node), "Stop leaked GPIO or allowed feedback");
  expectLevels({1});  // Fault shutdown attempts to silence the buzzer.

  using team12::timing::Stage;
  unsigned queued = 0, merged = 0, suppressed = 0, errors = 0, on = 0, off = 0;
  for (std::size_t i = 0; i < trace.size(); ++i) {
    const auto& row = trace.at(i);
    require(row.endUs >= row.startUs, "Nonmonotonic feedback trace");
    if (row.stage == Stage::FeedbackQueued) ++queued;
    if (row.stage == Stage::FeedbackMerged) ++merged;
    if (row.stage == Stage::FeedbackSuppressed) ++suppressed;
    if (row.stage == Stage::BuzzerError) ++errors;
    if (row.event && (row.stage == Stage::BuzzerOn || row.stage == Stage::BuzzerOff)) {
      require(row.event == 1 || row.event == 51, "Merged key produced a GPIO write");
      if (row.stage == Stage::BuzzerOn) ++on;
      else ++off;
    }
  }
  require(!trace.dropped() && queued == 2 && merged == 49 && suppressed == 2 &&
          errors == 1 && on == 2 && off == 2, "Incorrect feedback trace");

  node.onInit();
  auto stopping = std::async(std::launch::async, [&] { return warn(node); });
  waitForLow();
  node.stop();
  require(!stopping.get() && owned == 0, "Stopped warning was acknowledged");
  expectLevels({0, 1});
}
}  // namespace

extern "C" {
gpiod_chip* gpiod_chip_open_by_name(const char*) {
  if (missingChip) errno = ENODEV;
  return missingChip ? nullptr : &chip;
}
void gpiod_chip_close(gpiod_chip*) {}
gpiod_line* gpiod_chip_get_line(gpiod_chip*, unsigned pin) {
  if (pin == BING_PIN && missingBuzzer) {
    errno = ENODEV;
    return nullptr;
  }
  if (pin == BING_PIN) return &buzzer;
  if (pin == TRIG_PIN) return &trigger;
  return pin == ECHO_PIN ? &echoInput : nullptr;
}
int gpiod_line_request_output(gpiod_line* line, const char*, int initial) {
  if (failRequest || initial != (line == &buzzer ? 1 : 0)) {
    errno = EBUSY;
    return -1;
  }
  ++owned;
  return 0;
}
int gpiod_line_request_both_edges_events(gpiod_line* line, const char*) {
  if (line != &echoInput) return -1;
  ++owned;
  return 0;
}
void gpiod_line_release(gpiod_line*) { --owned; }

int gpiod_line_set_value(gpiod_line* line, int value) {
  std::lock_guard<std::mutex> lock(logMutex);
  if (line == &trigger) {
    if (value == 0) {
      ++attempts;
      edge = 0;
      pulseStart = duration_cast<nanoseconds>(steady_clock::now().time_since_epoch());
    }
    return 0;
  }
  if (line != &buzzer || (failWrite > 0 && --failWrite == 0)) return -1;
  levels.push_back(value);
  changed.notify_all();
  return 0;
}

int gpiod_line_event_wait(gpiod_line* line, const timespec* timeout) {
  std::unique_lock<std::mutex> lock(logMutex);
  ++waits;
  valid &= line == &echoInput && timeout && timeout->tv_sec == 0 &&
           timeout->tv_nsec > 0 && timeout->tv_nsec <= 30000000;
  if (!valid) return -1;
  if ((attempts == 2 && edge == 0) || (attempts == 3 && edge < 3)) return 1;
  lock.unlock();
  std::this_thread::sleep_for(nanoseconds(timeout->tv_nsec));
  return 0;
}

int gpiod_line_event_read(gpiod_line*, gpiod_line_event* event) {
  std::lock_guard<std::mutex> lock(logMutex);
  const bool stale = attempts == 3 && edge == 0;
  const bool falling = stale || edge == 2;
  const auto time = pulseStart + (stale ? -1s : falling ? 600us : 0us);
  event->event_type = falling ? GPIOD_LINE_EVENT_FALLING_EDGE
                              : GPIOD_LINE_EVENT_RISING_EDGE;
  event->ts.tv_sec = duration_cast<seconds>(time).count();
  event->ts.tv_nsec = static_cast<long>((time % 1s).count());
  ++edge;
  ++reads;
  changed.notify_all();
  return 0;
}
}  // extern "C"

int main() {
  try {
    checkProximity();
    checkFeedback();
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
