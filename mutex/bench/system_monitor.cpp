// Sample an already running process. No elevation, hardware setup or child process.
#include "statistics.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <unistd.h>

namespace {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using team12::bench::nonnegative;

struct Task {
  long long start, ticks, pages;
  Clock::time_point sampled;
};

std::optional<Task> readTask(const fs::path& path) {
  // comm (field 2) may contain blanks and closing parentheses.
  std::ifstream file(path / "stat");
  std::string line;
  if (!std::getline(file, line)) return {};
  const auto close = line.rfind(')');
  if (close == std::string::npos) return {};
  std::istringstream in(line.substr(close + 1));
  std::string fields[25];
  for (int i = 3; i <= 24; ++i) if (!(in >> fields[i])) return {};
  auto user = nonnegative(fields[14]), sys = nonnegative(fields[15]);
  auto birth = nonnegative(fields[22]), rss = nonnegative(fields[24]);
  if (!user || !sys || !birth || !rss) return {};
  return Task{*birth, *user + *sys, *rss, Clock::now()};
}

std::string counter(const char* path) {
  std::string value;
  if (std::ifstream(path) >> value && nonnegative(value)) return value;
  return "NA";
}
}  // namespace

int main(int argc, char** argv) {
  if (argc != 4) {
    std::cerr << "usage: team12_monitor PID|self samples interval_ms > system.csv\n";
    return 2;
  }
  const auto pid = std::string_view(argv[1]) == "self"
      ? std::optional<long long>(getpid()) : nonnegative(argv[1]);
  const auto count = nonnegative(argv[2]), interval = nonnegative(argv[3]);
  const long ticks = sysconf(_SC_CLK_TCK), page = sysconf(_SC_PAGESIZE);
  if (!pid || *pid == 0 || !count || *count < 2 || *count > 100000 ||
      !interval || *interval < 100 || *interval > 60000 || ticks <= 0 || page <= 0)
    return 2;
  const auto proc = fs::path("/proc") / std::to_string(*pid);
  const auto original = readTask(proc);
  if (!original) return 3;
  std::map<std::string, Task> previous;
  std::cout << "monotonic_us,pid,scope,tid,cpu_pct,rss_kib,zone0_mC,cpu0_kHz\n"
            << std::fixed << std::setprecision(3);
  for (long long i = 0; i < *count; ++i) {
    const auto process = readTask(proc);
    if (!process || process->start != original->start) {
      std::cerr << "Target exited or PID changed after " << i << " samples\n";
      return 3;
    }
    std::map<std::string, Task> current;
    auto emit = [&](const std::string& key, Task now, bool total) {
      const auto us = std::chrono::duration_cast<std::chrono::microseconds>(
          now.sampled.time_since_epoch()).count();
      std::cout << us << ',' << *pid << ',' << (total ? "process" : "thread")
                << ',' << (total ? std::to_string(*pid) : key) << ',';
      auto it = previous.find(key);
      if (it != previous.end() && it->second.start == now.start &&
          now.ticks >= it->second.ticks && now.sampled > it->second.sampled) {
        const double elapsed = std::chrono::duration<double>(now.sampled - it->second.sampled).count();
        std::cout << (now.ticks - it->second.ticks) * 100. / ticks / elapsed;
      } else std::cout << "NA";
      if (total) {
        std::cout << ',' << now.pages * page / 1024 << ','
                  << counter("/sys/class/thermal/thermal_zone0/temp") << ','
                  << counter("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq") << '\n';
      } else std::cout << ",NA,NA,NA\n";
      current.emplace(key, now);
    };
    emit("total", *process, true);
    std::error_code error;
    for (fs::directory_iterator it(proc / "task", error), end;
         !error && it != end; it.increment(error)) {
      if (auto task = readTask(it->path())) emit(it->path().filename().string(), *task, false);
    }
    if (error) return 3;
    previous.swap(current);
    if (!std::cout.flush()) return 4;
    if (i + 1 < *count)
      std::this_thread::sleep_until(process->sampled + std::chrono::milliseconds(*interval));
  }
}
