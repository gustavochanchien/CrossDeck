#include "AppManagerActivity.h"

#include <GfxRenderer.h>

#include <algorithm>
#include <cstdio>

#include "AppRegistry.h"
#include "AppStore.h"
#include "ListScrollHelper.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/EfficientUi.h"

namespace apps {
namespace {
constexpr int OUTER_X = 32;
constexpr int CARD_RADIUS = 10;

void drawChevronTriangle(GfxRenderer& renderer, const int cx, const int cy, const bool down) {
  const int xs[3] = {cx - 4, cx + 4, cx};
  const int ys[3] = {down ? (cy - 3) : (cy + 3), down ? (cy - 3) : (cy + 3), down ? (cy + 3) : (cy - 3)};
  renderer.fillPolygon(xs, ys, 3, true);
}
}  // namespace

void AppManagerActivity::reloadLocked() {
  auto& reg = AppRegistry::instance();
  reg.reloadAll();
  seenGeneration = reg.generation();
  allItems = reg.allApps();
  const int totalRows = static_cast<int>(allItems.size()) + 1;  // row 0 = Drawer Layout toggle
  if (selectedIdx >= totalRows) {
    selectedIdx = std::max(0, totalRows - 1);
  }
}

void AppManagerActivity::reload() {
  RenderLock lock(*this);
  reloadLocked();
}

void AppManagerActivity::onEnter() {
  Activity::onEnter();
  {
    RenderLock lock(*this);
    pendingDeleteId.clear();
    statusBanner.clear();
    reloadLocked();
  }
  requestUpdate();
}

void AppManagerActivity::loop() {
  if (AppRegistry::instance().generation() != seenGeneration) {
    {
      RenderLock lock(*this);
      auto& reg = AppRegistry::instance();
      seenGeneration = reg.generation();
      allItems = reg.allApps();
      const int totalRows = static_cast<int>(allItems.size()) + 1;
      if (selectedIdx >= totalRows) selectedIdx = std::max(0, totalRows - 1);
    }
    requestUpdate();
  }

  const bool back = mappedInput.wasPressed(MappedInputManager::Button::Back);
  if (back && pendingDeleteId.empty()) {
    finishAfterBackPress();
    return;
  }

  const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
  const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
  const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
  const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);
  const bool confirm = mappedInput.wasPressed(MappedInputManager::Button::Confirm);
  const bool up = mappedInput.wasPressed(navUp);
  const bool down = mappedInput.wasPressed(navDown);
  const bool left = mappedInput.wasPressed(navLeft);
  const bool right = mappedInput.wasPressed(navRight);
  if (!back && !confirm && !up && !down && !left && !right) return;

  std::string delId;
  std::string delName;
  bool changed = false;
  {
    RenderLock lock(*this);
    if (back) {
      pendingDeleteId.clear();
      statusBanner = "Uninstall cancelled";
      changed = true;
    } else if (!allItems.empty()) {
      const int totalRows = static_cast<int>(allItems.size()) + 1;
      auto& reg = AppRegistry::instance();
      if (down || up) {
        pendingDeleteId.clear();
        selectedIdx = (selectedIdx + (down ? 1 : totalRows - 1)) % totalRows;
        changed = true;
      } else if (selectedIdx == 0) {
        if (confirm || left || right) {
          const bool nextCompact = !reg.isCompactDrawer();
          reg.setCompactDrawer(nextCompact);
          statusBanner = nextCompact ? "Drawer set to Compact List" : "Drawer set to Card Grid";
          changed = true;
        }
      } else {
        const AppDescriptor* app = allItems[static_cast<size_t>(selectedIdx - 1)];
        if (app) {
          if (confirm) {
            if (!pendingDeleteId.empty() && pendingDeleteId == app->id) {
              delId = app->id;
              delName = app->name;
              pendingDeleteId.clear();
            } else {
              const bool nextEnabled = !reg.isEnabled(app->id);
              reg.setEnabled(app->id, nextEnabled);
              statusBanner = app->name + (nextEnabled ? " shown in Apps" : " hidden from Apps");
              reloadLocked();
              changed = true;
            }
          } else if (right) {
            pendingDeleteId.clear();
            reg.togglePinned(app->id);
            statusBanner = app->name + (reg.isPinned(app->id) ? " pinned to top" : " unpinned");
            reloadLocked();
            changed = true;
          } else if (left) {
            if (app->source == AppSource::Wasm) {
              pendingDeleteId = app->id;
              statusBanner = "Press Select to uninstall " + app->name + " (Back cancels)";
              changed = true;
            } else if (app->supportsWidget) {
              const bool already = (reg.userConfig().activeWidgetId == app->id);
              reg.setActiveWidget(already ? "" : app->id);
              statusBanner = already ? "Dashboard widget cleared" : (app->name + " set as Dashboard widget");
              reloadLocked();
              changed = true;
            }
          }
        }
      }
    }
  }
  if (!delId.empty()) {
    const bool removed = deleteWasmApp(delId);
    {
      RenderLock lock(*this);
      statusBanner = removed ? ("Removed " + delName) : ("Failed to remove " + delName);
      reloadLocked();
    }
    changed = true;
  }
  if (changed) requestUpdate();
}

void AppManagerActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int contentW = safe.width - OUTER_X * 2;

  const int headerY = safe.y + 10;
  renderer.drawText(UI_12_FONT_ID, safe.x + OUTER_X, headerY, "App Manager", true, EpdFontFamily::BOLD);
  char subBuf[40];
  std::snprintf(subBuf, sizeof(subBuf), "%u installed", static_cast<unsigned>(allItems.size()));
  const int sw = renderer.getTextWidth(SMALL_FONT_ID, subBuf);
  renderer.drawText(SMALL_FONT_ID, safe.x + safe.width - OUTER_X - sw, headerY + 6, subBuf, true);

  const int dividerY = headerY + renderer.getLineHeight(UI_12_FONT_ID) + 10;
  renderer.drawLine(safe.x + OUTER_X, dividerY, safe.x + safe.width - OUTER_X, dividerY, true);

  int listTop = dividerY + 12;
  if (!statusBanner.empty()) {
    const int bh = 34;
    renderer.drawRoundedRect(safe.x + OUTER_X, listTop, contentW, bh, 2, 6, true);
    const std::string msg = renderer.truncatedText(SMALL_FONT_ID, statusBanner.c_str(), contentW - 18);
    renderer.drawText(SMALL_FONT_ID, safe.x + OUTER_X + 10, listTop + 8, msg.c_str(), true, EpdFontFamily::BOLD);
    listTop += bh + 10;
  }

  const int totalRows = static_cast<int>(allItems.size()) + 1;
  const int safeBottom = safe.y + safe.height;
  constexpr int SCROLLBAR_W = 5;
  constexpr int SCROLLBAR_GAP = 6;
  const int helpY = safeBottom - 24;
  constexpr int FOOTER_H = 22;
  const int footerY = helpY - FOOTER_H - 4;
  const int listBottom = footerY - 6;
  const int rowH = 62;
  const int rowGap = 8;
  const int maxVisible = std::max(1, (listBottom - listTop + rowGap) / (rowH + rowGap));
  const int trackH = std::max(rowH, maxVisible * rowH + (maxVisible - 1) * rowGap);
  const ListScrollMetrics scroll = computeRollingScrollMetrics(totalRows, selectedIdx, maxVisible, listTop, trackH);
  const int listW = scroll.overflows ? (contentW - SCROLLBAR_W - SCROLLBAR_GAP) : contentW;
  const auto& reg = AppRegistry::instance();

  int y = listTop;
  for (int row = scroll.startIdx; row < scroll.startIdx + scroll.visibleCount; ++row) {
    const bool selected = (row == selectedIdx);
    const bool fg = efficientui::drawSelectableCard(renderer, safe.x + OUTER_X, y, listW, rowH, CARD_RADIUS,
                                                    selected, /*drawUnselectedBorder=*/true,
                                                    /*unselectedBorderWidth=*/2);

    if (row == 0) {
      renderer.drawText(UI_10_FONT_ID, safe.x + OUTER_X + 14, y + 10, "Apps Drawer Layout", fg, EpdFontFamily::BOLD);
      renderer.drawText(SMALL_FONT_ID, safe.x + OUTER_X + 14, y + 36, "Switch between compact list & cards", fg);
      const char* modeLbl = reg.isCompactDrawer() ? "LIST" : "GRID";
      const int mw = renderer.getTextWidth(SMALL_FONT_ID, modeLbl, EpdFontFamily::BOLD);
      renderer.drawText(SMALL_FONT_ID, safe.x + OUTER_X + listW - 14 - mw, y + 12, modeLbl, fg, EpdFontFamily::BOLD);
      y += rowH + rowGap;
      continue;
    }

    const AppDescriptor* app = allItems[static_cast<size_t>(row - 1)];
    const bool enabled = reg.isEnabled(app->id);
    const bool pinned = reg.isPinned(app->id);
    const bool isWidget = (reg.userConfig().activeWidgetId == app->id);

    std::string title = app->name;
    if (pinned) title = "* " + title;
    const std::string truncTitle = renderer.truncatedText(UI_10_FONT_ID, title.c_str(), listW - 140, EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, safe.x + OUTER_X + 14, y + 10, truncTitle.c_str(), fg, EpdFontFamily::BOLD);

    // Status pill on right
    const char* stateLabel = enabled ? "ON" : "HIDDEN";
    const int stW = renderer.getTextWidth(SMALL_FONT_ID, stateLabel, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, safe.x + OUTER_X + listW - 14 - stW, y + 12, stateLabel, fg,
                      EpdFontFamily::BOLD);

    std::string meta = (app->source == AppSource::Wasm) ? "WASM" : "Native";
    meta += " · ";
    meta += categoryLabel(app->category);
    if (!app->version.empty()) {
      meta += " · v";
      meta += app->version;
    }
    if (isWidget) meta += " · Widget";
    const std::string truncMeta = renderer.truncatedText(SMALL_FONT_ID, meta.c_str(), listW - 28);
    renderer.drawText(SMALL_FONT_ID, safe.x + OUTER_X + 14, y + 36, truncMeta.c_str(), fg);

    y += rowH + rowGap;
  }

  if (scroll.overflows) {
    const int trackX = safe.x + OUTER_X + contentW - SCROLLBAR_W;
    renderer.drawRoundedRect(trackX, listTop, SCROLLBAR_W, trackH, 1, 2, true);
    if (scroll.thumbH > 0) {
      renderer.fillRoundedRect(trackX, scroll.thumbY, SCROLLBAR_W, scroll.thumbH, 2, Color::Black);
    }

    char moreBuf[48];
    if (scroll.hiddenBelow > 0 && scroll.hiddenAbove > 0) {
      std::snprintf(moreBuf, sizeof(moreBuf), "%d above · %d more below", scroll.hiddenAbove, scroll.hiddenBelow);
    } else if (scroll.hiddenBelow > 0) {
      std::snprintf(moreBuf, sizeof(moreBuf), "%d more below", scroll.hiddenBelow);
    } else {
      std::snprintf(moreBuf, sizeof(moreBuf), "%d above · End of list", scroll.hiddenAbove);
    }
    const auto style = (scroll.hiddenBelow > 0) ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    const int tw = renderer.getTextWidth(SMALL_FONT_ID, moreBuf, style);
    const int pillW = std::min(contentW, tw + 44);
    const int pillX = safe.x + OUTER_X + (contentW - pillW) / 2;
    const int midY = footerY + FOOTER_H / 2;
    renderer.drawRoundedRect(pillX, footerY, pillW, FOOTER_H, (scroll.hiddenBelow > 0) ? 2 : 1, 9, true);
    renderer.drawText(SMALL_FONT_ID, pillX + (pillW - tw) / 2,
                      footerY + std::max(1, (FOOTER_H - renderer.getLineHeight(SMALL_FONT_ID)) / 2), moreBuf, true,
                      style);
    if (scroll.hiddenAbove > 0 && scroll.hiddenBelow > 0) {
      drawChevronTriangle(renderer, pillX + 12, midY, false);
      drawChevronTriangle(renderer, pillX + pillW - 12, midY, true);
    } else if (scroll.hiddenBelow > 0) {
      drawChevronTriangle(renderer, pillX + 12, midY, true);
      drawChevronTriangle(renderer, pillX + pillW - 12, midY, true);
    } else {
      drawChevronTriangle(renderer, pillX + 12, midY, false);
      drawChevronTriangle(renderer, pillX + pillW - 12, midY, false);
    }
  }

  // Action help strip above bottom hints
  const char* sideHelp = "< Widget / Remove     > Pin to Top";
  renderer.drawCenteredText(SMALL_FONT_ID, helpY, sideHelp, true);
  (void)metrics;

  const auto hints = mappedInput.mapDirectionalMenuHints("Back", pendingDeleteId.empty() ? "Toggle" : "Delete", "Up",
                                                         "Down", "<", ">");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  renderer.displayBuffer();
}

}  // namespace apps
