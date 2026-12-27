#pragma once

#include <opencv2/core/mat.hpp>

#include <array>
#include <cstddef>

class Camera {
 public:
  Camera() = default;
  ~Camera() noexcept;
  Camera(const Camera&) = delete;
  Camera& operator=(const Camera&) = delete;

  // Open once. Initialization errors unwind the owning worker and its mappings.
  void start(const char* device);
  bool readFrame();
  const cv::Mat& rgb() const { return rgb_; }

 private:
  struct Mapping {
    void* data = nullptr;
    std::size_t length = 0;
  };
  int fd_ = -1;
  bool streaming_ = false;
  std::array<Mapping, 4> buffers_{};
  std::size_t mapped_ = 0;
  cv::Mat rgb_;
};
