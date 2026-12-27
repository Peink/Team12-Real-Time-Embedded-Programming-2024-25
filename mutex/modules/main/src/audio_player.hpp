#pragma once

#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

namespace lcy {
// A single owner serializes speech for all nodes. GPIO warnings are separate.
class AudioPlayer {
 public:
  AudioPlayer();
  ~AudioPlayer();
  void enqueue(const char* file);
  void stop();

 private:
  using Clock = std::chrono::steady_clock;
  struct Clip { std::string name; Clock::time_point requested; };
  void run();
  void play(const std::string& file);

  std::mutex mutex_;
  std::condition_variable ready_;
  std::deque<Clip> clips_;
  bool stopping_ = false;
  std::thread thread_;
};
}  // namespace lcy
