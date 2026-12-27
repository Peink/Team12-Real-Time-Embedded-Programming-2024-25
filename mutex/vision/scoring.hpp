#pragma once

#include <cmath>
#include <cstddef>
#include <optional>

namespace team12::vision::evaluation {

enum class Label { Same, Different };
enum class Decision { Match, NoMatch, AcquisitionFailed };

inline bool validCosine(double value) {
  return std::isfinite(value) && value >= -1.0 && value <= 1.0;
}

inline Decision decide(std::optional<double> score, double threshold) {
  if (!score || !validCosine(*score) || !validCosine(threshold))
    return Decision::AcquisitionFailed;
  return *score >= threshold ? Decision::Match : Decision::NoMatch;
}

struct Rate {
  std::size_t count = 0;
  std::size_t denominator = 0;

  void observe(bool error) {
    ++denominator;
    if (error) ++count;
  }

  std::optional<double> fraction() const {
    if (!denominator) return std::nullopt;
    return static_cast<double>(count) / static_cast<double>(denominator);
  }
};

struct Summary {
  Rate sameFailures, differentFailures;
  Rate falseAccepts, falseRejects;

  void observe(Label label, Decision decision) {
    const bool same = label == Label::Same;
    const bool failed = decision == Decision::AcquisitionFailed;
    (same ? sameFailures : differentFailures).observe(failed);
    if (failed) return;  // Each error rate uses only scored pairs in its class.
    if (same) falseRejects.observe(decision == Decision::NoMatch);
    else falseAccepts.observe(decision == Decision::Match);
  }

  Rate acquisitionFailures() const {
    return {sameFailures.count + differentFailures.count,
            sameFailures.denominator + differentFailures.denominator};
  }

  std::size_t scored() const {
    return falseAccepts.denominator + falseRejects.denominator;
  }
};

}  // namespace team12::vision::evaluation
