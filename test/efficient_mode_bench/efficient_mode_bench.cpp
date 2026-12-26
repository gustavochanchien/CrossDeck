#include <GfxRenderer.h>
#include <CrossPointSettings.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

// Exercise the REAL production helper header directly!
#include "../../src/util/EfficientUi.h"

namespace {

constexpr int kTotalPixels = GfxRenderer::WIDTH * GfxRenderer::HEIGHT;  // 384,000 px

uint64_t countFlippedPixels(const std::array<uint8_t, GfxRenderer::BUFFER_SIZE>& a,
                            const std::array<uint8_t, GfxRenderer::BUFFER_SIZE>& b) {
  uint64_t diff = 0;
  const uint64_t* pa = reinterpret_cast<const uint64_t*>(a.data());
  const uint64_t* pb = reinterpret_cast<const uint64_t*>(b.data());
  const size_t words = GfxRenderer::BUFFER_SIZE / sizeof(uint64_t);
  for (size_t i = 0; i < words; ++i) {
    diff += static_cast<uint64_t>(__builtin_popcountll(pa[i] ^ pb[i]));
  }
  return diff;
}

uint64_t countBlackPixels(const std::array<uint8_t, GfxRenderer::BUFFER_SIZE>& buf) {
  uint64_t black = 0;
  const uint64_t* p = reinterpret_cast<const uint64_t*>(buf.data());
  const size_t words = GfxRenderer::BUFFER_SIZE / sizeof(uint64_t);
  for (size_t i = 0; i < words; ++i) {
    // 0-bit = black ink, 1-bit = white paper
    black += static_cast<uint64_t>(__builtin_popcountll(~p[i]));
  }
  return black;
}

constexpr uint8_t kAdaptiveTileGrid = 16;
constexpr uint16_t kAdaptiveTileCount = kAdaptiveTileGrid * kAdaptiveTileGrid;
constexpr uint16_t kAdaptiveUltraMaxTiles = 64;

std::array<uint16_t, kAdaptiveTileCount> hashTiles(const std::array<uint8_t, GfxRenderer::BUFFER_SIZE>& buf) {
  std::array<uint16_t, kAdaptiveTileCount> hashes{};
  hashes.fill(static_cast<uint16_t>(0x811Cu));
  uint16_t xEnd[kAdaptiveTileGrid];
  for (uint8_t tx = 0; tx < kAdaptiveTileGrid; ++tx) {
    xEnd[tx] = static_cast<uint16_t>(((static_cast<uint32_t>(tx + 1) * GfxRenderer::WIDTH_BYTES)) / kAdaptiveTileGrid);
  }
  for (uint16_t py = 0; py < GfxRenderer::HEIGHT; ++py) {
    const uint16_t rowBase =
        static_cast<uint16_t>(((static_cast<uint32_t>(py) * kAdaptiveTileGrid) / GfxRenderer::HEIGHT) *
                              kAdaptiveTileGrid);
    const uint8_t* row = buf.data() + static_cast<size_t>(py) * GfxRenderer::WIDTH_BYTES;
    uint16_t bx = 0;
    for (uint8_t tx = 0; tx < kAdaptiveTileGrid; ++tx) {
      const uint16_t end = xEnd[tx];
      uint16_t h = hashes[rowBase + tx];
      while (bx < end) {
        h = static_cast<uint16_t>((h ^ row[bx++]) * 257u + 13u);
      }
      hashes[rowBase + tx] = h;
    }
  }
  return hashes;
}

uint16_t countChangedTiles(const std::array<uint8_t, GfxRenderer::BUFFER_SIZE>& a,
                           const std::array<uint8_t, GfxRenderer::BUFFER_SIZE>& b) {
  const auto ha = hashTiles(a);
  const auto hb = hashTiles(b);
  uint16_t changed = 0;
  for (uint16_t i = 0; i < kAdaptiveTileCount; ++i) {
    if (ha[i] != hb[i]) ++changed;
  }
  return changed;
}

struct ScenarioResult {
  std::string name;
  double stdFlippedPx = 0;
  double effFlippedPx = 0;
  double effChangedTiles = 0;
  double stdBlackPx = 0;
  double effBlackPx = 0;
  double stdDrawUs = 0;
  double effDrawUs = 0;
  int stdSdOps = 0;
  int effSdOps = 0;
  double minExpectedFlipReductionPct = 50.0;
};

using RenderFn = std::function<void(GfxRenderer&, int state, bool eff)>;

ScenarioResult runScenario(const std::string& name, const int numStates, const int timingIters, const int stdSdOps,
                           const int effSdOps, const double minExpectedReductionPct, const RenderFn& renderFn) {
  ScenarioResult res;
  res.name = name;
  res.stdSdOps = stdSdOps;
  res.effSdOps = effSdOps;
  res.minExpectedFlipReductionPct = minExpectedReductionPct;

  GfxRenderer r;
  std::array<uint8_t, GfxRenderer::BUFFER_SIZE> prev{};

  auto measureMode = [&](const bool eff, double& outFlipped, double& outBlack, double& outUs, double* outTiles) {
    SETTINGS.efficientMode = eff ? 1 : 0;

    // 1. Exact pixel flips across state transitions (0->1, 1->2, ..., N-2->N-1)
    uint64_t flipSum = 0;
    uint64_t blackSum = 0;
    uint64_t tileSum = 0;
    renderFn(r, 0, eff);
    prev = r.fb;
    for (int s = 1; s < numStates; ++s) {
      renderFn(r, s, eff);
      flipSum += countFlippedPixels(prev, r.fb);
      blackSum += countBlackPixels(r.fb);
      if (outTiles) tileSum += countChangedTiles(prev, r.fb);
      prev = r.fb;
    }
    const int transitions = std::max(1, numStates - 1);
    outFlipped = static_cast<double>(flipSum) / transitions;
    outBlack = static_cast<double>(blackSum) / transitions;
    if (outTiles) *outTiles = static_cast<double>(tileSum) / transitions;

    // 2. Host CPU draw time (µs/frame) averaged over timingIters frames
    // Warmup
    for (int i = 0; i < 16; ++i) renderFn(r, i % numStates, eff);
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < timingIters; ++i) {
      renderFn(r, i % numStates, eff);
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double totalUs = std::chrono::duration<double, std::micro>(t1 - t0).count();
    outUs = totalUs / timingIters;
  };

  measureMode(false, res.stdFlippedPx, res.stdBlackPx, res.stdDrawUs, nullptr);
  measureMode(true, res.effFlippedPx, res.effBlackPx, res.effDrawUs, &res.effChangedTiles);
  return res;
}

// ---------------------------------------------------------------------------
// 1. Personal Hub Home (HubHomeUi exact geometry: Hero card + 6 tiles)
// ---------------------------------------------------------------------------
void renderHubHome(GfxRenderer& r, const int selIdx, const bool eff) {
  r.clearScreen(0xFF);
  constexpr int outerX = 34;
  constexpr int contentW = 480 - outerX * 2;  // 412
  // Hero card
  const int heroY = 64;
  const int heroH = 216;
  const bool heroSel = (selIdx == 0);
  if (eff) {
    r.drawRect(outerX, heroY, contentW, heroH, heroSel ? 3 : 1, true);
    if (heroSel) r.fillRect(outerX + 3, heroY + 3, 5, heroH - 6, true);
  } else {
    r.fillRoundedRect(outerX, heroY, contentW, heroH, 14, Color::White);
    r.drawRoundedRect(outerX, heroY, contentW, heroH, heroSel ? 3 : 1, 14, true);
  }
  // Cover thumbnail area (112x168)
  if (eff) {
    r.drawRect(outerX + 16, heroY + 24, 112, 168, 1, true);
  } else {
    r.fillRoundedRect(outerX + 16, heroY + 24, 112, 168, 8, Color::LightGray);
    r.drawRoundedRect(outerX + 16, heroY + 24, 112, 168, 1, 8, true);
  }
  // Hero title & Read badge
  r.drawSyntheticText(outerX + 144, heroY + 36, 16, 12, 18, true);
  const bool tagFg = efficientui::drawSelectableKey(r, outerX + 144, heroY + 150, 92, 32, 8, heroSel, 1, false, eff);
  r.drawSyntheticText(outerX + 156, heroY + 158, 6, 10, 14, tagFg);

  // 2x3 Navigation Tiles (Library, Files, Apps, Sync, Notes, Settings)
  const int gridTop = heroY + heroH + 18;
  constexpr int gap = 14;
  const int tileW = (contentW - gap) / 2;  // 199
  constexpr int tileH = 96;
  for (int i = 0; i < 6; ++i) {
    const int row = i / 2;
    const int col = i % 2;
    const int tx = outerX + col * (tileW + gap);
    const int ty = gridTop + row * (tileH + gap);
    const bool sel = (selIdx == i + 1);
    const bool fg = efficientui::drawSelectableCard(r, tx, ty, tileW, tileH, 14, sel, true, 1, true, eff);
    r.drawRect(tx + 16, ty + 20, 28, 28, 2, fg);
    r.drawSyntheticText(tx + 54, ty + 24, 9, 11, 16, fg);
    r.drawSyntheticText(tx + 54, ty + 52, 11, 8, 12, fg);
  }
}

// ---------------------------------------------------------------------------
// 2 & 3. FreeInkUI Lists (Settings / Library / FileBrowser / Chapters)
//        Compare Lyra/Hub LightPill AND Classic/RoundedRaff InvertFill vs Triangle
// ---------------------------------------------------------------------------
void renderFreeInkList(GfxRenderer& r, const int selIdx, const bool eff, const bool classicInvertFill) {
  r.clearScreen(0xFF);
  constexpr int rowX = 12;
  constexpr int rowW = 456;
  constexpr int rowH = 54;
  constexpr int topY = 72;
  constexpr int visibleRows = 11;
  for (int i = 0; i < visibleRows; ++i) {
    const int y = topY + i * rowH;
    const bool sel = (i == selIdx);
    bool fg = true;
    if (eff) {
      if (sel) {
        // FreeInkUI SelectionStyle::Triangle (12x18 triangle at rowX)
        const int cy = y + rowH / 2;
        r.fillTriangle(rowX, cy - 9, rowX + 12, cy, rowX, cy + 9, true);
      }
      r.drawLine(rowX, y + rowH - 1, rowX + rowW - 1, y + rowH - 1, true);
    } else if (classicInvertFill) {
      if (sel) {
        r.fillRoundedRect(rowX, y + 2, rowW, rowH - 4, 8, Color::Black);
        fg = false;
      }
      r.drawLine(rowX, y + rowH - 1, rowX + rowW - 1, y + rowH - 1, true);
    } else {
      // Lyra / Hub LightPill (LightGray Bayer dither pill)
      if (sel) {
        r.fillRoundedRect(rowX, y + 2, rowW, rowH - 4, 12, Color::LightGray);
      }
      r.drawLine(rowX, y + rowH - 1, rowX + rowW - 1, y + rowH - 1, true);
    }
    r.drawSyntheticText(rowX + 20, y + 17, 18, 11, 16, fg);
    r.drawSyntheticText(rowX + rowW - 84, y + 19, 6, 9, 14, fg);
  }
}

// ---------------------------------------------------------------------------
// 4. Tab Bar Focus & Switch (UiTabListActivity: Library / Settings tabs)
// ---------------------------------------------------------------------------
void renderTabBar(GfxRenderer& r, const int activeTab, const bool eff) {
  r.clearScreen(0xFF);
  constexpr int tabY = 12;
  constexpr int tabH = 48;
  constexpr int tabCount = 3;
  const int tabW = 456 / tabCount;
  if (!eff) {
    // Focused tab band wash in Standard mode
    r.fillRectDither(0, tabY, 480, tabH, Color::LightGray);
  }
  for (int t = 0; t < tabCount; ++t) {
    const int tx = 12 + t * tabW;
    const bool active = (t == activeTab);
    const bool fg = efficientui::drawSelectableTab(r, tx + 4, tabY + 4, tabW - 8, tabH - 8, 8, active, eff);
    r.drawSyntheticText(tx + 28, tabY + 16, 8, 10, 14, fg);
  }
  r.drawLine(0, tabY + tabH, 479, tabY + tabH, true);
}

// ---------------------------------------------------------------------------
// 5. App Drawer (Compact List + Category Tabs)
// ---------------------------------------------------------------------------
void renderAppDrawerCompact(GfxRenderer& r, const int selIdx, const bool eff) {
  r.clearScreen(0xFF);
  constexpr int outerX = 32;
  constexpr int contentW = 480 - outerX * 2;  // 416
  // Category tabs
  constexpr int tabY = 58;
  constexpr int tabH = 30;
  constexpr int tabGap = 6;
  constexpr int tabW = (contentW - tabGap * 4) / 5;
  for (int t = 0; t < 5; ++t) {
    const int tx = outerX + t * (tabW + tabGap);
    const bool fg = efficientui::drawSelectableTab(r, tx, tabY, tabW, tabH, 6, t == 0, eff);
    r.drawSyntheticText(tx + 12, tabY + 8, 4, 9, 12, fg);
  }
  // 10 compact app rows
  constexpr int rowH = 46;
  constexpr int rowGap = 5;
  constexpr int gridTop = tabY + tabH + 10;
  for (int i = 0; i < 10; ++i) {
    const int cy = gridTop + i * (rowH + rowGap);
    const bool sel = (i == selIdx);
    const bool fg = efficientui::drawSelectableCard(r, outerX, cy, contentW, rowH, 8, sel, true, 1, true, eff);
    // 36x36 badge icon
    r.drawRect(outerX + 6, cy + 5, 36, 36, 2, fg);
    r.drawSyntheticText(outerX + 50, cy + 7, 12, 10, 14, fg);
    r.drawSyntheticText(outerX + 50, cy + 25, 16, 8, 11, fg);
  }
}

// ---------------------------------------------------------------------------
// 6. Option Popup (Settings Enum Picker / Confirmation)
// ---------------------------------------------------------------------------
void renderOptionPopup(GfxRenderer& r, const int selIdx, const bool eff) {
  r.clearScreen(0xFF);
  constexpr int boxX = 64;
  constexpr int boxY = 180;
  constexpr int boxW = 352;
  constexpr int boxH = 340;
  efficientui::drawStaticCard(r, boxX, boxY, boxW, boxH, 12, 2, true, eff);
  for (int i = 0; i < 6; ++i) {
    const int ry = boxY + 48 + i * 44;
    const bool sel = (i == selIdx);
    const bool fg = efficientui::drawSelectableKey(r, boxX + 16, ry, boxW - 44, 38, 8, sel, 0, false, eff);
    r.drawSyntheticText(boxX + 30, ry + 11, 14, 10, 14, fg);
  }
  // Scrollbar track
  if (eff) {
    r.drawRect(boxX + boxW - 18, boxY + 48, 8, 256, 1, true);
  } else {
    r.fillRectDither(boxX + boxW - 18, boxY + 48, 8, 256, Color::LightGray);
  }
  r.fillRect(boxX + boxW - 18, boxY + 48, 8, 90, true);
}

// ---------------------------------------------------------------------------
// 7. QWERTY Keyboard (41-key grid, KeyboardEntryActivity)
// ---------------------------------------------------------------------------
void renderKeyboard(GfxRenderer& r, const int selIdx, const bool eff) {
  r.clearScreen(0xFF);
  constexpr int kbX = 4;
  constexpr int kbY = 460;
  constexpr int kbW = 472;
  constexpr int kbH = 260;
  if (!eff) {
    // Touch/default LightGray keyboard panel wash
    r.fillRectDither(kbX, kbY, kbW, kbH, Color::LightGray);
  }
  constexpr int rows = 5;
  constexpr int cols = 10;
  constexpr int gap = 6;
  const int keyW = (kbW - 8 - gap * (cols - 1)) / cols;  // 41
  const int keyH = (kbH - 8 - gap * (rows - 1)) / rows;  // 45
  int idx = 0;
  for (int row = 0; row < rows; ++row) {
    const int rowCols = (row == 4) ? 5 : cols;
    const int rw = (row == 4) ? ((kbW - 8 - gap * 4) / 5) : keyW;
    for (int col = 0; col < rowCols; ++col) {
      const int kx = kbX + 4 + col * (rw + gap);
      const int ky = kbY + 4 + row * (keyH + gap);
      const bool sel = (idx == selIdx);
      const bool fg = efficientui::drawSelectableKey(r, kx, ky, rw, keyH, 3, sel, 1, true, eff);
      r.drawSyntheticText(kx + rw / 2 - 4, ky + keyH / 2 - 7, 1, 9, 14, fg);
      ++idx;
    }
  }
}

// ---------------------------------------------------------------------------
// 8. Calculator 6x4 Keypad (CalculatorActivity)
// ---------------------------------------------------------------------------
void renderCalculator(GfxRenderer& r, const int selIdx, const bool eff) {
  r.clearScreen(0xFF);
  constexpr int outerX = 34;
  constexpr int contentW = 480 - outerX * 2;
  efficientui::drawStaticCard(r, outerX, 56, contentW, 166, 12, 2, true, eff);
  constexpr int gap = 8;
  constexpr int cols = 4;
  constexpr int rows = 6;
  const int keyW = (contentW - gap * (cols - 1)) / cols;  // 97
  constexpr int keyH = 74;
  constexpr int gridTop = 236;
  for (int row = 0; row < rows; ++row) {
    for (int col = 0; col < cols; ++col) {
      const int kx = outerX + col * (keyW + gap);
      const int ky = gridTop + row * (keyH + gap);
      const int idx = row * cols + col;
      const bool sel = (idx == selIdx);
      const bool isEq = (row == 5 && col == 3);
      const bool fg = efficientui::drawSelectableKey(r, kx, ky, keyW, keyH, 10, sel, isEq ? 3 : 1, true, eff);
      r.drawSyntheticText(kx + keyW / 2 - 8, ky + keyH / 2 - 7, 2, 10, 14, fg);
    }
  }
}

// ---------------------------------------------------------------------------
// 9. Neko-Lite Chapter List & Native Cards (Anki / Todo / QR / Z-Machine)
// ---------------------------------------------------------------------------
void renderNekoChapters(GfxRenderer& r, const int selIdx, const bool eff) {
  r.clearScreen(0xFF);
  constexpr int outerX = 28;
  constexpr int contentW = 480 - outerX * 2;  // 424
  constexpr int rowH = 58;
  constexpr int bodyTop = 64;
  for (int i = 0; i < 10; ++i) {
    const int y = bodyTop + i * rowH;
    const bool sel = (i == selIdx);
    const bool fg = efficientui::drawSelectableCard(r, outerX, y, contentW, rowH - 6, 8, sel, false, 1, false, eff);
    if (!sel) {
      r.drawLine(outerX, y + rowH - 4, outerX + contentW, y + rowH - 4, true);
    }
    r.drawSyntheticText(outerX + 12, y + 6, 18, 10, 14, fg);
    r.drawSyntheticText(outerX + 12, y + 32, 12, 8, 11, fg);
  }
}

// ---------------------------------------------------------------------------
// 10. Game Grids (Tic-Tac-Toe 3x3 cells: 120x120 each)
// ---------------------------------------------------------------------------
void renderTicTacToe(GfxRenderer& r, const int selIdx, const bool eff) {
  r.clearScreen(0xFF);
  constexpr int gridSz = 360;
  constexpr int cellSz = 120;
  constexpr int gx = 60;
  constexpr int gy = 140;
  r.drawRect(gx - 4, gy - 4, gridSz + 8, gridSz + 8, 2, true);
  for (int i = 1; i < 3; ++i) {
    r.fillRect(gx + i * cellSz, gy, 3, gridSz, true);
    r.fillRect(gx, gy + i * cellSz, gridSz, 3, true);
  }
  for (int row = 0; row < 3; ++row) {
    for (int col = 0; col < 3; ++col) {
      const int idx = row * 3 + col;
      const int cx = gx + col * cellSz;
      const int cy = gy + row * cellSz;
      const bool sel = (idx == selIdx);
      bool fg = true;
      if (sel) {
        if (eff) {
          r.drawRect(cx + 6, cy + 6, cellSz - 12, cellSz - 12, 4, true);
        } else {
          r.fillRoundedRect(cx + 6, cy + 6, cellSz - 12, cellSz - 12, 8, Color::Black);
          fg = false;
        }
      }
      if (idx % 3 == 0) {
        r.drawLine(cx + 26, cy + 26, cx + cellSz - 26, cy + cellSz - 26, fg);
        r.drawLine(cx + cellSz - 26, cy + 26, cx + 26, cy + cellSz - 26, fg);
      }
    }
  }
}

}  // namespace

