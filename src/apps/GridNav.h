#pragma once

namespace apps {

// Consistent 2D grid navigation:
// - Left/Right wrap to the previous/next row (reading order).
// - Up/Down wrap to the previous/next column (column order).
struct GridNav {
  static void stepLeft(int& col, int& row, const int cols, const int rows) {
    if (--col < 0) {
      col = cols - 1;
      row = (row + rows - 1) % rows;
    }
  }

  static void stepRight(int& col, int& row, const int cols, const int rows) {
    if (++col >= cols) {
      col = 0;
      row = (row + 1) % rows;
    }
  }

  static void stepUp(int& col, int& row, const int cols, const int rows) {
    if (--row < 0) {
      row = rows - 1;
      col = (col + cols - 1) % cols;
    }
  }

  static void stepDown(int& col, int& row, const int cols, const int rows) {
    if (++row >= rows) {
      row = 0;
      col = (col + 1) % cols;
    }
  }
};

}  // namespace apps
