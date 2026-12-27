#include "live.hpp"

#include <iostream>
#include <limits>
#include <stdexcept>

using namespace team12::vision;
using namespace std::chrono_literals;
#define CHECK(expr) do { if (!(expr)) { std::cerr << #expr << " failed at " << __LINE__ << '\n'; return 1; } } while (false)

int main(int argc, char** argv) {
  // Known landmarks on deterministic noise exercise the full SFace path.
  // No images or embeddings are read from a user or written to disk.
  cv::Mat texture(112, 112, CV_8UC3);
  cv::RNG rng(991);
  rng.fill(texture, cv::RNG::UNIFORM, 0, 255);
  const cv::Mat valid = (cv::Mat_<float>(1,15) <<
      8,8,96,96,38,52,74,52,56,72,42,92,70,92,1);
  const auto uniform = [](int n) {
    return cv::Mat(112, 112, CV_8UC3, cv::Scalar::all(n));
  };
  cv::Mat multiple;
  cv::vconcat(valid, valid, multiple);
  CHECK(assess({}, valid) == Quality::InvalidImage);
  CHECK(assess(texture, {}) == Quality::NoFace);
  CHECK(assess(texture, multiple) == Quality::Multiple);
  CHECK(assess(texture, valid) == Quality::Usable);
  CHECK(assess(uniform(20), valid) == Quality::Dark);
  CHECK(assess(uniform(230), valid) == Quality::Bright);
  CHECK(assess(uniform(120), valid) == Quality::Blurred);
  cv::Mat bad = valid.clone();
  bad.at<float>(0, 0) = -1;
  CHECK(assess(texture, bad) == Quality::Clipped);
  valid.copyTo(bad);
  bad.at<float>(0, 2) = 79;
  CHECK(assess(texture, bad) == Quality::Small);
  valid.copyTo(bad);
  bad.at<float>(0, 6) = 39;
  CHECK(assess(texture, bad) == Quality::Landmarks);
  bad.at<float>(0, 6) = std::numeric_limits<float>::quiet_NaN();
  CHECK(assess(texture, bad) == Quality::Landmarks);
  if (argc == 1) return 0;
  if (argc != 2) return 2;

  cv::setNumThreads(1);
  static auto testTime = Clock::time_point{};
  LiveSession session(argv[1], texture, valid, 0.5, 60s, [] { return testTime; });
  // The second source arrived 400 ms after the first. It has spent 150 ms
  // in the pipeline. The previous vote must survive this 2.5 Hz workload.
  CHECK(session.inspect(texture, valid, {testTime, 1, true}).collected == 1);
  testTime += 550ms;
  CHECK(session.inspect(texture, valid, {testTime - 150ms, 2, true}).collected == 2);
  session.reset();
  auto check = [&](const cv::Mat& found, unsigned number) {
    return session.inspect(texture, found, {testTime, number, true});
  };
  for (unsigned n = 0; n < 4; ++n)
    CHECK(check(valid, n).verdict == Verdict::Collecting);
  CHECK(check(valid, 4).verdict == Verdict::Match);
  // Move the very same texture far across the frame. Overlap alone must reset.
  cv::Mat wide = cv::Mat::zeros(112, 256, CV_8UC3);
  texture.copyTo(wide(cv::Rect(128, 0, 112, 112)));
  cv::Mat shifted = valid.clone();
  for (int col : {0, 4, 6, 8, 10, 12}) shifted.at<float>(0, col) += 128;
  CHECK(session.inspect(wide, shifted, {testTime, 5, true}).collected == 1);
  CHECK(check(multiple, 6).quality == Quality::Multiple);
  CHECK(check(valid, 7).collected == 1);
  CHECK(check({}, 8).quality == Quality::NoFace);
  CHECK(check(valid, 9).collected == 1);
  CHECK(check(valid, 10).collected == 2);
  session.tick(testTime + kExpiry);
  CHECK(check(valid, 11).collected == 1);
  CHECK(check(valid, 11).verdict == Verdict::Rejected);
  session.tick(session.deadline());
  CHECK(!session.active());
  CHECK(check(valid, 12).verdict == Verdict::Expired);
  return 0;
}
