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
  return boxesFrom(bgr, faces(bgr));
}

std::vector<cv::Rect> boxesFrom(const cv::Mat& bgr, const cv::Mat& found) {
  std::vector<cv::Rect> boxes;
  for (int i = 0; i < found.rows; ++i) {
    const auto box = bounds(bgr, found.ptr<float>(i));
    if (!box.empty()) boxes.push_back(box);
  }
  return boxes;
}

const char* reason(Quality quality) {
  switch (quality) {
    case Quality::Usable: return "usable";
    case Quality::InvalidImage: return "invalid image";
    case Quality::NoFace: return "no face";
    case Quality::Multiple: return "multiple faces";
    case Quality::Clipped: return "face outside frame";
    case Quality::Small: return "move closer";
    case Quality::Landmarks: return "check face position";
    case Quality::Dark: return "too dark";
    case Quality::Bright: return "too bright";
    case Quality::Blurred: return "insufficient detail";
    case Quality::InvalidFeature: return "feature unavailable";
  }
  return "unavailable";
}

Quality assess(const cv::Mat& image, const cv::Mat& found) {
  if (image.empty() || image.type() != CV_8UC3 || image.dims != 2)
    return Quality::InvalidImage;
  if (found.empty()) return Quality::NoFace;
  if (found.rows != 1) return Quality::Multiple;
  if (found.type() != CV_32F || found.cols != 15 || !cv::checkRange(found))
    return Quality::Landmarks;
  const float* f = found.ptr<float>();
  if (f[0] < 0 || f[1] < 0 || f[0] + f[2] > image.cols ||
      f[1] + f[3] > image.rows) return Quality::Clipped;
  if (f[2] < 80 || f[3] < 80) return Quality::Small;
  for (int i = 4; i < 14; i += 2) {
    if (f[i] < f[0] || f[i] >= f[0] + f[2] ||
        f[i + 1] < f[1] || f[i + 1] >= f[1] + f[3]) return Quality::Landmarks;
  }
  if (f[6] - f[4] < 0.2f * f[2] || f[12] <= f[10] ||
      f[9] <= std::min(f[5], f[7]) || f[9] >= std::max(f[11], f[13]))
    return Quality::Landmarks;

  // Normalize the crop size so the detail measure has a consistent scale.
  cv::Mat crop, gray, edges;
  cv::resize(image(bounds(image, f)), crop, {96, 96}, 0, 0, cv::INTER_AREA);
  cv::cvtColor(crop, gray, cv::COLOR_BGR2GRAY);
  const double light = cv::mean(gray)[0];
  if (light < 40) return Quality::Dark;
  if (light > 215) return Quality::Bright;
  cv::Laplacian(gray, edges, CV_32F);
  cv::Scalar mean, deviation;
  cv::meanStdDev(edges, mean, deviation);
  if (deviation[0] * deviation[0] < 40) return Quality::Blurred;
  return Quality::Usable;
}

SFace::SFace(const std::string& model)
    : recognizer_(cv::FaceRecognizerSF::create(model, "")) {
  if (!recognizer_) throw std::runtime_error("Face recognition model unavailable");
}

Feature SFace::extract(const cv::Mat& bgr, const cv::Mat& found, bool filter) {
  if (filter) {
    const auto quality = assess(bgr, found);
    if (quality != Quality::Usable) return {quality, {}};
  }
  if (found.rows != 1 || bounds(bgr, found.ptr<float>()).empty())
    return {Quality::InvalidFeature, {}};
  cv::Mat aligned, feature;
  recognizer_->alignCrop(bgr, found.row(0), aligned);
  if (aligned.empty()) return {Quality::InvalidFeature, {}};
  recognizer_->feature(aligned, feature);
  if (feature.empty() || !cv::checkRange(feature) || cv::norm(feature) <= 0)
    return {Quality::InvalidFeature, {}};
  return {Quality::Usable, feature.clone()};
}

std::optional<double> SFace::score(const cv::Mat& a, const cv::Mat& b) {
  if (a.empty() || b.empty()) return std::nullopt;
  // Some OpenCV versions normalize inputs in place.
  const double similarity = recognizer_->match(a.clone(), b.clone(),
                                              cv::FaceRecognizerSF::FR_COSINE);
  if (!std::isfinite(similarity)) return std::nullopt;
  return std::clamp(similarity, -1., 1.);
}

Verifier::Verifier(const std::string& yunet, const std::string& sface)
    : detector_(yunet), matcher_(sface) {}

std::optional<double> Verifier::compare(const cv::Mat& left, const cv::Mat& right,
                                        bool filter) {
  const auto a = matcher_.extract(left, detector_.faces(left), filter);
  if (a.values.empty()) return std::nullopt;
  const auto b = matcher_.extract(right, detector_.faces(right), filter);
  return matcher_.score(a.values, b.values);
}

}  // namespace team12::vision
