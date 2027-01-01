#pragma once

#include <QImage>

#include <atomic>
#include <mutex>
#include <thread>

#include "zmq_subscriber.hpp"
#include "../mutex/modules/camera/capture_timing.hpp"

struct DisplayFrame {
  QImage image;
  // A newer preview must never overwrite the frame selected by an alarm.
  QImage capture;
  team12::video::CaptureClock::time_point captureUntil{};
};

class VideoReceiver {
 public:
  explicit VideoReceiver(VideoEndpoints endpoints);
  ~VideoReceiver();
  void stop();
  DisplayFrame take();

 private:
  void run(VideoEndpoints endpoints);
  std::atomic<bool> running_{true};
  std::mutex mutex_;
  DisplayFrame latest_;
  std::thread worker_;
};
