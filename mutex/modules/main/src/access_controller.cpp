#include "access_controller.hpp"

#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string_view>
#include <utility>

#ifdef __linux__
#include <fcntl.h>
#include <unistd.h>
#endif

#ifdef TEAM12_GPIO_LOCK
#include "gpio_lock.hpp"
#endif

namespace team12::access {
namespace {
using namespace std::chrono_literals;
using Result = lcy::UnlockResult;

class Simulation final : public Output {
 public:
  bool setReleased(bool) noexcept override { return true; }
};

std::string_view option(const char* name) {
  const auto* value = std::getenv(name);
  return value ? value : "";
}

unsigned number(std::string_view value, const char* name) {
  unsigned n = 0;
  const auto end = value.data() + value.size();
  const auto parsed = std::from_chars(value.data(), end, n);
  if (parsed.ec != std::errc{} || parsed.ptr != end)
    throw std::invalid_argument(std::string("Invalid or missing ") + name);
  return n;
}

constexpr std::size_t traceLimit = 60000;
}  // namespace

Settings Settings::fromEnvironment() {
  Settings s;
  const auto mode = option("TEAM12_LOCK_MODE");
  if (mode.empty() || mode == "off") return s;
  if (mode == "simulate") s.mode = Mode::Simulate;
  else if (mode == "gpio") s.mode = Mode::Gpio;
  else throw std::invalid_argument("TEAM12_LOCK_MODE must be off, simulate or gpio");

  const auto policy = option("TEAM12_LOCK_POLICY");
  if (policy == "both") s.policy = Policy::Both;
  else if (policy == "finger") s.policy = Policy::Finger;
  else if (policy == "pin") s.policy = Policy::Pin;
  else if (policy != "either" && !policy.empty())
    throw std::invalid_argument("TEAM12_LOCK_POLICY must be either, pin, finger or both");

  const auto hold = option("TEAM12_LOCK_HOLD_MS");
  if (s.mode == Mode::Gpio || !hold.empty()) {
    s.hold = std::chrono::milliseconds(number(hold, "TEAM12_LOCK_HOLD_MS"));
    if (s.hold < 100ms || s.hold > 10000ms)
      throw std::invalid_argument("TEAM12_LOCK_HOLD_MS must be 100..10000");
  }
  if (s.mode == Mode::Gpio) {
    s.line = number(option("TEAM12_LOCK_LINE"), "TEAM12_LOCK_LINE");
    const auto level = option("TEAM12_LOCK_ACTIVE");
    if (level != "high" && level != "low")
      throw std::invalid_argument("Set TEAM12_LOCK_ACTIVE to high or low");
    s.activeHigh = level == "high";
  }
  s.trace = option("TEAM12_ACCESS_CSV");
  return s;
}

void Authorization::beginFingerprint(Time now) noexcept {
  if (policy_ == Policy::Pin || (policy_ == Policy::Both && now >= pinUntil_)) {
    cancel();
    return;
  }
  fingerUntil_ = policy_ == Policy::Both ? pinUntil_ : now + window;
}

void Authorization::cancel() noexcept {
  pinUntil_ = fingerUntil_ = {};
}

bool Authorization::verified(Result result, Time now) noexcept {
  const bool freshFinger = now < fingerUntil_;
  cancel();  // Consume pending factors on rejection, success or a new PIN.
  if (result == Result::PinAccepted) {
    if (policy_ == Policy::Both) pinUntil_ = now + window;
    return policy_ == Policy::Either || policy_ == Policy::Pin;
  }
  return result == Result::FingerAccepted && freshFinger && policy_ != Policy::Pin;
}

std::unique_ptr<Controller> Controller::fromEnvironment() {
  auto config = Settings::fromEnvironment();
  if (config.mode == Mode::Off) return {};
  std::unique_ptr<Output> output;
  if (config.mode == Mode::Simulate) {
    output = std::make_unique<Simulation>();
    std::fputs("Lock simulation active. No actuator output.\n", stderr);
  } else {
#ifdef TEAM12_GPIO_LOCK
    output = makeGpio(config.line, config.activeHigh);
#else
    throw std::runtime_error("This build has no physical lock backend");
#endif
  }
  return std::make_unique<Controller>(std::move(config), std::move(output));
}

Controller::Controller(Settings settings, std::unique_ptr<Output> output)
    : settings_(std::move(settings)), output_(std::move(output)), auth_(settings_.policy) {
  if (settings_.mode == Mode::Off || !output_ || settings_.hold < 100ms || settings_.hold > 10000ms)
    throw std::invalid_argument("Invalid lock configuration");
  if (!settings_.trace.empty()) samples_.reserve(traceLimit);
  worker_ = std::thread(&Controller::run, this);
}

Controller::~Controller() { stop(); }

void Controller::beginFingerprint() noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!busy_ && !stopping_ && !fault_) auth_.beginFingerprint(Clock::now());
}

