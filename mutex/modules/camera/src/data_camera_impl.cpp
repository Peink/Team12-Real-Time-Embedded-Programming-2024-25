#include "data_camera_impl.hpp"

#include <cstdlib>
#include <iostream>

#include "../camera_session.hpp"
#include "zmq_publisher.hpp"

void dataCameraImpl::onInit() {
  std::lock_guard<std::mutex> lock(lifecycle_);
  if (worker_.joinable()) return;
  captureRequestedNs_ = 0;
  gate_.start();
  try {
    worker_ = std::thread(&dataCameraImpl::run, this);
  } catch (const std::exception& error) {
    gate_.stop();
    std::cerr << "Camera worker unavailable: " << error.what() << '\n';
  }
}

void dataCameraImpl::stop() {
  std::lock_guard<std::mutex> lock(lifecycle_);
  gate_.stop();
  if (worker_.joinable()) worker_.join();
}

void dataCameraImpl::hasEventCallback(lcy::mutex_event_with_param& event) {
  if (event.event_type == ECHO_DISTANCE_DANGER_EVENT && gate_.active())
    captureRequestedNs_ = team12::video::monotonicNs();
}

void dataCameraImpl::run() {
  using namespace team12::video;
  try {
    const auto cfg = cameraConfig(std::getenv("TEAM12_CAMERA_DEVICE"),
                                  std::getenv("TEAM12_CAMERA_FORMAT"),
                                  std::getenv("TEAM12_VIDEO_FORMAT"),
                                  std::getenv("TEAM12_VIDEO_BIND"));

    // Keep sockets on the worker and retain subscriptions across device loss.
    zmq::context_t context(1);
    ZmqPublisher video(context, cfg.bind, "5557");
    ZmqPublisher commands(context, cfg.bind, "5558");
    CameraOutput output(video, commands, cfg.wireSize);
    const bool signalPressure = cfg.allowsPressure() && pressure_;
    CaptureStats stats;

    runCapture(cfg, stats, [this] { return gate_.active(); },
      [this](std::chrono::milliseconds delay, const char* reason) {
        std::cerr << "Camera unavailable: " << reason << ", retry in "
                  << delay.count() << " ms\n";
        gate_.wait(delay);
      },
      [&](const Camera& camera, std::uint64_t number) {
        // An alarm may arrive during decoding. Leave it for a frame dequeued
        // after that alarm, without consuming a newer concurrent request.
        auto requested = captureRequestedNs_.load();
        if (requested && (camera.capturedNs() < requested ||
                          !captureRequestedNs_.compare_exchange_strong(requested, 0)))
          requested = 0;
        if (gate_.active())
          output.send(camera, number, requested, monotonicNs(),
                      signalPressure && pressure_->active());
      });

    std::clog << "Camera attempts=" << stats.attempts << " failures=" << stats.failures
              << " recoveries=" << stats.recoveries << " waits=" << stats.waiting
              << " invalid=" << stats.invalid << " driver_gaps=" << stats.driverGaps
              << " frames=" << stats.frames << " yuyv=" << stats.yuyvFrames
              << " encode_failures=" << output.encodeFailures << " pub_accepted=" << output.accepted
              << " pub_failures=" << output.sendFailures << " capture_accepted=" << output.captures
              << " capture_failures=" << output.commandFailures << " expired=" << output.expired << '\n';
  } catch (const std::exception& error) {
    std::cerr << "Camera disabled: " << error.what() << '\n';
  }
  gate_.stop();
}
