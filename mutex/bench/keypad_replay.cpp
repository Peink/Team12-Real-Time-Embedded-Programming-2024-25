// Link this unchanged driver to each revision. No GPIO library or hardware.
// Time, not scanner iteration count, determines which switches are closed.
#include "data_echo_impl.hpp"
#include "data_keyboard_impl.hpp"
#include "replay_scheduler.hpp"
#ifdef TEAM12_WITH_TIMING
#include "runtime_trace.hpp"
#endif
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#else
#include <time.h>
#endif

struct gpiod_chip {};
struct gpiod_line { unsigned pin; };
namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
gpiod_chip chip;
team12::bench::ReplaySchedule schedule;
std::array<gpiod_line, 32> lines{};
struct Observation { int key; long long us; };
std::vector<Observation> responses;
std::vector<long long> scans;
// Distinguish slow host sleeps from time spent inside device callbacks.
std::vector<long long> simulatedWaits;
Clock::time_point origin;
int count = 25, period = 200000;
constexpr int hold = 100000;
bool trace = true;
long long nowUs() {
  return std::chrono::duration_cast<std::chrono::microseconds>(
      Clock::now() - origin).count();
}
long long release(int n) { return static_cast<long long>(period) * n + hold; }
int digit(int n) { return (n % 2) ? 5 : 6; }

class Observer final : public lcy::mutexNode {
 public:
  void onInit() override {}
  void hasEventCallback(lcy::mutex_event_with_param& e) override {
    if (e.event_type == KEY_PRESS_EVENT && e.param)
      responses.push_back({*static_cast<const int*>(e.param), nowUs()});
  }
};
double cpuSeconds() {
#ifdef _WIN32
  FILETIME a{}, b{}, c{}, d{};
  if (!GetProcessTimes(GetCurrentProcess(), &a, &b, &c, &d)) std::abort();
  return (c.dwLowDateTime + 4294967296. * c.dwHighDateTime +
          d.dwLowDateTime + 4294967296. * d.dwHighDateTime) / 1e7;
#else
  timespec ts{};
  if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts)) std::abort();
  return ts.tv_sec + ts.tv_nsec / 1e9;
#endif
}
}  // namespace

extern "C" {
gpiod_chip* gpiod_chip_open_by_name(const char*) { return &chip; }
void gpiod_chip_close(gpiod_chip*) {}
gpiod_line* gpiod_chip_get_line(gpiod_chip*, unsigned pin) {
  return &lines.at(pin);
}
int gpiod_line_request_output(gpiod_line*, const char*, int) { return 0; }
int gpiod_line_request_input(gpiod_line*, const char*) { return 0; }
int gpiod_line_request_both_edges_events(gpiod_line*, const char*) { return 0; }
int gpiod_line_request_rising_edge_events(gpiod_line* line, const char*) {
  if (line->pin == 24) schedule.applyOnce();
  if (trace && line->pin == 24) {
    const auto t = nowUs();
    if (t >= 0 && t < release(count)) scans.push_back(t);
  }
  return 0;
}
int gpiod_line_request_bulk_output(gpiod_line_bulk*, const char*, const int*) { return 0; }
int gpiod_line_set_value_bulk(gpiod_line_bulk*, const int*) { return 0; }
int gpiod_line_set_value(gpiod_line*, int) { return 0; }
int gpiod_line_get_value(gpiod_line*) { return 0; }
int gpiod_line_event_wait(gpiod_line* line, const timespec* timeout) {
  const auto t = nowUs();
  if (line->pin != ECHO_PIN && t >= 0 && t / period < count && t % period < hold) {
    const auto col = digit(static_cast<int>(t / period)) == 6 ? 22u : 27u;
    if (line->pin == 23 || line->pin == col) return 1;
  }
  std::this_thread::sleep_for(std::chrono::seconds(timeout->tv_sec) +
                              std::chrono::nanoseconds(timeout->tv_nsec));
  if (trace && line->pin == 24 && t >= 0 && t < release(count))
    simulatedWaits.push_back(nowUs() - t);
  return 0;
}
int gpiod_line_event_read(gpiod_line*, gpiod_line_event* event) {
  event->event_type = GPIOD_LINE_EVENT_RISING_EDGE;
  return 0;
}
void gpiod_line_release(gpiod_line*) {}
void gpiod_line_release_bulk(gpiod_line_bulk*) {}
}

int main(int argc, char** argv) {
  if (argc < 2 || argc > 6) {
    std::cerr << "Usage: replay CSV [samples] [period_ms] [trace=1] [settle_ms]\n";
    return 2;
  }
  auto argument = [&](int pos, int fallback, int high) {
    if (argc <= pos) return fallback;
    auto value = team12::bench::nonnegative(argv[pos]);
    return value && *value <= high ? static_cast<int>(*value) : -1;
  };
  count = argument(2, 25, 100000);
  const int ms = argument(3, 200, 2000);
  const int tracing = argument(4, 1, 1);
  const int settle = argument(5, 300, 600000);
  if (count < 1 || ms < 150 || tracing < 0 || settle < 200 || !schedule.configure())
    return 2;
  trace = tracing != 0;
  period = ms * 1000;
  std::ofstream csv(argv[1]);
  if (!csv) return 2;
#ifdef _WIN32
  // Windows host emulation only. Request timer precision for this process.
#ifdef PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION
  PROCESS_POWER_THROTTLING_STATE policy{PROCESS_POWER_THROTTLING_CURRENT_VERSION,
      PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION, 0};
  if (!SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling,
                             &policy, sizeof(policy)))
    std::cerr << "Process timer policy unavailable. Check mock_wait_p99_ms.\n";
