#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

#include "mutex_node.hpp"

namespace team12::video {

class CaptureGate {
 public:
  bool active() const { return running_.load(); }
  void start() { running_ = true; }
  void stop() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      running_ = false;
    }
    wake_.notify_all();
  }
  void wait(std::chrono::milliseconds delay) {
    std::unique_lock<std::mutex> lock(mutex_);
    wake_.wait_for(lock, delay, [this] { return !active(); });
  }

 private:
  std::atomic<bool> running_{false};
  std::mutex mutex_;
  std::condition_variable wake_;
};

}  // namespace team12::video

class dataCameraImpl final : public lcy::mutexNode {
 public:
  ~dataCameraImpl() override { stop(); }
  void onInit() override;
  void stop() override;
  void hasEventCallback(lcy::mutex_event_with_param& event) override;

 private:
  void run();
  std::mutex lifecycle_;
  std::thread worker_;
  team12::video::CaptureGate gate_;
  std::atomic<std::uint64_t> captureRequestedNs_{0};
};
