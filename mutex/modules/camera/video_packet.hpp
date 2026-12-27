#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace team12::video {

// Both wire formats retain the original native-endian sequence and RGB888 order.
inline constexpr int kWidth = 640;
inline constexpr int kHeight = 480;
inline constexpr int kStride = kWidth * 3;
inline constexpr std::size_t kPixels = kStride * kHeight;
inline constexpr std::size_t kHeader = sizeof(std::uint16_t);
inline constexpr std::size_t kCompactSize = kHeader + kPixels;
inline constexpr std::size_t kLegacySize = kHeader + 2 * kPixels;
inline constexpr char kCapture[] = "start_capture";

struct FrameView {
  std::uint16_t sequence = 0;
  const std::uint8_t* rgb = nullptr;  // Borrowed until the packet is released.
};

inline bool validSize(std::size_t n) {
  return n == kCompactSize || n == kLegacySize;
}

inline bool decode(const void* data, std::size_t size, FrameView& out) {
  out = {};
  if (!data || !validSize(size)) return false;
  std::memcpy(&out.sequence, data, kHeader);
  out.rgb = static_cast<const std::uint8_t*>(data) + kHeader;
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
  if (!data || !validSize(size) || !rgb || stride < kStride ||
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

}  // namespace team12::video
