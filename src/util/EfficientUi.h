#pragma once

#include <GfxRenderer.h>

#include <algorithm>

#include "CrossPointSettings.h"

namespace efficientui {

inline bool enabled() { return SETTINGS.efficientMode != 0; }

// Returns true when X3's shortened Turbo UI LUT should be active. This is the
// single source of truth for every setFastUiMode()/setAdaptiveFastUi() call.
// Only the explicit Fast UI Refresh setting engages it. Efficient Mode does not:
// the 6-frame Turbo waveform under-drives changed pixels, leaving a grey ghost
// until the driver's ~340 ms idle settle scrub runs 1.2 s later, and that
// blocking scrub landed on top of the next button press.
inline bool fastUiLutEnabled() {
  return SETTINGS.fastUiRefresh != 0 && CrossPointSettings::fastUiRefreshSupported();
}

// Corner radius for cards/buttons: 0 in Efficient Mode to skip 4-corner arc
// scanline loops and keep strokes byte-aligned and fast.
inline int radius(const int normalRadius, const bool eff = enabled()) { return eff ? 0 : normalRadius; }

// Refresh mode helper for non-critical UI cleanups (returning to Home, slider
// release, keyboard idle scrub). Keeps UI on FAST_REFRESH in Efficient Mode;
// cold-start/wake resyncs are still handled by the panel driver itself.
inline HalDisplay::RefreshMode uiRefreshMode(const bool preferClean, const bool eff = enabled()) {
  return (!eff && preferClean) ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH;
}

// Draws a selectable card/row container and returns the foreground ink polarity
// (`true` = black ink on white, `false` = white ink on black).
//
// Normal Mode:    solid black rounded fill when selected (fg=false); optional
//                 rounded outline when unselected (fg=true).
// Efficient Mode: keeps the interior white and text/icons untouched (fg=true),
//                 drawing a crisp 3px hollow outline + 5px left accent bar when
//                 selected — cutting per-step pixel flips by ~90-95%.
inline bool drawSelectableCard(const GfxRenderer& renderer, const int x, const int y, const int w, const int h,
                               const int cornerRadius, const bool selected, const bool drawUnselectedBorder = true,
                               const int unselectedBorderWidth = 1, const bool fillUnselectedWhite = false,
                               const bool eff = enabled()) {
  if (eff) {
    if (selected) {
      renderer.drawRect(x, y, w, h, 3, true);
      if (w > 12 && h > 8) {
        renderer.fillRect(x + 3, y + 3, 5, h - 6, true);
      }
    } else if (drawUnselectedBorder) {
      renderer.drawRect(x, y, w, h, unselectedBorderWidth, true);
    }
    return true;  // Foreground stays black (no text/icon inversion)
  }

  if (selected) {
    renderer.fillRoundedRect(x, y, w, h, cornerRadius, Color::Black);
    return false;
  }
  if (fillUnselectedWhite) {
    renderer.fillRoundedRect(x, y, w, h, cornerRadius, Color::White);
  }
  if (drawUnselectedBorder) {
    renderer.drawRoundedRect(x, y, w, h, unselectedBorderWidth, cornerRadius, true);
  }
  return true;
}

// Draws a selectable tab button and returns foreground ink polarity.
// Efficient Mode uses a crisp 3px outline + bottom accent bar on white interior.
inline bool drawSelectableTab(const GfxRenderer& renderer, const int x, const int y, const int w, const int h,
                              const int cornerRadius, const bool active, const bool eff = enabled()) {
  if (eff) {
    if (active) {
      renderer.drawRect(x, y, w, h, 3, true);
      if (w > 8 && h > 8) {
        renderer.fillRect(x + 3, y + h - 5, w - 6, 2, true);
      }
    } else {
      renderer.drawRect(x, y, w, h, 1, true);
    }
    return true;
  }

  if (active) {
    renderer.fillRoundedRect(x, y, w, h, cornerRadius, Color::Black);
    return false;
  }
  renderer.drawRoundedRect(x, y, w, h, 1, cornerRadius, true);
  return true;
}

// Draws a selectable keypad key / compact grid cell / small pill button and
// returns foreground ink polarity.
// Efficient Mode uses a 3px hollow outline on white interior (matching D-Pad QWERTY).
inline bool drawSelectableKey(const GfxRenderer& renderer, const int x, const int y, const int w, const int h,
                              const int cornerRadius, const bool selected, const int unselectedBorderWidth = 1,
                              const bool fillUnselectedWhite = false, const bool eff = enabled()) {
  if (eff) {
    if (selected) {
      renderer.drawRect(x, y, w, h, 3, true);
    } else if (unselectedBorderWidth > 0) {
      renderer.drawRect(x, y, w, h, unselectedBorderWidth, true);
    }
    return true;
  }

  if (selected) {
    renderer.fillRoundedRect(x, y, w, h, cornerRadius, Color::Black);
    return false;
  }
  if (fillUnselectedWhite) {
    renderer.fillRoundedRect(x, y, w, h, cornerRadius, Color::White);
  }
  if (unselectedBorderWidth > 0) {
    renderer.drawRoundedRect(x, y, w, h, unselectedBorderWidth, cornerRadius, true);
  }
  return true;
}

// Draws a non-selected static card outline (skips redundant white fill & rounded arcs in Efficient Mode).
inline void drawStaticCard(const GfxRenderer& renderer, const int x, const int y, const int w, const int h,
                           const int cornerRadius, const int borderWidth = 1, const bool fillWhite = false,
                           const bool eff = enabled()) {
  if (eff) {
    renderer.drawRect(x, y, w, h, borderWidth, true);
    return;
  }
  if (fillWhite) {
    renderer.fillRoundedRect(x, y, w, h, cornerRadius, Color::White);
  }
  renderer.drawRoundedRect(x, y, w, h, borderWidth, cornerRadius, true);
}

}  // namespace efficientui
