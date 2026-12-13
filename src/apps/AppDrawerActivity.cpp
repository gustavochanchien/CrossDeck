#include "AppDrawerActivity.h"

#include <GfxRenderer.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>

#include "AppManagerActivity.h"
#include "AppRegistry.h"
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
    case AppIconId::Anki: {
      // Stacked flashcards + spark
      renderer.drawRoundedRect(x + 9, y + 6, 18, 22, 2, 3, fg);
      renderer.fillRoundedRect(x + 6, y + 10, 18, 20, 3, bgCol);
      renderer.drawRoundedRect(x + 6, y + 10, 18, 20, 2, 3, fg);
      renderer.drawLine(x + 15, y + 15, x + 15, y + 25, 2, fg);
      renderer.drawLine(x + 10, y + 20, x + 20, y + 20, 2, fg);
      break;
    }
    case AppIconId::Wasm: {
      // Crisp "WA" code box glyph
      const int tw = renderer.getTextWidth(SMALL_FONT_ID, "WA", EpdFontFamily::BOLD);
      renderer.drawText(SMALL_FONT_ID, x + (36 - tw) / 2, y + 10, "WA", fg, EpdFontFamily::BOLD);
      break;
    }
    case AppIconId::Qr: {
      renderer.fillRect(x + 7, y + 7, 9, 9, fg);
      renderer.fillRect(x + 9, y + 9, 5, 5, bg);
      renderer.fillRect(x + 20, y + 7, 9, 9, fg);
      renderer.fillRect(x + 22, y + 9, 5, 5, bg);
      renderer.fillRect(x + 7, y + 20, 9, 9, fg);
      renderer.fillRect(x + 9, y + 22, 5, 5, bg);
      renderer.fillRect(x + 20, y + 20, 4, 4, fg);
      renderer.fillRect(x + 25, y + 25, 4, 4, fg);
      break;
    }
    case AppIconId::Todo: {
      // Crisp 3-row checklist glyph
      for (int row = 0; row < 3; ++row) {
        const int ry = y + 8 + row * 9;
        renderer.drawRect(x + 7, ry, 6, 6, fg);
        if (row == 0) renderer.fillRect(x + 9, ry + 2, 2, 2, fg);
        renderer.drawLine(x + 16, ry + 3, x + 29, ry + 3, 2, fg);
      }
      break;
    }
    case AppIconId::Book: {
      // Quote / Dictionary / Interactive Fiction card glyph
      renderer.drawRoundedRect(x + 7, y + 7, 22, 22, 2, 3, fg);
      renderer.drawLine(x + 12, y + 13, x + 24, y + 13, 2, fg);
      renderer.drawLine(x + 12, y + 19, x + 24, y + 19, 1, fg);
      renderer.drawLine(x + 12, y + 24, x + 20, y + 24, 1, fg);
      break;
    }
    case AppIconId::Calc: {
      // 4-quadrant + - x = calculator badge
      renderer.drawLine(x + 18, y + 7, x + 18, y + 29, 1, fg);
      renderer.drawLine(x + 7, y + 18, x + 29, y + 18, 1, fg);
      // Plus top-left
      renderer.drawLine(x + 12, y + 9, x + 12, y + 15, 2, fg);
      renderer.drawLine(x + 9, y + 12, x + 15, y + 12, 2, fg);
      // Minus top-right
      renderer.drawLine(x + 21, y + 12, x + 27, y + 12, 2, fg);
      // Equals bottom-right
      renderer.drawLine(x + 21, y + 22, x + 27, y + 22, 2, fg);
      renderer.drawLine(x + 21, y + 26, x + 27, y + 26, 2, fg);
      // Dot/multiply bottom-left
      renderer.drawLine(x + 10, y + 22, x + 15, y + 27, 2, fg);
      renderer.drawLine(x + 15, y + 22, x + 10, y + 27, 2, fg);
      break;
    }
    case AppIconId::Dice: {
      // Magic 8-Ball solid circle with inner "8"
      renderer.fillRoundedRect(x + 6, y + 6, 24, 24, 12, fgCol);
      renderer.fillRoundedRect(x + 11, y + 11, 14, 14, 7, bgCol);
      const int tw = renderer.getTextWidth(SMALL_FONT_ID, "8", EpdFontFamily::BOLD);
      renderer.drawText(SMALL_FONT_ID, x + (36 - tw) / 2, y + 10, "8", fg, EpdFontFamily::BOLD);
      break;
    }
    case AppIconId::Fluid: {
      // Cluster of fluid droplets inside tilt beaker
      renderer.drawRoundedRect(x + 7, y + 7, 22, 22, 2, 4, fg);
      renderer.fillRoundedRect(x + 10, y + 20, 5, 5, 2, fgCol);
      renderer.fillRoundedRect(x + 16, y + 21, 5, 5, 2, fgCol);
      renderer.fillRoundedRect(x + 22, y + 19, 5, 5, 2, fgCol);
      renderer.fillRoundedRect(x + 13, y + 14, 4, 4, 2, fgCol);
      renderer.fillRoundedRect(x + 20, y + 13, 4, 4, 2, fgCol);
      break;
    }
    case AppIconId::Minesweeper: {
      // Crisp naval mine silhouette (center disc + 8 spikes)
      renderer.fillRoundedRect(x + 12, y + 12, 12, 12, 6, fgCol);
      renderer.drawLine(x + 18, y + 7, x + 18, y + 29, 2, fg);
      renderer.drawLine(x + 7, y + 18, x + 29, y + 18, 2, fg);
      renderer.drawLine(x + 10, y + 10, x + 26, y + 26, 2, fg);
      renderer.drawLine(x + 26, y + 10, x + 10, y + 26, 2, fg);
      renderer.fillRect(x + 15, y + 15, 3, 3, bg);
      break;
    }
    case AppIconId::Gamepad: {
      // Classic P2P controller glyph (D-pad + action dots)
      renderer.drawRoundedRect(x + 6, y + 11, 24, 15, 2, 6, fg);
      renderer.drawLine(x + 12, y + 15, x + 12, y + 22, 2, fg);
      renderer.drawLine(x + 9, y + 18, x + 15, y + 18, 2, fg);
      renderer.fillRect(x + 21, y + 16, 3, 3, fg);
      renderer.fillRect(x + 24, y + 19, 3, 3, fg);
      break;
    }
    default: {
      // 4-tile grid glyph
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
  // 3 horizontal sliders glyph
  for (int row = 0; row < 3; ++row) {
    const int ly = y + 10 + row * 8;
    renderer.drawLine(x + 8, ly, x + 28, ly, 2, fg);
    const int kx = (row == 1) ? (x + 20) : (x + 13);
    renderer.fillRect(kx, ly - 3, 5, 7, fg);
  }
}

}  // namespace

