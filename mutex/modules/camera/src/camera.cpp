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

void Camera::start(const char* device) {
  using namespace team12::video;
  if (fd_ >= 0 || !device) throw std::logic_error("Invalid camera start");
  fd_ = open(device, O_RDWR | O_NONBLOCK | O_CLOEXEC);
  if (fd_ < 0) throw std::system_error(errno, std::generic_category(), device);

  v4l2_format format{};
  format.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
  format.fmt.pix.width = kWidth;
  format.fmt.pix.height = kHeight;
  format.fmt.pix.pixelformat = V4L2_PIX_FMT_MJPEG;
  format.fmt.pix.field = V4L2_FIELD_NONE;
  requireIoctl(fd_, VIDIOC_S_FMT, &format, "VIDIOC_S_FMT");
  const auto& actual = format.fmt.pix;
  if (actual.width != kWidth || actual.height != kHeight ||
      actual.pixelformat != V4L2_PIX_FMT_MJPEG)
    throw std::runtime_error("Camera requires 640x480 MJPEG");

  v4l2_requestbuffers request{};
  request.type = format.type;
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

bool Camera::readFrame() {
  using namespace team12::video;
  if (!streaming_) return false;
  pollfd ready{fd_, POLLIN, 0};
  const int result = poll(&ready, 1, 100);
  if (!result || (result < 0 && errno == EINTR)) return false;
  if (result < 0 || (ready.revents & (POLLERR | POLLHUP | POLLNVAL)))
    throw std::runtime_error("Camera disconnected");

  v4l2_buffer buf{};
  buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
  buf.memory = V4L2_MEMORY_MMAP;
  if (control(fd_, VIDIOC_DQBUF, &buf) < 0) {
    if (errno == EAGAIN) return false;
    throw std::system_error(errno, std::generic_category(), "VIDIOC_DQBUF");
  }
  // Return every dequeued slot, including bad JPEGs and exception paths.
  cv::Mat bgr;
  try {
    if (buf.index < mapped_ && !(buf.flags & V4L2_BUF_FLAG_ERROR) &&
        buf.bytesused && buf.bytesused <= buffers_[buf.index].length &&
        buf.bytesused <= INT_MAX) {
      const cv::Mat jpeg(1, static_cast<int>(buf.bytesused), CV_8UC1,
                         buffers_[buf.index].data);
      bgr = cv::imdecode(jpeg, cv::IMREAD_COLOR);
    }
  } catch (const cv::Exception&) {
    bgr.release();
  } catch (...) {
    control(fd_, VIDIOC_QBUF, &buf);
    throw;
  }
  requireIoctl(fd_, VIDIOC_QBUF, &buf, "VIDIOC_QBUF");
  if (bgr.cols != kWidth || bgr.rows != kHeight || bgr.type() != CV_8UC3)
    return false;
  cv::cvtColor(bgr, rgb_, cv::COLOR_BGR2RGB);
  return true;
}
