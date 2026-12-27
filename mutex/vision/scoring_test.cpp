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
  Sweep crossing;
  if (crossing.approximateEer()) return 1;
  crossing.observe(Label::Same, 0.45);
  crossing.observe(Label::Different, 0.45);
  if (crossing.approximateEer() != 0.5) return 1;
  Sweep outside;
  outside.observe(Label::Same, -0.5);
  outside.observe(Label::Different, -0.1);
  if (outside.approximateEer()) return 1;
  Sweep roc;
  roc.observe(Label::Same, 0.8);
  roc.observe(Label::Same, std::nullopt);
  roc.observe(Label::Different, 0.3);
  roc.observe(Label::Different, -0.2);
  if (roc.approximateEer() != 0. || roc.rows[29].falseAccepts.count != 1 ||
      roc.rows[30].falseAccepts.count != 0 ||
      roc.rows[79].falseRejects.count != 0 ||
      roc.rows[80].falseRejects.count != 1 ||
      roc.rows[0].falseAccepts.denominator != 2 ||
      roc.rows[99].falseRejects.denominator != 1 ||
      roc.rows[49].acquisitionFailures().count != 1) return 1;
  return 0;
}
