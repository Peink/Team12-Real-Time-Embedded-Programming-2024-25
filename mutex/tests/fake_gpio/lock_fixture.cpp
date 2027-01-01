#include "lock_fixture.hpp"

#include <gpiod.h>

#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <vector>

struct gpiod_chip {};
struct gpiod_line {};

namespace {
using fake_gpio::Call;
using fake_gpio::Failure;
gpiod_chip chip;
gpiod_line pin;
Failure failure = Failure::None;
unsigned remainingFailures = 0;
std::mutex guard;
std::condition_variable changed;
std::vector<Call> calls;

void record(Call call) {
  std::lock_guard<std::mutex> lock(guard);
  calls.push_back(call);
  changed.notify_all();
}
}  // namespace

namespace fake_gpio {
void environment(const char* key, const char* value) {
#ifdef _WIN32
  const auto status = _putenv_s(key, value);
#else
  const auto status = setenv(key, value, 1);
#endif
  if (status) throw std::runtime_error("Cannot configure GPIO test");
}

void failOn(Failure mode) { failure = mode; }
void failWrites(unsigned count) { remainingFailures = count; }

bool waitCalls(unsigned count, std::chrono::milliseconds timeout) {
  std::unique_lock<std::mutex> lock(guard);
  return changed.wait_for(lock, timeout, [&] { return calls.size() >= count; });
}

void expectCalls(std::initializer_list<Call> expected) {
  std::lock_guard<std::mutex> lock(guard);
  if (calls != std::vector<Call>(expected))
    throw std::runtime_error("Unexpected lock GPIO transition sequence");
  calls.clear();
}
}  // namespace fake_gpio

extern "C" {
gpiod_chip* gpiod_chip_open_by_name(const char* name) {
  record(Call::Open);
  return failure == Failure::Open || std::strcmp(name, "gpiochip4") ? nullptr : &chip;
}
void gpiod_chip_close(gpiod_chip* handle) {
  if (handle != &chip) std::abort();
  record(Call::Close);
}
gpiod_line* gpiod_chip_get_line(gpiod_chip* handle, unsigned offset) {
  record(Call::Lookup);
  return failure == Failure::Lookup || handle != &chip || offset != 25 ? nullptr : &pin;
}
int gpiod_line_request_output(gpiod_line* line, const char* consumer, int initial) {
  record(initial ? Call::RequestHigh : Call::RequestLow);
  return failure == Failure::Request || line != &pin || std::strcmp(consumer, "team12-lock")
             ? -1 : 0;
}
void gpiod_line_release(gpiod_line* line) {
  if (line != &pin) std::abort();
  record(Call::Release);
}
int gpiod_line_set_value(gpiod_line* line, int level) {
  if (line != &pin) std::abort();
  record(level ? Call::High : Call::Low);
  if (!remainingFailures) return 0;
  --remainingFailures;
  return -1;
}
}
