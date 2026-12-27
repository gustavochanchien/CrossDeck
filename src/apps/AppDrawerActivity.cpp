#include "AppDrawerActivity.h"

#include <GfxRenderer.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>

#include "AppManagerActivity.h"
#include "AppRegistry.h"
#include "ListScrollHelper.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/EfficientUi.h"

namespace apps {
namespace {

constexpr int OUTER_X = 32;
constexpr int CARD_RADIUS = 10;

void drawAppBadgeIcon(GfxRenderer& renderer, const AppIconId icon, const int x, const int y, const bool inverted) {
  const bool fg = !inverted;
  const bool bg = inverted;
  const Color fgCol = fg ? Color::Black : Color::White;
  const Color bgCol = bg ? Color::Black : Color::White;
  renderer.fillRoundedRect(x, y, 36, 36, 8, bgCol);
  renderer.drawRoundedRect(x, y, 36, 36, 2, 8, fg);

  switch (icon) {
    case AppIconId::Plugins: {
      // Interlocking blocks glyph for Plugins / Plugin Hub
      renderer.fillRoundedRect(x + 7, y + 7, 10, 10, 2, fgCol);
      renderer.drawRoundedRect(x + 19, y + 7, 10, 10, 2, 2, fg);
      renderer.drawRoundedRect(x + 7, y + 19, 10, 10, 2, 2, fg);
      renderer.fillRoundedRect(x + 19, y + 19, 10, 10, 2, fgCol);
      break;
    }
    case AppIconId::Book: {
      renderer.drawRoundedRect(x + 7, y + 7, 22, 22, 2, 3, fg);
      renderer.drawLine(x + 12, y + 13, x + 24, y + 13, 2, fg);
      renderer.drawLine(x + 12, y + 19, x + 24, y + 19, 1, fg);
      renderer.drawLine(x + 12, y + 24, x + 20, y + 24, 1, fg);
      break;
    }
    case AppIconId::Benchmark: {
      renderer.drawRoundedRect(x + 6, y + 7, 24, 22, 2, 3, fg);
      renderer.fillRect(x + 10, y + 21, 3, 5, fg);
      renderer.fillRect(x + 15, y + 17, 3, 9, fg);
      renderer.fillRect(x + 20, y + 13, 3, 13, fg);
      renderer.fillRect(x + 25, y + 10, 2, 16, fg);
      renderer.drawLine(x + 10, y + 15, x + 16, y + 11, 2, fg);
      renderer.drawLine(x + 16, y + 11, x + 22, y + 13, 2, fg);
      break;
    }
    case AppIconId::XtApp: {
      // Lua XTApp card badge: framed play/script glyph
      renderer.drawRoundedRect(x + 7, y + 7, 22, 22, 2, 4, fg);
      const int xs[3] = {x + 14, x + 24, x + 14};
      const int ys[3] = {y + 12, y + 18, y + 24};
      renderer.fillPolygon(xs, ys, 3, fg);
      break;
    }
    case AppIconId::Store: {
      // App catalog download tray glyph
      renderer.drawLine(x + 18, y + 8, x + 18, y + 21, 2, fg);
      const int xs[3] = {x + 12, x + 24, x + 18};
      const int ys[3] = {y + 17, y + 17, y + 24};
      renderer.fillPolygon(xs, ys, 3, fg);
      renderer.drawLine(x + 9, y + 27, x + 27, y + 27, 2, fg);
      renderer.drawLine(x + 9, y + 22, x + 9, y + 27, 2, fg);
      renderer.drawLine(x + 27, y + 22, x + 27, y + 27, 2, fg);
      break;
    }
    default: {
      renderer.fillRoundedRect(x + 7, y + 7, 9, 9, 2, fgCol);
      renderer.fillRoundedRect(x + 20, y + 7, 9, 9, 2, fgCol);
      renderer.fillRoundedRect(x + 7, y + 20, 9, 9, 2, fgCol);
      renderer.drawRoundedRect(x + 20, y + 20, 9, 9, 2, 2, fg);
      break;
    }
  }
}

void drawManagerGlyph(GfxRenderer& renderer, const int x, const int y, const bool inverted) {
  const bool fg = !inverted;
  const bool bg = inverted;
  renderer.fillRoundedRect(x, y, 36, 36, 8, bg ? Color::Black : Color::White);
  renderer.drawRoundedRect(x, y, 36, 36, 2, 8, fg);
  for (int row = 0; row < 3; ++row) {
    const int ly = y + 10 + row * 8;
    renderer.drawLine(x + 8, ly, x + 28, ly, 2, fg);
    const int kx = (row == 1) ? (x + 20) : (x + 13);
    renderer.fillRect(kx, ly - 3, 5, 7, fg);
  }
}

void drawChevronTriangle(GfxRenderer& renderer, const int cx, const int cy, const bool down, const bool black = true) {
  const int xs[3] = {cx - 5, cx + 5, cx};
  const int ys[3] = {down ? (cy - 3) : (cy + 3), down ? (cy - 3) : (cy + 3), down ? (cy + 3) : (cy - 3)};
  renderer.fillPolygon(xs, ys, 3, black);
}

void drawVerticalScrollbar(GfxRenderer& renderer, const int x, const int y, const int w, const int h,
                           const ListScrollMetrics& scroll) {
  if (!scroll.overflows || h < 12) return;
  renderer.drawRoundedRect(x, y, w, h, 1, 2, true);
  if (scroll.thumbH > 0) {
    renderer.fillRoundedRect(x, scroll.thumbY, w, scroll.thumbH, 2, Color::Black);
  }
}

void drawOverflowFooter(GfxRenderer& renderer, const int areaX, const int areaW, const int footerY, const int footerH,
                        const ListScrollMetrics& scroll) {
  if (!scroll.overflows) return;

  char label[64];
  if (scroll.hiddenBelow > 0 && scroll.hiddenAbove > 0) {
    std::snprintf(label, sizeof(label), "%d above · %d more below · %d/%d", scroll.hiddenAbove, scroll.hiddenBelow,
                  scroll.curPage, scroll.numPages);
  } else if (scroll.hiddenBelow > 0) {
    std::snprintf(label, sizeof(label), "%d more below · Page %d/%d", scroll.hiddenBelow, scroll.curPage,
                  scroll.numPages);
  } else {
    std::snprintf(label, sizeof(label), "%d above · Page %d/%d", scroll.hiddenAbove, scroll.curPage, scroll.numPages);
  }

  const auto style = (scroll.hiddenBelow > 0) ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
  const int textW = renderer.getTextWidth(SMALL_FONT_ID, label, style);
  const int chevronPad = 20;
  const int pillW = std::min(areaW, textW + chevronPad * 2 + 12);
  const int pillX = areaX + (areaW - pillW) / 2;
  const int midY = footerY + footerH / 2;

  renderer.fillRoundedRect(pillX, footerY, pillW, footerH, 10, Color::White);
  renderer.drawRoundedRect(pillX, footerY, pillW, footerH, (scroll.hiddenBelow > 0) ? 2 : 1, 10, true);

  const int textH = renderer.getLineHeight(SMALL_FONT_ID);
  const int textY = footerY + std::max(1, (footerH - textH) / 2);
  const std::string clipped = renderer.truncatedText(SMALL_FONT_ID, label, std::max(40, pillW - chevronPad * 2), style);
  const int clippedW = renderer.getTextWidth(SMALL_FONT_ID, clipped.c_str(), style);
  renderer.drawText(SMALL_FONT_ID, pillX + (pillW - clippedW) / 2, textY, clipped.c_str(), true, style);

  if (scroll.hiddenAbove > 0 && scroll.hiddenBelow > 0) {
    drawChevronTriangle(renderer, pillX + 12, midY, false, true);
    drawChevronTriangle(renderer, pillX + pillW - 13, midY, true, true);
  } else if (scroll.hiddenBelow > 0) {
    drawChevronTriangle(renderer, pillX + 12, midY, true, true);
    drawChevronTriangle(renderer, pillX + pillW - 13, midY, true, true);
  } else if (scroll.hiddenAbove > 0) {
    drawChevronTriangle(renderer, pillX + 12, midY, false, true);
    drawChevronTriangle(renderer, pillX + pillW - 13, midY, false, true);
  }
}

}  // namespace

int AppDrawerActivity::tabCategoryFilter() const {
  switch (activeTab) {
    case 1:
      return static_cast<int>(AppCategory::Plugins);
    case 2:
      return static_cast<int>(AppCategory::Tools);
    case 0:
    default:
      return -1;
  }
}

const char* AppDrawerActivity::tabTitle(const int tab) {
  switch (tab) {
    case 1:
      return "Plugins";
    case 2:
      return "Tools";
    case 0:
    default:
      return "All";
  }
}

void AppDrawerActivity::filterItemsLocked() {
  auto& reg = AppRegistry::instance();
  seenGeneration = reg.generation();
  items = reg.visibleApps(tabCategoryFilter());
  const int totalSlots = static_cast<int>(items.size()) + 1;  // +1 for App Manager card
  if (selectedIdx >= totalSlots) selectedIdx = std::max(0, totalSlots - 1);
}

void AppDrawerActivity::filterItems() {
  RenderLock lock(*this);
  filterItemsLocked();
}

void AppDrawerActivity::reloadItems() {
  RenderLock lock(*this);
  AppRegistry::instance().reloadAll();
  filterItemsLocked();
}

void AppDrawerActivity::onEnter() {
  Activity::onEnter();
  AppRegistry::instance().ensureInitialized();
  reloadItems();
  requestUpdate();
}

void AppDrawerActivity::launchSelected() {
  if (selectedIdx == static_cast<int>(items.size())) {
    auto mgr = makeUniqueNoThrow<AppManagerActivity>(renderer, mappedInput);
    if (!mgr) return;
    startActivityForResult(std::move(mgr), [this](const ActivityResult&) {
      reloadItems();
      requestUpdate();
    });
    return;
  }
  if (selectedIdx < 0 || selectedIdx >= static_cast<int>(items.size())) return;
  const AppDescriptor* app = items[static_cast<size_t>(selectedIdx)];
  if (!app) return;

  auto act = AppRegistry::instance().createAppActivity(app->id, renderer, mappedInput);
  if (!act) return;
  startActivityForResult(std::move(act), [this](const ActivityResult&) {
    reloadItems();
    requestUpdate();
  });
}

void AppDrawerActivity::loop() {
  if (AppRegistry::instance().generation() != seenGeneration) {
    filterItems();
    requestUpdate();
  }
  if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
    mappedInput.suppressNextBackRelease();
    onGoHome(HomeMenuItem::APPS);
    return;
  }