void Controller::cancel() noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  auth_.cancel();
}

void Controller::verified(Result result) noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto now = Clock::now();
  if (busy_ || stopping_ || fault_ || !auth_.verified(result, now)) return;
  // One grant, no queue and no extension of an active release.
  busy_ = true;
  grant_ = now;
  due_ = now + settings_.hold;
  changed_.notify_one();
}

bool Controller::faulted() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return fault_;
}

void Controller::record(const char* event, Time at, bool ok) {
  if (settings_.trace.empty()) return;
  if (samples_.size() == traceLimit) {
    overflow_ = true;
    return;
  }
  samples_.push_back({seq_, event, at, due_, ok});
}

void Controller::run() {
  std::unique_lock<std::mutex> lock(mutex_);
  while (!stopping_) {
    changed_.wait(lock, [this] { return stopping_ || busy_; });
    if (stopping_) break;
    ++seq_;
    record("grant", grant_, true);
    lock.unlock();
    // Late grants must never produce a delayed unlock. The worker owns all
    // GPIO I/O so device writes cannot hold the keypad or fingerprint mutex.
    const auto now = Clock::now();
    const bool released = now < due_ && now - grant_ <= 100ms && output_->setReleased(true);
    const auto done = Clock::now();
    lock.lock();
    record("release", done, released);
    if (!released) fault_ = true;
    else changed_.wait_until(lock, due_, [this] { return stopping_; });

    unsigned stoppingAttempts = 0;
    bool warned = false;
    for (;;) {
      const bool shutdown = stopping_ && Clock::now() < due_ && released;
      lock.unlock();
      const bool restored = output_->setReleased(false);
      const auto at = Clock::now();
      lock.lock();
      record(shutdown ? "stop" : "relock", at, restored);
      if (restored) break;
      // Never grant again after a write failure. Retry the inactive level
      // while running, but bound the retry loop when the process exits.
      fault_ = true;
      if (!warned) {
        warned = true;
        lock.unlock();
        std::fputs("Lock restore failed. Physical state unknown. Retrying inactive output.\n", stderr);
        lock.lock();
      }
      if (stopping_ && ++stoppingAttempts >= 3) break;
      changed_.wait_for(lock, 50ms);
    }
    busy_ = false;
    if (fault_) break;
  }
  lock.unlock();
  if (faulted())
    std::fputs("Lock output fault. Further releases disabled. Inspect actuator and restart.\n", stderr);
}

void Controller::stop() {
  if (!worker_.joinable()) return;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    stopping_ = true;
    auth_.cancel();
  }
  changed_.notify_all();
  worker_.join();
  output_.reset();
  if (!settings_.trace.empty() && !save())
    std::fputs("Access trace incomplete or unavailable. Use a new writable file.\n", stderr);
}

bool Controller::save() const {
  // Persist after stopping. Never overwrite an existing trace or credential.
  if (overflow_) return false;
#ifdef __linux__
  const int fd = ::open(settings_.trace.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  if (fd < 0) return false;
  auto* file = ::fdopen(fd, "w");
  if (!file) {
    ::close(fd);
    return false;
  }
#else
  auto* file = std::fopen(settings_.trace.c_str(), "wx");
  if (!file) return false;
#endif
  const auto us = [this](Time t) -> long long {
    return std::chrono::duration_cast<std::chrono::microseconds>(t - start_).count();
  };
  const auto* mode = settings_.mode == Mode::Simulate ? "simulate" : "gpio";
  bool ok = std::fputs("seq,mode,event,at_us,due_us,ok\n", file) >= 0;
  for (const auto& s : samples_) {
    if (std::fprintf(file, "%u,%s,%s,%lld,%lld,%d\n", s.seq, mode, s.event,
                     us(s.at), us(s.due), static_cast<int>(s.ok)) < 0) {
      ok = false;
      break;
    }
  }
  return std::fclose(file) == 0 && ok;
}
}  // namespace team12::access
