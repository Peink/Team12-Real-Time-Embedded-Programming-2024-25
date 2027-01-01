#include "camera.hpp"
#include "data_camera_impl.hpp"
#include "../modules/camera/camera_session.hpp"

#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <sys/mman.h>

#include <opencv2/imgcodecs.hpp>

#include <cerrno>
#include <chrono>
#include <cstdarg>
#include <cstring>
#include <iostream>
#include <system_error>
#include <thread>
#include <vector>

using namespace team12::video;
using namespace std::chrono_literals;

namespace {
constexpr int kFd = 123;
constexpr int kStep = 2 * kWidth + 8;
std::vector<unsigned char> bytes;
int opened = 0, closed = 0, mapped = 0, unmapped = 0, stopped = 0, queued = 0;
bool failMap = true, timeout = false, disconnected = false, flagged = false;
bool rejectMjpeg = false, substitute = false, badResolution = false, badStride = false;
int openFailures = 0;
unsigned used = 0, sequence = 0;

// Keep checks active in Release builds and give diagnostics for CI failures.
#define CHECK(condition) do { \
  if (!(condition)) { \
    std::cerr << "Camera test line " << __LINE__ << " failed: " #condition "\n"; \
    return false; \
  } \
} while (false)
}  // namespace

extern "C" {
int __wrap_open(const char* name, int flags, ...) {
  if (std::strcmp(name, "mock") || !(flags & O_NONBLOCK) || !(flags & O_CLOEXEC))
    return -1;
  if (openFailures) {
    --openFailures;
    errno = ENODEV;
    return -1;
  }
  ++opened;
  return kFd;
}
int __wrap_close(int fd) {
  if (fd == kFd) ++closed;
  return 0;
}
void* __wrap_mmap(void*, std::size_t, int, int, int, off_t) {
  if (failMap && mapped == 1) {
    errno = ENOMEM;
    return MAP_FAILED;
  }
  ++mapped;
  return bytes.data();
}
int __wrap_munmap(void*, std::size_t) {
  ++unmapped;
  return 0;
}
int __wrap_poll(struct pollfd* ready, nfds_t count, int millis) {
  if (count != 1 || millis <= 0 || millis > 100) return -1;
  if (timeout) return 0;
  ready->revents = disconnected ? POLLHUP : POLLIN;
  return 1;
}
int __wrap_ioctl(int fd, unsigned long op, ...) {
  if (fd != kFd) return -1;
  va_list args;
  va_start(args, op);
  void* arg = va_arg(args, void*);
  va_end(args);
  switch (op) {
    case VIDIOC_QUERYCAP: {
      auto* caps = static_cast<v4l2_capability*>(arg);
      caps->capabilities = V4L2_CAP_DEVICE_CAPS;
      caps->device_caps = V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING;
      return 0;
    }
    case VIDIOC_S_FMT: {
      auto& pix = static_cast<v4l2_format*>(arg)->fmt.pix;
      if (pix.pixelformat == V4L2_PIX_FMT_MJPEG) {
        if (rejectMjpeg) {
          errno = EINVAL;
          return -1;
        }
        if (substitute) pix.pixelformat = V4L2_PIX_FMT_YUYV;
      }
      if (badResolution) pix.width = 320;
      if (pix.pixelformat == V4L2_PIX_FMT_YUYV)
        pix.bytesperline = badStride ? 40 : kStep;
      return 0;
    }
    case VIDIOC_STREAMON:
      return 0;
    case VIDIOC_REQBUFS:
      static_cast<v4l2_requestbuffers*>(arg)->count = 2;
      return 0;
    case VIDIOC_QUERYBUF:
      static_cast<v4l2_buffer*>(arg)->length = bytes.size();
      return 0;
    case VIDIOC_QBUF:
      ++queued;
      return 0;
    case VIDIOC_DQBUF: {
      auto* buf = static_cast<v4l2_buffer*>(arg);
      buf->index = 1;
      buf->sequence = sequence++;
      buf->bytesused = used;
      if (flagged) buf->flags |= V4L2_BUF_FLAG_ERROR;
      return 0;
    }
    case VIDIOC_STREAMOFF:
      ++stopped;
      return -1;  // Even a failed stream-off must not throw from a destructor.
    default:
      return -1;
  }
}
}

