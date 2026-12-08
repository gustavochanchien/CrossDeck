#pragma once

#include <array>
#include <string>
#include <vector>

#include "RecentBooksStore.h"
#include "components/themes/BaseTheme.h"

class GfxRenderer;

class HubHomeUi final {
 public:
  static constexpr int TILE_COUNT = 6;
  static constexpr int GRID_COLS = 3;
  static constexpr int GRID_ROWS = 2;
  static constexpr int TOTAL_ITEMS = 1 + TILE_COUNT;  // 0 = Hero book card, 1..6 = tiles

  enum class TileAction : uint8_t {
    Library = 0,
    Files = 1,
    Hotspot = 2,
    Saved = 3,
    Stats = 4,
    Settings = 5,
  };

  struct TileSpec {
    const char* title;
    const char* subtitle;
    TileAction action;
  };

  struct State {
    const std::vector<RecentBook>* recentBooks = nullptr;
    int bookIndex = 0;
    int selectorIndex = 0;
    float bookProgressPercent = -1.0f;
    bool hasPlugins = false;
    bool statsEnabled = true;
  };

  explicit HubHomeUi(GfxRenderer& renderer) : renderer(renderer) {}

  void render(const State& state);
  int hitTest(int x, int y) const;
  TileAction tileActionAt(int tileIndex, bool statsEnabled, bool hasPlugins) const;
  int heroCoverHeight() const { return lastHeroCoverHeight; }
  Rect itemRect(int selectorIndex) const {
    if (selectorIndex <= 0) return heroRect;
    if (selectorIndex <= TILE_COUNT) return tileRects[selectorIndex - 1];
    return Rect(0, 0, 0, 0);
  }

 private:
  GfxRenderer& renderer;
  Rect heroRect{0, 0, 0, 0};
  std::array<Rect, TILE_COUNT> tileRects;
  int lastHeroCoverHeight = 180;

  void computeLayout();
  void drawHeroCard(const State& state, bool selected);
  void drawTile(int tileIndex, const TileSpec& spec, bool selected);
};
