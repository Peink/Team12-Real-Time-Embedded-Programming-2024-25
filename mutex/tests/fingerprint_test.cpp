#include "fingerlib/acknowledgement.hpp"
#include "fingerlib/verification.hpp"

#include <iostream>
#include <string>

namespace {
using fingerprint::Outcome;

bool checkReplies() {
  using Byte = std::uint8_t;
  constexpr std::uint32_t address = 0xffffffff;
  constexpr Byte match[] = {0xef, 1, 0xff, 0xff, 0xff, 0xff, 7, 0,
                            7, 0, 0, 5, 0, 0x40, 0, 0x53};
  constexpr Byte success[] = {0xef, 1, 0xff, 0xff, 0xff, 0xff, 7, 0, 3, 0, 0, 10};
  constexpr Byte score[] = {0xef, 1, 0xff, 0xff, 0xff, 0xff, 7, 0,
                            5, 0, 0, 0x40, 0, 0x4c};
  constexpr Byte missing[] = {0xef, 1, 0xff, 0xff, 0xff, 0xff, 7, 0, 3, 9, 0, 19};
  fingerprint::Acknowledgement ack;

  for (std::size_t split = 0; split < sizeof(match); ++split) {
    ack.reset();
    ack.append(match, split);
    if (ack.ready() || ack.validate(address, 4)) return false;
    ack.append(match + split, sizeof(match) - split);
    const auto* result = ack.validate(address, 4);
    if (!ack.ready() || !result || result[9] != 0 || result[11] != 5 ||
        result[13] != 0x40 || ack.validate(address, 0) ||
        ack.validate(0x12345678, 4)) return false;
  }

  // Corrupt one byte at a time, including the header and checksum.
  for (std::size_t i = 0; i < sizeof(match); ++i) {
    ack.reset();
    const Byte changed = match[i] ^ 1;
    ack.append(match, i);
    ack.append(&changed, 1);
    ack.append(match + i + 1, sizeof(match) - i - 1);
    if (ack.validate(address, 4)) return false;
  }

  ack.reset();
  ack.append(score, sizeof(score));
  if (!ack.validate(address, 2) || ack.validate(address, 4)) return false;

  ack.reset();
  ack.append(success, sizeof(success));
  if (!ack.validate(address, 0) || ack.validate(address, 4)) return false;
  ack.append(match, sizeof(match));  // Two ACKs for one request are ambiguous.
  if (ack.validate(address, 4) || ack.validate(address, 0)) return false;

  ack.reset();
  ack.append(missing, sizeof(missing));
  const auto* failure = ack.validate(address, 4);
  if (!failure || failure[9] != 9) return false;

  ack.reset();
  Byte oversized[45]{};
  ack.append(oversized, sizeof(oversized));
  return ack.ready() && !ack.validate(address, 4);
}

// Record every call so a later stage cannot run after an earlier failure.
bool check(const char* name, int emptyScans, int capture, int extract, int search,
           Outcome expected, const char* expectedCalls) {
  std::string calls;
  const auto result = fingerprint::verify(
      [&] {
        calls += 'C';
        return emptyScans-- > 0 ? 0x02 : capture;
      },
      [&] {
        calls += 'E';
        return extract;
      },
      [&] {
        calls += 'S';
        return search;
      },
      [&] { calls += 'W'; });

  if (result == expected && calls == expectedCalls) return true;
  std::cerr << name << ": result=" << static_cast<int>(result) << ", calls=" << calls << '\n';
  return false;
}

}  // namespace

int main() {
  if (!checkReplies()) {
    std::cerr << "Fingerprint acknowledgement checks failed\n";
    return 1;
  }
  bool ok = check("match", 0, 0, 0, 0, Outcome::Success, "CES");
  ok &= check("retry then match", 2, 0, 0, 0, Outcome::Success, "CWCWCES");
  ok &= check("last attempt", 9, 0, 0, 0, Outcome::Success, "CWCWCWCWCWCWCWCWCWCES");
  ok &= check("no finger", 10, 0, 0, 0, Outcome::Failed, "CWCWCWCWCWCWCWCWCWC");
  ok &= check("capture timeout", 0, 0xff, 0, 0, Outcome::Failed, "C");
  ok &= check("poor image", 0, 0, 0x06, 0, Outcome::Failed, "CE");
  ok &= check("extract timeout", 0, 0, 0xff, 0, Outcome::Failed, "CE");
  ok &= check("capture rejected", 0, 9, 0, 0, Outcome::Failed, "C");
  ok &= check("extraction rejected", 0, 0, 9, 0, Outcome::Failed, "CE");
  ok &= check("no match", 0, 0, 0, 0x09, Outcome::NoMatch, "CES");
  ok &= check("search timeout", 0, 0, 0, 0xff, Outcome::Failed, "CES");
  return ok ? 0 : 1;
}
