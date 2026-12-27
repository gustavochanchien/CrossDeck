#include "QrExportActivity.h"

#include <GfxRenderer.h>

#include <algorithm>
#include <cstdio>

#include "QrExportChunker.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/QrUtils.h"

namespace apps {

QrExportActivity::QrExportActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string title,
                                   std::string payload, std::string subtitle)
    : Activity("QrExport", renderer, mappedInput),
      title(std::move(title)),
      subtitle(std::move(subtitle)),
      rawBytes(payload.size()),
      chunks(chunkQrPayload(payload)) {}

void QrExportActivity::onEnter() {
  Activity::onEnter();
  pageIndex = 0;
  requestUpdate();
}

void QrExportActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return;
  }

  if (chunks.size() <= 1) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      finish();
    }
    return;
  }

  const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
  const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
  const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
  const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);
  const bool next = mappedInput.wasPressed(navDown) || mappedInput.wasPressed(navRight) ||
                    mappedInput.wasReleased(MappedInputManager::Button::Confirm);
  const bool prev = mappedInput.wasPressed(navUp) || mappedInput.wasPressed(navLeft);
  if (next || prev) {
    {
      RenderLock lock(*this);
      pageIndex = (pageIndex + (next ? 1 : chunks.size() - 1)) % chunks.size();
    }
    requestUpdate();
  }
}

void QrExportActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  constexpr int PAD_X = 22;

  const int headerY = safe.y + 10;
  const std::string heading = title.empty() ? "QR Export" : title;
  renderer.drawText(UI_12_FONT_ID, safe.x + PAD_X, headerY, heading.c_str(), true, EpdFontFamily::BOLD);

  char pageBuf[32];
  if (chunks.empty()) {
    std::snprintf(pageBuf, sizeof(pageBuf), "Empty");
  } else {
    std::snprintf(pageBuf, sizeof(pageBuf), "%u / %u", static_cast<unsigned>(pageIndex + 1),
                  static_cast<unsigned>(chunks.size()));
  }
  const int pw = renderer.getTextWidth(UI_10_FONT_ID, pageBuf, EpdFontFamily::BOLD);
  renderer.drawText(UI_10_FONT_ID, safe.x + safe.width - PAD_X - pw, headerY + 4, pageBuf, true, EpdFontFamily::BOLD);

  const int dividerY = headerY + renderer.getLineHeight(UI_12_FONT_ID) + 10;
  renderer.drawLine(safe.x + PAD_X, dividerY, safe.x + safe.width - PAD_X, dividerY, true);

  const int bodyTop = dividerY + 18;
  const int bodyBottom = safe.y + safe.height - metrics.buttonHintsHeight - 16;
  const int bodyH = std::max(120, bodyBottom - bodyTop);

  if (chunks.empty()) {
    renderer.drawCenteredText(UI_10_FONT_ID, bodyTop + bodyH / 2 - 12, "Nothing to export yet.", true);
  } else {
    // Keep generous white quiet-zone around QR for instant phone camera scanning
    const int maxQrDim = std::min({safe.width - PAD_X * 2 - 24, bodyH - 92, 360});
    const int qrDim = std::max(160, maxQrDim);
    const int qrX = safe.x + (safe.width - qrDim) / 2;
    const int qrY = bodyTop + 8;

    renderer.drawRoundedRect(qrX - 10, qrY - 10, qrDim + 20, qrDim + 20, 2, 10, true);
    QrUtils::drawQrCode(renderer, Rect(qrX, qrY, qrDim, qrDim), chunks[pageIndex]);

    int textY = qrY + qrDim + 24;
    const std::string hint = subtitle.empty() ? "Scan with your phone camera (no Wi-Fi needed)" : subtitle;
    renderer.drawCenteredText(UI_10_FONT_ID, textY, hint.c_str(), true);
    textY += renderer.getLineHeight(UI_10_FONT_ID) + 6;

    char metaBuf[64];
    if (chunks.size() > 1) {
      std::snprintf(metaBuf, sizeof(metaBuf), "Part %u of %u  ·  %u bytes total", static_cast<unsigned>(pageIndex + 1),
                    static_cast<unsigned>(chunks.size()), static_cast<unsigned>(rawBytes));
    } else {
      std::snprintf(metaBuf, sizeof(metaBuf), "%u bytes  ·  Direct QR payload", static_cast<unsigned>(rawBytes));
    }
    renderer.drawCenteredText(SMALL_FONT_ID, textY, metaBuf, true);
  }

  const auto hints =
      chunks.size() > 1 ? mappedInput.mapMenuHints("Back", "Next", "Prev", "Next", "<", ">")
                        : mappedInput.mapMenuHints("Back", "Done", "", "");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  renderer.displayBuffer();
}

}  // namespace apps
