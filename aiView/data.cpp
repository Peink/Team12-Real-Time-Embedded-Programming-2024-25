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
    CaptureMatcher matcher;
    QImage previous;
    while (running_) {
      zmq::message_t packet, command;
      receiver.next(packet, command);
      const auto now = CaptureClock::now();
      if (command.size()) {
        if (const auto until = matcher.command(command.data(), command.size(), now)) {
          std::lock_guard<std::mutex> lock(mutex_);
          latest_.capture = previous;
          latest_.captureUntil = *until;
        }
      }
      if (!packet.size()) continue;
      FrameView frame;
      if (!decode(packet.data(), packet.size(), frame)) continue;

      // The packet expires on the next iteration. Own the pixels before handoff.
      QImage image(kWidth, kHeight, QImage::Format_RGB888);
      if (image.isNull() || image.bytesPerLine() != kStride) continue;
      std::memcpy(image.bits(), frame.rgb, kPixels);
      previous = image;  // QImage shares the immutable pixel buffer.
      const auto until = matcher.frame(frame, now);
      std::lock_guard<std::mutex> lock(mutex_);
      latest_.image = std::move(image);
      if (until) {
        latest_.capture = latest_.image;
        latest_.captureUntil = *until;
      }
    }
  } catch (const std::exception& error) {
    std::cerr << "Video receiver stopped: " << error.what() << '\n';
  }
}
