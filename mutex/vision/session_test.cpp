#include "session.hpp"

#include <iostream>
#include <limits>

using namespace team12::vision;
using namespace std::chrono_literals;

#define CHECK(expr) do { if (!(expr)) { std::cerr << #expr << " failed at " << __LINE__ << '\n'; return 1; } } while (false)

int main() {
  const Clock::time_point start{};
  Votes votes(0.5, start + 10s);
  auto now = start;
  std::uint64_t id = 0;
  auto step = [&](std::optional<double> score, bool same = true) {
    now += 200ms;
    return votes.observe(now, {now, ++id, true}, score, same);
  };
  for (double score : {0.5, 0.4, 0.8, 0.2})
    CHECK(step(score) == Verdict::Collecting);
  CHECK(step(0.5) == Verdict::Match && votes.positives() == 3);
  CHECK(step(0.4) == Verdict::NoMatch && votes.positives() == 2);
  CHECK(step(0.9, false) == Verdict::Collecting && votes.count() == 1);
  CHECK(step(std::nullopt) == Verdict::Rejected && votes.count() == 0);
  CHECK(step(0.9) == Verdict::Collecting);
  now += 300ms;
  CHECK(step(0.9) == Verdict::Collecting && votes.count() == 1);
  CHECK(votes.observe(now, {now, id, true}, 0.9, true) == Verdict::Rejected);
  CHECK(votes.observe(now, {now - 500ms, ++id, true}, 0.9, true) == Verdict::Rejected);
  CHECK(votes.observe(now, {now + 1ms, ++id, true}, 0.9, true) == Verdict::Rejected);
  for (double score : {-1.1, 1.1, std::numeric_limits<double>::quiet_NaN(),
                       std::numeric_limits<double>::infinity()}) {
    CHECK(step(score) == Verdict::Rejected && votes.count() == 0);
    bool failed = false;
    try { Votes invalid(score, start + 1s); }
    catch (const std::invalid_argument&) { failed = true; }
    CHECK(failed);
  }
  CHECK(votes.observe(start + 10s, {start + 10s, 1, true}, 1., true) == Verdict::Expired);
  CHECK(votes.count() == 0);
  CHECK(votes.observe(start, {start, 3, true}, 1., true) == Verdict::Expired);
  for (double invalid : {-1., 0.}) {
    bool rejected = false;
    try { Votes noThreshold(invalid, start + 1s); }
    catch (const std::invalid_argument&) { rejected = true; }
    CHECK(rejected);
  }
  CHECK(continuity(FrameStamp{now, 65535, false}, {now + 10ms, 0, false}) == Continuity::Next);
  CHECK(continuity(FrameStamp{now, 23, false}, {now + 10ms, 0, false}) == Continuity::Reset);
  CHECK(continuity(FrameStamp{now, 5, true}, {now + 10ms, 2, true}) == Continuity::Reset);
  CHECK(continuity(FrameStamp{now, 1, true}, {now + 10ms, 2, false}) == Continuity::Reset);
  PressureFence pressure;
  CHECK(pressure.accepts(now) && !pressure.pending());
  pressure.mark(now);
  pressure.mark(now + 10ms);
  CHECK(pressure.pending() && !pressure.accepts(now + 10ms));
  CHECK(pressure.accepts(now + 11ms));  // New frame may already be waiting.
  CHECK(pressure.resetDisplay() && !pressure.resetDisplay() && pressure.pending());
  CHECK(pressure.resetWorker() && !pressure.resetWorker());
  CHECK(!pressure.accepts(now) && pressure.accepts(now + 20ms));
  Pace pace;
  pace.record(200ms);
  CHECK(pace.period() == 200ms);
  pace.record(180ms);
  CHECK(pace.period() == 400ms);
  for (int i = 0; i < 4; ++i) pace.record(100ms);
  CHECK(pace.period() == 400ms);
  pace.record(140ms);
  CHECK(pace.period() == 200ms);
  return 0;
}
