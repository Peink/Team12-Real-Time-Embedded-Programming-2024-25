#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <optional>

#include "video_packet.hpp"

namespace team12::video {

using CaptureClock = std::chrono::steady_clock;
constexpr std::uint64_t kCaptureLifetimeNs = 1'000'000'000;

// Port 5558, v1: tag, version, timed flag and three little-endian uint64s.
// The publisher's monotonic request stamp is an opaque event ID on the viewer.
// Only the *remaining duration* may be transferred between different clocks.
using CapturePacket = std::array<std::uint8_t, 30>;
constexpr std::uint8_t kCaptureTag[] = {'T', '1', '2', 'C', 1};

inline CapturePacket encodeCapture(std::uint64_t id, std::uint64_t number,
                                   bool timed, std::uint64_t remainingNs) {
  CapturePacket packet{};
  std::memcpy(packet.data(), kCaptureTag, sizeof(kCaptureTag));
  packet[5] = timed;
  writeLe64(packet.data() + 6, id);
  writeLe64(packet.data() + 14, number);
  writeLe64(packet.data() + 22, remainingNs);
  return packet;
}

struct CaptureRequest {
  std::uint64_t id, number, remainingNs;
  bool timed;
};

inline std::optional<CaptureRequest> decodeCapture(const void* data, std::size_t size) {
  if (!data || size != CapturePacket{}.size() ||
      std::memcmp(data, kCaptureTag, sizeof(kCaptureTag))) return std::nullopt;
  const auto* bytes = static_cast<const std::uint8_t*>(data);
  CaptureRequest request{readLe64(bytes + 6), readLe64(bytes + 14),
                         readLe64(bytes + 22), bytes[5] == 1};
  if (!request.id || bytes[5] > 1 || !request.remainingNs ||
      request.remainingNs > kCaptureLifetimeNs) return std::nullopt;
  return request;
}

// PUB sockets can deliver the frame first. Keep only its identifying fields,
// never a pointer into a ZeroMQ buffer. The caller retains the matching image.
class CaptureMatcher {
 public:
  using Time = CaptureClock::time_point;
  using Deadline = std::optional<Time>;

  Deadline command(const void* data, std::size_t size, Time now) {
    if (isCapture(data, size)) {
      // Old senders do not identify a frame. Only accept a subsequent frame.
      if (!pending_ || now >= until_) {
        pending_ = CaptureRequest{0, 0, kCaptureLifetimeNs, false};
        until_ = now + std::chrono::seconds(1);
      }
      return std::nullopt;
    }
    const auto request = decodeCapture(data, size);
    if (!request || std::find(recent_.begin(), recent_.end(), request->id) != recent_.end())
      return std::nullopt;
    // A delayed duplicate must not displace a newer pending command. Keep
    // bounded history without assuming that IDs stay ordered across reboots.
    recent_[next_] = request->id;
    next_ = (next_ + 1) % recent_.size();
    pending_ = request;
    until_ = now + std::chrono::duration_cast<CaptureClock::duration>(
                       std::chrono::nanoseconds(request->remainingNs));
    return match(now);
  }

  Deadline frame(const FrameView& image, Time now) {
    cached_ = Frame{image.timed() ? image.frameNumber : image.sequence, image.timed(), now};
    return match(now);
  }

 private:
  struct Frame {
    std::uint64_t number;
    bool timed;
    Time received;
  };

  Deadline match(Time now) {
    if (now >= until_) pending_.reset();
    if (!pending_ || !cached_) return std::nullopt;
    if (pending_->id) {
      const auto target = pending_->timed ? pending_->number
                                        : static_cast<std::uint16_t>(pending_->number);
      if (cached_->timed != pending_->timed || cached_->number != target)
        return std::nullopt;
    }
    // Start the remaining budget at the first observed half of the pair.
    // A late command cannot give an already cached frame a new window.
    const auto budget = std::chrono::duration_cast<CaptureClock::duration>(
        std::chrono::nanoseconds(pending_->remainingNs));
    const auto limit = std::min(until_, cached_->received + budget);
    pending_.reset();
    if (now >= limit) return std::nullopt;
    return limit;
  }

  std::array<std::uint64_t, 8> recent_{};
  std::size_t next_ = 0;
  std::optional<CaptureRequest> pending_;
  Time until_{};
  std::optional<Frame> cached_;
};

}  // namespace team12::video
