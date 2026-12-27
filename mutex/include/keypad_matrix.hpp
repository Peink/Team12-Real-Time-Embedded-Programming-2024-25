#pragma once

#include <array>

namespace keypad {

// The physical rows and columns are sampled in two passes. Reject incomplete
// pairs and chords instead of combining coordinates from different presses.
class Matrix {
 public:
  static constexpr std::array<unsigned, 4> rows{24, 23, 11, 26};
  static constexpr std::array<unsigned, 4> columns{17, 27, 22, 18};
  static constexpr int idle = -1;
  static constexpr int invalid = -2;

  // A fresh release is required at startup and after a destructive prompt.
  void requireRelease() { *this = Matrix{}; }

  int sample(int row, int column) {
    if (row == idle && column == idle) {
      if (held_ < stable) held_ = 0;
      if (released_ < stable) ++released_;
      if (released_ < stable) return idle;
      const int result = held_ == stable ? candidate_ : idle;
      candidate_ = idle;
      held_ = 0;
      ready_ = true;
      return result;
    }
    released_ = 0;
    if (!ready_) return idle;
    if (row < idle || column < idle || row >= 4 || column >= 4) {
      requireRelease();
      return invalid;
    }
    // A release may occur between passes. Only tolerate a partial sample
    // if the observed coordinate still agrees with an established press.
    if (row == idle || column == idle) {
      if (held_ < stable) {
        held_ = 0;
      } else if ((row != idle && row != heldRow_) ||
                 (column != idle && column != heldColumn_)) {
        requireRelease();
        return invalid;
      }
      return idle;
    }
    const int key = layout[row][column];
    if (candidate_ != key) {
      if (held_ == stable) {
        requireRelease();
        return invalid;
      }
      candidate_ = key;
      held_ = 0;
    }
    if (held_ < stable) ++held_;
    heldRow_ = row;
    heldColumn_ = column;
    return idle;
  }

 private:
  static constexpr int layout[4][4] = {
      {1, 2, 3, 12}, {4, 5, 6, 13}, {7, 8, 9, 14}, {10, 0, 11, 15}};
  static constexpr int stable = 3;
  int candidate_ = idle;
  int heldRow_ = idle;
  int heldColumn_ = idle;
  int held_ = 0;
  int released_ = 0;
  bool ready_ = false;
};

}  // namespace keypad
