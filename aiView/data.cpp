#include "data.hpp"

#include <cstring>
#include <iostream>
#include <utility>

#include "../mutex/modules/camera/video_packet.hpp"

VideoReceiver::VideoReceiver(VideoEndpoints endpoints)
    : worker_(&VideoReceiver::run, this, std::move(endpoints)) {}

VideoReceiver::~VideoReceiver() { stop(); }

void VideoReceiver::stop() {
  running_ = false;
  if (worker_.joinable()) worker_.join();
}

DisplayFrame VideoReceiver::take() {
  std::lock_guard<std::mutex> lock(mutex_);
  return std::exchange(latest_, DisplayFrame{});
}

void VideoReceiver::run(VideoEndpoints endpoints) {
  using namespace team12::video;
  try {
    ZmqSubscriber receiver(endpoints);
    bool capture = false;
    while (running_) {
      zmq::message_t packet;
      if (!receiver.next(packet, capture)) continue;
      FrameView frame;
      if (!decode(packet.data(), packet.size(), frame)) continue;

      // The packet expires on the next iteration. Own the pixels before handoff.
      QImage image(kWidth, kHeight, QImage::Format_RGB888);
      if (image.isNull() || image.bytesPerLine() != kStride) continue;
      std::memcpy(image.bits(), frame.rgb, kPixels);
      std::lock_guard<std::mutex> lock(mutex_);
      latest_.image = std::move(image);
      latest_.capture = latest_.capture || capture;
      capture = false;
    }
  } catch (const std::exception& error) {
    std::cerr << "Video receiver stopped: " << error.what() << '\n';
  }
}
