#include "HubHomeUi.h"

#include <Bitmap.h>
#include <FreeInkUIGfxRenderer.h>
#include <FreeInkUIIcon.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalDisplay.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Memory.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <string>

#include "components/AppsGlyph.h"
#include "components/UITheme.h"
#include "components/UiAppHelpers.h"
#include "components/icons/listIcons.h"
#include "fontIds.h"
#include "util/EfficientUi.h"

namespace {
constexpr int OUTER_MARGIN_X = 16;
constexpr int GLANCE_H = 34;
constexpr int SECTION_GAP = 12;
constexpr int TILE_GAP = 12;
constexpr int HERO_RADIUS = 12;
constexpr int TILE_RADIUS = 10;

bool containsPoint(const Rect& r, const int x, const int y) {
  return x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height;
}

void drawFreeInkIcon(GfxRenderer& renderer, const freeink::Icon& icon, const int x, const int y, const bool fgBlack) {
  const auto bmp = freeink::ui::bitmapFromIcon(icon);
  if (!bmp.data) return;
  const int w = bmp.width;
  const int h = bmp.height;
  const int stride = (w + 7) / 8;
  for (int row = 0; row < h; ++row) {
    const uint8_t* rowPtr = bmp.data + row * stride;
    for (int col = 0; col < w; ++col) {
      // freeink::Icon uses Mask1 polarity (bit 0 = ink, bit 1 = transparent).
      if ((rowPtr[col >> 3] & (0x80u >> (col & 7))) == 0) {
        renderer.drawPixel(x + col, y + row, fgBlack);
      }
    }
  }
}

void drawAnkiIcon(GfxRenderer& renderer, const int x, const int y, const bool fgBlack) {
  // Stacked flashcards glyph
  renderer.drawRoundedRect(x + 7, y + 4, 21, 16, 2, 3, fgBlack);
  renderer.fillRoundedRect(x + 4, y + 10, 21, 17, 3, fgBlack ? Color::White : Color::Black);
  renderer.drawRoundedRect(x + 4, y + 10, 21, 17, 2, 3, fgBlack);
  renderer.drawLine(x + 9, y + 16, x + 20, y + 16, 2, fgBlack);
  renderer.drawLine(x + 9, y + 21, x + 17, y + 21, 2, fgBlack);
}

void drawSettingsIcon(GfxRenderer& renderer, const int x, const int y, const bool fgBlack) {
  // Crisp mechanical sliders / settings glyph
  const Color c = fgBlack ? Color::Black : Color::White;
  renderer.drawLine(x + 4, y + 8, x + 28, y + 8, 2, fgBlack);
  renderer.fillRoundedRect(x + 9, y + 5, 6, 7, 2, c);
  renderer.drawLine(x + 4, y + 16, x + 28, y + 16, 2, fgBlack);
  renderer.fillRoundedRect(x + 18, y + 13, 6, 7, 2, c);
  renderer.drawLine(x + 4, y + 24, x + 28, y + 24, 2, fgBlack);
  renderer.fillRoundedRect(x + 12, y + 21, 6, 7, 2, c);
}

const freeink::Icon* iconForTileAction(const HubHomeUi::TileAction action) {
  switch (action) {
    case HubHomeUi::TileAction::Library:
      return &icon_library_32;
    case HubHomeUi::TileAction::Files:
      return &icon_folder_32;
    case HubHomeUi::TileAction::FileTransfer:
      return &icon_upload_32;
    default:
      return nullptr;
  }
}

void formatGb(const uint64_t bytes, char* buf, const size_t len) {
  const double gb = static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0);
  if (gb >= 10.0) {
    std::snprintf(buf, len, "%.0f GB", gb);
  } else if (gb >= 1.0) {
    std::snprintf(buf, len, "%.1f GB", gb);
  } else {
    const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
    std::snprintf(buf, len, "%.0f MB", mb);
  }
}

