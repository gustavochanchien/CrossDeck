#include "HubHomeUi.h"

#include <Bitmap.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include "components/UITheme.h"
#include "components/UiAppHelpers.h"
#include "components/icons/readingStatsIcons.h"
#include "fontIds.h"

namespace {
constexpr int OUTER_MARGIN_X = 16;
constexpr int SECTION_GAP = 14;
constexpr int TILE_GAP = 12;
constexpr int HERO_RADIUS = 12;
constexpr int TILE_RADIUS = 10;

bool containsPoint(const Rect& r, const int x, const int y) {
  return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}

const freeink::Icon& iconForTileAction(const HubHomeUi::TileAction action) {
  switch (action) {
    case HubHomeUi::TileAction::Library:
      return icon_landmark_32;
    case HubHomeUi::TileAction::Files:
      return icon_folder_32;
    case HubHomeUi::TileAction::Hotspot:
      return icon_radio_tower_32;
    case HubHomeUi::TileAction::Saved:
      return icon_book_marked_32;
    case HubHomeUi::TileAction::Stats:
      return icon_reading_stats_32;
    case HubHomeUi::TileAction::Settings:
    default:
      return icon_lyra_settings_32;
  }
}
}  // namespace

HubHomeUi::TileAction HubHomeUi::tileActionAt(const int tileIndex, const bool /*statsEnabled*/,
                                              const bool /*hasPlugins*/) const {
  switch (tileIndex) {
    case 0:
      return TileAction::Library;
    case 1:
      return TileAction::Files;
    case 2:
      return TileAction::Hotspot;
    case 3:
      return TileAction::Saved;
    case 4:
      return TileAction::Stats;
    case 5:
    default:
      return TileAction::Settings;
  }
}

void HubHomeUi::computeLayout() {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int headerBottom = UITheme::getHeaderRect(renderer, metrics.homeTopPadding).y + metrics.homeTopPadding;

  const int contentX = safe.x + OUTER_MARGIN_X;
  const int contentW = std::max(120, safe.width - OUTER_MARGIN_X * 2);
  const int contentTop = std::max(safe.y, headerBottom + 8);
  const int contentBottom = safe.y + safe.height - 10;
  const int contentH = std::max(160, contentBottom - contentTop);

  const int heroH = std::clamp((contentH * 43) / 100, 150, 290);
  heroRect = Rect{contentX, contentTop, contentW, heroH};
  lastHeroCoverHeight = std::max(80, heroH - 28);

  const int gridTop = heroRect.y + heroRect.height + SECTION_GAP;
  const int gridH = std::max(100, contentBottom - gridTop);
  const int tileW = (contentW - TILE_GAP * (GRID_COLS - 1)) / GRID_COLS;
  const int tileH = (gridH - TILE_GAP * (GRID_ROWS - 1)) / GRID_ROWS;

  for (int row = 0; row < GRID_ROWS; ++row) {
    for (int col = 0; col < GRID_COLS; ++col) {
      const int idx = row * GRID_COLS + col;
      const int x = contentX + col * (tileW + TILE_GAP);
      const int y = gridTop + row * (tileH + TILE_GAP);
      const int w = (col == GRID_COLS - 1) ? (contentX + contentW - x) : tileW;
      const int h = (row == GRID_ROWS - 1) ? (gridTop + gridH - y) : tileH;
      tileRects[idx] = Rect{x, y, w, h};
    }
  }
}

