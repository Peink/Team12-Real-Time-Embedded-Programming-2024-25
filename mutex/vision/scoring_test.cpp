#include "scoring.hpp"

#include <iostream>
#include <limits>

using namespace team12::vision::evaluation;

int main() {
  constexpr double threshold = 0.5;  // Synthetic test boundary, not a default.
  if (decide(threshold, threshold) != Decision::Match ||
      decide(threshold - 0.01, threshold) != Decision::NoMatch ||
      decide(1.0, 1.0) != Decision::Match ||
      decide(-1.0, -1.0) != Decision::Match ||
      decide(std::nullopt, threshold) != Decision::AcquisitionFailed) {
    std::cerr << "Decision boundary or missing-score check failed\n";
    return 1;
  }
  for (double value : {-1.01, 1.01, std::numeric_limits<double>::infinity(),
                       std::numeric_limits<double>::quiet_NaN()}) {
    if (validCosine(value) ||
        decide(value, threshold) != Decision::AcquisitionFailed ||
        decide(threshold, value) != Decision::AcquisitionFailed) {
      std::cerr << "Invalid cosine value was accepted\n";
      return 1;
    }
  }

  Summary counts;
  counts.observe(Label::Same, Decision::AcquisitionFailed);
  counts.observe(Label::Different, Decision::AcquisitionFailed);
  if (counts.scored() != 0 || counts.falseAccepts.fraction() ||
      counts.falseRejects.fraction() || counts.acquisitionFailures().fraction() != 1.0) {
    std::cerr << "Unscored pairs polluted the comparison denominators\n";
    return 1;
  }

  counts.observe(Label::Same, Decision::Match);
  counts.observe(Label::Same, Decision::NoMatch);
  counts.observe(Label::Different, Decision::NoMatch);
  counts.observe(Label::Different, Decision::NoMatch);
  counts.observe(Label::Different, Decision::Match);
  counts.observe(Label::Same, Decision::AcquisitionFailed);

  const auto failures = counts.acquisitionFailures();
  if (counts.scored() != 5 || failures.denominator != 8 || failures.count != 3 ||
      counts.sameFailures.fraction() != 0.5 ||
      counts.differentFailures.fraction() != 0.25 ||
      counts.falseAccepts.count != 1 || counts.falseAccepts.denominator != 3 ||
      counts.falseRejects.count != 1 || counts.falseRejects.denominator != 2) {
    std::cerr << "Incorrect per-class counts or denominators\n";
    return 1;
  }
  return 0;
}