bool formatActivityGlance(const HubHomeUi::State& state, char* buf, const size_t len) {
  const unsigned ready = static_cast<unsigned>(state.ankiSummary.totalDue + state.ankiSummary.totalNew);
  if (ready > 0 && state.openTodoCount > 0) {
    std::snprintf(buf, len, tr(STR_HUB_GLANCE_CARDS_TASKS_FORMAT), ready, static_cast<unsigned>(state.openTodoCount));
    return true;
  }
  if (ready > 0) {
    std::snprintf(buf, len, tr(STR_HUB_GLANCE_ANKI_DUE_FORMAT), ready);
    return true;
  }
  if (state.openTodoCount > 0) {
    std::snprintf(buf, len, tr(STR_HUB_GLANCE_OPEN_TASKS_FORMAT), static_cast<unsigned>(state.openTodoCount));
    return true;
  }
  if (state.ankiSummary.streakDays > 0) {
    std::snprintf(buf, len, tr(STR_HUB_GLANCE_ANKI_STREAK_FORMAT),
                  static_cast<unsigned>(state.ankiSummary.streakDays));
    return true;
  }
  buf[0] = '\0';
  return false;
}
}  // namespace

HubHomeUi::TileAction HubHomeUi::tileActionAt(const int tileIndex) const {
  switch (tileIndex) {
    case 0:
      return TileAction::Library;
    case 1:
      return TileAction::Apps;
    case 2:
      return TileAction::FileTransfer;
    case 3:
      return TileAction::Files;
    case 4:
      return TileAction::Anki;
    case 5:
    default:
      return TileAction::Settings;
  }
}

void HubHomeUi::computeLayout() {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const Rect headerRect = UITheme::getInstance().getHeaderRect(renderer, true, false);
  const int headerBottom = headerRect.y + headerRect.height;

  const int contentX = safe.x + OUTER_MARGIN_X;
  const int contentW = std::max(120, safe.width - OUTER_MARGIN_X * 2);
  const int contentTop = std::max(safe.y, headerBottom + 4);
  const int contentBottom = safe.y + safe.height - 10;

  glanceRect = Rect{contentX, contentTop, contentW, GLANCE_H};

  const int heroTop = glanceRect.y + glanceRect.height + 10;
  const int remH = std::max(180, contentBottom - heroTop);
  const int heroH = std::clamp((remH * 40) / 100, 150, 255);
  heroRect = Rect{contentX, heroTop, contentW, heroH};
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
  (void)metrics;
}

void HubHomeUi::invalidateCoverCache() {
  cachedCoverValid = false;
  cachedCoverHasImage = false;
  cachedCoverPath.clear();
}

