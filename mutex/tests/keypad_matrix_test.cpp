#include "keypad_matrix.hpp"

#include <cstdlib>
#include <iostream>

namespace {
using keypad::Matrix;

void check(bool passed, int line) {
  if (!passed) {
    std::cerr << "Matrix check failed at source line " << line << '\n';
    std::exit(EXIT_FAILURE);
  }
}
#define CHECK(c) check((c), __LINE__)

void hold(Matrix& matrix, int row, int column, int frames = 5) {
  for (int i = 0; i < frames; ++i)
    CHECK(matrix.sample(row, column) == Matrix::idle);
}

int release(Matrix& matrix) {
  hold(matrix, Matrix::idle, Matrix::idle, 2);
  return matrix.sample(Matrix::idle, Matrix::idle);
}
}  // namespace

int main() {
  Matrix matrix;
  // Starting up or returning from a blocking warning with a key already
  // held must never count as a new confirmation.
  hold(matrix, 2, 3, 100);
  CHECK(release(matrix) == Matrix::idle);

  constexpr int expected[4][4] = {
      {1, 2, 3, 12}, {4, 5, 6, 13}, {7, 8, 9, 14}, {10, 0, 11, 15}};
  for (int row = 0; row < 4; ++row) {
    for (int col = 0; col < 4; ++col) {
      hold(matrix, row, col, 100);
      CHECK(release(matrix) == expected[row][col]);
      CHECK(release(matrix) == Matrix::idle);
    }
  }
  hold(matrix, 2, 3, 2);  // Short bounce.
  CHECK(release(matrix) == Matrix::idle);
  for (int gap : {Matrix::idle, 2}) {
    for (int i = 0; i < 4; ++i) {
      hold(matrix, 2, 3, 1);
      hold(matrix, gap, Matrix::idle, 1);
    }
    CHECK(release(matrix) == Matrix::idle);
  }
  hold(matrix, 2, 3);
  CHECK(matrix.sample(0, Matrix::idle) == Matrix::invalid);
  CHECK(release(matrix) == Matrix::idle);
  hold(matrix, 2, Matrix::idle);
  hold(matrix, Matrix::idle, 3);
  CHECK(release(matrix) == Matrix::idle);
  hold(matrix, 2, 3);
  CHECK(matrix.sample(Matrix::invalid, 3) == Matrix::invalid);
  hold(matrix, 2, 3);
  CHECK(release(matrix) == Matrix::idle);
  hold(matrix, 2, 3);
  CHECK(matrix.sample(0, 3) == Matrix::invalid);
  CHECK(release(matrix) == Matrix::idle);

  matrix.requireRelease();
  hold(matrix, 2, 3);
  CHECK(release(matrix) == Matrix::idle);
  hold(matrix, 2, 3);
  CHECK(release(matrix) == 14);
  CHECK(release(matrix) == Matrix::idle);
}
