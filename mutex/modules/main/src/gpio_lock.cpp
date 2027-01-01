#include "gpio_lock.hpp"

#include <gpiod.h>

#include <stdexcept>

#include "data_echo_impl.hpp"
#include "keypad_matrix.hpp"
#include "runtime_paths.hpp"

namespace team12::access {

bool availableLine(unsigned line) noexcept {
  // GP0/GP1 are reserved for HAT identification. Reserve the entire matrix,
  // including offsets temporarily unclaimed between keypad scans.
  if (line < 2 || line > 27 || line == ECHO_PIN || line == TRIG_PIN || line == BING_PIN)
    return false;
  for (auto row : keypad::Matrix::rows)
    if (line == row) return false;
  for (auto column : keypad::Matrix::columns)
    if (line == column) return false;
  return true;
}

namespace {

class GpioLock final : public Output {
 public:
  GpioLock(const char* name, unsigned offset, bool activeHigh)
      : chip_(gpiod_chip_open_by_name(name), gpiod_chip_close), active_(activeHigh) {
    if (!chip_) throw std::runtime_error("Cannot open lock GPIO chip");
    line_ = gpiod_chip_get_line(chip_.get(), offset);
    if (!line_) throw std::runtime_error("Cannot find lock GPIO line");
    // Set the safe level in the initial output request, including active-low
    // drivers. Only a successful request transfers ownership of the line.
    if (gpiod_line_request_output(line_, "team12-lock", !active_) != 0)
      throw std::runtime_error("Cannot reserve lock GPIO as inactive output");
  }

  ~GpioLock() override {
    setReleased(false);
    gpiod_line_release(line_);
  }

  bool setReleased(bool released) noexcept override {
    if (gpiod_line_set_value(line_, released ? active_ : !active_) == 0) return true;
    // A failed write leaves the physical level uncertain. Never repeat an
    // activation, and propagate the fault even if the fallback succeeds.
    gpiod_line_set_value(line_, !active_);
    return false;
  }

 private:
  std::unique_ptr<gpiod_chip, decltype(&gpiod_chip_close)> chip_;
  const bool active_;
  gpiod_line* line_ = nullptr;
};

}  // namespace

std::unique_ptr<Output> makeGpio(unsigned line, bool activeHigh) {
  if (!availableLine(line)) throw std::invalid_argument("Reserved or invalid lock GPIO offset");
  const auto name = runtime::gpioChipName();
  if (name.empty()) throw std::invalid_argument("Invalid TEAM12_GPIO_CHIP");
  return std::make_unique<GpioLock>(name.c_str(), line, activeHigh);
}

}  // namespace team12::access
