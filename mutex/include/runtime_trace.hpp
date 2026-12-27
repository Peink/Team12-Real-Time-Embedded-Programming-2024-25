#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#ifdef __linux__
#include <fcntl.h>
#include <unistd.h>
#endif

namespace team12::timing {

using Clock = std::chrono::steady_clock;
using Time = Clock::time_point;
using EventId = std::uint32_t;

// No key, row/column, PIN, task result, device name or arbitrary text.
enum class Stage : std::uint8_t {
  Scan, Debounce, Queue, Callback, FeedbackQueued, FeedbackMerged,
  FeedbackSuppressed, BuzzerOn, BuzzerOff, BuzzerError, Discard,
  ScanError, Overflow, Count
};

struct Sample {
  std::int64_t startUs, endUs;
  EventId event;
  Stage stage;
  std::uint8_t depth;
};

// One owner in the loader. All device libraries receive the same instance.
// Producers claim separate preallocated slots. No reader until all joins.
class Recorder {
 public:
  explicit Recorder(std::string path, std::size_t capacity = 1u << 20)
      : path_(std::move(path)), samples_(capacity) {}

  static std::unique_ptr<Recorder> fromEnvironment() {
    const char* path = std::getenv("TEAM12_TIMING_CSV");
    if (!path || !*path) return nullptr;
    return std::make_unique<Recorder>(path);
  }

  void record(Stage stage, EventId id, Time start, Time end,
              std::size_t depth = 0) noexcept {
    const auto i = next_.fetch_add(1, std::memory_order_relaxed);
    if (i < samples_.size())
      samples_[i] = {us(start), us(end), id, stage, static_cast<std::uint8_t>(depth)};
  }

  void mark(Stage stage, EventId id) noexcept {
    const auto now = Clock::now();
    record(stage, id, now, now);
  }

  // The following functions are for stopped recorders only.
  std::size_t size() const { return std::min(samples_.size(), next_.load()); }
  std::size_t dropped() const { return next_.load() - size(); }
  const Sample& at(std::size_t i) const { return samples_.at(i); }

  bool writeCsv() const {
    // Never truncate an existing file, especially a misconfigured data path.
#ifdef __linux__
    const int fd = ::open(path_.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    auto* file = ::fdopen(fd, "w");
    if (!file) {
      ::close(fd);
      return false;
    }
#else
    auto* file = std::fopen(path_.c_str(), "wx");
    if (!file) return false;
#endif
    const bool ok = writeRows(file);
    return std::fclose(file) == 0 && ok;
  }

 private:
  static std::int64_t us(Time t) {
    return std::chrono::duration_cast<std::chrono::microseconds>(
        t.time_since_epoch()).count();
  }

  bool writeRows(std::FILE* file) const {
    constexpr const char* names[] = {
        "scan", "debounce", "queue", "callback", "feedback_queued",
        "feedback_merged", "feedback_suppressed", "buzzer_on", "buzzer_off",
        "buzzer_error", "discard", "scan_error", "overflow"};
    static_assert(sizeof(names) / sizeof(*names) == static_cast<unsigned>(Stage::Count));
    if (std::fputs("stage,event_id,start_us,end_us,queue_depth,dropped\n", file) < 0)
      return false;
    const auto count = size();
    for (std::size_t i = 0; i < count; ++i) {
      const auto& row = samples_[i];
      if (row.stage >= Stage::Count ||
          std::fprintf(file, "%s,%u,%lld,%lld,%u,0\n",
                       names[static_cast<unsigned>(row.stage)],
                       static_cast<unsigned>(row.event),
                       static_cast<long long>(row.startUs),
                       static_cast<long long>(row.endUs),
                       static_cast<unsigned>(row.depth)) < 0) return false;
    }
    const auto end = static_cast<long long>(us(Clock::now()));
    return std::fprintf(file, "summary,0,%lld,%lld,0,%zu\n", end, end, dropped()) >= 0;
  }

  std::string path_;
  std::vector<Sample> samples_;
  std::atomic<std::size_t> next_{0};
};

}  // namespace team12::timing
