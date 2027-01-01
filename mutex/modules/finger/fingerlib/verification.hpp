#pragma once

namespace fingerprint {

enum class Outcome { Success, Failed, Uncertain, NoMatch };

constexpr int kSuccess = 0x00;
constexpr int kNoFinger = 0x02;
constexpr int kNotFound = 0x09;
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
Outcome verify(Capture capture, Extract extract, Search search, Wait wait) {
  if (!captureImage(capture, wait) || extract() != kSuccess) return Outcome::Failed;
  // Only a validated negative search response means the print was rejected.
  const auto status = search();
  if (status == kNotFound) return Outcome::NoMatch;
  return status == kSuccess ? Outcome::Success : Outcome::Failed;
}

}  // namespace fingerprint
