#pragma once

#include <memory>

#include "lock_output.hpp"

namespace team12::access {

// Logical Raspberry Pi GPIO offset. The kernel still arbitrates line ownership.
bool availableLine(unsigned line) noexcept;

// Requires an external, energize-to-release driver with a defined inactive bias.
// Successful writes only indicate command delivery, not bolt position.
std::unique_ptr<Output> makeGpio(unsigned line, bool activeHigh);

}  // namespace team12::access