void HubHomeUi::drawHeroCard(const State& state, const bool selected) {
  renderer.fillRoundedRect(heroRect.x, heroRect.y, heroRect.width, heroRect.height, HERO_RADIUS, Color::White);
  renderer.drawRoundedRect(heroRect.x, heroRect.y, heroRect.width, heroRect.height, selected ? 3 : 1, HERO_RADIUS,
                           true);

  const int pad = 14;
  const int innerX = heroRect.x + pad;
  const int innerY = heroRect.y + pad;
  const int innerW = heroRect.width - pad * 2;
  const int innerH = heroRect.height - pad * 2;

  const bool hasBooks = state.recentBooks != nullptr && !state.recentBooks->empty();
  const int bookCount = hasBooks ? static_cast<int>(state.recentBooks->size()) : 0;
  const int bookIdx = hasBooks ? std::clamp(state.bookIndex, 0, bookCount - 1) : 0;

  // Cover slot (2:3 aspect on the left of the hero card)
  const int coverH = std::max(80, innerH);
  const int coverW = std::min((innerW * 36) / 100, (coverH * 2) / 3);
  const Rect coverRect{innerX, innerY + (innerH - coverH) / 2, coverW, coverH};

  bool coverDrawn = false;
  if (hasBooks) {
    const RecentBook& book = (*state.recentBooks)[bookIdx];
    const std::string thumbPath = UITheme::getCoverThumbPath(book.coverBmpPath, coverRect.width, coverRect.height);
    if (!thumbPath.empty() && Storage.exists(thumbPath.c_str())) {
      FsFile file;
      if (Storage.openFileForRead("HUB", thumbPath.c_str(), file)) {
        Bitmap bitmap(file);
        if (bitmap.parseHeaders() == BmpReaderError::Ok) {
          const int bw = bitmap.getWidth();
          const int bh = bitmap.getHeight();
          if (bw > 0 && bh > 0) {
            const float scale = std::min(static_cast<float>(coverRect.width) / static_cast<float>(bw),
                                         static_cast<float>(coverRect.height) / static_cast<float>(bh));
            const int drawW = std::max(1, static_cast<int>(std::lround(bw * scale)));
            const int drawH = std::max(1, static_cast<int>(std::lround(bh * scale)));
            const int drawX = coverRect.x + (coverRect.width - drawW) / 2;
            const int drawY = coverRect.y + (coverRect.height - drawH) / 2;
            renderer.drawBitmap(bitmap, drawX, drawY, drawW, drawH);
            renderer.preserveImagePolarity(drawX, drawY, drawW, drawH);
            renderer.drawRect(drawX, drawY, drawW, drawH, true);
            coverDrawn = true;
          }
        }
        file.close();
      }
    }
  }

  if (!coverDrawn) {
    renderer.fillRoundedRect(coverRect.x, coverRect.y, coverRect.width, coverRect.height, 6, Color::LightGray);
    renderer.drawRoundedRect(coverRect.x, coverRect.y, coverRect.width, coverRect.height, 1, 6, true);
    drawLucideIcon(renderer, icon_book_open_32, coverRect.x + (coverRect.width - 32) / 2,
                   coverRect.y + (coverRect.height - 32) / 2, true);
  }

  // Metadata + progress on the right side of the hero card
  const int textX = coverRect.x + coverRect.width + 16;
  const int textW = std::max(60, innerX + innerW - textX);
  int curY = innerY + 2;

  const int smallLineH = renderer.getLineHeight(SMALL_FONT_ID);
  const int titleFontId = renderer.filenameFontId(UI_12_FONT_ID);
  const int authorFontId = renderer.filenameFontId(UI_10_FONT_ID);
  const int titleLineH = renderer.getLineHeight(titleFontId);
  const int authorLineH = renderer.getLineHeight(authorFontId);

  // Top badge row ("CONTINUE READING" / selected "READ" pill / "< 1/3 >")
  const char* eyebrow = hasBooks ? tr(STR_CONTINUE_READING) : tr(STR_NO_OPEN_BOOK);
  std::string rightTag;
  if (hasBooks && bookCount > 1) {
    char buf[20];
    std::snprintf(buf, sizeof(buf), "< %d/%d >", bookIdx + 1, bookCount);
    rightTag = buf;
  } else if (selected && hasBooks) {
    rightTag = tr(STR_READ);
  }

  int rightTagW = 0;
  if (!rightTag.empty()) {
    rightTagW = renderer.getTextWidth(SMALL_FONT_ID, rightTag.c_str()) + 12;
    const int pillX = textX + textW - rightTagW;
    if (selected) {
      renderer.fillRoundedRect(pillX, curY - 1, rightTagW, smallLineH + 4, 6, Color::Black);
      renderer.drawText(SMALL_FONT_ID, pillX + 6, curY + 1, rightTag.c_str(), false);
    } else {
      renderer.drawText(SMALL_FONT_ID, pillX + 6, curY + 1, rightTag.c_str(), true);
    }
  }

  const int eyebrowMaxW = std::max(40, textW - rightTagW - 6);
  const std::string clippedEyebrow = renderer.truncatedText(SMALL_FONT_ID, eyebrow, eyebrowMaxW);
  renderer.drawText(SMALL_FONT_ID, textX, curY + 1, clippedEyebrow.c_str(), true);
  curY += smallLineH + 10;

  if (hasBooks) {
    const RecentBook& book = (*state.recentBooks)[bookIdx];
    const auto lines = renderer.wrappedText(titleFontId, book.title.c_str(), textW, 3, EpdFontFamily::BOLD);
    for (const auto& line : lines) {
      if (curY + titleLineH > innerY + innerH - 36) break;
      renderer.drawText(titleFontId, textX, curY, line.c_str(), true, EpdFontFamily::BOLD);
      curY += titleLineH + 2;
    }

    if (!book.author.empty() && curY + authorLineH <= innerY + innerH - 28) {
      curY += 4;
      const std::string author = renderer.truncatedText(authorFontId, book.author.c_str(), textW);
      renderer.drawText(authorFontId, textX, curY, author.c_str(), true);
    }

    // Bottom progress bar inside hero card
    const int barH = 10;
    const int barY = innerY + innerH - barH - 2;
    const float pct = std::clamp(state.bookProgressPercent, 0.0f, 100.0f);
    if (state.bookProgressPercent >= 0.0f) {
      char pctBuf[16];
      std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", static_cast<int>(std::lround(pct)));
      const int pctW = renderer.getTextWidth(SMALL_FONT_ID, pctBuf);
      const int barW = std::max(40, textW - pctW - 10);
      renderer.drawRoundedRect(textX, barY, barW, barH, 1, 4, true);
      const int fillW = static_cast<int>(std::lround((barW - 4) * (pct / 100.0f)));
      if (fillW > 0) {
        renderer.fillRoundedRect(textX + 2, barY + 2, fillW, barH - 4, 2, Color::Black);
      }
      renderer.drawText(SMALL_FONT_ID, textX + barW + 8, barY - (smallLineH - barH) / 2, pctBuf, true);
    }
  } else {
    const auto hintLines =
        renderer.wrappedText(UI_10_FONT_ID, "Open Files or tap Hotspot to send books.", textW, 3);
    for (const auto& line : hintLines) {
      if (curY + authorLineH > innerY + innerH) break;
      renderer.drawText(UI_10_FONT_ID, textX, curY, line.c_str(), true);
      curY += authorLineH + 2;
    }
  }
}

