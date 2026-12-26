#include "DailyQuotesActivity.h"

#include <GfxRenderer.h>

#include <algorithm>
#include <cstdio>

#include "components/UITheme.h"
#include "fontIds.h"
#include "util/EfficientUi.h"

namespace apps {
namespace {
constexpr int OUTER_X = 34;
constexpr int CARD_RADIUS = 12;
}  // namespace

void DailyQuotesActivity::onEnter() {
  Activity::onEnter();
  mode = Mode::Card;
  selectedRow = 0;
  reloadData();
  requestUpdate();
}

void DailyQuotesActivity::reloadData() {
  daily::ensureSeeded();
  daily::DailySnippet nextCurrent;
  daily::DailyConfig nextConfig;
  std::vector<daily::QuoteSourceFile> nextSources;
  daily::resolveCurrentSnippet(false, nextCurrent);
  daily::loadConfig(nextConfig);
  daily::listSourceFiles(nextSources, &nextConfig);
  RenderLock lock(*this);
  config = std::move(nextConfig);
  sources = std::move(nextSources);
  current = std::move(nextCurrent);
}

void DailyQuotesActivity::persistEnabledFiles() {
  {
    RenderLock lock(*this);
    config.hasExplicitFileSelection = true;
    config.enabledFiles.clear();
    for (const auto& s : sources) {
      if (s.enabled) config.enabledFiles.push_back(s.fileName);
    }
  }
  daily::saveConfig(config);
  daily::DailySnippet nextCurrent;
  daily::resolveCurrentSnippet(false, nextCurrent);
  RenderLock lock(*this);
  current = std::move(nextCurrent);
}

void DailyQuotesActivity::loop() {
  const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
  const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
  const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
  const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);

  if (mode == Mode::Card) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      finish();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      std::vector<daily::QuoteSourceFile> nextSources;
      daily::listSourceFiles(nextSources, &config);
      {
        RenderLock lock(*this);
        mode = Mode::Settings;
        selectedRow = 0;
        sources = std::move(nextSources);
      }
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navRight) || mappedInput.wasPressed(navDown)) {
      daily::DailySnippet next;
      daily::stepSnippet(1, next);
      {
        RenderLock lock(*this);
        current = std::move(next);
      }
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navLeft) || mappedInput.wasPressed(navUp)) {
      daily::DailySnippet next;
      daily::stepSnippet(-1, next);
      {
        RenderLock lock(*this);
        current = std::move(next);
      }
      requestUpdate();
      return;
    }
    return;
  }

  // Settings mode: Row 0 = Rotate Cadence, Row 1 = Show on Sleep Screen, Rows 2..N = /quotes files
  const int totalRows = 2 + static_cast<int>(sources.size());
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    daily::DailySnippet next;
    daily::resolveCurrentSnippet(false, next);
    {
      RenderLock lock(*this);
      mode = Mode::Card;
      current = std::move(next);
    }
    requestUpdate();
    return;
  }
  if (mappedInput.wasPressed(navDown)) {
    {
      RenderLock lock(*this);
      selectedRow = (selectedRow + 1) % totalRows;
    }
    requestUpdate();
    return;
  }
  if (mappedInput.wasPressed(navUp)) {
    {
      RenderLock lock(*this);
      selectedRow = (selectedRow + totalRows - 1) % totalRows;
    }
    requestUpdate();
    return;
  }

  const bool confirm = mappedInput.wasReleased(MappedInputManager::Button::Confirm);
  const bool nextOpt = mappedInput.wasPressed(navRight);
  const bool prevOpt = mappedInput.wasPressed(navLeft);
  if (!confirm && !nextOpt && !prevOpt) return;

  if (selectedRow == 0) {
    {
      RenderLock lock(*this);
      const int delta = prevOpt ? -1 : 1;
      config.cadence = static_cast<daily::RotationCadence>((static_cast<int>(config.cadence) + delta + 5) % 5);
    }
    daily::saveConfig(config);
    requestUpdate();
  } else if (selectedRow == 1) {
    {
      RenderLock lock(*this);
      config.showOnSleepDashboard = !config.showOnSleepDashboard;
    }
    daily::saveConfig(config);
    requestUpdate();
  } else {
    const int srcIdx = selectedRow - 2;
    if (srcIdx >= 0 && srcIdx < static_cast<int>(sources.size())) {
      {
        RenderLock lock(*this);
        sources[static_cast<size_t>(srcIdx)].enabled = !sources[static_cast<size_t>(srcIdx)].enabled;
      }
      persistEnabledFiles();
      requestUpdate();
    }
  }
}

