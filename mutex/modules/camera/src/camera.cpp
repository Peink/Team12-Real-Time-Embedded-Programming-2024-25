#include "camera.hpp"

#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <cerrno>
#include <climits>
#include <stdexcept>
#include <system_error>

#include "../video_packet.hpp"

namespace {
int control(int fd, unsigned long op, void* arg) {
  int status;
  do {
    status = ioctl(fd, op, arg);
  } while (status < 0 && errno == EINTR);
  return status;
}

void requireIoctl(int fd, unsigned long op, void* arg, const char* name) {
  if (control(fd, op, arg) < 0)
    throw std::system_error(errno, std::generic_category(), name);
}
}  // namespace

void Camera::configure(Format mode) {
  using namespace team12::video;
  v4l2_capability caps{};
  requireIoctl(fd_, VIDIOC_QUERYCAP, &caps, "VIDIOC_QUERYCAP");
  const auto flags = (caps.capabilities & V4L2_CAP_DEVICE_CAPS)
                         ? caps.device_caps : caps.capabilities;
  if (!(flags & V4L2_CAP_VIDEO_CAPTURE) || !(flags & V4L2_CAP_STREAMING))
    throw std::runtime_error("Camera needs single-plane V4L2 streaming capture");

  // Probe the actual negotiated mode. Drivers can silently substitute a
  // different format, resolution or stride even when S_FMT succeeds.
  for (const auto candidate : {Format::Mjpeg, Format::Yuyv}) {
    if (mode != Format::Auto && mode != candidate) continue;
    v4l2_format format{};
    format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    auto& pix = format.fmt.pix;
    pix.width = kWidth;
    pix.height = kHeight;
    const auto fourcc = candidate == Format::Mjpeg ? V4L2_PIX_FMT_MJPEG : V4L2_PIX_FMT_YUYV;
    pix.pixelformat = fourcc;
    pix.field = V4L2_FIELD_NONE;
    if (control(fd_, VIDIOC_S_FMT, &format) < 0) {
      if (errno == EINVAL) continue;
      throw std::system_error(errno, std::generic_category(), "VIDIOC_S_FMT");
    }
    if (pix.width != kWidth || pix.height != kHeight || pix.pixelformat != fourcc)
      continue;
    if (candidate == Format::Yuyv) {
      stride_ = pix.bytesperline ? pix.bytesperline : kWidth * 2;
      if (stride_ < kWidth * 2) continue;
    }
    format_ = candidate;
    return;
  }
  throw std::runtime_error("No compatible 640x480 MJPEG/YUYV capture mode");
}

void Camera::start(const char* device, Format mode) {
  if (fd_ >= 0 || !device) throw std::logic_error("Invalid camera start");
  fd_ = open(device, O_RDWR | O_NONBLOCK | O_CLOEXEC);
  if (fd_ < 0) throw std::system_error(errno, std::generic_category(), device);
  configure(mode);

  v4l2_requestbuffers request{};
  request.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
  request.count = buffers_.size();
  request.memory = V4L2_MEMORY_MMAP;
  requireIoctl(fd_, VIDIOC_REQBUFS, &request, "VIDIOC_REQBUFS");
  if (request.count == 0 || request.count > buffers_.size())
    throw std::runtime_error("Unsupported camera buffer count");

  for (unsigned i = 0; i < request.count; ++i) {
    v4l2_buffer buffer{};
    buffer.index = i;
    buffer.type = request.type;
    buffer.memory = request.memory;
    requireIoctl(fd_, VIDIOC_QUERYBUF, &buffer, "VIDIOC_QUERYBUF");
    void* data = mmap(nullptr, buffer.length, PROT_READ | PROT_WRITE,
                      MAP_SHARED, fd_, buffer.m.offset);
    if (data == MAP_FAILED)
      throw std::system_error(errno, std::generic_category(), "mmap");
    buffers_[mapped_++] = {data, buffer.length};
    requireIoctl(fd_, VIDIOC_QBUF, &buffer, "VIDIOC_QBUF");
  }
  auto type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
  requireIoctl(fd_, VIDIOC_STREAMON, &type, "VIDIOC_STREAMON");
  streaming_ = true;
}

Camera::~Camera() noexcept {
  if (streaming_) {
    auto type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    control(fd_, VIDIOC_STREAMOFF, &type);
  }
  for (std::size_t i = 0; i < mapped_; ++i)
    munmap(buffers_[i].data, buffers_[i].length);
  if (fd_ >= 0) close(fd_);
}

bool Camera::convert(const Mapping& mapping, std::size_t used) {
  using namespace team12::video;
  if (!used || used > mapping.length || used > INT_MAX) return false;
  if (format_ == Format::Yuyv) {
    constexpr std::size_t row = kWidth * 2;
    if (used < row || stride_ > (used - row) / (kHeight - 1)) return false;
    // Conversion must finish before the mapped source is returned to V4L2.
    const cv::Mat packed(kHeight, kWidth, CV_8UC2, mapping.data, stride_);
    cv::cvtColor(packed, rgb_, cv::COLOR_YUV2RGB_YUY2);
    return true;
  }
  const cv::Mat jpeg(1, static_cast<int>(used), CV_8UC1, mapping.data);
  const auto bgr = cv::imdecode(jpeg, cv::IMREAD_COLOR);
  if (bgr.cols != kWidth || bgr.rows != kHeight || bgr.type() != CV_8UC3)
    return false;
  cv::cvtColor(bgr, rgb_, cv::COLOR_BGR2RGB);
  return true;
}

Camera::Read Camera::read() {
  if (!streaming_) return Read::Waiting;
  pollfd ready{fd_, POLLIN, 0};
  const int result = ::poll(&ready, 1, 100);
  if (!result || (result < 0 && errno == EINTR)) return Read::Waiting;
  if (result < 0 || (ready.revents & (POLLERR | POLLHUP | POLLNVAL)))
    throw std::runtime_error("Camera disconnected");

  v4l2_buffer buf{};
  buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
  buf.memory = V4L2_MEMORY_MMAP;
  if (control(fd_, VIDIOC_DQBUF, &buf) < 0) {
    if (errno == EAGAIN) return Read::Waiting;
    throw std::system_error(errno, std::generic_category(), "VIDIOC_DQBUF");
  }
  capturedNs_ = team12::video::monotonicNs();
  sequence_ = buf.sequence;
  bool valid = false;
  try {
    if (buf.index < mapped_ && !(buf.flags & V4L2_BUF_FLAG_ERROR))
      valid = convert(buffers_[buf.index], buf.bytesused);
  } catch (const cv::Exception&) {
    valid = false;
  } catch (...) {
    control(fd_, VIDIOC_QBUF, &buf);
    throw;
  }
  requireIoctl(fd_, VIDIOC_QBUF, &buf, "VIDIOC_QBUF");
  return valid ? Read::Frame : Read::Invalid;
}