  const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
  const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
  const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
  const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);

  const bool right = mappedInput.wasPressed(navRight);
  const bool left = mappedInput.wasPressed(navLeft);
  const bool down = mappedInput.wasPressed(navDown);
  const bool up = mappedInput.wasPressed(navUp);

  if (right || left) {
    {
      RenderLock lock(*this);
      activeTab = (activeTab + (right ? 1 : TAB_COUNT - 1)) % TAB_COUNT;
      selectedIdx = 0;
    }
    if (efficientui::enabled()) {
      filterItems();
    } else {
      reloadItems();
    }
    requestUpdate();
    return;
  }

  if (down || up) {
    {
      RenderLock lock(*this);
      const int totalSlots = static_cast<int>(items.size()) + 1;
      selectedIdx = (selectedIdx + (down ? 1 : totalSlots - 1)) % totalSlots;
    }
    requestUpdate();
    return;
  }

  if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
    launchSelected();
    return;
  }
}

void AppDrawerActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int contentW = safe.width - OUTER_X * 2;

  // Header
  const int headerY = safe.y + 10;
  renderer.drawText(UI_12_FONT_ID, safe.x + OUTER_X, headerY, "Apps & Plugins", true, EpdFontFamily::BOLD);
  char countBuf[32];
  const auto& reg = AppRegistry::instance();
  std::snprintf(countBuf, sizeof(countBuf), "%u items", static_cast<unsigned>(reg.enabledCount()));
  const int cw = renderer.getTextWidth(SMALL_FONT_ID, countBuf);
  renderer.drawText(SMALL_FONT_ID, safe.x + safe.width - OUTER_X - cw, headerY + 6, countBuf, true);

  // Category tab strip
  const int tabY = headerY + renderer.getLineHeight(UI_12_FONT_ID) + 12;
  const int tabH = 30;
  const int tabGap = 6;
  const int tabW = (contentW - tabGap * (TAB_COUNT - 1)) / TAB_COUNT;
  for (int t = 0; t < TAB_COUNT; ++t) {
    const int tx = safe.x + OUTER_X + t * (tabW + tabGap);
    const bool active = (t == activeTab);
    const bool tabFg = efficientui::drawSelectableTab(renderer, tx, tabY, tabW, tabH, 6, active);
    const char* lbl = tabTitle(t);
    const int lw = renderer.getTextWidth(SMALL_FONT_ID, lbl, active ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
    renderer.drawText(SMALL_FONT_ID, tx + std::max(2, (tabW - lw) / 2), tabY + 6, lbl, tabFg,
                      active ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
  }

  const int gridTop = tabY + tabH + 10;
  const int safeBottom = safe.y + safe.height;
  constexpr int FOOTER_H = 24;
  constexpr int SCROLLBAR_W = 5;
  constexpr int SCROLLBAR_GAP = 6;
  const int footerY = safeBottom - FOOTER_H - 6;
  const int gridBottomFull = safeBottom - 8;
  const int gridBottomWithFooter = footerY - 6;
  const int totalSlots = static_cast<int>(items.size()) + 1;
  const bool compact = reg.isCompactDrawer();

  ListScrollMetrics scroll{};

  if (compact) {
    constexpr int ROW_H = 46;
    constexpr int ROW_GAP = 5;
    const int fullPerPage = std::max(1, (gridBottomFull - gridTop + ROW_GAP) / (ROW_H + ROW_GAP));
    const bool overflows = (totalSlots > fullPerPage);
    const int activeBottom = overflows ? gridBottomWithFooter : gridBottomFull;
    const int perPage = std::max(1, (activeBottom - gridTop + ROW_GAP) / (ROW_H + ROW_GAP));
    const int trackH = std::max(ROW_H, perPage * ROW_H + (perPage - 1) * ROW_GAP);
    scroll = computePagedScrollMetrics(totalSlots, selectedIdx, perPage, gridTop, trackH);
    const int listW = scroll.overflows ? (contentW - SCROLLBAR_W - SCROLLBAR_GAP) : contentW;

    for (int slot = scroll.startIdx; slot < scroll.startIdx + scroll.visibleCount; ++slot) {
      const int rel = slot - scroll.startIdx;
      const int cx = safe.x + OUTER_X;
      const int cy = gridTop + rel * (ROW_H + ROW_GAP);
      const bool selected = (slot == selectedIdx);
      const bool isManagerRow = (slot == static_cast<int>(items.size()));

      const bool fg = efficientui::drawSelectableCard(renderer, cx, cy, listW, ROW_H, 8, selected,
                                                      /*drawUnselectedBorder=*/true, /*unselectedBorderWidth=*/1,
                                                      /*fillUnselectedWhite=*/true);

      const int iconX = cx + 6;
      const int iconY = cy + (ROW_H - 36) / 2;
      const int textX = iconX + 44;

      if (isManagerRow) {
        drawManagerGlyph(renderer, iconX, iconY, !fg);
        renderer.drawText(UI_10_FONT_ID, textX, cy + 13, "App Manager", fg, EpdFontFamily::BOLD);
        const char* tag = "Layout & Manage";
        const int tw = renderer.getTextWidth(SMALL_FONT_ID, tag);
        renderer.drawText(SMALL_FONT_ID, cx + listW - 12 - tw, cy + 15, tag, fg);
      } else {
        const AppDescriptor* app = items[static_cast<size_t>(slot)];
        drawAppBadgeIcon(renderer, app->icon, iconX, iconY, !fg);

        std::string tag = categoryLabel(app->category);
        if (reg.isPinned(app->id)) tag = "* " + tag;
        const int tagW = renderer.getTextWidth(SMALL_FONT_ID, tag.c_str());
        renderer.drawText(SMALL_FONT_ID, cx + listW - 12 - tagW, cy + 15, tag.c_str(), fg);

        const int availW = listW - (textX - cx) - tagW - 22;
        const std::string titleStr =
            renderer.truncatedText(UI_10_FONT_ID, app->name.c_str(), std::max(60, availW), EpdFontFamily::BOLD);
        renderer.drawText(UI_10_FONT_ID, textX, cy + 3, titleStr.c_str(), fg, EpdFontFamily::BOLD);
        const std::string sub = renderer.truncatedText(SMALL_FONT_ID, app->subtitle.c_str(), std::max(60, availW));
        renderer.drawText(SMALL_FONT_ID, textX, cy + 22, sub.c_str(), fg);
      }
    }

    drawVerticalScrollbar(renderer, safe.x + OUTER_X + contentW - SCROLLBAR_W, gridTop, SCROLLBAR_W, trackH, scroll);
  } else {
    constexpr int COLS = 2;
    constexpr int GAP_X = 12;
    constexpr int GAP_Y = 12;
    constexpr int cardH = 104;
    const int fullVisibleRows = std::max(1, (gridBottomFull - gridTop + GAP_Y) / (cardH + GAP_Y));
    const bool overflows = (totalSlots > fullVisibleRows * COLS);
    const int activeBottom = overflows ? gridBottomWithFooter : gridBottomFull;
    const int visibleRows = std::max(1, (activeBottom - gridTop + GAP_Y) / (cardH + GAP_Y));
    const int perPage = visibleRows * COLS;
    const int trackH = std::max(cardH, visibleRows * cardH + (visibleRows - 1) * GAP_Y);
    scroll = computePagedScrollMetrics(totalSlots, selectedIdx, perPage, gridTop, trackH);
    const int gridW = scroll.overflows ? (contentW - SCROLLBAR_W - SCROLLBAR_GAP) : contentW;
    const int cardW = (gridW - GAP_X) / COLS;

    for (int slot = scroll.startIdx; slot < scroll.startIdx + scroll.visibleCount; ++slot) {
      const int rel = slot - scroll.startIdx;
      const int row = rel / COLS;
      const int col = rel % COLS;
      const int cx = safe.x + OUTER_X + col * (cardW + GAP_X);
      const int cy = gridTop + row * (cardH + GAP_Y);
      const bool selected = (slot == selectedIdx);
      const bool isManagerCard = (slot == static_cast<int>(items.size()));

      const bool fg = efficientui::drawSelectableCard(renderer, cx, cy, cardW, cardH, CARD_RADIUS, selected,
                                                      /*drawUnselectedBorder=*/true, /*unselectedBorderWidth=*/2,
                                                      /*fillUnselectedWhite=*/true);

      const int iconX = cx + 12;
      const int iconY = cy + 12;
      const int textX = iconX + 46;
      const int textW = cardW - (textX - cx) - 10;

      if (isManagerCard) {
        drawManagerGlyph(renderer, iconX, iconY, !fg);
        renderer.drawText(UI_10_FONT_ID, textX, cy + 14, "App Manager", fg, EpdFontFamily::BOLD);
        renderer.drawText(SMALL_FONT_ID, textX, cy + 40, "Show & pin apps", fg);
        renderer.drawText(SMALL_FONT_ID, cx + 12, cy + cardH - 24, "Manage installed apps", fg);
      } else {
        const AppDescriptor* app = items[static_cast<size_t>(slot)];
        drawAppBadgeIcon(renderer, app->icon, iconX, iconY, !fg);
        const std::string titleStr =
            renderer.truncatedText(UI_10_FONT_ID, app->name.c_str(), textW, EpdFontFamily::BOLD);
        renderer.drawText(UI_10_FONT_ID, textX, cy + 14, titleStr.c_str(), fg, EpdFontFamily::BOLD);

        std::string badge = categoryLabel(app->category);
        if (reg.isPinned(app->id)) badge = "* " + badge;
        renderer.drawText(SMALL_FONT_ID, textX, cy + 40, badge.c_str(), fg);

        const std::string sub = renderer.truncatedText(SMALL_FONT_ID, app->subtitle.c_str(), cardW - 24);
        renderer.drawText(SMALL_FONT_ID, cx + 12, cy + cardH - 24, sub.c_str(), fg);
      }
    }

    drawVerticalScrollbar(renderer, safe.x + OUTER_X + contentW - SCROLLBAR_W, gridTop, SCROLLBAR_W, trackH, scroll);
  }

  if (scroll.overflows) {
    char pgBuf[16];
    std::snprintf(pgBuf, sizeof(pgBuf), "%d/%d", scroll.curPage, scroll.numPages);
    const int titleW = renderer.getTextWidth(UI_12_FONT_ID, "Apps & Plugins", EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, safe.x + OUTER_X + titleW + 10, headerY + 6, pgBuf, true, EpdFontFamily::BOLD);
    drawOverflowFooter(renderer, safe.x + OUTER_X, contentW, footerY, FOOTER_H, scroll);
  }

  (void)metrics;

  const auto hints = mappedInput.mapDirectionalMenuHints("Back", "Open", "Up", "Down", "<", ">");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  renderer.displayBuffer();
}

}  // namespace apps
