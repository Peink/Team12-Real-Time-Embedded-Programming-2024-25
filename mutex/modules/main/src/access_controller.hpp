#pragma once

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "lock_output.hpp"
#include "mutex_node.hpp"

namespace team12::access {
using Clock = std::chrono::steady_clock;
using Time = Clock::time_point;
enum class Mode { Off, Simulate, Gpio };
enum class Policy { Either, Pin, Finger, Both };

struct Settings {
  Mode mode = Mode::Off;
  Policy policy = Policy::Either;
  std::chrono::milliseconds hold{3000};
  unsigned line = 0;
  bool activeHigh = false;
  std::string trace;

  static Settings fromEnvironment();
};

// A fingerprint result is valid only for a request admitted by this gate.
// In two-factor mode the request must start after the PIN was accepted.
class Authorization {
 public:
  explicit Authorization(Policy policy) : policy_(policy) {}
  void beginFingerprint(Time now) noexcept;
  void cancel() noexcept;
  bool verified(lcy::UnlockResult result, Time now) noexcept;

 private:
  static constexpr auto window = std::chrono::seconds(15);
  Policy policy_;
  Time pinUntil_{}, fingerUntil_{};
};

class Controller final : public lcy::AccessGate {
 public:
  static std::unique_ptr<Controller> fromEnvironment();
  Controller(Settings settings, std::unique_ptr<Output> output);
  ~Controller() override;
  void beginFingerprint() noexcept override;
  void cancel() noexcept override;
  void verified(lcy::UnlockResult result) noexcept override;
  void stop();
  bool faulted() const;

 private:
  struct Sample {
    unsigned seq;
    const char* event;
    Time at, due;
    bool ok;
  };
  void run();
  void record(const char* event, Time at, bool ok);
  bool save() const;

  const Settings settings_;
  const Time start_ = Clock::now();
  std::unique_ptr<Output> output_;
  Authorization auth_;
  mutable std::mutex mutex_;
  std::condition_variable changed_;
  bool busy_ = false, stopping_ = false, fault_ = false;
  unsigned seq_ = 0;
  Time grant_{}, due_{};
  std::vector<Sample> samples_;
  bool overflow_ = false;
  std::thread worker_;
};
}  // namespace team12::access
