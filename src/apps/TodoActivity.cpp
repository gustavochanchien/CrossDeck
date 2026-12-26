#include "TodoActivity.h"

#include <GfxRenderer.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>

#include "QrExportActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/EfficientUi.h"

namespace apps {
namespace {
constexpr int OUTER_X = 34;
constexpr int CARD_RADIUS = 10;
}  // namespace

void TodoActivity::onEnter() {
  Activity::onEnter();
  selectedIdx = 0;
  reload();
  requestUpdate();
}

void TodoActivity::reload() {
  todo::TodoList next;
  todo::loadList(next);
  size_t nextOpen = 0;
  size_t nextDone = 0;
  for (const auto& item : next.items) {
    if (item.done) nextDone++;
    else nextOpen++;
  }
  RenderLock lock(*this);
  list = std::move(next);
  openCount = nextOpen;
  doneCount = nextDone;
  const int rows = totalRows();
  if (selectedIdx >= rows) selectedIdx = rows > 0 ? rows - 1 : 0;
}

int TodoActivity::totalRows() const {
  return static_cast<int>(list.items.size()) + (doneCount > 0 ? 1 : 0);
}

void TodoActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return;
  }

  const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
  const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
  const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
  const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);

  // Side > exports open tasks via Zero-Wi-Fi QR code
  if (mappedInput.wasPressed(navRight)) {
    auto qrAct = makeUniqueNoThrow<QrExportActivity>(renderer, mappedInput, "To-Do QR Export",
                                                     todo::formatOpenTasksForQr(list),
                                                     "Scan with phone (no Wi-Fi needed)");
    if (qrAct) {
      startActivityForResult(std::move(qrAct), [this](const ActivityResult&) { requestUpdate(); });
    }
    return;
  }

  const int rows = totalRows();
  if (rows <= 0) return;

  const bool down = mappedInput.wasPressed(navDown);
  const bool up = mappedInput.wasPressed(navUp);
  if (down || up) {
    {
      RenderLock lock(*this);
      selectedIdx = (selectedIdx + (down ? 1 : rows - 1)) % rows;
    }
    requestUpdate();
    return;
  }

  const bool isClearRow = (doneCount > 0 && selectedIdx == static_cast<int>(list.items.size()));
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (isClearRow) {
      todo::clearCompleted();
      reload();
      requestUpdate();
      return;
    }
    const std::string id = list.items[static_cast<size_t>(selectedIdx)].id;
    todo::toggleDone(id);
    reload();
    requestUpdate();
    return;
  }

  // Side < toggles high-priority star on selected item
  if (mappedInput.wasPressed(navLeft) && !isClearRow) {
    const std::string id = list.items[static_cast<size_t>(selectedIdx)].id;
    todo::togglePriority(id);
    reload();
    requestUpdate();
    return;
  }
}

void TodoActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int contentW = safe.width - OUTER_X * 2;
  const int headerY = safe.y + 8;

  renderer.drawText(UI_12_FONT_ID, safe.x + OUTER_X, headerY, "To-Do List", true, EpdFontFamily::BOLD);
  char cntBuf[36];
  std::snprintf(cntBuf, sizeof(cntBuf), "%u open · %u done", static_cast<unsigned>(openCount),
                static_cast<unsigned>(doneCount));
  const int cw = renderer.getTextWidth(SMALL_FONT_ID, cntBuf);
  renderer.drawText(SMALL_FONT_ID, safe.x + safe.width - OUTER_X - cw, headerY + 6, cntBuf, true);

  const int divY = headerY + renderer.getLineHeight(UI_12_FONT_ID) + 10;
  renderer.drawLine(safe.x + OUTER_X, divY, safe.x + safe.width - OUTER_X, divY, true);

  const int listTop = divY + 14;
  const int listBottom = safe.y + safe.height - metrics.buttonHintsHeight - 36;
  const int rows = totalRows();

  if (rows == 0) {
    const int boxH = 180;
    const int boxY = listTop + std::max(10, (listBottom - listTop - boxH) / 2);
    renderer.drawRoundedRect(safe.x + OUTER_X, boxY, contentW, boxH, 2, 12, true);
    renderer.drawCenteredText(UI_12_FONT_ID, boxY + 34, "No tasks yet!", true, EpdFontFamily::BOLD);
    renderer.drawCenteredText(UI_10_FONT_ID, boxY + 80, "Add tasks in the Companion App ->", true);
    renderer.drawCenteredText(UI_10_FONT_ID, boxY + 108, "To-Do tab (syncs on update over Wi-Fi).", true);
  } else {
    const int rowH = 58;
    const int gap = 8;
    const int maxVisible = std::max(1, (listBottom - listTop) / (rowH + gap));
    const int startIdx = std::max(0, selectedIdx - maxVisible + 1);
    int y = listTop;

    for (int i = startIdx; i < rows && i < startIdx + maxVisible; ++i) {
      const bool sel = (i == selectedIdx);
      const bool fg = efficientui::drawSelectableCard(renderer, safe.x + OUTER_X, y, contentW, rowH, CARD_RADIUS, sel,
                                                      /*drawUnselectedBorder=*/true, /*unselectedBorderWidth=*/1);

      if (doneCount > 0 && i == static_cast<int>(list.items.size())) {
        char clr[48];
        std::snprintf(clr, sizeof(clr), "Clear %u completed task%s", static_cast<unsigned>(doneCount),
                      doneCount == 1 ? "" : "s");
        const int tw = renderer.getTextWidth(UI_10_FONT_ID, clr, EpdFontFamily::BOLD);
        renderer.drawText(UI_10_FONT_ID, safe.x + OUTER_X + (contentW - tw) / 2, y + 18, clr, fg, EpdFontFamily::BOLD);
      } else {
        const auto& item = list.items[static_cast<size_t>(i)];
        // Crisp 20x20 checkbox
        const int cbX = safe.x + OUTER_X + 14;
        const int cbY = y + (rowH - 20) / 2;
        renderer.drawRoundedRect(cbX, cbY, 20, 20, 2, 4, fg);
        if (item.done) {
          renderer.drawLine(cbX + 4, cbY + 10, cbX + 8, cbY + 15, 2, fg);
          renderer.drawLine(cbX + 8, cbY + 15, cbX + 16, cbY + 5, 2, fg);
        }

        const int tx = cbX + 30;
        const int tw = contentW - (tx - (safe.x + OUTER_X)) - 14;
        std::string label = (item.priority && !item.done) ? ("* " + item.text) : item.text;
        label = renderer.truncatedText(UI_10_FONT_ID, label.c_str(), tw,
                                       item.priority && !item.done ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
        const int textY = y + (rowH - renderer.getLineHeight(UI_10_FONT_ID)) / 2;
        renderer.drawText(UI_10_FONT_ID, tx, textY, label.c_str(), fg,
                          item.priority && !item.done ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
        if (item.done) {
          const int lw = renderer.getTextWidth(UI_10_FONT_ID, label.c_str());
          const int strikeY = textY + renderer.getLineHeight(UI_10_FONT_ID) / 2;
          renderer.drawLine(tx, strikeY, tx + lw, strikeY, fg);
        }
      }
      y += rowH + gap;
    }
  }

  const char* help = "< Star Priority     > Export Open QR";
  const int hw = renderer.getTextWidth(SMALL_FONT_ID, help);
  renderer.drawText(SMALL_FONT_ID, safe.x + (safe.width - hw) / 2, safe.y + safe.height - metrics.buttonHintsHeight - 28,
                    help, true);

  const bool sideHoriz = mappedInput.usesHorizontalSideButtonsInMenus();
  const auto hints = mappedInput.mapMenuHints("Back", rows > 0 ? "Toggle" : "", sideHoriz ? "Up" : "^",
                                              sideHoriz ? "Down" : "v", "<", "QR>");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

}  // namespace apps
