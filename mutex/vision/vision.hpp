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

std::vector<cv::Rect> boxesFrom(const cv::Mat& image, const cv::Mat& detected);

enum class Quality {
  Usable, InvalidImage, NoFace, Multiple, Clipped, Small, Landmarks,
  Dark, Bright, Blurred, InvalidFeature
};
const char* reason(Quality quality);
Quality assess(const cv::Mat& image, const cv::Mat& detected);

struct Feature {
  Quality quality;
  cv::Mat values;
};

class SFace {
 public:
  explicit SFace(const std::string& model);
  Feature extract(const cv::Mat& image, const cv::Mat& detected, bool filter = true);
  std::optional<double> score(const cv::Mat& left, const cv::Mat& right);

 private:
  cv::Ptr<cv::FaceRecognizerSF> recognizer_;
};

class Verifier {
 public:
  Verifier(const std::string& yunet, const std::string& sface);
  std::optional<double> compare(const cv::Mat& left, const cv::Mat& right,
                                bool filter = false);

 private:
  Detector detector_;
  SFace matcher_;
};

}  // namespace team12::vision