namespace {
bool configs() {
  auto defaults = cameraConfig(nullptr, nullptr, nullptr, nullptr);
  CHECK(defaults.path == "/dev/video0" && defaults.bind == "127.0.0.1");
  CHECK(!defaults.allowsPressure());
  CHECK(cameraConfig("", "", "timed", "127.0.0.1").allowsPressure());
  CHECK(!cameraConfig("", "", "timed", "192.0.2.7").allowsPressure());
  CHECK(!cameraConfig("", "", "legacy", "127.0.0.1").allowsPressure());
  CHECK(defaults.mode == Camera::Format::Auto && defaults.wireSize == kCompactSize);
  auto explicitCfg = cameraConfig("mock", "yuyv", "timed", "192.0.2.7");
  CHECK(explicitCfg.path == "mock" && explicitCfg.bind == "192.0.2.7");
  CHECK(explicitCfg.mode == Camera::Format::Yuyv && explicitCfg.wireSize == kTimedSize);
  CHECK(cameraConfig("", "mjpeg", "legacy", "").wireSize == kLegacySize);
  auto rejected = [](const char* mode, const char* wire, const char* host) {
    try {
      cameraConfig("mock", mode, wire, host);
      return false;
    } catch (const std::invalid_argument&) {
      return true;
    }
  };
  for (auto host : {"*", "0.0.0.0", "224.0.0.1", "localhost", "127.0.0.1:42"})
    CHECK(rejected("auto", "compact", host));
  CHECK(rejected("other", "", "") && rejected("", "invalid", ""));
  return true;
}

bool publish(const Camera& camera) {
  struct Sink {
    bool accept = true;
    unsigned calls = 0;
    FrameView frame;
    std::optional<CaptureRequest> capture;
    bool write(const void* data, std::size_t size) {
      ++calls;
      capture = decodeCapture(data, size);
      return (capture || decode(data, size, frame)) && accept;
    }
  } video, commands;

  CameraOutput output(video, commands, kTimedSize);
  output.send(Camera{}, 0, 1, 1);  // Empty input must not trigger a capture.
  CHECK(output.encodeFailures == 1 && video.calls == 0 && commands.calls == 0);
  output.send(camera, 0, 1, 2);
  CHECK(output.accepted == 1 && output.captures == 1 && commands.capture);
  CHECK(commands.capture->id == 1 && commands.capture->number == 0 &&
        commands.capture->remainingNs == kCaptureLifetimeNs - 1 && commands.capture->timed);
  CHECK(video.frame.timed() && video.frame.capturedNs == camera.capturedNs());
  video.accept = commands.accept = false;
  output.send(camera, 1, 2, 3);
  CHECK(output.commandFailures == 0 && output.sendFailures == 1 && commands.calls == 1);
  video.accept = true;
  output.send(camera, 2, 3, 4);
  CHECK(output.commandFailures == 1 && commands.calls == 2);
  commands.accept = true;
  output.send(camera, 3, 1, 1'000'000'001);
  CHECK(output.expired == 1 && commands.calls == 2);
  CHECK(output.accepted == 3 && video.calls == 4 && video.frame.frameNumber == 3);
  output.send(camera, 4, 0, 4, true);
  CHECK(video.frame.pressure && video.frame.frameNumber == 4 && commands.calls == 2);
  output.send(camera, 5, 0, 5);
  CHECK(!video.frame.pressure && video.frame.timed() && video.frame.frameNumber == 5);
  for (const auto size : {kCompactSize, kLegacySize}) {
    CameraOutput plain(video, commands, size);
    plain.send(camera, 65537, 6, 7);
    CHECK(commands.capture && commands.capture->number == 65537 && !commands.capture->timed);
    CHECK(!video.frame.timed() && video.frame.sequence == 1);
  }
  return true;
}

bool mjpeg() {
  const cv::Mat image(kHeight, kWidth, CV_8UC3, cv::Scalar(10, 40, 200));
  CHECK(cv::imencode(".jpg", image, bytes));
  try {
    Camera partial;
    partial.start("mock");
    return false;
  } catch (const std::system_error&) {
    CHECK(closed == 1 && unmapped == 1 && stopped == 0);
  }
  failMap = false;
  queued = 0;
  {
    Camera camera;
    camera.start("mock");
    CHECK(queued == 2 && camera.format() == Camera::Format::Mjpeg);
    timeout = true;
    CHECK(camera.read() == Camera::Read::Waiting && queued == 2);
    timeout = false;
    for (auto badSize : {0u, 1u, static_cast<unsigned>(bytes.size() + 1)}) {
      used = badSize;
      CHECK(camera.read() == Camera::Read::Invalid);
    }
    CHECK(queued == 5);
    used = bytes.size();
    flagged = true;
    CHECK(camera.read() == Camera::Read::Invalid && queued == 6);
    flagged = false;
    const auto before = monotonicNs();
    CHECK(camera.readFrame() && queued == 7);
    CHECK(camera.capturedNs() >= before && camera.capturedNs() <= monotonicNs());
    const auto pixel = camera.rgb().at<cv::Vec3b>(0, 0);
    CHECK(pixel[0] > 180 && pixel[2] < 30);
    CHECK(publish(camera));
  }
  CHECK(closed == 2 && mapped == 3 && mapped == unmapped && stopped == 1);
  return true;
}

bool reconnect() {
  auto cfg = cameraConfig("mock", "auto", "timed", "");
  CaptureStats stats;
  std::vector<long long> delays;
  std::vector<std::uint64_t> frames;
  bool clean = true;
  openFailures = 6;
  sequence = 0xffffffffu;
  runCapture(cfg, stats, [&] { return delays.size() < 9 && frames.size() < 3; },
    [&](auto delay, const char*) {
      clean &= opened == closed && mapped == unmapped;
      delays.push_back(delay.count());
      disconnected = false;
    },
    [&](const Camera&, auto number) {
      frames.push_back(number);
      if (number == 0) sequence += 2;  // Two missing driver buffers across wrap.
      if (number == 1) disconnected = true;
    });
  const std::vector<long long> expected{250, 500, 1000, 2000, 4000, 4000, 250};
  CHECK(delays == expected && clean && opened == closed && mapped == unmapped);
  CHECK(stats.attempts == 8 && stats.failures == 7 && stats.recoveries == 2);
  CHECK(stats.driverGaps == 2 && stats.frames == 3 && stats.yuyvFrames == 0);
  CHECK(frames == std::vector<std::uint64_t>({0, 1, 2}));

  // Simulate two seconds with neither a payload nor a usable frame. Opening
  // successfully between stalls must not reset backoff.
  stats = {};
  delays.clear();
  timeout = true;
  auto now = std::chrono::steady_clock::time_point{};
  runCapture(cfg, stats, [&] { return delays.size() < 2 && stats.frames < 2; },
    [&](auto delay, const char*) {
      delays.push_back(delay.count());
      timeout = false;
      flagged = true;
    }, [](const Camera&, auto) {}, [&] { return now += 1s; });
  flagged = false;
  CHECK(delays == std::vector<long long>({250, 500}));
  CHECK(stats.waiting == 2 && stats.invalid == 2 && stats.frames == 0);
  CHECK(stats.recoveries == 0 && opened == closed && mapped == unmapped);
  return true;
}

bool yuyv() {
  bytes.assign(kHeight * kStep, 0);
  for (int y = 0; y < kHeight; ++y) {
    auto* row = bytes.data() + y * kStep;
    for (int x = 0; x < kWidth * 2; x += 4) {
      row[x] = row[x + 2] = 82;
      row[x + 1] = 90;
      row[x + 3] = 240;
    }
  }
  auto unsupported = [](Camera::Format mode) {
    try {
      Camera camera;
      camera.start("mock", mode);
      return false;
    } catch (const std::runtime_error&) {
      return true;
    }
  };
  rejectMjpeg = true;
  CHECK(unsupported(Camera::Format::Mjpeg));
  badResolution = true;
  CHECK(unsupported(Camera::Format::Auto));
  badResolution = false;
  badStride = true;
  CHECK(unsupported(Camera::Format::Yuyv));
  badStride = false;
  for (auto mode : {Camera::Format::Auto, Camera::Format::Yuyv, Camera::Format::Auto}) {
    Camera camera;
    camera.start("mock", mode);
    CHECK(camera.format() == Camera::Format::Yuyv);
    used = bytes.size() - 9;  // Last row lacks one byte.
    CHECK(camera.read() == Camera::Read::Invalid);
    used = bytes.size() - 8;  // Trailing padding may be omitted.
    CHECK(camera.readFrame());
    const auto pixel = camera.rgb().at<cv::Vec3b>(kHeight - 1, kWidth - 1);
    CHECK(pixel[0] >= 245 && pixel[1] <= 5 && pixel[2] <= 5);
    rejectMjpeg = false;
    substitute = true;
  }
  CHECK(unsupported(Camera::Format::Mjpeg));
  CHECK(opened == closed && mapped == unmapped);
  return true;
}

bool interruptible() {
  CaptureGate gate;
  gate.start();
  CaptureStats stats;
  std::atomic<bool> waiting{false};
  openFailures = 2;
  std::thread worker([&] {
    runCapture(cameraConfig("mock", "", "", ""), stats, [&] { return gate.active(); },
      [&](auto, const char*) {
        waiting = true;
        gate.wait(4s);
      }, [](const Camera&, auto) {});
  });
  const auto deadline = std::chrono::steady_clock::now() + 2s;
  while (!waiting && std::chrono::steady_clock::now() < deadline)
    std::this_thread::yield();
  const auto before = std::chrono::steady_clock::now();
  gate.stop();
  worker.join();
  CHECK(waiting && std::chrono::steady_clock::now() - before < 2s);
  CHECK(stats.attempts == 1 && stats.failures == 1 && openFailures == 1);
  return true;
}
}  // namespace

int main() {
  return configs() && mjpeg() && reconnect() && yuyv() && interruptible() ? 0 : 1;
}
