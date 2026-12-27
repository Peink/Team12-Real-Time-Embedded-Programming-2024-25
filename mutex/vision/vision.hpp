#pragma once

#include <opencv2/core.hpp>
#include <opencv2/objdetect/face.hpp>

#include <optional>
#include <string>
#include <vector>

namespace team12::vision {

// Instances belong to a single worker. No identity or image data is cached.
class Detector {
 public:
  explicit Detector(const std::string& model);
  std::vector<cv::Rect> boxes(const cv::Mat& bgr);
  cv::Mat faces(const cv::Mat& bgr);

 private:
  cv::Ptr<cv::FaceDetectorYN> detector_;
};

class Verifier {
 public:
  Verifier(const std::string& yunet, const std::string& sface);
  std::optional<double> compare(const cv::Mat& left, const cv::Mat& right);

 private:
  cv::Mat extract(const cv::Mat& bgr);
  Detector detector_;
  cv::Ptr<cv::FaceRecognizerSF> recognizer_;
};

}  // namespace team12::vision