void DailyQuotesActivity::renderCardView() {
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int contentW = safe.width - OUTER_X * 2;
  const int headerY = safe.y + 8;

  renderer.drawText(UI_12_FONT_ID, safe.x + OUTER_X, headerY, "Daily Quotes", true, EpdFontFamily::BOLD);
  const char* cad = daily::cadenceLabel(config.cadence);
  const int cw = renderer.getTextWidth(SMALL_FONT_ID, cad);
  renderer.drawText(SMALL_FONT_ID, safe.x + safe.width - OUTER_X - cw, headerY + 6, cad, true);

  const int divY = headerY + renderer.getLineHeight(UI_12_FONT_ID) + 10;
  renderer.drawLine(safe.x + OUTER_X, divY, safe.x + safe.width - OUTER_X, divY, true);

  const int cardTop = divY + 18;
  const int cardBottom = safe.y + safe.height - metrics.buttonHintsHeight - 18;
  const int cardH = std::max(200, cardBottom - cardTop);
  const Rect card{safe.x + OUTER_X, cardTop, contentW, cardH};

  renderer.fillRoundedRect(card.x, card.y, card.width, card.height, CARD_RADIUS, Color::White);
  renderer.drawRoundedRect(card.x, card.y, card.width, card.height, 2, CARD_RADIUS, true);

  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10H = renderer.getLineHeight(UI_10_FONT_ID);
  const int ui12H = renderer.getLineHeight(UI_12_FONT_ID);

  if (!current.valid) {
    renderer.drawCenteredText(UI_12_FONT_ID, card.y + card.height / 2 - 36, "No quote files enabled", true,
                              EpdFontFamily::BOLD);
    renderer.drawCenteredText(UI_10_FONT_ID, card.y + card.height / 2 + 4, "Press Select to pick files in /quotes",
                              true);
  } else {
    // Source badge top-left
    const std::string srcLbl = renderer.truncatedText(SMALL_FONT_ID, current.sourceLabel.c_str(), contentW - 120,
                                                      EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, card.x + 18, card.y + 16, srcLbl.c_str(), true, EpdFontFamily::BOLD);

    char idxBuf[32];
    std::snprintf(idxBuf, sizeof(idxBuf), "#%u / %u", static_cast<unsigned>(current.index + 1),
                  static_cast<unsigned>(current.totalEntries));
    const int iw = renderer.getTextWidth(SMALL_FONT_ID, idxBuf);
    renderer.drawText(SMALL_FONT_ID, card.x + card.width - 18 - iw, card.y + 16, idxBuf, true);

    const int innerX = card.x + 24;
    const int innerW = card.width - 48;
    const int bodyAreaTop = card.y + 52;
    const int bodyAreaH = std::max(100, card.height - 104);

    const auto bodyLines = renderer.wrappedText(UI_12_FONT_ID, current.body.c_str(), innerW, 10);
    int totalH = static_cast<int>(bodyLines.size()) * (ui12H + 6);
    if (!current.title.empty()) totalH += ui12H + 20;
    if (!current.attribution.empty()) totalH += ui10H + 18;

    int curY = bodyAreaTop + std::max(0, (bodyAreaH - totalH) / 2);

    if (!current.title.empty()) {
      const std::string t = renderer.truncatedText(UI_12_FONT_ID, current.title.c_str(), innerW, EpdFontFamily::BOLD);
      const int tw = renderer.getTextWidth(UI_12_FONT_ID, t.c_str(), EpdFontFamily::BOLD);
      renderer.drawText(UI_12_FONT_ID, innerX + std::max(0, (innerW - tw) / 2), curY, t.c_str(), true,
                        EpdFontFamily::BOLD);
      curY += ui12H + 10;
      renderer.drawLine(innerX + innerW / 4, curY, innerX + (innerW * 3) / 4, curY, true);
      curY += 12;
    }

    for (const auto& ln : bodyLines) {
      const int lw = renderer.getTextWidth(UI_12_FONT_ID, ln.c_str());
      renderer.drawText(UI_12_FONT_ID, innerX + std::max(0, (innerW - lw) / 2), curY, ln.c_str(), true);
      curY += ui12H + 6;
    }

    if (!current.attribution.empty()) {
      curY += 8;
      std::string attr = "— " + current.attribution;
      attr = renderer.truncatedText(UI_10_FONT_ID, attr.c_str(), innerW);
      const int aw = renderer.getTextWidth(UI_10_FONT_ID, attr.c_str());
      renderer.drawText(UI_10_FONT_ID, innerX + std::max(0, (innerW - aw) / 2), curY, attr.c_str(), true);
    }

    const char* footer = config.showOnSleepDashboard ? "Shown on Sleep Dashboard · /quotes/" : "Sleep Dashboard: Off";
    const int fw = renderer.getTextWidth(SMALL_FONT_ID, footer);
    renderer.drawText(SMALL_FONT_ID, card.x + std::max(12, (card.width - fw) / 2), card.y + card.height - smallH - 14,
                      footer, true);
  }

  const auto hints = mappedInput.mapMenuHints("Back", "Sources", "Prev", "Next", "<", ">");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void DailyQuotesActivity::renderSettingsView() {
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int contentW = safe.width - OUTER_X * 2;
  const int headerY = safe.y + 8;

  renderer.drawText(UI_12_FONT_ID, safe.x + OUTER_X, headerY, "Quote Sources & Schedule", true, EpdFontFamily::BOLD);
  const int divY = headerY + renderer.getLineHeight(UI_12_FONT_ID) + 10;
  renderer.drawLine(safe.x + OUTER_X, divY, safe.x + safe.width - OUTER_X, divY, true);

  const int listTop = divY + 12;
  const int listBottom = safe.y + safe.height - metrics.buttonHintsHeight - 36;
  const int rowH = 56;
  const int gap = 8;
  const int totalRows = 2 + static_cast<int>(sources.size());
  const int maxVisible = std::max(1, (listBottom - listTop) / (rowH + gap));
  const int startRow = std::max(0, selectedRow - maxVisible + 1);

  int y = listTop;
  for (int row = startRow; row < totalRows && row < startRow + maxVisible; ++row) {
    const bool sel = (row == selectedRow);
    const bool fg = efficientui::drawSelectableCard(renderer, safe.x + OUTER_X, y, contentW, rowH, 10, sel,
                                                    /*drawUnselectedBorder=*/true, /*unselectedBorderWidth=*/1);

    if (row == 0) {
      renderer.drawText(UI_10_FONT_ID, safe.x + OUTER_X + 14, y + 10, "Rotate New Quote", fg, EpdFontFamily::BOLD);
      renderer.drawText(SMALL_FONT_ID, safe.x + OUTER_X + 14, y + 34, "How often to pick a new entry", fg);
      const char* val = daily::cadenceLabel(config.cadence);
      const int vw = renderer.getTextWidth(UI_10_FONT_ID, val, EpdFontFamily::BOLD);
      renderer.drawText(UI_10_FONT_ID, safe.x + OUTER_X + contentW - 14 - vw, y + 18, val, fg, EpdFontFamily::BOLD);
    } else if (row == 1) {
      renderer.drawText(UI_10_FONT_ID, safe.x + OUTER_X + 14, y + 10, "Show on Sleep Dashboard", fg,
                        EpdFontFamily::BOLD);
      renderer.drawText(SMALL_FONT_ID, safe.x + OUTER_X + 14, y + 34, "Display active quote on sleep screen", fg);
      const char* val = config.showOnSleepDashboard ? "ON" : "OFF";
      const int vw = renderer.getTextWidth(UI_10_FONT_ID, val, EpdFontFamily::BOLD);
      renderer.drawText(UI_10_FONT_ID, safe.x + OUTER_X + contentW - 14 - vw, y + 18, val, fg, EpdFontFamily::BOLD);
    } else {
      const auto& s = sources[static_cast<size_t>(row - 2)];
      std::string title = std::string(s.enabled ? "[x] " : "[ ] ") + s.label;
      title = renderer.truncatedText(UI_10_FONT_ID, title.c_str(), contentW - 110, EpdFontFamily::BOLD);
      renderer.drawText(UI_10_FONT_ID, safe.x + OUTER_X + 14, y + 10, title.c_str(), fg, EpdFontFamily::BOLD);

      char meta[64];
      std::snprintf(meta, sizeof(meta), "/quotes/%s", s.fileName.c_str());
      const std::string clipped = renderer.truncatedText(SMALL_FONT_ID, meta, contentW - 110);
      renderer.drawText(SMALL_FONT_ID, safe.x + OUTER_X + 14, y + 34, clipped.c_str(), fg);

      char cnt[24];
      std::snprintf(cnt, sizeof(cnt), "%u items", static_cast<unsigned>(s.entryCount));
      const int cw = renderer.getTextWidth(SMALL_FONT_ID, cnt);
      renderer.drawText(SMALL_FONT_ID, safe.x + OUTER_X + contentW - 14 - cw, y + 20, cnt, fg);
    }

    y += rowH + gap;
  }

  const char* help = "Drop .txt / .tsv / .csv files into /quotes on SD";
  const int hw = renderer.getTextWidth(SMALL_FONT_ID, help);
  renderer.drawText(SMALL_FONT_ID, safe.x + (safe.width - hw) / 2, safe.y + safe.height - metrics.buttonHintsHeight - 28,
                    help, true);

  const auto hints = mappedInput.mapDirectionalMenuHints("Back", "Toggle", "Up", "Down", "<", ">");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void DailyQuotesActivity::render(RenderLock&&) {
  if (mode == Mode::Settings) {
    renderSettingsView();
  } else {
    renderCardView();
  }
}

}  // namespace apps
