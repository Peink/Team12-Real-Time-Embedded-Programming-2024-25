#include "vision.hpp"

#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace team12::vision {
namespace {
constexpr int width = 320, height = 240;

cv::Rect bounds(const cv::Mat& image, const float* f) {
  return cv::Rect(cvRound(f[0]), cvRound(f[1]), cvRound(f[2]), cvRound(f[3])) &
         cv::Rect(0, 0, image.cols, image.rows);
}
}  // namespace

Detector::Detector(const std::string& model)
    : detector_(cv::FaceDetectorYN::create(model, "", {width, height}, 0.85f, 0.3f, 500)) {
  if (!detector_) throw std::runtime_error("Face detector unavailable");
}

cv::Mat Detector::faces(const cv::Mat& bgr) {
  if (bgr.empty() || bgr.type() != CV_8UC3 || bgr.dims != 2) return {};
  // Preserve aspect ratio. Undo padding for boxes AND all five landmarks.
  const double scale = std::min(double(width) / bgr.cols, double(height) / bgr.rows);
  const int w = std::max(1, cvRound(bgr.cols * scale));
  const int h = std::max(1, cvRound(bgr.rows * scale));
  const int x = (width - w) / 2, y = (height - h) / 2;
  cv::Mat input(height, width, CV_8UC3, cv::Scalar::all(0));
  cv::resize(bgr, input(cv::Rect(x, y, w, h)), {w, h}, 0, 0, cv::INTER_LINEAR);
  cv::Mat result;
  detector_->detect(input, result);
  if (result.empty()) return {};
  if (result.type() != CV_32F || result.cols != 15 || !cv::checkRange(result))
    throw std::runtime_error("Invalid detector output");
  const float sx = static_cast<float>(bgr.cols) / w;
  const float sy = static_cast<float>(bgr.rows) / h;
  for (int i = 0; i < result.rows; ++i) {
    float* r = result.ptr<float>(i);
    for (int column = 0; column < 14; column += 2) {
      r[column] = (r[column] - (column == 2 ? 0 : x)) * sx;
      r[column + 1] = (r[column + 1] - (column == 2 ? 0 : y)) * sy;
    }
  }
  return result;
}

std::vector<cv::Rect> Detector::boxes(const cv::Mat& bgr) {
  const cv::Mat found = faces(bgr);
  std::vector<cv::Rect> boxes;
  for (int i = 0; i < found.rows; ++i) {
    const auto box = bounds(bgr, found.ptr<float>(i));
    if (!box.empty()) boxes.push_back(box);
  }
  return boxes;
}

Verifier::Verifier(const std::string& yunet, const std::string& sface)
    : detector_(yunet), recognizer_(cv::FaceRecognizerSF::create(sface, "")) {
  if (!recognizer_) throw std::runtime_error("Face recognition model unavailable");
}

cv::Mat Verifier::extract(const cv::Mat& bgr) {
  const auto found = detector_.faces(bgr);
  if (found.rows != 1 || bounds(bgr, found.ptr<float>()).empty()) return {};
  cv::Mat aligned, feature;
  recognizer_->alignCrop(bgr, found.row(0), aligned);
  if (aligned.empty()) return {};
  recognizer_->feature(aligned, feature);
  if (feature.empty() || !cv::checkRange(feature) || cv::norm(feature) <= 0)
    return {};
  // A subsequent forward pass can reuse the network output buffer.
  return feature.clone();
}

std::optional<double> Verifier::compare(const cv::Mat& left, const cv::Mat& right) {
  auto a = extract(left);
  if (a.empty()) return std::nullopt;
  auto b = extract(right);
  if (b.empty()) return std::nullopt;
  const double similarity = recognizer_->match(a, b, cv::FaceRecognizerSF::FR_COSINE);
  if (!std::isfinite(similarity)) return std::nullopt;
  return std::clamp(similarity, -1., 1.);
}

}  // namespace team12::vision
