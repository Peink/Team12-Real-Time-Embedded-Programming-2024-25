// Synthetic, deterministic model checks. No reader, camera or biometric corpus.
#include "live.hpp"

#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

void checkFeatures(const std::string& model) {
  // Exercise the actual alignment, DNN and cosine matcher with known landmarks.
  // This verifies plumbing only. The texture is not a real face.
  const auto sf = cv::FaceRecognizerSF::create(model, "");
  cv::Mat texture(112, 112, CV_8UC3);
  cv::RNG rng(991);
  rng.fill(texture, cv::RNG::UNIFORM, 0, 255);
  const cv::Mat landmarks = (cv::Mat_<float>(1,15) <<
      8,8,96,96,38,52,74,52,56,72,42,92,70,92,1);
  cv::Mat crop, a, b;
  sf->alignCrop(texture, landmarks, crop);
  sf->feature(crop, a);
  a = a.clone();
  sf->feature(crop, b);
  const auto score = sf->match(a, b, cv::FaceRecognizerSF::FR_COSINE);
  if (a.empty() || !cv::checkRange(a) || !std::isfinite(score) ||
      std::abs(1. - score) > 1e-4)
    throw std::runtime_error("SFace feature consistency check failed");
}

// Simulated workload only. YuNet processes a moving shape. The independent
// SFace input has known synthetic landmarks, so a blank detection cannot
// silently skip the expensive forward pass.
class SyntheticComparison {
 public:
  explicit SyntheticComparison(const std::string& weights)
      : texture_(112, 112, CV_8UC3),
        landmarks_((cv::Mat_<float>(1,15) <<
            8,8,96,96,38,52,74,52,56,72,42,92,70,92,1)) {
    cv::RNG rng(991);
    rng.fill(texture_, cv::RNG::UNIFORM, 0, 255);
    session_ = std::make_unique<team12::vision::LiveSession>(
        weights, texture_, landmarks_, 0.5, 120s);
  }
  void run() {
    const auto response = session_->inspect(texture_, landmarks_, {Clock::now(), ++id_, true});
    using team12::vision::Verdict;
    if (response.verdict != Verdict::Collecting && response.verdict != Verdict::Match)
      throw std::runtime_error("Synthetic comparison workload failed");
  }
 private:
  cv::Mat texture_, landmarks_;
  std::unique_ptr<team12::vision::LiveSession> session_;
  std::uint64_t id_ = 0;
};

void profile(team12::vision::Detector& detector, int frames, const std::string& marker,
             SyntheticComparison* comparison = nullptr) {
  const bool paced = !marker.empty();
  cv::Mat image(480, 640, CV_8UC3, cv::Scalar(25, 30, 40));
  std::vector<double> elapsed;
  std::vector<double> recognition;
  for (int i = 0; i < 5; ++i) {
    detector.boxes(image);
    if (comparison) comparison->run();
  }
  const auto start = Clock::now();
  const auto cpuStart = std::clock();
  auto next = start;
  int stale = 0;
  // Publish readiness only after warm-up. Keep doing real inference until the
  // replay acknowledges completion. A missing acknowledgement is a failed run.
  if (paced) {
    std::ofstream ready(marker + ".ready");
    ready << "ready\n";
    ready.close();
    if (!ready) throw std::runtime_error("Cannot signal model readiness");
  }
  bool done = false;
  for (int i = 0; i < frames; ++i) {
    image.setTo(cv::Scalar(25, 30, 40));
    cv::rectangle(image, {i % 400, 75, 150, 120}, {50, 170, 80}, -1);
    const auto begin = Clock::now();
    next = begin + 200ms;
    detector.boxes(image);
    if (comparison) {
      const auto detected = Clock::now();
      comparison->run();
      recognition.push_back(std::chrono::duration<double, std::milli>(
          Clock::now() - detected).count());
    }
    const auto duration = Clock::now() - begin;
    if (duration >= 500ms) ++stale;
    elapsed.push_back(std::chrono::duration<double, std::milli>(duration).count());
    if (paced) {
      std::this_thread::sleep_until(next);
      if (std::filesystem::exists(marker + ".done")) {
        done = true;
        break;
      }
    }
  }
  if (paced && !done) throw std::runtime_error("Missing replay completion");
  frames = static_cast<int>(elapsed.size());
  const auto seconds = std::chrono::duration<double>(Clock::now() - start).count();
  const double cpu = 100. * (std::clock() - cpuStart) / CLOCKS_PER_SEC / seconds;
  std::sort(elapsed.begin(), elapsed.end());
  auto p = [&](int percentile) { return elapsed[(frames * percentile + 99) / 100 - 1]; };
  if (comparison) {
    std::sort(recognition.begin(), recognition.end());
    std::cout << "SFACE synthetic comparisons=" << recognition.size()
              << " p95_ms=" << recognition[(recognition.size() * 95 + 99) / 100 - 1] << '\n';
  }
  std::cout << (comparison ? "YUNET_SFACE" : "YUNET") << " synthetic frames=" << frames << " paced=" << paced
            << " p50_ms=" << p(50) << " p95_ms=" << p(95) << " p99_ms=" << p(99)
            << " stale=" << stale << " inference_per_s=" << frames / seconds
            << " model_cpu_pct=" << cpu << " elapsed_s=" << seconds << '\n';
}
}  // namespace

int main(int argc, char** argv) try {
  const bool full = argc == 5 && std::string(argv[4]) == "--with-sface";
  if (argc != 3 && argc != 4 && !full) return 2;
  cv::setNumThreads(1);
  team12::vision::Detector detector(argv[1]);
  const cv::Mat blank(480, 640, CV_8UC3, cv::Scalar::all(0));
  if (!detector.boxes(blank).empty() || !detector.boxes({}).empty()) return 1;
  if (argc >= 4) {
    const std::string marker = argv[3];
    if (marker.empty() || std::filesystem::exists(marker + ".ready") ||
        std::filesystem::exists(marker + ".done")) return 2;
    std::unique_ptr<SyntheticComparison> comparison;
    if (full) comparison = std::make_unique<SyntheticComparison>(argv[2]);
    profile(detector, 300, marker, comparison.get());
  } else {
    team12::vision::Verifier verifier(argv[1], argv[2]);
    if (verifier.compare(blank, blank).has_value()) return 1;
    checkFeatures(argv[2]);
    profile(detector, 100, {});
  }
  return 0;
} catch (const std::exception& e) {
  std::cerr << "Model test failed: " << e.what() << '\n';
  return 1;
}
