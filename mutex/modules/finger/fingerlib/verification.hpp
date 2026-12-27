#pragma once

namespace fingerprint {

constexpr int kSuccess = 0x00;
constexpr int kNoFinger = 0x02;
constexpr int kCaptureAttempts = 10;

// Retry only while the sensor is waiting for a finger. Transport errors
// and other failures must stop the current operation.
template <typename Capture, typename Wait>
bool captureImage(Capture capture, Wait wait) {
  for (int attempt = 0; attempt < kCaptureAttempts; ++attempt) {
    const auto status = capture();
    if (status != kNoFinger) return status == kSuccess;
    if (attempt + 1 < kCaptureAttempts) wait();
  }
  return false;
}

template <typename Capture, typename Extract, typename Search, typename Wait>
bool verify(Capture capture, Extract extract, Search search, Wait wait) {
  return captureImage(capture, wait) && extract() == kSuccess &&
         search() == kSuccess;
}

}  // namespace fingerprint
