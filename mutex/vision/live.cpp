#include "live.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace team12::vision {
namespace {
void discard(cv::Mat& feature) {
  // All stored features are private clones, not shared network output buffers.
  if (!feature.empty() && feature.isContinuous())
    std::fill_n(feature.data, feature.total() * feature.elemSize(), 0);
  feature.release();
}
}  // namespace

LiveSession::LiveSession(const std::string& model, const cv::Mat& reference,
                         const cv::Mat& detected, double threshold,
                         std::chrono::seconds duration, Now now)
    : now_(now), matcher_(std::make_unique<SFace>(model)), threshold_(threshold),
      votes_(threshold, now_() + duration) {
  if (duration.count() < 1 || duration.count() > 300)
    throw std::invalid_argument("Session duration must be 1 to 300 seconds");
  auto feature = matcher_->extract(reference, detected);
  if (feature.quality != Quality::Usable)
    throw std::invalid_argument(std::string("Reference rejected: ") + reason(feature.quality));
  reference_ = std::move(feature.values);
}

LiveSession::~LiveSession() { finish(); }

void LiveSession::reset() {
  votes_.clear();
  discard(anchor_);
  previous_ = {};
  last_.reset();
}

void LiveSession::finish() {
  reset();
  discard(reference_);
  matcher_.reset();
}

void LiveSession::tick(Clock::time_point now) {
  if (!active()) return;
  if (votes_.expired(now)) finish();
  else if (last_ && now - last_->source >= kExpiry) reset();
}

Feedback LiveSession::inspect(const cv::Mat& image, const cv::Mat& detected,
                              const FrameStamp& stamp) {
  // The previous source frame may be older than the expiry limit while
  // this fresh frame finishes detection. Check continuity source to source.
  const auto start = now_();
  if (votes_.expired(start)) finish();
  if (!active()) return {Verdict::Expired, Quality::Usable, 0};
  const auto step = continuity(last_, stamp);
  if (step == Continuity::Reset) reset();
  if (step == Continuity::Duplicate || stamp.source > start || start - stamp.source >= kExpiry) {
    reset();
    return {Verdict::Rejected, Quality::InvalidImage, 0};
  }
  auto probe = matcher_->extract(image, detected);
  if (probe.quality != Quality::Usable) {
    reset();
    return {Verdict::Rejected, probe.quality, 0};
  }

  const auto box = boxesFrom(image, detected).at(0);
  if (!anchor_.empty()) {
    const auto overlap = (box & previous_).area();
    const double combined = static_cast<double>(box.area()) + previous_.area() - overlap;
    // Compare with the first sample, rather than accumulating small shifts.
    const auto similarity = matcher_->score(anchor_, probe.values);
    if (overlap < 0.3 * combined || !similarity || *similarity < threshold_) reset();
  }
  const auto score = matcher_->score(reference_, probe.values);
  const auto verdict = votes_.observe(now_(), stamp, score, !anchor_.empty());
  if (verdict == Verdict::Expired) {
    finish();
    return {verdict, Quality::Usable, 0};
  }
  if (verdict == Verdict::Rejected) {
    reset();
    return {verdict, Quality::InvalidFeature, 0};
  }
  if (anchor_.empty()) anchor_ = std::move(probe.values);
  previous_ = box;
  last_ = stamp;
  return {verdict, Quality::Usable, votes_.count()};
}
}  // namespace team12::vision