int main(int argc, char** argv) {
  bool assertMode = false;
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--assert") == 0) assertMode = true;
  }

  // Unit-check EfficientUi helper return values & semantics first
  {
    GfxRenderer r;
    SETTINGS.efficientMode = 0;
    const bool stdSelCardFg = efficientui::drawSelectableCard(r, 10, 10, 200, 60, 10, true);
    const bool stdUnselCardFg = efficientui::drawSelectableCard(r, 10, 80, 200, 60, 10, false);
    const bool stdSelTabFg = efficientui::drawSelectableTab(r, 10, 150, 100, 32, 6, true);
    const bool stdSelKeyFg = efficientui::drawSelectableKey(r, 10, 200, 60, 40, 6, true);
    SETTINGS.efficientMode = 1;
    const bool effSelCardFg = efficientui::drawSelectableCard(r, 10, 10, 200, 60, 10, true);
    const bool effSelTabFg = efficientui::drawSelectableTab(r, 10, 150, 100, 32, 6, true);
    const bool effSelKeyFg = efficientui::drawSelectableKey(r, 10, 200, 60, 40, 6, true);

    if (stdSelCardFg != false || stdUnselCardFg != true || stdSelTabFg != false || stdSelKeyFg != false ||
        effSelCardFg != true || effSelTabFg != true || effSelKeyFg != true) {
      std::fprintf(stderr, "FAIL: EfficientUi foreground polarity invariant violated!\n");
      return 1;
    }
    if (efficientui::uiRefreshMode(true, false) != HalDisplay::HALF_REFRESH ||
        efficientui::uiRefreshMode(true, true) != HalDisplay::FAST_REFRESH ||
        efficientui::radius(12, false) != 12 || efficientui::radius(12, true) != 0) {
      std::fprintf(stderr, "FAIL: EfficientUi refresh/radius helper invariant violated!\n");
      return 1;
    }
  }

  constexpr int kIters = 800;
  std::vector<ScenarioResult> results;
  results.push_back(runScenario("Hub Home (Hero + 6 Tiles)", 7, kIters, 1, 0, 75.0, renderHubHome));
  results.push_back(runScenario("List: Lyra LightPill vs Tri", 10, kIters, 0, 0, 95.0,
                                [](GfxRenderer& r, int s, bool eff) { renderFreeInkList(r, s, eff, false); }));
  results.push_back(runScenario("List: Classic Invert vs Tri", 10, kIters, 0, 0, 98.0,
                                [](GfxRenderer& r, int s, bool eff) { renderFreeInkList(r, s, eff, true); }));
  results.push_back(runScenario("Tab Bar (3 Tabs + Wash)", 3, kIters, 0, 0, 70.0, renderTabBar));
  results.push_back(runScenario("App Drawer (10 Compact Rows)", 10, kIters, 1, 0, 80.0, renderAppDrawerCompact));
  results.push_back(runScenario("Option Popup (6 Options)", 6, kIters, 0, 0, 80.0, renderOptionPopup));
  results.push_back(runScenario("QWERTY Keyboard (41 Keys)", 12, kIters, 0, 0, 65.0, renderKeyboard));
  results.push_back(runScenario("Calculator Keypad (6x4)", 12, kIters, 0, 0, 75.0, renderCalculator));
  results.push_back(runScenario("Neko-Lite Chapters (10 Rows)", 10, kIters, 10, 0, 82.0, renderNekoChapters));
  results.push_back(runScenario("Tic-Tac-Toe 3x3 Grid", 9, kIters, 0, 0, 65.0, renderTicTacToe));

  std::printf("\n=== CrossDeck Efficient Mode Host Framebuffer Benchmark (480x800 = %d px) ===\n", kTotalPixels);
  std::printf("%-30s | %10s %10s %8s | %9s %9s %7s | %8s | %9s\n", "Scenario", "Std Flip", "Eff Flip", "Ink Cut",
              "Std µs", "Eff µs", "CPU x", "SD Ops", "Eff Tiles");
  std::printf(
      "-------------------------------+--------------------------------+-------------------------------+----------+----------\n");

  bool allPassed = true;
  double sumStdFlip = 0, sumEffFlip = 0;
  double sumStdUs = 0, sumEffUs = 0;

  for (const auto& r : results) {
    const double flipCutPct = (r.stdFlippedPx > 0.0) ? (100.0 * (1.0 - r.effFlippedPx / r.stdFlippedPx)) : 0.0;
    const double cpuSpeedup = (r.effDrawUs > 0.0) ? (r.stdDrawUs / r.effDrawUs) : 1.0;
    sumStdFlip += r.stdFlippedPx;
    sumEffFlip += r.effFlippedPx;
    sumStdUs += r.stdDrawUs;
    sumEffUs += r.effDrawUs;

    char sdBuf[16];
    if (r.stdSdOps > 0) {
      std::snprintf(sdBuf, sizeof(sdBuf), "%d -> %d", r.stdSdOps, r.effSdOps);
    } else {
      std::snprintf(sdBuf, sizeof(sdBuf), "-");
    }

    const char* lutTag = (r.effChangedTiles < kAdaptiveUltraMaxTiles) ? "ULTRA" : "FAST";
    std::printf("%-30s | %7.0f px %7.0f px %6.1f%% | %6.1f µs %6.1f µs %5.2fx | %8s | %4.1f %s\n", r.name.c_str(),
                r.stdFlippedPx, r.effFlippedPx, flipCutPct, r.stdDrawUs, r.effDrawUs, cpuSpeedup, sdBuf,
                r.effChangedTiles, lutTag);

    if (assertMode && flipCutPct < r.minExpectedFlipReductionPct) {
      std::fprintf(stderr, "FAIL: %s achieved %.1f%% pixel-flip reduction (expected >= %.1f%%)\n", r.name.c_str(),
                   flipCutPct, r.minExpectedFlipReductionPct);
      allPassed = false;
    }
    if (assertMode && r.effChangedTiles >= kAdaptiveUltraMaxTiles) {
      std::fprintf(stderr, "FAIL: %s changed %.1f/256 tiles in Efficient Mode (should stay < %u for ULTRA LUT)\n",
                   r.name.c_str(), r.effChangedTiles, static_cast<unsigned>(kAdaptiveUltraMaxTiles));
      allPassed = false;
    }
  }

  // Verify full screen transition (Hub Home -> Settings List) triggers clean FAST waveform (>= 48 tiles)
  {
    GfxRenderer r1, r2;
    renderHubHome(r1, 0, true);
    renderFreeInkList(r2, 0, true, false);
    const uint16_t transitionTiles = countChangedTiles(r1.fb, r2.fb);
    std::printf(
        "-------------------------------+--------------------------------+-------------------------------+----------+----------\n");
    std::printf("Screen Transition (Home->List): %u/256 tiles changed -> %s (threshold=%u)\n",
                static_cast<unsigned>(transitionTiles),
                (transitionTiles >= kAdaptiveUltraMaxTiles) ? "CLEAN FAST" : "ULTRA",
                static_cast<unsigned>(kAdaptiveUltraMaxTiles));
    if (assertMode && transitionTiles < kAdaptiveUltraMaxTiles) {
      std::fprintf(stderr, "FAIL: Screen transition changed only %u tiles (expected >= %u for clean FAST)\n",
                   static_cast<unsigned>(transitionTiles), static_cast<unsigned>(kAdaptiveUltraMaxTiles));
      allPassed = false;
    }
  }

  const double avgFlipCut = 100.0 * (1.0 - sumEffFlip / sumStdFlip);
  const double avgCpuSpeedup = sumStdUs / sumEffUs;
  std::printf(
      "-------------------------------+--------------------------------+-------------------------------+----------+----------\n");
  std::printf("%-30s | %7.0f px %7.0f px %6.1f%% | %6.1f µs %6.1f µs %5.2fx |\n\n", "AVERAGE ACROSS 10 SCREENS",
              sumStdFlip / results.size(), sumEffFlip / results.size(), avgFlipCut, sumStdUs / results.size(),
              sumEffUs / results.size(), avgCpuSpeedup);

  if (assertMode && !allPassed) return 1;
  return 0;
}
