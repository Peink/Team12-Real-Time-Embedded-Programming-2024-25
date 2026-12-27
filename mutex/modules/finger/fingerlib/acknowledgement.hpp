#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace fingerprint {

// Only one command can be outstanding. An ACK has a 9-byte header, a
// confirmation byte, up to 32 result bytes (ReadNotepad), and a 2-byte sum.
class Acknowledgement {
 public:
  void reset() {
    used_ = 0;
    invalid_ = false;
  }

  void append(const void* data, std::size_t size) {
    if (!data || size > bytes_.size() - used_) {
      invalid_ = true;
      return;
    }
    std::memcpy(bytes_.data() + used_, data, size);
    used_ += size;
  }

  bool ready() const {
    if (invalid_) return true;
    if (used_ < 9) return false;
    const auto length = word(7);
    return length < 3 || length > bytes_.size() - 9 || used_ >= 9u + length;
  }

  // A successful search must include the ID and score. In particular, a
  // status-only ACK for a previous operation cannot confirm a match.
  const std::uint8_t* validate(std::uint32_t address, std::size_t resultSize) const {
    if (invalid_ || used_ < 12 || word(0) != 0xef01 || bytes_[6] != 0x07 ||
        word(2) != (address >> 16) || word(4) != (address & 0xffff) ||
        used_ != 9u + word(7)) {
      return nullptr;
    }
    if (used_ - 12 != resultSize && !(bytes_[9] != 0 && used_ == 12)) {
      return nullptr;
    }
    std::uint16_t sum = 0;
    for (std::size_t i = 6; i < used_ - 2; ++i) sum += bytes_[i];
    return sum == word(used_ - 2) ? bytes_.data() : nullptr;
  }

 private:
  std::uint16_t word(std::size_t pos) const {
    return (bytes_[pos] << 8) | bytes_[pos + 1];
  }

  std::array<std::uint8_t, 44> bytes_{};
  std::size_t used_ = 0;
  bool invalid_ = false;
};

}  // namespace fingerprint