void HubHomeUi::drawTile(const int tileIndex, const TileSpec& spec, const bool selected) {
  const Rect& r = tileRects[tileIndex];
  renderer.fillRoundedRect(r.x, r.y, r.width, r.height, TILE_RADIUS, selected ? Color::Black : Color::White);
  if (!selected) {
    renderer.drawRoundedRect(r.x, r.y, r.width, r.height, 1, TILE_RADIUS, true);
  }

  const bool fgBlack = !selected;
  const int titleH = renderer.getLineHeight(UI_10_FONT_ID);
  const int subH = renderer.getLineHeight(SMALL_FONT_ID);
  const bool showSub = spec.subtitle != nullptr && spec.subtitle[0] != '\0' && r.height >= 96;
  const int iconSize = 32;
  const int gap1 = 10;
  const int gap2 = showSub ? 4 : 0;
  const int totalContentH = iconSize + gap1 + titleH + (showSub ? (gap2 + subH) : 0);

  int curY = r.y + std::max(8, (r.height - totalContentH) / 2);
  const freeink::Icon& icon = iconForTileAction(spec.action);
  drawLucideIcon(renderer, icon, r.x + (r.width - iconSize) / 2, curY, fgBlack);
  curY += iconSize + gap1;

  const int maxTextW = std::max(24, r.width - 12);
  const std::string title = renderer.truncatedText(UI_10_FONT_ID, spec.title, maxTextW, EpdFontFamily::BOLD);
  const int titleW = renderer.getTextWidth(UI_10_FONT_ID, title.c_str(), EpdFontFamily::BOLD);
  renderer.drawText(UI_10_FONT_ID, r.x + (r.width - titleW) / 2, curY, title.c_str(), fgBlack, EpdFontFamily::BOLD);
  curY += titleH + gap2;

  if (showSub) {
    const std::string sub = renderer.truncatedText(SMALL_FONT_ID, spec.subtitle, maxTextW);
    const int subW = renderer.getTextWidth(SMALL_FONT_ID, sub.c_str());
    renderer.drawText(SMALL_FONT_ID, r.x + (r.width - subW) / 2, curY, sub.c_str(), fgBlack);
  }
}

void HubHomeUi::render(const State& state) {
  computeLayout();

  const auto& metrics = UITheme::getInstance().getMetrics();
  GUI.drawHeader(renderer, UITheme::getHeaderRect(renderer, metrics.homeTopPadding), nullptr);

  drawHeroCard(state, state.selectorIndex == 0);

  const std::array<TileSpec, TILE_COUNT> tiles = {{
      {tr(STR_LIBRARY), "Books", TileAction::Library},
      {tr(STR_BROWSE_FILES), "SD Card", TileAction::Files},
      {tr(STR_HUB_HOTSPOT), "Wi-Fi AP", TileAction::Hotspot},
      {tr(STR_BOOKMARKS), "Saved", TileAction::Saved},
      {tr(STR_READING_STATS), "Activity", TileAction::Stats},
      {tr(STR_SETTINGS_TITLE), "Device", TileAction::Settings},
  }};

  for (int i = 0; i < TILE_COUNT; ++i) {
    drawTile(i, tiles[i], state.selectorIndex == (1 + i));
  }
}

int HubHomeUi::hitTest(const int x, const int y) const {
  if (containsPoint(heroRect, x, y)) return 0;
  for (int i = 0; i < TILE_COUNT; ++i) {
    if (containsPoint(tileRects[i], x, y)) return 1 + i;
  }
  return -1;
}
