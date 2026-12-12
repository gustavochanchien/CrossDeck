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

// One-button RTL guided manga zoom flow shared by offline XTC and Wi-Fi stream readers:
//   Enter zoom (Confirm) -> Zone 0 (Top-Right), autoZoomOnNext = true
//   Forward repeats: Zone 0 -> 1 -> 2 -> 3 -> 4 -> 5 -> Next Page Full 1x Overview -> Forward zooms to Zone 0!
//   Back repeats symmetrically: Zone 0 -> Same Page Full 1x Overview -> Prev Page Zone 5 -> ...
//   Explicit exitZoom (Back or Confirm while zoomed) disables guided zoom and restores normal 1x reading.
struct GuidedZoomState {
  bool zoomed = false;
  bool autoZoomOnNext = false;
  uint8_t zone = 0;

  enum class StepResult : uint8_t {
    RedrawSamePage = 0,
    NextPage,
    PrevPage,
  };

  bool rtlControlsActive() const { return zoomed || autoZoomOnNext; }

  void enterZoom() {
    zoomed = true;
    autoZoomOnNext = true;
    zone = 0;
  }

  void exitZoom() {
    zoomed = false;
    autoZoomOnNext = false;
    zone = 0;
  }

  StepResult stepForward() {
    if (zoomed) {
      if (!ZoomViewport::stepForward(zone)) {
        return StepResult::RedrawSamePage;
      }
      // Finished Bottom-Left (zone 5): turn to next page showing full 1x overview first,
      // keeping autoZoomOnNext armed so the next Forward press zooms straight to Top-Right.
      zoomed = false;
      zone = 0;
      autoZoomOnNext = true;
      return StepResult::NextPage;
    }
    if (autoZoomOnNext) {
      // Currently showing full-page overview pause: Forward zooms into Top-Right (zone 0).
      zoomed = true;
      zone = 0;
      return StepResult::RedrawSamePage;
    }
    return StepResult::NextPage;
  }

  StepResult stepBack() {
    if (zoomed) {
      if (!ZoomViewport::stepBack(zone)) {
        return StepResult::RedrawSamePage;
      }
      // Stepping back from Top-Right returns to full-page 1x overview of the same page.
      zoomed = false;
      zone = 0;
      autoZoomOnNext = true;
      return StepResult::RedrawSamePage;
    }
    if (autoZoomOnNext) {
      // Stepping back from full-page overview returns to the previous page's Bottom-Left (zone 5).
      zoomed = true;
      zone = ZoomViewport::kZoneCount - 1;
      return StepResult::PrevPage;
    }
    return StepResult::PrevPage;
  }

  // Restore clean overview state if PrevPage was blocked at page 0.
  void onPrevPageBlocked() {
    if (autoZoomOnNext) {
      zoomed = false;
      zone = 0;
    }
  }
};

// Map black pixel coverage from a high-res (2x) 1-bit block down to a 4-level e-ink
// grayscale level (matching BitmapHelpers::grayPlanePixel: 0=black, 1=dark gray,
// 2=light gray, 3=white). Preserves thin 1px high-res ink lines at 1x zoom while
// turning 2x dithered screentones into smooth 4-level e-ink grays.
inline uint8_t mapBlackCoverageToGrayLevel(uint16_t blackCount, uint16_t totalSamples) {
  if (blackCount == 0 || totalSamples == 0) return 3;               // Pure white
  if (blackCount * 4u <= totalSamples) return 2;                    // Light gray (1/4 black)
  if (blackCount * 4u <= totalSamples * 2u) return 1;               // Dark gray (2/4 black)
  return 0;                                                         // Pure black (3/4 or 4/4 black)
}

}  // namespace neko
