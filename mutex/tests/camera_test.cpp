#include "camera.hpp"

#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <sys/mman.h>

#include <opencv2/imgcodecs.hpp>

#include <cerrno>
#include <cstdarg>
#include <cstring>
#include <system_error>
#include <vector>

namespace {
constexpr int kFd = 123;
std::vector<unsigned char> jpeg;
int closed = 0, mapped = 0, unmapped = 0, stopped = 0, queued = 0;
bool failMap = true;
bool timeout = false;
unsigned used = 0;
}  // namespace

extern "C" {
int __wrap_open(const char* name, int flags, ...) {
  if (std::strcmp(name, "mock") || !(flags & O_NONBLOCK)) return -1;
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
  return jpeg.data();
}
int __wrap_munmap(void*, std::size_t) {
  ++unmapped;
  return 0;
}
int __wrap_poll(struct pollfd* ready, nfds_t count, int millis) {
  if (count != 1 || millis <= 0 || millis > 200) return -1;
  if (timeout) return 0;
  ready->revents = POLLIN;
  return 1;
}
int __wrap_ioctl(int fd, unsigned long op, ...) {
  if (fd != kFd) return -1;
  va_list args;
  va_start(args, op);
  void* arg = va_arg(args, void*);
  va_end(args);
  switch (op) {
    case VIDIOC_S_FMT:
    case VIDIOC_STREAMON:
      return 0;
    case VIDIOC_REQBUFS:
      static_cast<v4l2_requestbuffers*>(arg)->count = 2;
      return 0;
    case VIDIOC_QUERYBUF:
      static_cast<v4l2_buffer*>(arg)->length = jpeg.size();
      return 0;
    case VIDIOC_QBUF:
      ++queued;
      return 0;
    case VIDIOC_DQBUF: {
      auto* buf = static_cast<v4l2_buffer*>(arg);
      buf->index = 1;
      buf->bytesused = used;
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

int main() {
  const cv::Mat image(480, 640, CV_8UC3, cv::Scalar(10, 40, 200));
  if (!cv::imencode(".jpg", image, jpeg)) return 1;
  try {
    Camera partial;
    partial.start("mock");
    return 1;
  } catch (const std::system_error&) {
    if (closed != 1 || unmapped != 1 || stopped != 0) return 1;
  }

  failMap = false;
  queued = 0;
  {
    Camera camera;
    camera.start("mock");
    if (queued != 2) return 1;
    timeout = true;
    if (camera.readFrame() || queued != 2) return 1;
    timeout = false;
    for (auto badSize : {0u, 1u, static_cast<unsigned>(jpeg.size() + 1)}) {
      used = badSize;
      if (camera.readFrame()) return 1;
    }
    if (queued != 5) return 1;
    used = jpeg.size();
    if (!camera.readFrame() || queued != 6) return 1;
    const auto pixel = camera.rgb().at<cv::Vec3b>(0, 0);
    if (pixel[0] < 180 || pixel[2] > 30) return 1;
  }
  return closed == 2 && mapped == 3 && mapped == unmapped && stopped == 1 ? 0 : 1;
}