void HubHomeUi::drawGlanceStrip(const State& state) {
  efficientui::drawStaticCard(renderer, glanceRect.x, glanceRect.y, glanceRect.width, glanceRect.height, 8, 1,
                              /*fillWhite=*/true);

  const int textH = renderer.getLineHeight(SMALL_FONT_ID);
  const int textY = glanceRect.y + (glanceRect.height - textH) / 2;
  const unsigned ready = static_cast<unsigned>(state.ankiSummary.totalDue + state.ankiSummary.totalNew);

  char leftBuf[64] = {0};
  char rightBuf[48] = {0};
  int leftPad = 12;
  int leftX = glanceRect.x + leftPad;

  if (!state.weatherEnabled) {
    struct tm localTm = {};
    const bool hasDate = halClock.isAvailable() && halClock.localTime(localTm) && (localTm.tm_year + 1900) >= 2024 &&
                         std::strftime(leftBuf, sizeof(leftBuf), "%a, %b %d", &localTm) > 0;
    if (hasDate) {
      formatActivityGlance(state, rightBuf, sizeof(rightBuf));
    } else if (ready > 0 && state.openTodoCount > 0) {
      std::snprintf(leftBuf, sizeof(leftBuf), tr(STR_HUB_GLANCE_ANKI_DUE_FORMAT), ready);
      std::snprintf(rightBuf, sizeof(rightBuf), tr(STR_HUB_GLANCE_OPEN_TASKS_FORMAT),
                    static_cast<unsigned>(state.openTodoCount));
    } else if (!formatActivityGlance(state, leftBuf, sizeof(leftBuf))) {
      std::snprintf(leftBuf, sizeof(leftBuf), "%s", tr(STR_HUB_PERSONAL_HUB));
    }
  } else {
    if (!formatActivityGlance(state, rightBuf, sizeof(rightBuf))) {
      std::snprintf(rightBuf, sizeof(rightBuf), "CrossDeck");
    }

    // Left side: weather icon + temp/condition (or connect prompt)
    leftPad = 10;
    leftX = glanceRect.x + leftPad;
    const auto& w = state.weather;
    if (w.freshness == weather::Freshness::LiveToday || w.freshness == weather::Freshness::CachedDay) {
      const int iconS = 20;
      weather::drawIcon(renderer, leftX, glanceRect.y + (glanceRect.height - iconS) / 2, iconS, w.code, false);
      leftX += iconS + 6;
      const char unitCh = w.useCelsius ? 'C' : 'F';
      if (w.freshness == weather::Freshness::LiveToday) {
        if (w.aqi >= 0 && w.uvMax >= 0) {
          std::snprintf(leftBuf, sizeof(leftBuf), "%d°%c %s  AQI:%d UV:%d", static_cast<int>(w.displayTemp), unitCh,
                        weather::shortCodeLabel(w.code), static_cast<int>(w.aqi), static_cast<int>(w.uvMax));
        } else if (w.aqi >= 0) {
          std::snprintf(leftBuf, sizeof(leftBuf), "%d°%c %s  AQI:%d", static_cast<int>(w.displayTemp), unitCh,
                        weather::shortCodeLabel(w.code), static_cast<int>(w.aqi));
        } else if (w.uvMax >= 0) {
          std::snprintf(leftBuf, sizeof(leftBuf), "%d°%c %s  H:%d L:%d UV:%d", static_cast<int>(w.displayTemp), unitCh,
                        weather::shortCodeLabel(w.code), static_cast<int>(w.tempHi), static_cast<int>(w.tempLo),
                        static_cast<int>(w.uvMax));
        } else {
          std::snprintf(leftBuf, sizeof(leftBuf), "%d°%c %s  H:%d L:%d", static_cast<int>(w.displayTemp), unitCh,
                        weather::codeLabel(w.code), static_cast<int>(w.tempHi), static_cast<int>(w.tempLo));
        }
      } else {
        std::snprintf(leftBuf, sizeof(leftBuf), "%d/%d°%c %s (%ud)", static_cast<int>(w.tempHi),
                      static_cast<int>(w.tempLo), unitCh, weather::codeLabel(w.code),
                      static_cast<unsigned>(w.cacheAgeDays));
      }
    } else if (w.freshness == weather::Freshness::Expired) {
      std::snprintf(leftBuf, sizeof(leftBuf), "Weather expired - Sync App/Wi-Fi");
    } else {
      std::snprintf(leftBuf, sizeof(leftBuf), "Weather: Connect App or Wi-Fi");
    }
  }

  int rightW = 0;
  if (rightBuf[0] != '\0') {
    rightW = renderer.getTextWidth(SMALL_FONT_ID, rightBuf);
    renderer.drawText(SMALL_FONT_ID, glanceRect.x + glanceRect.width - 12 - rightW, textY, rightBuf, true);
  }

  const int maxLeftW = std::max(60, glanceRect.width - rightW - (rightW > 0 ? 34 : 24));
  const int availLeftW = std::max(40, maxLeftW - (leftX - glanceRect.x - leftPad));
  const std::string clippedLeft = renderer.truncatedText(SMALL_FONT_ID, leftBuf, availLeftW);
  renderer.drawText(SMALL_FONT_ID, leftX, textY, clippedLeft.c_str(), true);
}

