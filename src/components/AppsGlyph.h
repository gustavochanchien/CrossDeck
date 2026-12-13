#pragma once

#include <GfxRenderer.h>

// The App Drawer's 32 px glyph (three filled squares and one outlined), drawn
// with primitives so the Deck tile, Lyra's home menu and the cover-grid tab
// share one mark without a bitmap asset.
inline void drawAppsGlyph(const GfxRenderer& renderer, const int x, const int y, const bool fgBlack) {
  const Color c = fgBlack ? Color::Black : Color::White;
  renderer.fillRoundedRect(x + 3, y + 3, 11, 11, 3, c);
  renderer.fillRoundedRect(x + 18, y + 3, 11, 11, 3, c);
  renderer.fillRoundedRect(x + 3, y + 18, 11, 11, 3, c);
  renderer.drawRoundedRect(x + 18, y + 18, 11, 11, 2, 3, fgBlack);
}
