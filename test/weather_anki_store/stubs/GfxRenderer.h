#pragma once
#include <cstdint>

enum class Color : uint8_t { White = 0, LightGray = 1, DarkGray = 2, Black = 3 };

class GfxRenderer {
 public:
  mutable int drawOps = 0;
  void fillRoundedRect(int, int, int, int, int, Color) const { ++drawOps; }
  void fillRect(int, int, int, int, bool = true) const { ++drawOps; }
  void drawLine(int, int, int, int, bool = true) const { ++drawOps; }
};
