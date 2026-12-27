#include "data_camera_impl.hpp"

#include <cstdlib>
#include <iostream>
#include <string_view>
#include <vector>

#include "../video_packet.hpp"
#include "camera.hpp"
#include "zmq_publisher.hpp"

void dataCameraImpl::onInit() {
  if (worker_.joinable()) return;
  captureRequested_ = false;
  running_ = true;
  try {
    worker_ = std::thread(&dataCameraImpl::run, this);
  } catch (const std::exception& error) {
    running_ = false;
    std::cerr << "Camera worker unavailable: " << error.what() << '\n';
  }
}

void dataCameraImpl::stop() {
  running_ = false;
  if (worker_.joinable()) worker_.join();
}

void dataCameraImpl::hasEventCallback(lcy::mutex_event_with_param& event) {
  if (event.event_type == ECHO_DISTANCE_DANGER_EVENT && running_)
    captureRequested_ = true;
}

void dataCameraImpl::run() {
  using namespace team12::video;
  try {
    const char* path = std::getenv("TEAM12_CAMERA_DEVICE");
    const char* format = std::getenv("TEAM12_VIDEO_FORMAT");
    const bool legacy = format && std::string_view(format) == "legacy";
    Camera camera;
    camera.start(path && *path ? path : "/dev/video0");

    // Keep both ZeroMQ sockets on their creating thread for their full lifetime.
    zmq::context_t context(1);
    ZmqPublisher video(context, "5557");
    ZmqPublisher commands(context, "5558");
    std::vector<std::uint8_t> packet(legacy ? kLegacySize : kCompactSize);
    std::uint16_t sequence = 0;
    while (running_) {
      if (captureRequested_.exchange(false))
        commands.write(kCapture, sizeof(kCapture) - 1);
      if (!camera.readFrame() || !running_) continue;
      const auto& rgb = camera.rgb();
      if (encode(packet.data(), packet.size(), sequence, rgb.data,
                 static_cast<std::size_t>(rgb.dataend - rgb.data), rgb.step[0])) {
        video.write(packet.data(), packet.size());
        ++sequence;
      }
    }
  } catch (const std::exception& error) {
    std::cerr << "Camera disabled: " << error.what() << '\n';
  }
  running_ = false;
}
