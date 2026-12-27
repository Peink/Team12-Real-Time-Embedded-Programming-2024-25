#pragma once

#include "scoring.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <utility>

namespace team12::vision {
using Clock = std::chrono::steady_clock;
inline constexpr auto kExpiry = std::chrono::milliseconds(500);

struct FrameStamp {
  Clock::time_point source;
  std::uint64_t number;
  bool timed;
};

// Access under the pipeline lock. The GUI and worker each clear once even
// when the first post-pressure frame arrives before either can wake up.
class PressureFence {
 public:
  void mark(Clock::time_point source) {
    if (!barrier_ || source > *barrier_) barrier_ = source;
    worker_ = display_ = true;
  }
  bool accepts(Clock::time_point source) const {
    return !barrier_ || source > *barrier_;
  }
  bool pending() const { return worker_; }
  bool resetWorker() { return std::exchange(worker_, false); }
  bool resetDisplay() { return std::exchange(display_, false); }

 private:
  std::optional<Clock::time_point> barrier_;
  bool worker_ = false, display_ = false;
};

// The old sequence wraps at 65535. Skips are normal when sampling a faster
// stream. Repeats must never earn additional votes. A restart clears history.
enum class Continuity { First, Next, Duplicate, Reset };

inline Continuity continuity(const std::optional<FrameStamp>& last,
                             const FrameStamp& current) {
  if (!last) return Continuity::First;
  if (current.timed != last->timed || current.source < last->source ||
      current.source - last->source >= kExpiry) return Continuity::Reset;
  if (current.number == last->number) return Continuity::Duplicate;
  if (current.timed)
    return current.number > last->number ? Continuity::Next : Continuity::Reset;
  const auto delta = static_cast<std::uint16_t>(current.number - last->number);
  return delta < 32768 ? Continuity::Next : Continuity::Reset;
}

enum class Verdict { Collecting, Match, NoMatch, Rejected, Expired };

class Votes {
 public:
  Votes(double threshold, Clock::time_point deadline)
      : threshold_(threshold), deadline_(deadline) {
    if (!evaluation::validCosine(threshold) || threshold <= 0)
      throw std::invalid_argument("Invalid session threshold");
  }

  bool expired(Clock::time_point now) const { return ended_ || now >= deadline_; }
  Clock::time_point deadline() const { return deadline_; }
  int count() const { return count_; }
  int positives() const { return static_cast<int>(std::count(window_.begin(), window_.end(), true)); }

  void clear() {
    window_.fill(false);
    count_ = next_ = 0;
    last_.reset();
  }

  Verdict observe(Clock::time_point now, const FrameStamp& stamp,
                  std::optional<double> score, bool sameTrack) {
    if (expired(now)) {
      ended_ = true;
      clear();
      return Verdict::Expired;
    }
    const auto step = continuity(last_, stamp);
    if (stamp.source > now || now - stamp.source >= kExpiry ||
        step == Continuity::Duplicate || !score || !evaluation::validCosine(*score)) {
      clear();
      return Verdict::Rejected;
    }
    if (step == Continuity::Reset || !sameTrack) clear();
    last_ = stamp;
    window_[next_] = *score >= threshold_;
    next_ = (next_ + 1) % 5;
    count_ = std::min(count_ + 1, 5);
    if (count_ < 5) return Verdict::Collecting;
    return positives() >= 3 ? Verdict::Match : Verdict::NoMatch;
  }

 private:
  double threshold_;
  Clock::time_point deadline_;
  std::optional<FrameStamp> last_;
  std::array<bool, 5> window_{};
  int count_ = 0;
  int next_ = 0;
  bool ended_ = false;
};

// Hysteresis prevents a single long startup frame from throttling the preview.
class Pace {
 public:
  std::chrono::milliseconds period() const {
    return std::chrono::milliseconds(slow_ ? 400 : 200);
  }
  void record(Clock::duration cost) {
    using namespace std::chrono_literals;
    if (slow_) {
      streak_ = cost <= 140ms ? streak_ + 1 : 0;
      if (streak_ == 5) { slow_ = false; streak_ = 0; }
    } else {
      streak_ = cost >= 180ms ? streak_ + 1 : 0;
      if (streak_ == 2) { slow_ = true; streak_ = 0; }
    }
  }

 private:
  bool slow_ = false;
  int streak_ = 0;
};
}  // namespace team12::vision
