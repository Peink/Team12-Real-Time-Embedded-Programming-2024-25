#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

namespace team12 {

// Only the keypad writes, under its existing queue lock. The publisher needs
// one bit of advice and never reads keyboard data or calls back into the node.
class InputPressure {
 public:
  using Clock = std::chrono::steady_clock;
  void observe(Clock::time_point now, Clock::duration queued, bool overflow) {
    using namespace std::chrono_literals;
    if (overflow || queued > 100ms)
      until_.store(ticks(now + 1s), std::memory_order_relaxed);
  }
  bool active(Clock::time_point now = Clock::now()) const {
    return ticks(now) < until_.load(std::memory_order_relaxed);
  }
  void clear() { until_.store(0, std::memory_order_relaxed); }

 private:
  static auto ticks(Clock::time_point now) -> std::int64_t {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        now.time_since_epoch()).count();
  }
  static_assert(std::atomic<std::int64_t>::is_always_lock_free);
  std::atomic<std::int64_t> until_{0};
};

}  // namespace team12
