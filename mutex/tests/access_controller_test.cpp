#include "access_controller.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace {
using namespace std::chrono_literals;
using namespace team12::access;
using Result = lcy::UnlockResult;

void check(bool ok, int line) {
  if (!ok) throw std::runtime_error("Access controller test failed on line " + std::to_string(line));
}
#define CHECK(expr) check((expr), __LINE__)

void option(const char* name, const char* value) {
#ifdef _WIN32
  CHECK(_putenv_s(name, value) == 0);
#else
  CHECK(setenv(name, value, 1) == 0);
#endif
}

void configuration() {
  for (const auto* name : {"TEAM12_LOCK_MODE", "TEAM12_LOCK_LINE", "TEAM12_LOCK_ACTIVE",
                           "TEAM12_LOCK_HOLD_MS", "TEAM12_LOCK_POLICY", "TEAM12_ACCESS_CSV"})
    option(name, "");
  CHECK(!Controller::fromEnvironment());
  auto reject = [](const char* name, const char* value) {
    option(name, value);
    try {
      Settings::fromEnvironment();
      CHECK(false);
    } catch (const std::invalid_argument&) {}
  };
  reject("TEAM12_LOCK_MODE", "on");
  reject("TEAM12_LOCK_MODE", "gpio");  // Missing hold, line and polarity.
  reject("TEAM12_LOCK_HOLD_MS", "100");
  reject("TEAM12_LOCK_LINE", "-1");
  reject("TEAM12_LOCK_LINE", "5x");
  reject("TEAM12_LOCK_LINE", "5");     // Missing polarity.
  reject("TEAM12_LOCK_ACTIVE", "1");
  option("TEAM12_LOCK_ACTIVE", "low");
  auto s = Settings::fromEnvironment();
  CHECK(s.mode == Mode::Gpio && s.line == 5 && !s.activeHigh && s.hold == 100ms);
  option("TEAM12_LOCK_ACTIVE", "high");
  CHECK(Settings::fromEnvironment().activeHigh);
  // The portable executable does not include the physical backend.
#ifndef TEAM12_GPIO_LOCK
  try {
    Controller::fromEnvironment();
    CHECK(false);
  } catch (const std::runtime_error&) {}
#endif
  option("TEAM12_LOCK_MODE", "simulate");
  for (const char* bad : {"0", "99", "10001", "100 ", "30.5", "+200", "99999999999"})
    reject("TEAM12_LOCK_HOLD_MS", bad);
  option("TEAM12_LOCK_HOLD_MS", "10000");
  reject("TEAM12_LOCK_POLICY", "any");
  option("TEAM12_LOCK_POLICY", "both");
  CHECK(Settings::fromEnvironment().policy == Policy::Both);
  option("TEAM12_LOCK_HOLD_MS", "");
  CHECK(Settings::fromEnvironment().hold == 3000ms);
  option("TEAM12_LOCK_MODE", "off");
  CHECK(!Controller::fromEnvironment());
}

void policy() {
  const Time t = Time{} + 1s;
  for (auto mode : {Policy::Either, Policy::Pin, Policy::Finger, Policy::Both}) {
    Authorization gate(mode);
    CHECK(!gate.verified(Result::PinRejected, t));
    CHECK(!gate.verified(Result::FingerAccepted, t)); // No live request.
    gate.beginFingerprint(t);
    CHECK(!gate.verified(Result::FingerRejected, t));
    CHECK(!gate.verified(Result::FingerAccepted, t));
    gate.beginFingerprint(t);
    CHECK(gate.verified(Result::FingerAccepted, t+2s) ==
          (mode == Policy::Either || mode == Policy::Finger));
    CHECK(!gate.verified(Result::FingerAccepted, t+2s));
    CHECK(gate.verified(Result::PinAccepted, t+3s) ==
          (mode == Policy::Either || mode == Policy::Pin));
    gate.beginFingerprint(t+4s);
    gate.cancel();
    CHECK(!gate.verified(Result::FingerAccepted, t+4s));
    gate.beginFingerprint(t+5s);
    CHECK(!gate.verified(Result::FingerAccepted, t+20s));
  }
  Authorization gate(Policy::Both);
  gate.beginFingerprint(t);  // A scan started before the PIN cannot count.
  CHECK(!gate.verified(Result::PinAccepted, t+1s));
  CHECK(!gate.verified(Result::FingerAccepted, t+2s));
  CHECK(!gate.verified(Result::PinAccepted, t+3s));
  gate.beginFingerprint(t+4s);
  CHECK(!gate.verified(Result::FingerAccepted, t+18s));  // Exact deadline.
  CHECK(!gate.verified(Result::PinAccepted, t+19s));
  gate.beginFingerprint(t+20s);
  CHECK(!gate.verified(Result::FingerRejected, t+20s));
  gate.beginFingerprint(t+21s);
  CHECK(!gate.verified(Result::FingerAccepted, t+22s));
  CHECK(!gate.verified(Result::PinAccepted, t+23s));
  gate.beginFingerprint(t+24s);
  CHECK(gate.verified(Result::FingerAccepted, t+25s));
  gate.beginFingerprint(t+26s);
  CHECK(!gate.verified(Result::FingerAccepted, t+27s));
}

struct Observation {
  struct Write { bool released; Time at; };
  std::mutex mutex;
  std::condition_variable changed;
  std::vector<Write> writes;
  bool failRelease = false;
  unsigned failRestores = 0;