void HubHomeUi::drawHeroCard(const State& state, const bool selected) {
  const bool eff = efficientui::enabled();
  efficientui::drawStaticCard(renderer, heroRect.x, heroRect.y, heroRect.width, heroRect.height, HERO_RADIUS,
                              selected ? 3 : 1, /*fillWhite=*/true, eff);
  if (eff && selected && heroRect.width > 12 && heroRect.height > 12) {
    renderer.fillRect(heroRect.x + 3, heroRect.y + 3, 5, heroRect.height - 6, true);
  }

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
  const int coverW = std::min((innerW * 34) / 100, (coverH * 2) / 3);
  const Rect coverRect{innerX, innerY + (innerH - coverH) / 2, coverW, coverH};

  bool coverDrawn = false;
  if (hasBooks) {
    const RecentBook& book = (*state.recentBooks)[bookIdx];
    const std::string thumbPath = UITheme::getCoverThumbPath(book.coverBmpPath, coverRect.height);
    const int curOrient = static_cast<int>(renderer.getOrientation());
    const bool curInv = display.isInverted();
    const bool cacheMatch = eff && cachedCoverValid && cachedCoverPath == thumbPath &&
                            cachedCoverRect.x == coverRect.x && cachedCoverRect.y == coverRect.y &&
                            cachedCoverRect.width == coverRect.width && cachedCoverRect.height == coverRect.height &&
                            cachedCoverOrientation == curOrient && cachedCoverInverted == curInv;

    if (cacheMatch) {
      if (cachedCoverHasImage && cachedCoverBuf && cachedCoverSize > 0) {
        coverDrawn = renderer.copyBufferToRegion(coverRect.x, coverRect.y, coverRect.width, coverRect.height,
                                                 cachedCoverBuf.get(), cachedCoverSize);
      }
    } else if (!thumbPath.empty() && Storage.exists(thumbPath.c_str())) {
      HalFile file;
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
      if (eff) {
        cachedCoverPath = thumbPath;
        cachedCoverRect = coverRect;
        cachedCoverOrientation = curOrient;
        cachedCoverInverted = curInv;
        cachedCoverHasImage = false;
        cachedCoverValid = true;
        if (coverDrawn) {
          const size_t needed =
              renderer.getRegionByteSize(coverRect.x, coverRect.y, coverRect.width, coverRect.height);
          if (needed > 0) {
            if (!cachedCoverBuf || cachedCoverSize < needed) {
              cachedCoverBuf = makeUniqueNoThrow<uint8_t[]>(needed);
              cachedCoverSize = cachedCoverBuf ? needed : 0;
            }
            if (cachedCoverBuf && renderer.copyRegionToBuffer(coverRect.x, coverRect.y, coverRect.width,
                                                              coverRect.height, cachedCoverBuf.get(), needed)) {
              cachedCoverHasImage = true;
            }
          }
        }
      }
    } else if (eff) {
      // Cache negative lookup too so missing covers do not hit Storage.exists() on every press.
      cachedCoverPath = thumbPath;
      cachedCoverRect = coverRect;
      cachedCoverOrientation = curOrient;
      cachedCoverInverted = curInv;
      cachedCoverHasImage = false;
      cachedCoverValid = true;
    }
  }

  if (!coverDrawn) {
    if (eff) {
      renderer.drawRect(coverRect.x, coverRect.y, coverRect.width, coverRect.height, 1, true);
    } else {
      renderer.fillRoundedRect(coverRect.x, coverRect.y, coverRect.width, coverRect.height, 6, Color::LightGray);
      renderer.drawRoundedRect(coverRect.x, coverRect.y, coverRect.width, coverRect.height, 1, 6, true);
    }
    drawFreeInkIcon(renderer, icon_book_32, coverRect.x + (coverRect.width - 32) / 2,
                    coverRect.y + (coverRect.height - 32) / 2, true);
  }

  // Metadata + progress on the right side of the hero card
  const int textX = coverRect.x + coverRect.width + 16;
  const int textW = std::max(60, innerX + innerW - textX);
  int curY = innerY + 2;

  const int smallLineH = renderer.getLineHeight(SMALL_FONT_ID);
  const int titleFontId = UI_12_FONT_ID;
  const int authorFontId = UI_10_FONT_ID;
  const int titleLineH = renderer.getLineHeight(titleFontId);
  const int authorLineH = renderer.getLineHeight(authorFontId);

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
      const bool tagFg =
          efficientui::drawSelectableKey(renderer, pillX, curY - 1, rightTagW, smallLineH + 4, 6, true, 0, false, eff);
      renderer.drawText(SMALL_FONT_ID, pillX + 6, curY + 1, rightTag.c_str(), tagFg);
    } else {
      renderer.drawText(SMALL_FONT_ID, pillX + 6, curY + 1, rightTag.c_str(), true);
    }
  }

  const int eyebrowMaxW = std::max(40, textW - rightTagW - 6);
  const std::string clippedEyebrow = renderer.truncatedText(SMALL_FONT_ID, eyebrow, eyebrowMaxW);
  renderer.drawText(SMALL_FONT_ID, textX, curY + 1, clippedEyebrow.c_str(), true);
  curY += smallLineH + 8;

  if (hasBooks) {
    const RecentBook& book = (*state.recentBooks)[bookIdx];
    const int bottomReserve = smallLineH + 26;
    const auto lines = renderer.wrappedText(titleFontId, book.title.c_str(), textW, 2, EpdFontFamily::BOLD);
    for (const auto& line : lines) {
      if (curY + titleLineH > innerY + innerH - bottomReserve) break;
      renderer.drawText(titleFontId, textX, curY, line.c_str(), true, EpdFontFamily::BOLD);
      curY += titleLineH + 2;
    }

    if (!book.author.empty() && curY + authorLineH <= innerY + innerH - bottomReserve) {
      curY += 2;
      const std::string author = renderer.truncatedText(authorFontId, book.author.c_str(), textW);
      renderer.drawText(authorFontId, textX, curY, author.c_str(), true);
    }

    const int barH = 10;
    const int barY = innerY + innerH - barH - 2;
    if (state.chapterTitle && state.chapterTitle[0] != '\0') {
      const std::string clippedChap = renderer.truncatedText(SMALL_FONT_ID, state.chapterTitle, textW);
      renderer.drawText(SMALL_FONT_ID, textX, barY - smallLineH - 6, clippedChap.c_str(), true);
    }

    const float pct = std::clamp(state.bookProgressPercent, 0.0f, 100.0f);
    if (state.bookProgressPercent >= 0.0f) {
      char pctBuf[16];
      std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", static_cast<int>(std::lround(pct)));
      const int pctW = renderer.getTextWidth(SMALL_FONT_ID, pctBuf);
      const int barW = std::max(40, textW - pctW - 10);
      const int fillW = static_cast<int>(std::lround((barW - 4) * (pct / 100.0f)));
      if (eff) {
        renderer.drawRect(textX, barY, barW, barH, 1, true);
        if (fillW > 0) {
          renderer.fillRect(textX + 2, barY + 2, fillW, barH - 4, true);
        }
      } else {
        renderer.drawRoundedRect(textX, barY, barW, barH, 1, 4, true);
        if (fillW > 0) {
          renderer.fillRoundedRect(textX + 2, barY + 2, fillW, barH - 4, 2, Color::Black);
        }
      }
      renderer.drawText(SMALL_FONT_ID, textX + barW + 8, barY - (smallLineH - barH) / 2, pctBuf, true);
    }
  } else {
    const char* hint = state.weatherEnabled ? tr(STR_HUB_EMPTY_HINT_WEATHER) : tr(STR_HUB_EMPTY_HINT);
    const auto hintLines = renderer.wrappedText(UI_10_FONT_ID, hint, textW, 3);
    for (const auto& line : hintLines) {
      if (curY + authorLineH > innerY + innerH) break;
      renderer.drawText(UI_10_FONT_ID, textX, curY, line.c_str(), true);
      curY += authorLineH + 2;
    }
  }
}

