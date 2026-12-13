#include "QrWalletActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>

#include "components/UITheme.h"
#include "fontIds.h"
#include "util/EfficientUi.h"
#include "util/QrUtils.h"

namespace apps {
namespace {
constexpr int OUTER_X = 34;
constexpr int CARD_RADIUS = 10;
}  // namespace

void QrWalletActivity::onEnter() {
  Activity::onEnter();
  mode = Mode::List;
  selectedIdx = 0;
  pendingDeleteId.clear();
  reloadItems();
  requestUpdate();
}

void QrWalletActivity::reloadItems() {
  qrwallet::loadItems(items);
  if (selectedIdx >= static_cast<int>(items.size())) {
    selectedIdx = items.empty() ? 0 : static_cast<int>(items.size()) - 1;
  }
}

void QrWalletActivity::loop() {
  const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
  const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
  const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
  const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);

  if (mode == Mode::ShowQr) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      mode = Mode::List;
      requestUpdate();
      return;
    }
    if (!items.empty()) {
      if (mappedInput.wasPressed(navRight) || mappedInput.wasPressed(navDown)) {
        selectedIdx = (selectedIdx + 1) % static_cast<int>(items.size());
        requestUpdate();
        return;
      }
      if (mappedInput.wasPressed(navLeft) || mappedInput.wasPressed(navUp)) {
        selectedIdx = (selectedIdx + static_cast<int>(items.size()) - 1) % static_cast<int>(items.size());
        requestUpdate();
        return;
      }
    }
    return;
  }

  // List mode
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (!pendingDeleteId.empty()) {
      pendingDeleteId.clear();
      requestUpdate();
      return;
    }
    finish();
    return;
  }

  if (items.empty()) return;

  if (mappedInput.wasPressed(navDown)) {
    pendingDeleteId.clear();
    selectedIdx = (selectedIdx + 1) % static_cast<int>(items.size());
    requestUpdate();
    return;
  }
  if (mappedInput.wasPressed(navUp)) {
    pendingDeleteId.clear();
    selectedIdx = (selectedIdx + static_cast<int>(items.size()) - 1) % static_cast<int>(items.size());
    requestUpdate();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    pendingDeleteId.clear();
    mode = Mode::ShowQr;
    requestUpdate();
    return;
  }
  // Side < toggles pin
  if (mappedInput.wasPressed(navLeft)) {
    pendingDeleteId.clear();
    const std::string id = items[static_cast<size_t>(selectedIdx)].id;
    qrwallet::togglePin(id);
    reloadItems();
    requestUpdate();
    return;
  }
  // Side > deletes (2-press confirmation)
  if (mappedInput.wasPressed(navRight)) {
    const std::string id = items[static_cast<size_t>(selectedIdx)].id;
    if (pendingDeleteId == id) {
      qrwallet::deleteItem(id);
      pendingDeleteId.clear();
      reloadItems();
    } else {
      pendingDeleteId = id;
    }
    requestUpdate();
    return;
  }
}

