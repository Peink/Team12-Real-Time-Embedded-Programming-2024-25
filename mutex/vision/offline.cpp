#include "scoring.hpp"
#include "vision.hpp"

#include <opencv2/core/utils/logger.hpp>
#include <opencv2/imgcodecs.hpp>

#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <locale>
#include <system_error>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {
namespace fs = std::filesystem;
using team12::vision::Verifier;
using namespace team12::vision::evaluation;

enum Exit { Success = 0, NoMatch = 1, InvalidInput = 2, NoScore = 3, RuntimeError = 4 };

void usage() {
  std::cerr << "Use only local samples you are authorized to compare.\n"
               "  compare  YUNET SFACE COSINE_THRESHOLD LEFT RIGHT\n"
               "  evaluate YUNET SFACE COSINE_THRESHOLD PAIRS.tsv\n"
               "Threshold must be finite in [-1, 1]. A tie is a match.\n"
               "TSV header: label\\tleft\\tright. Use same or different.\n"
               "Relative image paths are resolved from the TSV directory.\n";
}

bool localPath(std::string_view name) {
  const auto slash = [](char c) { return c == '/' || c == '\\'; };
  return !name.empty() && name.find('\0') == name.npos &&
         name.find("://") == name.npos &&
         !(name.size() >= 2 && slash(name[0]) && slash(name[1]));
}

bool regularFile(const fs::path& path) {
  std::error_code ec;
  return fs::is_regular_file(path, ec);
}

bool parseThreshold(const char* text, double& value) {
  std::istringstream in(text);
  in.imbue(std::locale::classic());
  return (in >> std::noskipws >> value) && in.eof() && validCosine(value);
}

struct Trial {
  Label label;
  fs::path left, right;
};

bool readTrials(const fs::path& path, std::vector<Trial>& trials) {
  if (!regularFile(path)) return false;
  std::ifstream input(path, std::ios::binary);
  std::string line;
  if (!std::getline(input, line)) return false;
  if (line.compare(0, 3, "\xef\xbb\xbf") == 0) line.erase(0, 3);
  if (!line.empty() && line.back() == '\r') line.pop_back();
  if (line != "label\tleft\tright") return false;
  // Validate the entire manifest before processing any sample.
  const auto directory = path.parent_path();
  while (std::getline(input, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const auto a = line.find('\t');
    if (a == line.npos) return false;
    const auto b = line.find('\t', a + 1);
    if (b == line.npos || line.find('\t', b + 1) != line.npos) return false;
    const auto label = line.substr(0, a);
    const auto left = line.substr(a + 1, b - a - 1);
    const auto right = line.substr(b + 1);
    if ((label != "same" && label != "different") ||
        !localPath(left) || !localPath(right)) return false;
    trials.push_back({label == "same" ? Label::Same : Label::Different,
                      directory / left, directory / right});
  }
  return input.eof() && !input.bad() && !trials.empty();
}

cv::Mat readLocalImage(const fs::path& path) {
  if (!regularFile(path)) return {};
  try {
    return cv::imread(path.string(), cv::IMREAD_COLOR);
  } catch (const cv::Exception&) {
    return {};
  }
}

Decision comparePair(Verifier& verifier, const fs::path& left,
                     const fs::path& right, double threshold) {
  const auto a = readLocalImage(left);
  if (a.empty()) return Decision::AcquisitionFailed;
  const auto b = readLocalImage(right);
  if (b.empty()) return Decision::AcquisitionFailed;
  return decide(verifier.compare(a, b), threshold);
}

void report(const char* name, Rate rate) {
  std::cout << name << " count=" << rate.count << " denominator=" << rate.denominator
            << " rate=";
  if (const auto fraction = rate.fraction()) std::cout << *fraction;
  else std::cout << "NA";
  std::cout << '\n';
}

int run(int argc, char** argv) {
  const std::string_view mode = argc > 1 ? argv[1] : "";
  if ((mode != "compare" || argc != 7) && (mode != "evaluate" || argc != 6)) {
    usage();
    return mode == "--help" && argc == 2 ? Success : InvalidInput;
  }
  double threshold = 0.0;
  if (!parseThreshold(argv[4], threshold) || !localPath(argv[2]) ||
      !localPath(argv[3]) || !localPath(argv[5]) ||
      (mode == "compare" && !localPath(argv[6]))) {
    usage();
    return InvalidInput;
  }
  std::vector<Trial> trials;
  if (mode == "evaluate" && !readTrials(argv[5], trials)) {
    std::cerr << "Unreadable, empty or invalid TSV manifest.\n";
    return InvalidInput;
  }

  // Suppress OpenCV diagnostics that can include filenames.
  cv::utils::logging::setLogLevel(cv::utils::logging::LOG_LEVEL_SILENT);
  if (!regularFile(argv[2]) || !regularFile(argv[3])) {
    std::cerr << "Local model files are required.\n";
    return RuntimeError;
  }
  const std::string yunetPath(argv[2]), sfacePath(argv[3]);
  Verifier verifier(yunetPath, sfacePath);
  if (mode == "compare") {
    const auto decision = comparePair(verifier, argv[5], argv[6], threshold);
    if (decision == Decision::AcquisitionFailed) {
      std::cout << "decision=acquisition_failed\n";
      return NoScore;
    }
    const bool matched = decision == Decision::Match;
    std::cout << (matched ? "decision=match\n" : "decision=no_match\n");
    return matched ? Success : NoMatch;
  }

  Summary summary;
  for (const auto& trial : trials)
    summary.observe(trial.label, comparePair(verifier, trial.left, trial.right, threshold));
  std::cout << std::setprecision(17) << "threshold=" << threshold
            << " pairs=" << trials.size() << " scored=" << summary.scored() << '\n';
  report("acquisition_failure", summary.acquisitionFailures());
  report("same_acquisition_failure", summary.sameFailures);
  report("different_acquisition_failure", summary.differentFailures);
  report("false_accept", summary.falseAccepts);
  report("false_reject", summary.falseRejects);
  return summary.scored() ? Success : NoScore;
}
}  // namespace

int main(int argc, char** argv) {
  try {
    return run(argc, argv);
  } catch (...) {
    // Never forward exception strings, which can contain private sample paths.
    std::cerr << "Offline verification could not complete.\n";
    return RuntimeError;
  }
}
