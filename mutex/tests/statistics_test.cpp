#include "statistics.hpp"
#include <limits>

int main() {
  using namespace team12::bench;
  if (nonnegative("") || nonnegative("-1") || nonnegative("7x") ||
      nonnegative("9223372036854775808") || nonnegative("00") != 0) return 1;
  Distribution empty({});
  if (empty.meanMs() != -1 || empty.ms(99) != -1) return 2;
  Samples input{1000000};
  for (int i = 999; i > 0; --i) input.push_back(i * 1000LL);
  Distribution d(std::move(input));
  if (d.meanMs() != 500.5 || d.ms(50) != 500 || d.ms(95) != 950 ||
      d.ms(99) != 990 || d.ms(99.9) != 999 || d.ms(100) != 1000) return 3;
  if (d.ms(0) != -1 || d.ms(101) != -1 ||
      d.ms(std::numeric_limits<double>::quiet_NaN()) != -1) return 4;
  return 0;
}