int AppDrawerActivity::tabCategoryFilter() const {
  switch (activeTab) {
    case 1:
      return static_cast<int>(AppCategory::Study);
    case 2:
      return static_cast<int>(AppCategory::Tools);
    case 3:
      return static_cast<int>(AppCategory::Games);
    case 4:
      return static_cast<int>(AppCategory::Wasm);
    case 0:
    default:
      return -1;
  }
}

const char* AppDrawerActivity::tabTitle(const int tab) {
  switch (tab) {
    case 1:
      return "Study";
    case 2:
      return "Tools";
    case 3:
      return "Games";
    case 4:
      return "WASM";
    case 0:
    default:
      return "All";
  }
}

void AppDrawerActivity::filterItems() {
  items = AppRegistry::instance().visibleApps(tabCategoryFilter());
  const int totalSlots = static_cast<int>(items.size()) + 1;  // +1 for App Manager card
  if (selectedIdx >= totalSlots) selectedIdx = std::max(0, totalSlots - 1);
}

void AppDrawerActivity::reloadItems() {
  AppRegistry::instance().reloadAll();
  filterItems();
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
  if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
    // The drawer is always the root screen (goToAppDrawer replaces): go Home
    // onto its Apps entry. A plain finish() pops it first, so Home could not
    // tell where Back came from. Suppress the release, which on Home would
    // reopen the last book.
    mappedInput.suppressNextBackRelease();
    onGoHome(HomeMenuItem::APPS);
    return;
  }

  const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
  const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
  const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
  const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);

  // Side / Left-Right switches category tabs cleanly
  if (mappedInput.wasPressed(navRight)) {
    activeTab = (activeTab + 1) % TAB_COUNT;
    selectedIdx = 0;
    if (efficientui::enabled()) {
      filterItems();
    } else {
      reloadItems();
    }
    requestUpdate();
    return;
  }
  if (mappedInput.wasPressed(navLeft)) {
    activeTab = (activeTab + TAB_COUNT - 1) % TAB_COUNT;
    selectedIdx = 0;
    if (efficientui::enabled()) {
      filterItems();
    } else {
      reloadItems();
    }
    requestUpdate();
    return;
  }

  const int totalSlots = static_cast<int>(items.size()) + 1;
  if (mappedInput.wasPressed(navDown)) {
    selectedIdx = (selectedIdx + 1) % totalSlots;
    requestUpdate();
    return;
  }
  if (mappedInput.wasPressed(navUp)) {
    selectedIdx = (selectedIdx + totalSlots - 1) % totalSlots;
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
  renderer.drawText(UI_12_FONT_ID, safe.x + OUTER_X, headerY, "Apps", true, EpdFontFamily::BOLD);
  char countBuf[40];
  const auto& reg = AppRegistry::instance();
  std::snprintf(countBuf, sizeof(countBuf), "%u apps · %u WASM", static_cast<unsigned>(reg.enabledCount()),
                static_cast<unsigned>(reg.wasmCount()));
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
  const int gridBottom = safe.y + safe.height - metrics.buttonHintsHeight - 10;
  const int totalSlots = static_cast<int>(items.size()) + 1;
  const bool compact = reg.isCompactDrawer();

  if (compact) {
    // Compact single-column App List (default): fits ~12 apps cleanly on one screen!
    constexpr int ROW_H = 46;
    constexpr int ROW_GAP = 5;
    const int perPage = std::max(1, (gridBottom - gridTop + ROW_GAP) / (ROW_H + ROW_GAP));
    const int pageStart = (selectedIdx / perPage) * perPage;

    if (items.empty() && activeTab == 4) {
      const int hintY = gridTop + ROW_H + 30;
      renderer.drawCenteredText(UI_10_FONT_ID, hintY, "No WASM apps installed yet.", true, EpdFontFamily::BOLD);
      renderer.drawCenteredText(SMALL_FONT_ID, hintY + 30, "Drop .wasm + app.json into /.crossink/apps/", true);
      renderer.drawCenteredText(SMALL_FONT_ID, hintY + 52, "or install via Hotspot Companion App.", true);
    }

    for (int slot = pageStart; slot < std::min(totalSlots, pageStart + perPage); ++slot) {
      const int rel = slot - pageStart;
      const int cx = safe.x + OUTER_X;
      const int cy = gridTop + rel * (ROW_H + ROW_GAP);
      const bool selected = (slot == selectedIdx);
      const bool isManagerRow = (slot == static_cast<int>(items.size()));

      const bool fg = efficientui::drawSelectableCard(renderer, cx, cy, contentW, ROW_H, 8, selected,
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
        renderer.drawText(SMALL_FONT_ID, cx + contentW - 12 - tw, cy + 15, tag, fg);
      } else {
        const AppDescriptor* app = items[static_cast<size_t>(slot)];
        drawAppBadgeIcon(renderer, app->icon, iconX, iconY, !fg);

        std::string tag = (app->source == AppSource::Wasm) ? "WASM" : categoryLabel(app->category);
        if (reg.isPinned(app->id)) tag = "* " + tag;
        const int tagW = renderer.getTextWidth(SMALL_FONT_ID, tag.c_str());
        renderer.drawText(SMALL_FONT_ID, cx + contentW - 12 - tagW, cy + 15, tag.c_str(), fg);

        const int availW = contentW - (textX - cx) - tagW - 22;
        const std::string titleStr =
            renderer.truncatedText(UI_10_FONT_ID, app->name.c_str(), std::max(60, availW), EpdFontFamily::BOLD);
        renderer.drawText(UI_10_FONT_ID, textX, cy + 3, titleStr.c_str(), fg, EpdFontFamily::BOLD);
        const std::string sub = renderer.truncatedText(SMALL_FONT_ID, app->subtitle.c_str(), std::max(60, availW));
        renderer.drawText(SMALL_FONT_ID, textX, cy + 22, sub.c_str(), fg);
      }
    }

    if (totalSlots > perPage) {
      const int curPage = selectedIdx / perPage + 1;
      const int numPages = (totalSlots + perPage - 1) / perPage;
      char pgBuf[16];
      std::snprintf(pgBuf, sizeof(pgBuf), "%d/%d", curPage, numPages);
      const int pw = renderer.getTextWidth(SMALL_FONT_ID, pgBuf, EpdFontFamily::BOLD);
      renderer.drawText(SMALL_FONT_ID, safe.x + OUTER_X + 76, headerY + 6, pgBuf, true, EpdFontFamily::BOLD);
      (void)pw;
    }
  } else {
    constexpr int COLS = 2;
    constexpr int GAP_X = 12;
    constexpr int GAP_Y = 12;
    const int cardW = (contentW - GAP_X) / COLS;
    const int cardH = 104;
    const int visibleRows = std::max(1, (gridBottom - gridTop + GAP_Y) / (cardH + GAP_Y));
    const int perPage = visibleRows * COLS;
    const int pageStart = (selectedIdx / perPage) * perPage;

    if (items.empty() && activeTab == 4) {
      const int hintY = gridTop + cardH + 28;
      renderer.drawCenteredText(UI_10_FONT_ID, hintY, "No WASM apps installed yet.", true, EpdFontFamily::BOLD);
      renderer.drawCenteredText(SMALL_FONT_ID, hintY + 30, "Drop .wasm + app.json into /.crossink/apps/", true);
      renderer.drawCenteredText(SMALL_FONT_ID, hintY + 52, "or install via Hotspot Companion App.", true);
    }

    for (int slot = pageStart; slot < std::min(totalSlots, pageStart + perPage); ++slot) {
      const int rel = slot - pageStart;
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
        renderer.drawText(SMALL_FONT_ID, textX, cy + 40, "Show, pin & uninstall", fg);
        renderer.drawText(SMALL_FONT_ID, cx + 12, cy + cardH - 24, "Manage installed apps", fg);
      } else {
        const AppDescriptor* app = items[static_cast<size_t>(slot)];
        drawAppBadgeIcon(renderer, app->icon, iconX, iconY, !fg);
        const std::string titleStr = renderer.truncatedText(UI_10_FONT_ID, app->name.c_str(), textW, EpdFontFamily::BOLD);
        renderer.drawText(UI_10_FONT_ID, textX, cy + 14, titleStr.c_str(), fg, EpdFontFamily::BOLD);

        std::string badge = (app->source == AppSource::Wasm) ? "WASM" : categoryLabel(app->category);
        if (reg.isPinned(app->id)) badge = "* " + badge;
        renderer.drawText(SMALL_FONT_ID, textX, cy + 40, badge.c_str(), fg);

        const std::string sub = renderer.truncatedText(SMALL_FONT_ID, app->subtitle.c_str(), cardW - 24);
        renderer.drawText(SMALL_FONT_ID, cx + 12, cy + cardH - 24, sub.c_str(), fg);
      }
    }
  }

  const auto hints = mappedInput.mapDirectionalMenuHints("Back", "Open", "Up", "Down", "<", ">");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  renderer.displayBuffer();
}

}  // namespace apps
