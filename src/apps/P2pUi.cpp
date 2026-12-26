#include "P2pUi.h"

#include <GfxRenderer.h>

#include <cstdio>
#include <string>

#include "MappedInputManager.h"
#include "P2pLink.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/EfficientUi.h"

namespace p2p {

void drawGameHeader(GfxRenderer& renderer, const char* title, const char* subtitle) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const Rect content = UITheme::getContentArea(renderer);
  const int innerW = content.width - 2 * metrics.headerSidePadding;
  const int titleW = title ? renderer.getTextWidth(UI_12_FONT_ID, title, EpdFontFamily::BOLD) : 0;
  const bool centered = metrics.headerTitleAlign == 1;
  const int maxSubW = centered ? ((innerW - titleW) / 2 - 10) : (innerW - titleW - 10);
  std::string fittedSub;
  const char* subPtr = nullptr;
  if (subtitle && subtitle[0] != '\0' && maxSubW > 0) {
    fittedSub = renderer.truncatedText(SMALL_FONT_ID, subtitle, maxSubW);
    if (!fittedSub.empty()) subPtr = fittedSub.c_str();
  }
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, w, metrics.headerHeight}, title, subPtr);
}

void drawModePickerScreen(GfxRenderer& renderer, const MappedInputManager& mappedInput, const char* title,
                          const char* subtitle, const int selectedIdx) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();

  drawGameHeader(renderer, title, subtitle);

  static constexpr const char* kTitles[3] = {
      "Solo vs CPU",
      "Pass & Play (2P)",
      "ESP-NOW P2P (2x X3)",
  };
  static constexpr const char* kDescs[3] = {
      "Play offline against built-in AI",
      "Two players sharing this X3",
      "Direct wireless link — no Wi-Fi router needed",
  };

  int y = metrics.topPadding + metrics.headerHeight + 28;
  const int cardX = 34;
  const int cardW = w - 68;

  for (int i = 0; i < 3; ++i) {
    const bool sel = (i == selectedIdx);
    const bool fg = efficientui::drawSelectableCard(renderer, cardX, y, cardW, 78, 10, sel,
                                                    /*drawUnselectedBorder=*/true, /*unselectedBorderWidth=*/2,
                                                    /*fillUnselectedWhite=*/true);
    renderer.drawText(UI_12_FONT_ID, cardX + 18, y + 14, kTitles[i], fg, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, cardX + 18, y + 46, kDescs[i], fg);
    y += 94;
  }

  renderer.drawCenteredText(SMALL_FONT_ID, h - 86, "Tip: Open ESP-NOW P2P on two X3 devices to auto-pair!");

  const bool sideHoriz = mappedInput.usesHorizontalSideButtonsInMenus();
  const auto hints = mappedInput.mapMenuHints("Back", "Start", sideHoriz ? "Up" : "^", sideHoriz ? "Down" : "v");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
}

void drawP2pLobbyScreen(GfxRenderer& renderer, const MappedInputManager& mappedInput, const char* title,
                        const P2pLink& link) {
  const int w = renderer.getScreenWidth();
  const int h = renderer.getScreenHeight();

  drawGameHeader(renderer, title, "ESP-NOW P2P");

  char selfId[16];
  link.formatSelfShort(selfId, sizeof(selfId));
  char line[64];

  const int boxX = 36;
  const int boxW = w - 72;
  const int boxY = h / 2 - 90;
  renderer.drawRoundedRect(boxX, boxY, boxW, 170, 2, 10, true);

  if (link.state() == LinkState::Error) {
    const char* errTitle = "ESP-NOW Init Failed";
    const char* errSub = "Try Solo or Pass & Play mode.";
    if (link.failure() == LinkFailure::DeliveryFailed) {
      errTitle = "Peer Unreachable";
      errSub = "Packet delivery failed. Return to menu.";
    } else if (link.failure() == LinkFailure::PeerLost) {
      errTitle = "Connection Lost";
      errSub = "Peer stopped responding.";
    }
    renderer.drawCenteredText(UI_12_FONT_ID, boxY + 34, errTitle, true, EpdFontFamily::BOLD);
    renderer.drawCenteredText(UI_10_FONT_ID, boxY + 78, errSub);
    const auto labels = mappedInput.mapLabels("Back", "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  } else if (link.hasPendingInvite()) {
    char peerId[16];
    link.formatPeerShort(peerId, sizeof(peerId));
    std::snprintf(line, sizeof(line), "Join Peer X3-%s?", peerId);
    renderer.drawCenteredText(UI_12_FONT_ID, boxY + 26, line, true, EpdFontFamily::BOLD);
    std::snprintf(line, sizeof(line), "Your Device ID: X3-%s  (Ch 1)", selfId);
    renderer.drawCenteredText(UI_10_FONT_ID, boxY + 68, line);
    renderer.drawCenteredText(SMALL_FONT_ID, boxY + 108, "Confirm the peer ID before pairing.");
    const auto labels = mappedInput.mapLabels("Decline", "Pair", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  } else {
    renderer.drawCenteredText(UI_12_FONT_ID, boxY + 26, "Searching for nearby X3...", true, EpdFontFamily::BOLD);
    std::snprintf(line, sizeof(line), "Your Device ID: X3-%s  (Ch 1)", selfId);
    renderer.drawCenteredText(UI_10_FONT_ID, boxY + 68, line);
    if (link.failure() == LinkFailure::HandshakeTimeout) {
      renderer.drawCenteredText(SMALL_FONT_ID, boxY + 106, "Pairing timed out — still searching...");
      renderer.drawCenteredText(SMALL_FONT_ID, boxY + 128, "Make sure the peer accepted on screen.");
    } else {
      renderer.drawCenteredText(SMALL_FONT_ID, boxY + 106, "Open this same game in ESP-NOW P2P");
      renderer.drawCenteredText(SMALL_FONT_ID, boxY + 128, "on a second X3 to pair.");
    }
    const auto labels = mappedInput.mapLabels("Cancel", "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }
}

}  // namespace p2p