void HubHomeUi::drawTile(const int tileIndex, const TileSpec& spec, const bool selected) {
  const Rect& r = tileRects[tileIndex];
  const bool fgBlack = efficientui::drawSelectableCard(renderer, r.x, r.y, r.width, r.height, TILE_RADIUS, selected,
                                                       /*drawUnselectedBorder=*/true, /*unselectedBorderWidth=*/1,
                                                       /*fillUnselectedWhite=*/true);
  const int titleH = renderer.getLineHeight(UI_10_FONT_ID);
  const int subH = renderer.getLineHeight(SMALL_FONT_ID);
  const bool showSub = !spec.subtitle.empty() && r.height >= 92;
  const int iconSize = 32;
  const int gap1 = 10;
  const int gap2 = showSub ? 4 : 0;
  const int totalContentH = iconSize + gap1 + titleH + (showSub ? (gap2 + subH) : 0);

  int curY = r.y + std::max(8, (r.height - totalContentH) / 2);
  const int iconX = r.x + (r.width - iconSize) / 2;
  if (spec.action == TileAction::Apps) {
    drawAppsGlyph(renderer, iconX, curY, fgBlack);
  } else if (spec.action == TileAction::Anki) {
    drawAnkiIcon(renderer, iconX, curY, fgBlack);
  } else if (spec.action == TileAction::Settings) {
    drawSettingsIcon(renderer, iconX, curY, fgBlack);
  } else if (const freeink::Icon* icon = iconForTileAction(spec.action)) {
    drawFreeInkIcon(renderer, *icon, iconX, curY, fgBlack);
  }
  curY += iconSize + gap1;

  const int maxTextW = std::max(24, r.width - 12);
  const std::string title = renderer.truncatedText(UI_10_FONT_ID, spec.title, maxTextW, EpdFontFamily::BOLD);
  const int titleW = renderer.getTextWidth(UI_10_FONT_ID, title.c_str(), EpdFontFamily::BOLD);
  renderer.drawText(UI_10_FONT_ID, r.x + (r.width - titleW) / 2, curY, title.c_str(), fgBlack, EpdFontFamily::BOLD);
  curY += titleH + gap2;

  if (showSub) {
    const std::string sub = renderer.truncatedText(SMALL_FONT_ID, spec.subtitle.c_str(), maxTextW);
    const int subW = renderer.getTextWidth(SMALL_FONT_ID, sub.c_str());
    renderer.drawText(SMALL_FONT_ID, r.x + (r.width - subW) / 2, curY, sub.c_str(), fgBlack);
  }
}

