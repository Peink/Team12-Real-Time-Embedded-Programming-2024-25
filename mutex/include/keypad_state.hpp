#pragma once

#include <chrono>
#include <functional>
#include <optional>

#include "pin_store.hpp"

namespace keypad {

enum class Action {
  None, Accepted, Rejected, Invalid, Cancelled, RequestCurrent, RequestNew,
  RepeatNew, Changed, Mismatch, SaveFailed, Unavailable, Enroll, ConfirmErase,
  EraseAll, ManagementRejected
};

class Keypad {
 public:
  using Clock = std::chrono::steady_clock;
  using Save = std::function<SaveResult(const Pin&)>;
  static constexpr auto confirmWindow = std::chrono::seconds(10);
  static constexpr auto idleTimeout = std::chrono::seconds(30);

  explicit Keypad(std::optional<Pin> pin) : pin_(pin) {}

  Action press(int key, Clock::time_point now, const Save& save);
  bool expire(Clock::time_point now);
  void warningFinished(bool played, Clock::time_point now);
  void reset();

 private:
  enum class Stage { Verify, Change, Enroll, Erase, NewPin, Repeat, Warning, ConfirmErase };
  Action confirm(Clock::time_point now, const Save& save);

  std::optional<Pin> pin_;
  Stage stage_ = Stage::Verify;
  Pin input_{};
  Pin proposed_{};
  std::size_t count_ = 0;
  bool overflow_ = false;
  Clock::time_point deadline_{};
};

}  // namespace keypad
