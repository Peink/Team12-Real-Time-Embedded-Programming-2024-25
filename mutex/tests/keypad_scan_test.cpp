#include "data_keyboard_impl.hpp"

#include <gpiod.h>

#include <array>
#include <chrono>
#include <future>
#include <iostream>
#include <memory>
#include <vector>

// Link the real scanner to these in-memory GPIO lines, never to libgpiod.
struct gpiod_chip {};
struct gpiod_line { bool owned = false; };

namespace {
using keypad::Matrix;
gpiod_chip chip;
std::array<gpiod_line, 32> lines{};
std::promise<void> finished;
// Scanner-owned state. The dispatcher sees only the completion snapshot.
std::atomic<unsigned> completedAxes{0};
bool eventValid = true;
unsigned axis = 0, inputs = 0, waits = 0, edges = 0, events = 0, closes = 0;
bool valid = true, low = false, high = false;

void checkBulk(gpiod_line_bulk* bulk, const int* values, int level) {
  const auto& pins = axis % 2 == 0 ? Matrix::columns : Matrix::rows;
  if (bulk->num_lines != 4 || !values) {
    valid = false;
    return;
  }
  for (unsigned i = 0; i < 4; ++i) {
    auto* line = bulk->lines[i];
    valid &= line == &lines[pins[i]] && values[i] == level;
    valid &= line->owned == (level == 1);
    line->owned = true;
  }
}

struct Recorder final : lcy::mutexNode {
  void onInit() override {}
  void hasEventCallback(lcy::mutex_event_with_param& event) override {
    // Four idle scans, five held, then three stable release scans.
    eventValid &= completedAxes >= 24 && event.event_type == KEY_PRESS_EVENT &&
                  event.eventId == 1 && event.param && *static_cast<int*>(event.param) == 6;
    ++events;
  }
};
}  // namespace

extern "C" {
gpiod_chip* gpiod_chip_open_by_name(const char*) { return &chip; }
void gpiod_chip_close(gpiod_chip*) { ++closes; }
gpiod_line* gpiod_chip_get_line(gpiod_chip*, unsigned pin) {
  return pin < lines.size() ? &lines[pin] : nullptr;
}
int gpiod_line_request_rising_edge_events(gpiod_line* line, const char*) {
  const auto& pins = axis % 2 == 0 ? Matrix::rows : Matrix::columns;
  valid &= inputs < 4 && line == &lines[pins[inputs]] && !line->owned;
  ++inputs;
  line->owned = true;
  return 0;
}
int gpiod_line_request_bulk_output(gpiod_line_bulk* bulk, const char*, const int* values) {
  valid &= inputs == 4 && !low && !high;
  checkBulk(bulk, values, 0);
  low = true;
  return 0;
}
int gpiod_line_set_value_bulk(gpiod_line_bulk* bulk, const int* values) {
  valid &= low && !high;
  checkBulk(bulk, values, 1);
  high = true;
  return 0;
}
int gpiod_line_event_wait(gpiod_line* line, const timespec*) {
  valid &= high && line->owned;
  ++waits;
  // Key 6 connects physical row GPIO 23 to column GPIO 22.
  return axis >= 8 && axis < 18 && line == &lines[axis % 2 == 0 ? 23 : 22];
}
int gpiod_line_event_read(gpiod_line*, gpiod_line_event* event) {
  event->event_type = GPIOD_LINE_EVENT_RISING_EDGE;
  ++edges;
  return 0;
}
void gpiod_line_release(gpiod_line* line) {
  valid &= line->owned;
  line->owned = false;
}
void gpiod_line_release_bulk(gpiod_line_bulk* bulk) {
  valid &= low && high && waits == 4 && bulk->num_lines == 4;
  for (unsigned i = 0; i < bulk->num_lines; ++i) gpiod_line_release(bulk->lines[i]);
  low = high = false;
  inputs = waits = 0;
  completedAxes = ++axis;
  if (axis == 32) finished.set_value();  // Observe four more idle scans.
}
}  // extern "C"

int main() {
  using namespace std::chrono_literals;
  auto done = finished.get_future();
  std::vector<std::shared_ptr<lcy::mutexNode>> nodes{std::make_shared<Recorder>()};
  team12::timing::Recorder trace("", 256);
  bool completed;
  {
    dataKeyBoardImpl keyboard("");
    keyboard.setNodeCallbackInterfaceList(&nodes);
    keyboard.setTimingRecorder(&trace);
    keyboard.onInit();
    completed = done.wait_for(2s) == std::future_status::ready;
  }
  for (const auto& line : lines) valid &= !line.owned;
  using team12::timing::Stage;
  unsigned scans = 0, published = 0, dequeued = 0, callbacks = 0;
  std::int64_t released = 0, dispatched = 0;
  for (std::size_t i = 0; i < trace.size(); ++i) {
    const auto& row = trace.at(i);
    valid &= row.startUs <= row.endUs;
    switch (row.stage) {
      case Stage::Scan:
        valid &= row.event == 0;
        ++scans;
        break;
      case Stage::Debounce:
        valid &= row.event == 1 && row.depth == 1 && scans == 12;
        released = row.endUs;
        ++published;
        break;
      case Stage::Queue:
        valid &= row.event == 1 && row.depth == 0 && row.startUs == released;
        dispatched = row.endUs;
        ++dequeued;
        break;
      case Stage::Callback:
        valid &= row.event == 1 && row.startUs >= dispatched;
        ++callbacks;
        break;
      default: valid = false;
    }
  }
  valid &= trace.dropped() == 0 && scans >= 16 &&
           published == 1 && dequeued == 1 && callbacks == 1;
  if (!completed || !valid || !eventValid || closes != 1 || edges != 10 || events != 1) {
    std::cerr << "Keypad scan failed: check axis pulses, release and cleanup\n";
    return 1;
  }
  return 0;
}
