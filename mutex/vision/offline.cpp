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
               "  evaluate-quality YUNET SFACE COSINE_THRESHOLD PAIRS.tsv\n"
               "  calibrate YUNET SFACE PAIRS.tsv\n"
               "Finite cosine threshold in [-1,1], or (0,1] for evaluate-quality. Ties match.\n"
               "TSV header: label\tleft\tright. Use same or different.\n"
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

std::optional<double> scorePair(Verifier& verifier, const fs::path& left,
                                const fs::path& right, bool quality) {
  const auto a = readLocalImage(left);
  if (a.empty()) return std::nullopt;
  const auto b = readLocalImage(right);
  if (b.empty()) return std::nullopt;
  return verifier.compare(a, b, quality);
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
  const bool sweep = mode == "calibrate";
  const bool gated = mode == "evaluate-quality";
  if ((mode != "compare" || argc != 7) && ((mode != "evaluate" && !gated) || argc != 6) &&
      (!sweep || argc != 5)) {
    usage();
    return mode == "--help" && argc == 2 ? Success : InvalidInput;
  }
  double threshold = 0.0;
  const char* input = argv[sweep ? 4 : 5];
  if ((!sweep && !parseThreshold(argv[4], threshold)) || (gated && threshold <= 0) ||
      !localPath(argv[2]) || !localPath(argv[3]) || !localPath(input) ||
      (mode == "compare" && !localPath(argv[6]))) {
    usage();
    return InvalidInput;
  }
  std::vector<Trial> trials;
  if (mode != "compare" && !readTrials(input, trials)) {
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
    const auto decision = decide(scorePair(verifier, input, argv[6], false), threshold);
    if (decision == Decision::AcquisitionFailed) {
      std::cout << "decision=acquisition_failed\n";
      return NoScore;
    }
    const bool matched = decision == Decision::Match;
    std::cout << (matched ? "decision=match\n" : "decision=no_match\n");
    return matched ? Success : NoMatch;
  }

  if (sweep) {
    Sweep roc;
    for (const auto& trial : trials)
      roc.observe(trial.label, scorePair(verifier, trial.left, trial.right, true));
    const auto& totals = roc.rows.front();
    if (!totals.falseAccepts.denominator || !totals.falseRejects.denominator) {
      report("same_acquisition_failure", totals.sameFailures);
      report("different_acquisition_failure", totals.differentFailures);
      std::cerr << "Calibration requires scored pairs in both classes.\n";
      return NoScore;
    }
    if (const auto eer = roc.approximateEer())
      std::cerr << "approximate_grid_eer=" << *eer << '\n';
    else std::cerr << "approximate_grid_eer=NA\n";
    std::cout << "threshold\tfpr\ttpr\tfrr\tfalse_accepts\tdifferent_scored\tfalse_rejects"
                 "\tsame_scored\tsame_failed\tdifferent_failed\n";
    std::cout << std::setprecision(12);
    for (std::size_t i = 0; i < roc.rows.size(); ++i) {
      const auto& row = roc.rows[i];
      const auto& fa = row.falseAccepts;
      const auto& fr = row.falseRejects;
      std::cout << Sweep::threshold(i) << '\t' << *fa.fraction() << '\t'
                << 1.0 - *fr.fraction() << '\t' << *fr.fraction() << '\t'
                << fa.count << '\t' << fa.denominator << '\t'
                << fr.count << '\t' << fr.denominator << '\t'
                << row.sameFailures.count << '\t' << row.differentFailures.count << '\n';
    }
    return Success;
  }

  Summary summary;
  for (const auto& trial : trials)
    summary.observe(trial.label, decide(scorePair(verifier, trial.left, trial.right, gated),
                                        threshold));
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
