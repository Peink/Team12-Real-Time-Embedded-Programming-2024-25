#pragma once

#include <chrono>
#include <optional>

namespace echo {

// Elapsed time is measured between GPIO edge timestamps, never by loop count.
constexpr auto timeout = std::chrono::milliseconds(30);
enum class Transition { None, Enter, Leave };

class Proximity {
 public:
  explicit Proximity(std::chrono::microseconds threshold) : threshold_(threshold) {}

  Transition sample(std::optional<std::chrono::nanoseconds> width) {
    if (!width || width->count() <= 0 || *width >= timeout) {
      // Missing evidence breaks a streak but cannot silence a latched alarm.
      hits_ = 0;
    } else if (*width > threshold_) {
      hits_ = 0;
      if (active_) {
        active_ = false;
        return Transition::Leave;
      }
    } else if (!active_ && ++hits_ == 10) {
      active_ = true;
      return Transition::Enter;
    }
    return Transition::None;
  }

 private:
  std::chrono::microseconds threshold_;
  int hits_ = 0;
  bool active_ = false;
};

}  // namespace echo