  std::vector<Write> wait(unsigned count) {
    std::unique_lock<std::mutex> lock(mutex);
    CHECK(changed.wait_for(lock, 2s, [&] { return writes.size() >= count; }));
    return writes;
  }
};

struct Mock : Output {
  Observation& obs;
  explicit Mock(Observation& o) : obs(o) {}
  bool setReleased(bool value) noexcept override {
    std::lock_guard<std::mutex> lock(obs.mutex);
    obs.writes.push_back({value, Clock::now()});
    obs.changed.notify_all();
    if (value) return !obs.failRelease;
    if (!obs.failRestores) return true;
    --obs.failRestores;
    return false;
  }
};

Settings simulation() {
  Settings s;
  s.mode = Mode::Simulate;
  s.hold = 150ms;
  return s;
}

void relock() {
  Observation obs;
  Controller c(simulation(), std::make_unique<Mock>(obs));
  const auto start = Clock::now();
  std::vector<std::thread> producers;
  for (int i=0; i<4; ++i) producers.emplace_back([&] { c.verified(Result::PinAccepted); });
  for (auto& t : producers) t.join();
  CHECK(obs.wait(1).front().released);
  std::this_thread::sleep_for(75ms);
  c.verified(Result::PinAccepted);
  c.beginFingerprint();
  c.verified(Result::FingerAccepted);
  auto writes = obs.wait(2);
  CHECK(!writes[1].released && writes[1].at >= start + 150ms);
  c.stop();
  c.stop();
  c.verified(Result::PinAccepted);
  CHECK(obs.writes.size() == 2 && !c.faulted());
}

void faults() {
  for (bool releaseFails : {true, false}) {
    Observation obs;
    obs.failRelease = releaseFails;
    obs.failRestores = 1;
    Controller c(simulation(), std::make_unique<Mock>(obs));
    c.verified(Result::PinAccepted);
    const auto writes = obs.wait(3);
    CHECK(writes[0].released && !writes[1].released && !writes[2].released);
    CHECK(c.faulted());
    c.verified(Result::PinAccepted);
    std::this_thread::sleep_for(30ms);
    c.stop();
    CHECK(obs.writes.size() == 3);
  }
  Observation stuck;
  stuck.failRestores = 1000;
  Controller c(simulation(), std::make_unique<Mock>(stuck));
  c.verified(Result::PinAccepted);
  stuck.wait(2);
  c.stop();
  CHECK(c.faulted() && stuck.writes.size() >= 4);
}

void shutdown() {
  Observation obs;
  auto s = simulation();
  s.policy = Policy::Both;
  s.hold = 10000ms;
  const auto start = Clock::now();
  {
    Controller c(s, std::make_unique<Mock>(obs));
    c.verified(Result::PinAccepted);
    c.beginFingerprint();
    c.cancel();
    c.verified(Result::FingerAccepted);
    c.verified(Result::PinAccepted);
    c.beginFingerprint();
    c.verified(Result::FingerAccepted);
    CHECK(obs.wait(1).front().released);
  }
  CHECK(obs.writes.size() == 2 && !obs.writes.back().released);
  CHECK(Clock::now() - start < 2s);
}

// Exercise the real worker, including tracing, with an in-memory output only.
void cycles(const std::filesystem::path& path, unsigned count) {
  CHECK(!std::filesystem::exists(path));
  auto s = simulation();
  s.policy = Policy::Both;
  s.trace = path.string();
  s.hold = 100ms;
  Observation obs;
  Controller controller(s, std::make_unique<Mock>(obs));
  for (unsigned i=0; i<count; ++i) {
    controller.verified(Result::PinAccepted);
    controller.beginFingerprint();
    controller.verified(Result::FingerAccepted);
    CHECK(obs.wait(2*i+1).back().released);
    std::this_thread::sleep_for(50ms);
    controller.verified(Result::PinAccepted); // Does not extend the deadline.
    CHECK(!obs.wait(2*i+2).back().released);
    std::this_thread::sleep_for(10ms);
  }
  controller.stop();
  CHECK(!controller.faulted() && obs.writes.size() == count * 2);
  std::ifstream csv(path);
  std::string row;
  CHECK(std::getline(csv, row) && row == "seq,mode,event,at_us,due_us,ok");
  for (unsigned i=1; i<=count; ++i) {
    long long due = 0;
    for (const char* event : {"grant", "release", "relock"}) {
      CHECK(static_cast<bool>(std::getline(csv, row)));
      const auto prefix = std::to_string(i) + ",simulate," + event + ",";
      CHECK(row.find(prefix) == 0);
      std::istringstream data(row.substr(prefix.size()));
      long long at, deadline;
      int ok;
      char sep, sep2;
      CHECK(static_cast<bool>(data >> at >> sep >> deadline >> sep2 >> ok));
      CHECK(sep == ',' && sep2 == ',' && ok == 1);
      if (!due) due = at + 100000;
      CHECK(deadline == due);
    }
  }
  CHECK(!std::getline(csv, row));
}

}  // namespace

int main(int argc, char** argv) try {
  if (argc == 3 && std::string(argv[1]) == "--simulate") {
    cycles(argv[2], 100);
    return 0;
  }
  CHECK(argc == 1);
  configuration();
  policy();
  relock();
  faults();
  shutdown();
  const auto path = std::filesystem::temp_directory_path() /
      ("team12-sim-" + std::to_string(Clock::now().time_since_epoch().count()) + ".csv");
  cycles(path, 2);
  std::filesystem::remove(path);
  return 0;
} catch (const std::exception& e) {
  std::cerr << e.what() << '\n';
  return 1;
}
