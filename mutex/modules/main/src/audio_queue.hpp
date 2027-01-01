#pragma once

#include <algorithm>
#include <chrono>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace lcy {

// AudioPlayer owns the lock. Pass monotonic time explicitly so queue behavior
// is testable without ALSA, sleeping or launching a child process.
class AudioQueue {
 public:
  using Clock = std::chrono::steady_clock;
  using Time = Clock::time_point;

  bool empty() const { return clips_.empty(); }
  void clear() {
    clips_.clear();
    lastWasWarning_ = false;
  }

  void enqueue(const char* file, Time now) {
    const auto cue = classify(file);
    expire(now);
    // Keep the latest step or outcome for each task. Keypad and fingerprint
    // operations can overlap, so one must not retire the other's prompts.
    clips_.erase(std::remove_if(clips_.begin(), clips_.end(), [cue](const Clip& c) {
      return supersedes(cue, c.cue);
    }), clips_.end());
    if (clips_.size() >= 4) {
      // A prompt must never evict a result. At equal priority drop only
      // the oldest entry, keeping the remaining results in arrival order.
      const auto oldest = std::min_element(clips_.begin(), clips_.end(),
          [](const Clip& a, const Clip& b) { return kind(a.cue) < kind(b.cue); });
      if (kind(oldest->cue) > kind(cue)) return;
      clips_.erase(oldest);
    }
    clips_.push_back({file, now, cue});
  }

  std::optional<std::string> take(Time now) {
    expire(now);
    if (clips_.empty()) return std::nullopt;
    // One repeating GPIO fault cannot continually overtake pending results.
    const auto priority = [this](Cue cue) {
      return lastWasWarning_ && cue == Cue::Warning ? Kind::Prompt : kind(cue);
    };
    const auto next = std::max_element(clips_.begin(), clips_.end(),
        [&](const Clip& a, const Clip& b) { return priority(a.cue) < priority(b.cue); });
    lastWasWarning_ = next->cue == Cue::Warning;
    auto file = std::move(next->name);
    clips_.erase(next);
    return file;
  }

 private:
  enum class Kind { Prompt, Result, Warning };
  enum class Cue { PinPrompt, FingerPrompt, Pin, Change, Verify, Enroll, Erase, Warning };
  struct Clip { std::string name; Time requested; Cue cue; };

  static Cue classify(std::string_view file) {
    // Keep the device modules' existing audio sink and numbered WAV contract.
    if (file == "4.wav" || file == "5.wav" || file == "6.wav") return Cue::PinPrompt;
    if (file == "7.wav" || file == "8.wav") return Cue::Change;
    if (file == "9.wav") return Cue::Warning;
    if (file == "10.wav") return Cue::FingerPrompt;
    if (file == "11.wav" || file == "12.wav") return Cue::Verify;
    if (file == "13.wav" || file == "14.wav") return Cue::Enroll;
    if (file == "15.wav" || file == "16.wav") return Cue::Erase;
    return Cue::Pin;  // PIN accepted, rejected or cancelled.
  }

  static Kind kind(Cue cue) {
    if (cue == Cue::PinPrompt || cue == Cue::FingerPrompt) return Kind::Prompt;
    return cue == Cue::Warning ? Kind::Warning : Kind::Result;
  }

  static bool supersedes(Cue next, Cue pending) {
    if (next == pending) return true;
    if (pending == Cue::PinPrompt) return next == Cue::Pin || next == Cue::Change;
    if (pending == Cue::FingerPrompt)
      return next == Cue::Verify || next == Cue::Enroll || next == Cue::Erase;
    return false;  // The generic warning may come from either module.
  }

  void expire(Time now) {
    using namespace std::chrono_literals;
    clips_.erase(std::remove_if(clips_.begin(), clips_.end(), [now](const Clip& c) {
      // The 2.47 s finger instruction can outlast a fast verification.
      const auto lifetime = kind(c.cue) == Kind::Prompt ? 2s : 10s;
      return now - c.requested >= lifetime;
    }), clips_.end());
  }

  std::deque<Clip> clips_;
  bool lastWasWarning_ = false;
};
}  // namespace lcy
