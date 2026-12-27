#pragma once

#include <opencv2/core/mat.hpp>

#include <array>
#include <cstddef>
#include <cstdint>

class Camera {
 public:
  enum class Format { Auto, Mjpeg, Yuyv };
  enum class Read { Waiting, Invalid, Frame };

  Camera() = default;
  ~Camera() noexcept;
  Camera(const Camera&) = delete;
  Camera& operator=(const Camera&) = delete;

  // One object per open attempt, including failed starts and reconnects.
  void start(const char* device, Format mode = Format::Auto);
  Read read();
  bool readFrame() { return read() == Read::Frame; }
  const cv::Mat& rgb() const { return rgb_; }
  std::uint64_t capturedNs() const { return capturedNs_; }
  std::uint32_t sequence() const { return sequence_; }
  Format format() const { return format_; }

 private:
  struct Mapping {
    void* data = nullptr;
    std::size_t length = 0;
  };
  void configure(Format mode);
  bool convert(const Mapping& mapping, std::size_t used);

  int fd_ = -1;
  bool streaming_ = false;
  Format format_ = Format::Auto;
  std::size_t stride_ = 0;
  std::array<Mapping, 4> buffers_{};
  std::size_t mapped_ = 0;
  std::uint64_t capturedNs_ = 0;
  std::uint32_t sequence_ = 0;
  cv::Mat rgb_;
};
