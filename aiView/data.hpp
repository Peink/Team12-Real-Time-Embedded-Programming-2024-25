#pragma once

#include <QImage>

#include <atomic>
#include <mutex>
#include <thread>

#include "zmq_subscriber.hpp"

struct DisplayFrame {
  QImage image;
  bool capture = false;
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
