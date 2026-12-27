#pragma once

#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace keypad {

using Pin = std::array<char, 6>;

// Unchanged means replacement failed before rename. After a successful
// rename, any durability or verification failure leaves the state Uncertain.
enum class SaveResult { Saved, Unchanged, Uncertain };

inline std::optional<Pin> parsePin(std::string_view text) {
  Pin pin{};
  if (text.size() < pin.size()) return std::nullopt;
  const auto suffix = text.substr(pin.size());
  if (!suffix.empty() && suffix != "\n" && suffix != "\r\n") {
    return std::nullopt;
  }
  for (std::size_t i = 0; i < pin.size(); ++i) {
    if (text[i] < '0' || text[i] > '9') return std::nullopt;
    pin[i] = text[i];
  }
  return pin;
}

class PinFile {
 public:
  explicit PinFile(std::string path);
  std::optional<Pin> load() const;
  SaveResult save(const Pin& pin) const;

 private:
  std::string path_;
};

}  // namespace keypad
