#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "RecentBooksStore.h"
#include "components/themes/BaseTheme.h"
#include "util/AnkiStore.h"
#include "util/WeatherStore.h"

class GfxRenderer;

class HubHomeUi final {
 public:
  static constexpr int TILE_COUNT = 6;
  static constexpr int GRID_COLS = 3;
  static constexpr int GRID_ROWS = 2;
  static constexpr int TOTAL_ITEMS = 1 + TILE_COUNT;  // 0 = Hero book card, 1..6 = tiles

  enum class TileAction : uint8_t {
    Library = 0,
    Apps = 1,
    FileTransfer = 2,
    Files = 3,
    Anki = 4,
    Settings = 5,
  };

  struct TileSpec {
    const char* title;
    std::string subtitle;
    TileAction action;
  };

  struct State {
    const std::vector<RecentBook>* recentBooks = nullptr;
    int bookIndex = 0;
    int selectorIndex = 0;
    float bookProgressPercent = -1.0f;
    const char* chapterTitle = nullptr;
    anki::Summary ankiSummary;
    uint16_t enabledAppCount = 1;
    uint16_t openTodoCount = 0;
    bool weatherEnabled = false;
    weather::ResolvedWeather weather;
    uint64_t sdTotalBytes = 0;
    uint64_t sdUsedBytes = 0;
  };

  explicit HubHomeUi(GfxRenderer& renderer) : renderer(renderer) { computeLayout(); }

  void computeLayout();
  void render(const State& state);
  void invalidateCoverCache();
  int hitTest(int x, int y) const;
  TileAction tileActionAt(int tileIndex) const;
  int heroCoverHeight() const { return lastHeroCoverHeight; }
  Rect itemRect(int selectorIndex) const {
    if (selectorIndex <= 0) return heroRect;
    if (selectorIndex <= TILE_COUNT) return tileRects[selectorIndex - 1];
    return Rect(0, 0, 0, 0);
  }

 private:
  GfxRenderer& renderer;
  Rect glanceRect{0, 0, 0, 0};
  Rect heroRect{0, 0, 0, 0};
  std::array<Rect, TILE_COUNT> tileRects;
  int lastHeroCoverHeight = 180;

  // Efficient Mode RAM snapshot of the hero cover region (~2-3 KB) to avoid
  // reopening, parsing, and rescaling the BMP from SD on every tile cursor step.
  std::unique_ptr<uint8_t[]> cachedCoverBuf;
  size_t cachedCoverSize = 0;
  std::string cachedCoverPath;
  Rect cachedCoverRect{0, 0, 0, 0};
  int cachedCoverOrientation = -1;
  bool cachedCoverInverted = false;
  bool cachedCoverValid = false;
  bool cachedCoverHasImage = false;

  void drawGlanceStrip(const State& state);
  void drawHeroCard(const State& state, bool selected);
  void drawTile(int tileIndex, const TileSpec& spec, bool selected);
};
