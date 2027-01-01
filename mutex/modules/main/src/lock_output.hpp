#pragma once

namespace team12::access {

// A successful write confirms only the electrical command, not bolt position.
class Output {
 public:
  virtual ~Output() = default;
  virtual bool setReleased(bool released) noexcept = 0;
};

}  // namespace team12::access