#endif
  if (timeBeginPeriod(1) != TIMERR_NOERROR) return 2;
#endif
  for (unsigned i = 0; i < lines.size(); ++i) lines[i].pin = i;
  responses.reserve(count * 2);
  if (trace) scans.reserve(static_cast<std::size_t>(count) * ms / 4);
  if (trace) simulatedWaits.reserve(scans.capacity());
  std::vector<std::shared_ptr<lcy::mutexNode>> nodes;
  auto echo = std::make_shared<dataEchoImpl>();
  auto keyboard = std::make_shared<dataKeyBoardImpl>("");
#ifdef TEAM12_WITH_TIMING
  auto recorder = team12::timing::Recorder::fromEnvironment();
  keyboard->setTimingRecorder(recorder.get());
  echo->setTimingRecorder(recorder.get());
#endif
  nodes = {keyboard, std::make_shared<Observer>(), echo};
  keyboard->setNodeCallbackInterfaceList(&nodes);
  origin = Clock::now() + std::chrono::milliseconds(settle);
  echo->onInit();
  keyboard->onInit();
  std::this_thread::sleep_until(origin);
  if (!schedule.ok.load()) {
    std::cerr << "Scanner not ready or requested scheduling unavailable. Discard run.\n";
#ifdef TEAM12_HAS_STOP
    keyboard->stop();
    echo->stop();
#endif
    keyboard.reset();
    nodes.clear();
    echo.reset();
#ifdef _WIN32
    timeEndPeriod(1);
#endif
    return 3;
  }
  const auto start = Clock::now();
  const auto cpu = cpuSeconds();
  std::this_thread::sleep_until(origin + std::chrono::microseconds(release(count)));
  const double utilization = 100. * (cpuSeconds() - cpu) /
      std::chrono::duration<double>(Clock::now() - start).count();
  // Let the final normal feedback complete before dismantling the old registry.
  std::this_thread::sleep_for(550ms);
#ifdef TEAM12_HAS_STOP
  keyboard->stop();
  echo->stop();
#endif
#ifdef TEAM12_WITH_TIMING
  if (recorder && !recorder->writeCsv()) return 2;
#endif
  keyboard.reset();
  nodes.clear();
  echo.reset();
#ifdef _WIN32
  timeEndPeriod(1);
#endif
  int unexpected = 0, missed = 0, late = 0, stalls = 0;
  std::vector<long long> observed(count, -1), latency, gaps;
  for (const auto& event : responses) {
    const int i = static_cast<int>((event.us - hold) / period);
    if (event.us < hold || i >= count || event.key != digit(i) || observed[i] >= 0)
      ++unexpected;
    else observed[i] = event.us;
  }
  csv << "kind,index,expected_us,observed_us,elapsed_us,status\n";
  for (int i = 0; i < count; ++i) {
    const auto delta = observed[i] - release(i);
    csv << "input," << i << ',' << release(i) << ',';
    if (observed[i] < 0) {
      ++missed;
      csv << ",,missing\n";
    } else {
      latency.push_back(delta);
      if (delta > 100000) ++late;
      csv << observed[i] << ',' << delta << ',' << (delta > 100000 ? "late" : "ok") << '\n';
    }
  }
  for (std::size_t i = 1; i < scans.size(); ++i) {
    const auto gap = scans[i] - scans[i - 1];
    if (gap > 25000) ++stalls;
    gaps.push_back(gap);
    csv << "scan," << i << ",," << scans[i] << ',' << gap << ",\n";
  }
  for (std::size_t i = 0; i < simulatedWaits.size(); ++i)
    csv << "mock_wait," << i << ",,," << simulatedWaits[i] << ",\n";
  csv.close();
  using team12::bench::Distribution;
  const Distribution keys(std::move(latency)), scansMs(std::move(gaps));
  std::cout << std::fixed << std::setprecision(3) << "REPLAY file=" << argv[1]
            << " inputs=" << count << " period_ms=" << ms << " missed=" << missed
            << " unexpected=" << unexpected << " late=" << late
            << " policy=" << schedule.name << " scanner_cpu=" << schedule.cpu
            << " origin_us=" << std::chrono::duration_cast<std::chrono::microseconds>(
                   origin.time_since_epoch()).count()
            << " deadline_miss_pct=" << 100. * (missed + late) / count
            << " mean_ms=" << keys.meanMs() << " p50_ms=" << keys.ms(50)
            << " p95_ms=" << keys.ms(95) << " p99_ms=" << keys.ms(99)
            << " p999_ms=" << keys.ms(99.9) << " max_ms=" << keys.ms(100)
            << " scan_p99_ms=" << scansMs.ms(99)
            << " scan_max_ms=" << scansMs.ms(100)
            << " mock_wait_p99_ms=" << Distribution(std::move(simulatedWaits)).ms(99)
            << " gaps_over_25ms=" << stalls << " process_cpu_pct=" << utilization << '\n';
  return !csv || unexpected || keys.sorted.empty() ? 1 : 0;
}
