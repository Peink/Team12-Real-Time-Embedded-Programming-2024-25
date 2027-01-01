#include "../modules/camera/capture_timing.hpp"

#include <iostream>

using namespace team12::video;
using namespace std::chrono_literals;

#define CHECK(expr) do { if (!(expr)) { \
  std::cerr << "Capture test line " << __LINE__ << " failed: " #expr "\n"; \
  return 1; \
} } while (false)

int main() {
  const CaptureClock::time_point start{};
  CaptureMatcher matcher;
  FrameView compact;
  compact.sequence = 17;
  auto command = [&](const CapturePacket& packet, CaptureClock::time_point time) {
    return matcher.command(packet.data(), packet.size(), time);
  };

  // The former bool survived an arbitrarily long interruption.
  CHECK(!matcher.command(kCapture, sizeof(kCapture) - 1, start));
  CHECK(!matcher.frame(compact, start + 1500ms));
  CHECK(!matcher.command(kCapture, sizeof(kCapture) - 1, start + 2s));
  CHECK(matcher.frame(compact, start + 2100ms) == start + 3s);
  CHECK(!matcher.frame(compact, start + 2200ms));

  // A missing target must not select a different subsequent image.
  const auto missing = encodeCapture(1, 18, false, kCaptureLifetimeNs);
  CHECK(!command(missing, start + 3s));
  compact.sequence = 19;
  CHECK(!matcher.frame(compact, start + 3100ms));
  compact.sequence = 18;
  CHECK(!matcher.frame(compact, start + 4s));
  CHECK(!command(missing, start + 4100ms));

  // Video first, including 16-bit wrap. A delayed duplicate cannot re-arm it.
  compact.sequence = 0;
  CHECK(!matcher.frame(compact, start + 5s));
  const auto wrapped = encodeCapture(2, 65536, false, kCaptureLifetimeNs);
  CHECK(command(wrapped, start + 5050ms) == start + 6s);
  CHECK(!command(wrapped, start + 5100ms));
  CHECK(!matcher.frame(compact, start + 5150ms));

  // A timed frame must match all 64 bits, not just the compact sequence.
  const auto timed = encodeCapture(3, 65536, true, 250'000'000);
  CHECK(!command(timed, start + 6s));
  CHECK(!matcher.frame(compact, start + 6010ms));
  FrameView full;
  full.capturedNs = 123;
  CHECK(!matcher.frame(full, start + 6020ms));
  full.frameNumber = 65536;
  CHECK(matcher.frame(full, start + 6030ms) == start + 6250ms);
  CHECK(!matcher.frame(full, start + 6040ms));
  const auto stale = encodeCapture(4, 65536, true, kCaptureLifetimeNs);
  CHECK(!command(stale, start + 8s));  // Cached pixels too old.
  CHECK(!matcher.frame(full, start + 8010ms));

  const auto shortLived = encodeCapture(5, 65537, true, 100'000'000);
  CHECK(!command(shortLived, start + 9s));
  CHECK(!command(shortLived, start + 9090ms));
  ++full.frameNumber;
  CHECK(!matcher.frame(full, start + 9100ms));

  // Malformed commands must not cancel an unrelated, correctly armed event.
  const auto next = encodeCapture(6, 21, false, kCaptureLifetimeNs);
  CHECK(!command(next, start + 10s));
  CHECK(!decodeCapture(nullptr, next.size()));
  CHECK(!decodeCapture(next.data(), next.size() - 1));
  CHECK(!matcher.command("start_capture!", 14, start + 10s));
  for (auto bad : {encodeCapture(0, 17, false, 1), encodeCapture(7, 17, false, 0),
                   encodeCapture(8, 17, false, kCaptureLifetimeNs + 1)}) {
    CHECK(!decodeCapture(bad.data(), bad.size()));
    CHECK(!command(bad, start + 10s));
  }
  for (int i : {0, 4, 5}) {
    auto bad = next;
    bad[i] ^= 2;
    CHECK(!decodeCapture(bad.data(), bad.size()));
  }
  compact.sequence = 21;
  CHECK(matcher.frame(compact, start + 10010ms) == start + 11s);

  // Budget already spent at the publisher must not be restored if video
  // arrives first and its command is delayed by more than the remaining time.
  compact.sequence = 22;
  CHECK(!matcher.frame(compact, start + 11s));
  CHECK(!command(encodeCapture(7, 22, false, 50'000'000), start + 11060ms));
  const auto current = encodeCapture(8, 23, false, kCaptureLifetimeNs);
  CHECK(!command(current, start + 11100ms));
  CHECK(!command(next, start + 11110ms)); // Repeat of event 6 after event 8.
  compact.sequence = 23;
  CHECK(matcher.frame(compact, start + 11120ms) == start + 12100ms);
  std::cout << "Capture timing passed: 1.5 s outage, legacy trigger, missing target, "
               "frame-first, wrap, timed IDs, expiry and duplicates\n";
}
