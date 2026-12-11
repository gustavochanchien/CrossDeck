#pragma once

#include <cstdint>

namespace neko {

// Shared 2x overlapping 6-zone (2 cols x 3 rows) manga zoom geometry.
// Steps in right-to-left manga reading order:
//   0: Top-Right     1: Top-Left
//   2: Mid-Right     3: Mid-Left
//   4: Bottom-Right  5: Bottom-Left
// The 50% vertical overlap ensures speech bubbles near the vertical midpoint
// are never clipped across a seam.
struct ZoomViewport {
  static constexpr uint8_t kZoneCount = 6;

  uint16_t srcX = 0;
  uint16_t srcY = 0;
  uint16_t srcW = 0;
  uint16_t srcH = 0;
  uint8_t col = 0;  // 0 = left, 1 = right
  uint8_t row = 0;  // 0 = top, 1 = mid, 2 = bottom

  static ZoomViewport forZone(uint8_t zone, uint16_t pageW, uint16_t pageH) {
    ZoomViewport vp{};
    const uint8_t z = zone % kZoneCount;
    vp.col = (z & 1U) == 0 ? 1 : 0;  // RTL: even zones are Right col (1), odd zones are Left col (0)
    vp.row = static_cast<uint8_t>(z / 2);

    vp.srcW = static_cast<uint16_t>((pageW + 1) / 2);
    vp.srcH = static_cast<uint16_t>((pageH + 1) / 2);
    const uint16_t maxX = pageW > vp.srcW ? static_cast<uint16_t>(pageW - vp.srcW) : 0;
    const uint16_t maxY = pageH > vp.srcH ? static_cast<uint16_t>(pageH - vp.srcH) : 0;

    vp.srcX = (vp.col == 1) ? maxX : 0;
    if (vp.row == 0) {
      vp.srcY = 0;
    } else if (vp.row == 1) {
      vp.srcY = static_cast<uint16_t>(maxY / 2);
    } else {
      vp.srcY = maxY;
    }
    return vp;
  }

  // Advance zone forward; returns true if the page itself should turn forward (and resets zone to 0).
  static bool stepForward(uint8_t& zone) {
    if (zone + 1 < kZoneCount) {
      zone++;
      return false;
    }
    zone = 0;
    return true;
  }

  // Step zone backward; returns true if the page itself should turn backward (and wraps zone to last).
  static bool stepBack(uint8_t& zone) {
    if (zone > 0) {
      zone--;
      return false;
    }
    zone = kZoneCount - 1;
    return true;
  }
};

}  // namespace neko
