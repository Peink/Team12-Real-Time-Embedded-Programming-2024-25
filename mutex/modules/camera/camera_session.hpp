#pragma once

#include <arpa/inet.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "camera.hpp"
#include "capture_timing.hpp"
#include "video_packet.hpp"

namespace team12::video {

struct CameraConfig {
  std::string path = "/dev/video0";
  std::string bind = "127.0.0.1";
  Camera::Format mode = Camera::Format::Auto;
  std::size_t wireSize = kCompactSize;
  bool allowsPressure() const {
    return wireSize == kTimedSize && bind.rfind("127.", 0) == 0;
  }
};

inline CameraConfig cameraConfig(const char* path, const char* mode,
                                 const char* wire, const char* bind) {
  CameraConfig cfg;
  if (path && *path) cfg.path = path;
  if (bind && *bind) {
    in_addr address{};
    if (inet_pton(AF_INET, bind, &address) != 1)
      throw std::invalid_argument("TEAM12_VIDEO_BIND requires an IPv4 address");
    const auto first = ntohl(address.s_addr) >> 24;
    if (first == 0 || first >= 224)
      throw std::invalid_argument("TEAM12_VIDEO_BIND requires a unicast address");
    cfg.bind = bind;
  }
  if (mode && *mode) {
    const std::string_view format(mode);
    if (format == "mjpeg") cfg.mode = Camera::Format::Mjpeg;
    else if (format == "yuyv") cfg.mode = Camera::Format::Yuyv;
    else if (format != "auto") throw std::invalid_argument("Unknown TEAM12_CAMERA_FORMAT");
  }
  if (wire && *wire) {
    const std::string_view format(wire);
    if (format == "legacy") cfg.wireSize = kLegacySize;
    else if (format == "timed") cfg.wireSize = kTimedSize;
    else if (format != "compact") throw std::invalid_argument("Unknown TEAM12_VIDEO_FORMAT");
  }
  return cfg;
}

// Both sinks implement write(data, size). PUB can silently drop for slow or
// absent subscribers, so these counters describe only local send outcomes.
template <class Sink>
class CameraOutput {
 public:
  CameraOutput(Sink& video, Sink& commands, std::size_t wireSize)
      : video_(video), commands_(commands), wireSize_(wireSize),
        packet_(wireSize == kTimedSize ? kPressureSize : wireSize) {}

  void send(const Camera& camera, std::uint64_t number, std::uint64_t requested,
            std::uint64_t now = monotonicNs(), bool pressure = false) {
    const auto& rgb = camera.rgb();
    if (rgb.empty()) {
      ++encodeFailures;
      return;
    }
    const auto available = static_cast<std::size_t>(rgb.dataend - rgb.data);
    const auto size = pressure && wireSize_ == kTimedSize ? kPressureSize : wireSize_;
    const bool encoded = wireSize_ == kTimedSize
        ? encodeTimed(packet_.data(), size, number, camera.capturedNs(),
                      rgb.data, available, rgb.step[0], pressure)
        : encode(packet_.data(), packet_.size(), static_cast<std::uint16_t>(number),
                 rgb.data, available, rgb.step[0]);
    if (!encoded) {
      ++encodeFailures;
      return;
    }
    // Never issue a capture command for a locally failed frame.
    if (!video_.write(packet_.data(), size)) {
      ++sendFailures;
      return;
    }
    ++accepted;
    if (!requested) return;
    if (now < requested || now - requested >= kCaptureLifetimeNs) {
      ++expired;
      return;
    }
    const auto command = encodeCapture(requested, number, wireSize_ == kTimedSize,
                                       kCaptureLifetimeNs - (now - requested));
    if (commands_.write(command.data(), command.size())) ++captures;
    else ++commandFailures;
  }

  std::uint64_t accepted = 0, sendFailures = 0, encodeFailures = 0;
  std::uint64_t captures = 0, commandFailures = 0, expired = 0;

 private:
  Sink& video_;
  Sink& commands_;
  const std::size_t wireSize_;
  std::vector<std::uint8_t> packet_;
};

struct CaptureStats {
  std::uint64_t attempts = 0, failures = 0, recoveries = 0;
  std::uint64_t waiting = 0, invalid = 0, driverGaps = 0;
  std::uint64_t frames = 0, yuyvFrames = 0;
};

// Use a fresh Camera per attempt and destroy it before waiting. The delay
// resets on a usable frame, not just a successful open of a stalled device.
template <class Active, class Wait, class Publish,
          class Now = decltype(&std::chrono::steady_clock::now)>
void runCapture(const CameraConfig& cfg, CaptureStats& stats, Active active,
                Wait wait, Publish publish, Now now = std::chrono::steady_clock::now) {
  using namespace std::chrono_literals;
  auto delay = 250ms;
  while (active()) {
    ++stats.attempts;
    try {
      Camera camera;
      camera.start(cfg.path.c_str(), cfg.mode);
      auto lastGood = now();
      std::optional<std::uint32_t> previous;
      bool first = true;
      while (active()) {
        const auto result = camera.read();
        if (!active()) return;
        if (result != Camera::Read::Waiting) {
          // Driver sequence numbers wrap and can reset after reopening.
          const auto sequence = camera.sequence();
          if (previous) {
            const std::uint32_t step = sequence - *previous;
            if (step > 1 && step < 0x80000000u) stats.driverGaps += step - 1;
          }
          previous = sequence;
        }
        if (result != Camera::Read::Frame) {
          if (result == Camera::Read::Waiting) ++stats.waiting;
          else ++stats.invalid;
          if (now() - lastGood >= 2s)
            throw std::runtime_error("No usable camera frame for two seconds");
          continue;
        }
        if (first && stats.attempts > 1) ++stats.recoveries;
        first = false;
        lastGood = now();
        delay = 250ms;
        if (camera.format() == Camera::Format::Yuyv) ++stats.yuyvFrames;
        // Number all decoded frames, including failed local sends. Continue
        // across reconnects so a driver counter reset is never a wire gap.
        publish(camera, stats.frames++);
      }
    } catch (const std::exception& error) {
      if (!active()) return;
      ++stats.failures;
      wait(delay, error.what());
      delay = std::min(delay * 2, 4000ms);
    }
  }
}

}  // namespace team12::video
