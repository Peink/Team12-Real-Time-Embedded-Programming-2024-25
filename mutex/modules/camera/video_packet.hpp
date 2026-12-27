#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace team12::video {

// All wire formats retain the original native-endian sequence and RGB888 order.
inline constexpr int kWidth = 640;
inline constexpr int kHeight = 480;
inline constexpr int kStride = kWidth * 3;
inline constexpr std::size_t kPixels = kStride * kHeight;
inline constexpr std::size_t kHeader = sizeof(std::uint16_t);
inline constexpr std::size_t kCompactSize = kHeader + kPixels;
inline constexpr std::size_t kLegacySize = kHeader + 2 * kPixels;
// Timed packets append a versioned trailer to the compact RGB payload.
// T12 + version 1, little-endian uint64 frame number and monotonic nanoseconds.
inline constexpr std::uint8_t kTimedTag[] = {'T', '1', '2', 1};
inline constexpr std::size_t kTimedSize = kCompactSize + sizeof(kTimedTag) + 16;
// v2 is reserved for a loopback-only pressure hint. The payload is still
// RGB888. The extra bytes carry flags and an XOR check of the metadata only.
inline constexpr std::size_t kPressureSize = kTimedSize + 2;
inline constexpr std::uint8_t kPressureFlag = 1;
inline constexpr char kCapture[] = "start_capture";

struct FrameView {
  std::uint16_t sequence = 0;
  const std::uint8_t* rgb = nullptr;  // Borrowed until the packet is released.
  std::uint64_t frameNumber = 0;
  std::uint64_t capturedNs = 0;
  bool pressure = false;
  bool timed() const { return capturedNs != 0; }
};

// Only compare values from the same host and boot. The publisher timestamps
// successful V4L2 dequeue, before decoding, not the sensor's exposure.
inline std::uint64_t monotonicNs() {
  return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count());
}

inline std::uint64_t readLe64(const std::uint8_t* data) {
  std::uint64_t value = 0;
  for (int i = 0; i < 8; ++i) value |= std::uint64_t{data[i]} << (8 * i);
  return value;
}

inline void writeLe64(std::uint8_t* data, std::uint64_t value) {
  for (int i = 0; i < 8; ++i) data[i] = static_cast<std::uint8_t>(value >> (8 * i));
}

inline bool validSize(std::size_t n) {
  return n == kCompactSize || n == kLegacySize || n == kTimedSize || n == kPressureSize;
}

inline std::uint8_t metadataCheck(const std::uint8_t* tag) {
  std::uint8_t check = 0;
  for (std::size_t i = 0; i < kPressureSize - kCompactSize - 1; ++i) check ^= tag[i];
  return check;
}

inline bool decode(const void* data, std::size_t size, FrameView& out) {
  out = {};
  if (!data || !validSize(size)) return false;
  const auto* bytes = static_cast<const std::uint8_t*>(data);
  FrameView parsed;
  std::memcpy(&parsed.sequence, data, kHeader);
  if (size == kTimedSize || size == kPressureSize) {
    const auto* tag = bytes + kCompactSize;
    if (std::memcmp(tag, kTimedTag, 3) != 0) return false;
    if (size == kPressureSize) {
      if (tag[3] != 2 || bytes[kTimedSize] != kPressureFlag ||
          bytes[kPressureSize - 1] != metadataCheck(tag)) return false;
      parsed.pressure = true;
    } else if (tag[3] != kTimedTag[3]) return false;
    parsed.frameNumber = readLe64(tag + 4);
    parsed.capturedNs = readLe64(tag + 12);
    if (!parsed.timed() || static_cast<std::uint16_t>(parsed.frameNumber) != parsed.sequence)
      return false;
  }
  parsed.rgb = bytes + kHeader;
  out = parsed;
  return true;
}

inline bool isCapture(const void* data, std::size_t size) {
  return data && size == sizeof(kCapture) - 1 &&
         std::memcmp(data, kCapture, size) == 0;
}

// The destination size selects the format. Validate before multiplying stride.
inline bool encode(void* data, std::size_t size, std::uint16_t sequence,
                   const std::uint8_t* rgb, std::size_t available,
                   std::size_t stride = kStride) {
  if (!data || (size != kCompactSize && size != kLegacySize) || !rgb || stride < kStride ||
      available < kStride || stride > (available - kStride) / (kHeight - 1))
    return false;
  std::memcpy(data, &sequence, kHeader);
  auto* output = static_cast<std::uint8_t*>(data) + kHeader;
  if (stride == kStride) {
    std::memcpy(output, rgb, kPixels);
  } else {
    for (int y = 0; y < kHeight; ++y)
      std::memcpy(output + y * kStride, rgb + y * stride, kStride);
  }
  if (size == kLegacySize) std::memset(output + kPixels, 0, kPixels);
  return true;
}

inline bool encodeTimed(void* data, std::size_t size, std::uint64_t frameNumber,
                        std::uint64_t capturedNs, const std::uint8_t* rgb,
                        std::size_t available, std::size_t stride = kStride,
                        bool pressure = false) {
  if (size != (pressure ? kPressureSize : kTimedSize) || capturedNs == 0 ||
      !encode(data, kCompactSize, static_cast<std::uint16_t>(frameNumber),
              rgb, available, stride)) return false;
  auto* tag = static_cast<std::uint8_t*>(data) + kCompactSize;
  std::memcpy(tag, kTimedTag, sizeof(kTimedTag));
  writeLe64(tag + 4, frameNumber);
  writeLe64(tag + 12, capturedNs);
  if (pressure) {
    tag[3] = 2;
    auto* bytes = static_cast<std::uint8_t*>(data);
    bytes[kTimedSize] = kPressureFlag;
    bytes[kPressureSize - 1] = metadataCheck(tag);
  }
  return true;
}

}  // namespace team12::video
