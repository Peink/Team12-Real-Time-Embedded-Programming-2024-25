#include "keypad_state.hpp"

namespace keypad {
namespace {
constexpr int confirmKey = 10;
constexpr int cancelKey = 11;
constexpr int changeKey = 12;
constexpr int enrollKey = 13;
constexpr int eraseKey = 14;
constexpr int fingerprintKey = 15;
}  // namespace

void Keypad::reset() {
  stage_ = Stage::Verify;
  input_.fill(0);
  proposed_.fill(0);
  count_ = 0;
  overflow_ = false;
  deadline_ = {};
}

bool Keypad::expire(Clock::time_point now) {
  if ((stage_ == Stage::Verify && count_ == 0) || now < deadline_) return false;
  reset();
  return true;
}

// The state consumer waits for feedback while scanning continues. Give the full interval
// after the warning, and revoke the operation if the warning did not play.
void Keypad::warningFinished(bool played, Clock::time_point now) {
  if (stage_ != Stage::Warning) return;
  if (!played || now >= deadline_) {
    reset();
    return;
  }
  stage_ = Stage::ConfirmErase;
  deadline_ = now + confirmWindow;
}

Action Keypad::press(int key, Clock::time_point now, const Save& save) {
  expire(now);
  if (key == fingerprintKey || key == cancelKey) {
    reset();
    // The fingerprint node already receives key 15 from the same broadcast.
    return key == fingerprintKey ? Action::None : Action::Cancelled;
  }
  if (stage_ == Stage::Warning || stage_ == Stage::ConfirmErase) {
    const bool confirmed = stage_ == Stage::ConfirmErase && key == eraseKey;
    reset();  // Consume authorization before dispatching any external event.
    return confirmed ? Action::EraseAll : Action::Cancelled;
  }
  if (key >= changeKey && key <= eraseKey) {
    reset();
    if (!pin_) return Action::Unavailable;
    deadline_ = now + idleTimeout;
    if (key == changeKey) stage_ = Stage::Change;
    if (key == enrollKey) stage_ = Stage::Enroll;
    if (key == eraseKey) stage_ = Stage::Erase;
    return Action::RequestCurrent;
  }
  if (key == confirmKey) return confirm(now, save);
  if (key < 0 || key > 9) {
    reset();
    return Action::Invalid;
  }

  if (count_ < input_.size()) input_[count_++] = static_cast<char>('0' + key);
  else overflow_ = true;  // Never accept a prefix or suffix of an overlong PIN.
  deadline_ = now + idleTimeout;
  return Action::None;
}

Action Keypad::confirm(Clock::time_point now, const Save& save) {
  if (!pin_ || count_ != input_.size() || overflow_) {
    reset();
    return pin_ ? Action::Invalid : Action::Unavailable;
  }

  const auto stage = stage_;
  const auto digits = input_;
  const bool repeated = digits == proposed_;
  reset();

  if (stage == Stage::NewPin) {
    proposed_ = digits;
    stage_ = Stage::Repeat;
    deadline_ = now + idleTimeout;
    return Action::RepeatNew;
  }
  if (stage == Stage::Repeat) {
    if (!repeated) return Action::Mismatch;
    const auto result = save ? save(digits) : SaveResult::Unchanged;
    if (result == SaveResult::Unchanged) return Action::SaveFailed;
    if (result != SaveResult::Saved) {
      // Replacement may already have happened. Never guess which PIN is valid.
      pin_.reset();
      return Action::Unavailable;
    }
    pin_ = digits;
    return Action::Changed;
  }

  if (digits != *pin_)
    return stage == Stage::Verify ? Action::Rejected : Action::ManagementRejected;
  switch (stage) {
    case Stage::Verify: return Action::Accepted;
    case Stage::Change:
      stage_ = Stage::NewPin;
      deadline_ = now + idleTimeout;
      return Action::RequestNew;
    case Stage::Enroll: return Action::Enroll;
    case Stage::Erase:
      stage_ = Stage::Warning;
      deadline_ = now + confirmWindow;
      return Action::ConfirmErase;
    default: return Action::Invalid;
  }
}

}  // namespace keypad
