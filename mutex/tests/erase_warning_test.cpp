#include "data_echo_impl.hpp"

#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <thread>
#include <vector>

// Link these fakes directly with data_echo_impl.cpp, without libgpiod.
struct gpiod_chip {};
struct gpiod_line { unsigned pin; };

namespace {
gpiod_chip chip;
gpiod_line buzzer{BING_PIN}, trigger{TRIG_PIN}, echoInput{ECHO_PIN};
bool missingChip = false;
bool missingBuzzer = false;
bool failRequest = false;
int failWrite = 0;
std::mutex logMutex;
std::condition_variable changed;
std::vector<int> levels;

bool warn(dataEchoImpl &node) {
  bool success = false;
  lcy::mutex_event_with_param event;
  event.event_type = ERASE_WARNING_EVENT;
  event.param = &success;
  node.hasEventCallback(event);
  return success;
}
}  // namespace

extern "C" {
gpiod_chip *gpiod_chip_open_by_name(const char *) {
  return missingChip ? nullptr : &chip;
}
void gpiod_chip_close(gpiod_chip *) {}
gpiod_line *gpiod_chip_get_line(gpiod_chip *, unsigned pin) {
  if (pin == BING_PIN) return missingBuzzer ? nullptr : &buzzer;
  if (pin == TRIG_PIN) return &trigger;
  return pin == ECHO_PIN ? &echoInput : nullptr;
}
int gpiod_line_request_output(gpiod_line *line, const char *, int initial) {
  return failRequest || initial != (line == &buzzer ? 1 : 0) ? -1 : 0;
}
int gpiod_line_request_input(gpiod_line *, const char *) { return 0; }
void gpiod_line_release(gpiod_line *) {}
int gpiod_line_get_value(gpiod_line *) {
  std::this_thread::sleep_for(std::chrono::milliseconds(1));
  return 0;
}
int gpiod_line_set_value(gpiod_line *line, int value) {
  if (line == &trigger) return 0;
  if (line != &buzzer) return -1;
  std::lock_guard<std::mutex> lock(logMutex);
  if (failWrite > 0 && --failWrite == 0) return -1;
  levels.push_back(value);
  changed.notify_one();
  return 0;
}
}

int main() {
  using namespace std::chrono_literals;
  for (auto *fault : {&missingChip, &missingBuzzer, &failRequest}) {
    *fault = true;
    dataEchoImpl node;
    node.onInit();
    if (warn(node) || !levels.empty()) return 1;
    *fault = false;
  }

  dataEchoImpl node;
  node.onInit();
  lcy::mutex_event_with_param key;
  key.event_type = KEY_PRESS_EVENT;
  key.keyFeedbackHandled = true;
  node.hasEventCallback(key);
  if (!levels.empty() || !warn(node) ||
      levels != std::vector<int>{0, 1, 0, 1, 0, 1}) {
    std::cerr << "Expected exactly three active-low pulses\n";
    return 1;
  }

  // A distance alarm takes over mid-pattern and stays on until explicitly ended.
  levels.clear();
  bool acknowledged = false;
  std::thread warning([&] { acknowledged = warn(node); });
  {
    std::unique_lock<std::mutex> lock(logMutex);
    changed.wait_for(lock, 1s, [] { return !levels.empty(); });
  }
  node.buzzerStart();
  warning.join();
  if (acknowledged || levels.empty() || levels.back() != 0 || warn(node))
    return 1;
  key.keyFeedbackHandled = false;
  node.hasEventCallback(key);
  if (levels.back() != 0) return 1;
  node.buzzerEnd();
  if (levels.back() != 1) return 1;

  levels.clear();
  failWrite = 4;  // The second pulse cannot turn off on its first attempt.
  if (warn(node) || levels != std::vector<int>{0, 1, 0, 1} || warn(node)) {
    std::cerr << "A failed GPIO write must block confirmation\n";
    return 1;
  }
  return 0;
}
