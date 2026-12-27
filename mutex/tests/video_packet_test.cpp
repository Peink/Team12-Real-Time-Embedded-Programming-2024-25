#include "../modules/camera/video_packet.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

using namespace team12::video;
using Bytes = std::vector<std::uint8_t>;

namespace {
bool checkFrames() {
  Bytes pixels(kPixels);
  for (std::size_t i = 0; i < kPixels; ++i) pixels[i] = (i * 17) % 253;
  Bytes packet(kLegacySize, 255);
  FrameView view;
  for (auto n : {kCompactSize, kLegacySize}) {
    for (auto sequence : {65535, 0, 1}) {
      if (!encode(packet.data(), n, sequence, pixels.data(), pixels.size()) ||
          !decode(packet.data(), n, view) || view.sequence != sequence ||
          view.timed() || view.frameNumber || view.capturedNs ||
          std::memcmp(view.rgb, pixels.data(), kPixels)) return false;
      if (n == kLegacySize &&
          !std::all_of(packet.begin() + kCompactSize, packet.end(),
                       [](auto v) { return v == 0; })) return false;
    }
  }

  for (auto invalid : {std::size_t{0}, kCompactSize - 1, kCompactSize + 1,
                       kLegacySize - 1, kLegacySize + 1}) {
    if (decode(packet.data(), invalid, view) || view.rgb ||
        encode(packet.data(), invalid, 0, pixels.data(), kPixels)) return false;
  }
  if (decode(nullptr, kCompactSize, view) ||
      encode(packet.data(), kCompactSize, 0, nullptr, kPixels) ||
      encode(packet.data(), kCompactSize, 0, pixels.data(), kPixels - 1) ||
      encode(packet.data(), kCompactSize, 0, pixels.data(), kPixels, kStride - 1) ||
      encode(packet.data(), kCompactSize, 0, pixels.data(), kPixels,
             std::numeric_limits<std::size_t>::max())) return false;

  constexpr std::size_t step = kStride + 8;
  Bytes padded(step * kHeight, 0xff);
  for (int row = 0; row < kHeight; ++row)
    std::memcpy(padded.data() + row * step, pixels.data() + row * kStride, kStride);
  return encode(packet.data(), kCompactSize, 0, padded.data(), padded.size() - 8, step) &&
         !std::memcmp(packet.data() + kHeader, pixels.data(), kPixels) &&
         isCapture("start_capture", 13) && !isCapture(nullptr, 13) &&
         !isCapture("start_capture!", 14) && !isCapture("start_capturz", 13);
}

bool checkTimed() {
  static_assert(kTimedSize == 921622);
  constexpr std::uint64_t number = 0x0123456789abffffULL;
  constexpr std::uint64_t stamp = 0xfedcba9876543210ULL;
  const std::uint8_t trailer[] = {
      'T', '1', '2', 1, 0xff, 0xff, 0xab, 0x89, 0x67, 0x45, 0x23, 0x01,
      0x10, 0x32, 0x54, 0x76, 0x98, 0xba, 0xdc, 0xfe};
  Bytes pixels(kPixels, 42), packet(kTimedSize);
  FrameView view;
  if (encode(packet.data(), kTimedSize, 0, pixels.data(), kPixels) ||
      encodeTimed(packet.data(), kCompactSize, number, stamp, pixels.data(), kPixels) ||
      encodeTimed(packet.data(), kTimedSize, number, 0, pixels.data(), kPixels) ||
      encodeTimed(packet.data(), kTimedSize, number, stamp, pixels.data(), kPixels - 1) ||
      !encodeTimed(packet.data(), kTimedSize, number, stamp, pixels.data(), kPixels) ||
      std::memcmp(packet.data() + kCompactSize, trailer, sizeof(trailer)) ||
      !decode(packet.data(), kTimedSize, view) || !view.timed() ||
      view.sequence != 65535 || view.frameNumber != number || view.capturedNs != stamp ||
      std::memcmp(view.rgb, pixels.data(), kPixels)) return false;

  for (auto offset : {std::size_t{0}, kCompactSize, kCompactSize + 3, kCompactSize + 4}) {
    packet[offset] ^= 1;
    if (decode(packet.data(), kTimedSize, view) || view.rgb || view.timed()) return false;
    packet[offset] ^= 1;
  }
  std::fill(packet.end() - 8, packet.end(), 0);
  if (decode(packet.data(), kTimedSize, view) ||
      decode(packet.data(), kTimedSize - 1, view)) return false;
  return encodeTimed(packet.data(), kTimedSize, number + 1, stamp, pixels.data(), kPixels) &&
         decode(packet.data(), kTimedSize, view) && view.sequence == 0 &&
         view.frameNumber == number + 1 && decode(packet.data(), kCompactSize, view) &&
         !view.timed() && !view.frameNumber;
}

bool checkPressure() {
  Bytes pixels(kPixels, 77), packet(kPressureSize);
  FrameView view;
  if (encodeTimed(packet.data(), kTimedSize, 4, 9, pixels.data(), kPixels, kStride, true) ||
      encodeTimed(packet.data(), kPressureSize, 4, 9, pixels.data(), kPixels) ||
      !encodeTimed(packet.data(), kPressureSize, 4, 9, pixels.data(), kPixels, kStride, true) ||
      !decode(packet.data(), packet.size(), view) || !view.pressure || !view.timed() ||
      view.frameNumber != 4 || view.capturedNs != 9 || std::memcmp(view.rgb, pixels.data(), kPixels))
    return false;
  if (decode(packet.data(), kTimedSize, view) || view.pressure) return false;
  for (std::size_t i = kCompactSize; i < packet.size(); ++i) {
    packet[i] ^= 4;
    if (decode(packet.data(), packet.size(), view) || view.pressure) return false;
    packet[i] ^= 4;
  }
  return encodeTimed(packet.data(), kTimedSize, 5, 11, pixels.data(), kPixels) &&
         decode(packet.data(), kTimedSize, view) && !view.pressure;
}

// Informational only. Reproduce the former per-channel push_back and full
// packet clear, with warmed-up storage and the same input for both builders.
template <class Build>
double medianMicros(Build build, Bytes& output) {
  using Clock = std::chrono::steady_clock;
  std::array<double, 31> times{};
  volatile std::uint8_t sample = 0;
  for (std::size_t i = 0; i <= times.size(); ++i) {
    const auto begin = Clock::now();
    build(static_cast<std::uint16_t>(i));
    const auto end = Clock::now();
    sample = output[kHeader + (i * 137) % kPixels];
    if (i) times[i - 1] = std::chrono::duration<double, std::micro>(end - begin).count();
  }
  (void)sample;
  std::sort(times.begin(), times.end());
  return times[times.size() / 2];
}
}  // namespace

int main() {
  if (!checkFrames() || !checkTimed() || !checkPressure()) return 1;
  Bytes rgb(kPixels, 123), oldPacket(kLegacySize), compact(kCompactSize);
  std::string staging;
  const double oldTime = medianMicros([&](std::uint16_t seq) {
    staging.clear();
    for (auto value : rgb) staging.push_back(static_cast<char>(value));
    std::memset(oldPacket.data(), 0, oldPacket.size());
    std::memcpy(oldPacket.data(), &seq, kHeader);
    std::memcpy(oldPacket.data() + kHeader, staging.data(), staging.size());
  }, oldPacket);
  const double newTime = medianMicros([&](std::uint16_t seq) {
    encode(compact.data(), compact.size(), seq, rgb.data(), rgb.size());
  }, compact);
  if (!std::equal(compact.begin(), compact.end(), oldPacket.begin())) return 1;
  std::cout << "RGB packet build only, median of 31 iterations: "
            << "former " << oldTime << " us (" << kLegacySize << " bytes), "
            << "compact " << newTime << " us (" << kCompactSize << " bytes)\n";
  return 0;
}
