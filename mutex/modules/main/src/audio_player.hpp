#pragma once

#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

#include "audio_queue.hpp"

namespace lcy {
// A single owner serializes speech for all nodes. GPIO warnings are separate.
class AudioPlayer {
 public:
  AudioPlayer();
  ~AudioPlayer();
  void enqueue(const char* file);
  void stop();

 private:
  using Clock = AudioQueue::Clock;
  void run();
  void play(const std::string& file);

  std::mutex mutex_;
  std::condition_variable ready_;
  AudioQueue clips_;
  bool stopping_ = false;
  std::thread thread_;
};
}  // namespace lcy
