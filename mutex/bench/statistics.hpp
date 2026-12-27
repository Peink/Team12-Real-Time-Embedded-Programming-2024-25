#pragma once

#include <algorithm>
#include <charconv>
#include <cmath>
#include <optional>
#include <string_view>
#include <vector>

namespace team12::bench {
using Samples = std::vector<long long>;

inline std::optional<long long> nonnegative(std::string_view token) {
  if (token.empty()) return {};
  long long value{};
  const auto end = token.data() + token.size();
  const auto parsed = std::from_chars(token.data(), end, value);
  if (parsed.ec != std::errc{} || parsed.ptr != end || value < 0) return {};
  return value;
}

// Nearest-rank percentiles in milliseconds. Absence of samples is not zero.
struct Distribution {
  explicit Distribution(Samples values) : sorted(std::move(values)) {
    std::sort(sorted.begin(), sorted.end());
  }
  double ms(double percentage) const {
    if (sorted.empty() || !(percentage > 0 && percentage <= 100)) return -1;
    const auto rank = static_cast<std::size_t>(std::ceil(percentage * sorted.size() / 100.));
    return sorted.at(rank - 1) / 1000.;
  }
  double meanMs() const {
    if (sorted.empty()) return -1;
    long double sum = 0;
    for (auto value : sorted) sum += value;
    return static_cast<double>(sum / sorted.size() / 1000.);
  }
  Samples sorted;
};
}  // namespace team12::bench
