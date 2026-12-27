#pragma once

#include "session.hpp"
#include "vision.hpp"

#include <memory>

namespace team12::vision {

struct Feedback {
  Verdict verdict;
  Quality quality;
  int collected;
};

// One claimed reference, one process, one non-renewable time window.
// The sole owner is the inference worker after start. No callbacks to the lock.
class LiveSession {
 public:
  using Now = Clock::time_point (*)();
  LiveSession(const std::string& model, const cv::Mat& reference,
              const cv::Mat& detected, double threshold,
              std::chrono::seconds duration, Now now = Clock::now);
  ~LiveSession();
  LiveSession(const LiveSession&) = delete;
  LiveSession& operator=(const LiveSession&) = delete;

  Clock::time_point deadline() const { return votes_.deadline(); }
  bool active() const { return matcher_ != nullptr; }
  void reset();
  void tick(Clock::time_point now);
  Feedback inspect(const cv::Mat& image, const cv::Mat& detected,
                   const FrameStamp& stamp);

 private:
  void finish();
  Now now_;
  std::unique_ptr<SFace> matcher_;
  double threshold_;
  Votes votes_;
  cv::Mat reference_, anchor_;
  cv::Rect previous_;
  std::optional<FrameStamp> last_;
};
}  // namespace team12::vision