void HubHomeUi::render(const State& state) {
  computeLayout();

  GUI.drawHeader(renderer, UITheme::getInstance().getHeaderRect(renderer, true, false), "CrossDeck", nullptr, false);

  drawGlanceStrip(state);
  drawHeroCard(state, state.selectorIndex == 0);

  char appsSub[40];
  if (state.enabledAppCount > 1) {
    std::snprintf(appsSub, sizeof(appsSub), "%u apps", static_cast<unsigned>(state.enabledAppCount));
  } else {
    std::snprintf(appsSub, sizeof(appsSub), "WASM & Games");
  }

  char filesSub[32];
  if (state.sdTotalBytes > 0 && state.sdUsedBytes > 0 && state.sdTotalBytes >= state.sdUsedBytes) {
    char freeBuf[16];
    formatGb(state.sdTotalBytes - state.sdUsedBytes, freeBuf, sizeof(freeBuf));
    std::snprintf(filesSub, sizeof(filesSub), "%s free", freeBuf);
  } else if (state.sdTotalBytes > 0) {
    char totBuf[16];
    formatGb(state.sdTotalBytes, totBuf, sizeof(totBuf));
    std::snprintf(filesSub, sizeof(filesSub), "%s SD", totBuf);
  } else {
    std::snprintf(filesSub, sizeof(filesSub), "SD Card");
  }

  char ankiSub[32];
  const unsigned ready = static_cast<unsigned>(state.ankiSummary.totalDue + state.ankiSummary.totalNew);
  if (state.ankiSummary.deckCount == 0) {
    std::snprintf(ankiSub, sizeof(ankiSub), "Flashcards");
  } else if (ready > 0) {
    std::snprintf(ankiSub, sizeof(ankiSub), "%u due", ready);
  } else {
    std::snprintf(ankiSub, sizeof(ankiSub), "%u/%u done", static_cast<unsigned>(state.ankiSummary.doneToday),
                  static_cast<unsigned>(state.ankiSummary.dailyGoal));
  }

  const std::array<TileSpec, TILE_COUNT> tiles = {{
      {tr(STR_LIBRARY), "Books", TileAction::Library},
      {tr(STR_APPS), appsSub, TileAction::Apps},
      {tr(STR_FILE_TRANSFER), "Wi-Fi & Hotspot", TileAction::FileTransfer},
      {tr(STR_BROWSE_FILES), filesSub, TileAction::Files},
      {tr(STR_ANKI), ankiSub, TileAction::Anki},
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