void QrWalletActivity::renderList() {
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int contentW = safe.width - OUTER_X * 2;
  const int headerY = safe.y + 8;

  renderer.drawText(UI_12_FONT_ID, safe.x + OUTER_X, headerY, "QR Wallet", true, EpdFontFamily::BOLD);
  char cntBuf[24];
  std::snprintf(cntBuf, sizeof(cntBuf), "%u saved", static_cast<unsigned>(items.size()));
  const int cw = renderer.getTextWidth(SMALL_FONT_ID, cntBuf);
  renderer.drawText(SMALL_FONT_ID, safe.x + safe.width - OUTER_X - cw, headerY + 6, cntBuf, true);

  const int divY = headerY + renderer.getLineHeight(UI_12_FONT_ID) + 10;
  renderer.drawLine(safe.x + OUTER_X, divY, safe.x + safe.width - OUTER_X, divY, true);

  const int listTop = divY + 14;
  const int listBottom = safe.y + safe.height - metrics.buttonHintsHeight - 36;

  if (items.empty()) {
    const int boxH = 190;
    const int boxY = listTop + std::max(10, (listBottom - listTop - boxH) / 2);
    renderer.drawRoundedRect(safe.x + OUTER_X, boxY, contentW, boxH, 2, 12, true);
    renderer.drawCenteredText(UI_12_FONT_ID, boxY + 34, "No QR codes saved yet", true, EpdFontFamily::BOLD);
    renderer.drawCenteredText(UI_10_FONT_ID, boxY + 80, "Open the Companion App -> QR tab", true);
    renderer.drawCenteredText(UI_10_FONT_ID, boxY + 108, "to create a link, Wi-Fi code, or", true);
    renderer.drawCenteredText(UI_10_FONT_ID, boxY + 136, "clean up a photo of a QR code.", true);
  } else {
    int y = listTop;
    if (!pendingDeleteId.empty()) {
      const char* warn = "Press > again to delete, or Back to cancel";
      const int ww = renderer.getTextWidth(SMALL_FONT_ID, warn, EpdFontFamily::BOLD);
      renderer.drawText(SMALL_FONT_ID, safe.x + std::max(OUTER_X, (safe.width - ww) / 2), y, warn, true,
                        EpdFontFamily::BOLD);
      y += renderer.getLineHeight(SMALL_FONT_ID) + 10;
    }

    const int rowH = 66;
    const int gap = 10;
    const int maxVisible = std::max(1, (listBottom - y) / (rowH + gap));
    const int startIdx = std::max(0, selectedIdx - maxVisible + 1);

    for (int i = startIdx; i < static_cast<int>(items.size()) && i < startIdx + maxVisible; ++i) {
      const auto& item = items[static_cast<size_t>(i)];
      const bool sel = (i == selectedIdx);
      const bool fg = efficientui::drawSelectableCard(renderer, safe.x + OUTER_X, y, contentW, rowH, CARD_RADIUS, sel,
                                                      /*drawUnselectedBorder=*/true, /*unselectedBorderWidth=*/1);

      std::string title = item.pinned ? ("* " + item.label) : item.label;
      title = renderer.truncatedText(UI_10_FONT_ID, title.c_str(), contentW - 110, EpdFontFamily::BOLD);
      renderer.drawText(UI_10_FONT_ID, safe.x + OUTER_X + 14, y + 10, title.c_str(), fg, EpdFontFamily::BOLD);

      std::string cat = item.category;
      for (char& c : cat) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
      const int catW = renderer.getTextWidth(SMALL_FONT_ID, cat.c_str(), EpdFontFamily::BOLD);
      renderer.drawText(SMALL_FONT_ID, safe.x + OUTER_X + contentW - 14 - catW, y + 12, cat.c_str(), fg,
                        EpdFontFamily::BOLD);

      const std::string sub = renderer.truncatedText(SMALL_FONT_ID, item.payload.c_str(), contentW - 28);
      renderer.drawText(SMALL_FONT_ID, safe.x + OUTER_X + 14, y + 38, sub.c_str(), fg);

      y += rowH + gap;
    }
  }

  const char* help = "< Pin to top     > Delete";
  const int hw = renderer.getTextWidth(SMALL_FONT_ID, help);
  renderer.drawText(SMALL_FONT_ID, safe.x + (safe.width - hw) / 2, safe.y + safe.height - metrics.buttonHintsHeight - 28,
                    help, true);

  const auto hints = mappedInput.mapDirectionalMenuHints("Back", items.empty() ? "" : "Show QR", "Up", "Down", "<", ">");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void QrWalletActivity::renderFullQr() {
  renderer.clearScreen(0xFF);
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int contentW = safe.width - OUTER_X * 2;
  const auto& item = items[static_cast<size_t>(selectedIdx)];

  const int headerY = safe.y + 10;
  const std::string title = renderer.truncatedText(UI_12_FONT_ID, item.label.c_str(), contentW - 70, EpdFontFamily::BOLD);
  renderer.drawText(UI_12_FONT_ID, safe.x + OUTER_X, headerY, title.c_str(), true, EpdFontFamily::BOLD);

  char idxBuf[24];
  std::snprintf(idxBuf, sizeof(idxBuf), "%d / %u", selectedIdx + 1, static_cast<unsigned>(items.size()));
  const int iw = renderer.getTextWidth(SMALL_FONT_ID, idxBuf);
  renderer.drawText(SMALL_FONT_ID, safe.x + safe.width - OUTER_X - iw, headerY + 6, idxBuf, true);

  const int topY = headerY + renderer.getLineHeight(UI_12_FONT_ID) + 22;
  const int bottomLimit = safe.y + safe.height - metrics.buttonHintsHeight - 72;
  const int maxQr = std::min(contentW - 24, std::max(180, bottomLimit - topY));
  const int qrSize = std::min(400, maxQr);
  const int qrX = safe.x + (safe.width - qrSize) / 2;
  const int qrY = topY + std::max(0, (bottomLimit - topY - qrSize) / 2);

  // Clean quiet zone around scannable 1-bit QR code
  renderer.fillRect(qrX - 12, qrY - 12, qrSize + 24, qrSize + 24, false);
  if (!QrUtils::drawQrCode(renderer, Rect(qrX, qrY, qrSize, qrSize), item.payload)) {
    renderer.drawCenteredText(UI_10_FONT_ID, qrY + qrSize / 2 - 10, tr(STR_QR_TOO_LARGE), true);
  }

  const std::string preview = renderer.truncatedText(SMALL_FONT_ID, item.payload.c_str(), contentW);
  const int pw = renderer.getTextWidth(SMALL_FONT_ID, preview.c_str());
  renderer.drawText(SMALL_FONT_ID, safe.x + (safe.width - pw) / 2, qrY + qrSize + 20, preview.c_str(), true);

  const auto hints = mappedInput.mapMenuHints("Menu", "", items.size() > 1 ? "Prev" : "",
                                              items.size() > 1 ? "Next" : "", items.size() > 1 ? "<" : "",
                                              items.size() > 1 ? ">" : "");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  // Crisp HALF_REFRESH so phone camera scans the QR immediately with zero ghosting!
  renderer.displayBuffer(HalDisplay::HALF_REFRESH);
}

void QrWalletActivity::render(RenderLock&&) {
  if (mode == Mode::ShowQr && !items.empty()) {
    renderFullQr();
  } else {
    renderList();
  }
}

}  // namespace apps
