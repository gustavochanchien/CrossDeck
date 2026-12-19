#include "AnkiActivity.h"

#include <GfxRenderer.h>
#include <HalGPIO.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>
#include <sstream>

#include "apps/QrExportActivity.h"
#include "util/BeginnerHanziBitmaps.h"

#include "components/UITheme.h"
#include "fontIds.h"
#include "util/EfficientUi.h"

namespace {
constexpr int OUTER_X = 34;
constexpr int CARD_RADIUS = 12;

bool decodeUtf8Codepoint(const std::string& s, size_t& pos, uint32_t& outCp) {
  if (pos >= s.size()) return false;
  const unsigned char c0 = static_cast<unsigned char>(s[pos]);
  if (c0 < 0x80) {
    outCp = c0;
    pos += 1;
    return true;
  }
  if ((c0 & 0xE0) == 0xC0 && pos + 1 < s.size()) {
    outCp = ((c0 & 0x1Fu) << 6) | (static_cast<unsigned char>(s[pos + 1]) & 0x3Fu);
    pos += 2;
    return true;
  }
  if ((c0 & 0xF0) == 0xE0 && pos + 2 < s.size()) {
    outCp = ((c0 & 0x0Fu) << 12) | ((static_cast<unsigned char>(s[pos + 1]) & 0x3Fu) << 6) |
            (static_cast<unsigned char>(s[pos + 2]) & 0x3Fu);
    pos += 3;
    return true;
  }
  if ((c0 & 0xF8) == 0xF0 && pos + 3 < s.size()) {
    outCp = ((c0 & 0x07u) << 18) | ((static_cast<unsigned char>(s[pos + 1]) & 0x3Fu) << 12) |
            ((static_cast<unsigned char>(s[pos + 2]) & 0x3Fu) << 6) |
            (static_cast<unsigned char>(s[pos + 3]) & 0x3Fu);
    pos += 4;
    return true;
  }
  pos += 1;
  outCp = '?';
  return true;
}

// If `line` consists solely of Hanzi characters present in our built-in bitmap table (plus optional spaces),
// returns those glyph pointers so we can render crisp giant flashcard characters without needing an SD CJK font.
bool extractHanziLineGlyphs(const std::string& line, std::vector<const uint8_t*>& outGlyphs) {
  outGlyphs.clear();
  size_t pos = 0;
  uint32_t cp = 0;
  while (decodeUtf8Codepoint(line, pos, cp)) {
    if (cp == ' ' || cp == '\t') continue;
    const uint8_t* bm = anki::findBeginnerHanziBitmap(cp);
    if (!bm) {
      outGlyphs.clear();
      return false;
    }
    outGlyphs.push_back(bm);
  }
  return !outGlyphs.empty();
}

void drawHanziBitmap(GfxRenderer& renderer, const uint8_t* bm, const int x, const int y, const int scale) {
  for (int row = 0; row < anki::HANZI_GLYPH_SIZE; ++row) {
    const uint8_t* rowPtr = bm + row * anki::HANZI_GLYPH_ROW_BYTES;
    int col = 0;
    while (col < anki::HANZI_GLYPH_SIZE) {
      const bool on = ((rowPtr[col >> 3] >> (7 - (col & 7))) & 1u) != 0;
      if (!on) {
        col++;
        continue;
      }
      int runEnd = col + 1;
      while (runEnd < anki::HANZI_GLYPH_SIZE && ((rowPtr[runEnd >> 3] >> (7 - (runEnd & 7))) & 1u) != 0) {
        runEnd++;
      }
      renderer.fillRect(x + col * scale, y + row * scale, (runEnd - col) * scale, scale, true);
      col = runEnd;
    }
  }
}

std::vector<std::string> wrapLines(const GfxRenderer& renderer, const int fontId, const std::string& text,
                                   const int maxWidth, const size_t maxLines) {
  std::vector<std::string> lines;
  if (text.empty() || maxWidth <= 20) return lines;

  size_t pos = 0;
  while (pos <= text.size() && lines.size() < maxLines) {
    size_t nl = text.find('\n', pos);
    const std::string para = (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);

    if (para.empty()) {
      if (!lines.empty()) lines.emplace_back("");
    } else {
      std::string cur;
      size_t p = 0;
      while (p < para.size() && lines.size() < maxLines) {
        while (p < para.size() && para[p] == ' ') p++;
        if (p >= para.size()) break;
        size_t end = p;
        while (end < para.size() && para[end] != ' ') end++;
        const std::string word = para.substr(p, end - p);
        const std::string candidate = cur.empty() ? word : (cur + " " + word);

        if (renderer.getTextWidth(fontId, candidate.c_str()) <= maxWidth) {
          cur = candidate;
        } else {
          if (!cur.empty()) {
            lines.push_back(cur);
            cur.clear();
            if (lines.size() >= maxLines) break;
          }
          if (renderer.getTextWidth(fontId, word.c_str()) <= maxWidth) {
            cur = word;
          } else {
            lines.push_back(renderer.truncatedText(fontId, word.c_str(), maxWidth));
          }
        }
        p = end;
      }
      if (!cur.empty() && lines.size() < maxLines) {
        lines.push_back(cur);
      }
    }

    if (nl == std::string::npos) break;
    pos = nl + 1;
  }
  return lines;
}
}  // namespace

void AnkiActivity::onEnter() {
  Activity::onEnter();
  mode = Mode::DeckList;
  selectedDeck = 0;
  partialFlipPending = false;
  pendingReviews.clear();
  reloadDecks();
  requestUpdate();
}

void AnkiActivity::onExit() {
  flushPendingReviews();
  Activity::onExit();
}

void AnkiActivity::prepareForSleep() {
  flushPendingReviews();
}

void AnkiActivity::flushPendingReviews() {
  if (pendingReviews.empty() || activeDeck.id.empty()) return;
  if (anki::recordReviews(activeDeck.id, activeDeck.name, pendingReviews)) {
    pendingReviews.clear();
    anki::loadStats(stats);
  }
}

void AnkiActivity::reloadDecks() {
  anki::syncFlashcardsFolder();
  anki::loadDecks(decks);
  anki::loadStats(stats);
  if (selectedDeck >= static_cast<int>(decks.size())) {
    selectedDeck = decks.empty() ? 0 : static_cast<int>(decks.size()) - 1;
  }
}

void AnkiActivity::startDeck(const int index) {
  if (index < 0 || index >= static_cast<int>(decks.size())) return;
  flushPendingReviews();
  activeDeck = decks[index];
  queue.clear();
  pendingReviews.clear();
  anki::loadSessionQueue(activeDeck.id, queue);
  currentIndex = 0;
  answerRevealed = false;
  sessionReviewed = 0;
  partialFlipPending = false;
  mode = queue.empty() ? Mode::SessionDone : Mode::Study;
  requestUpdate();
}

void AnkiActivity::applyRating(const anki::Rating rating) {
  if (currentIndex >= queue.size()) return;
  const int32_t today = anki::currentEpochDay();
  const anki::Card updated = anki::computeNextSchedule(queue[currentIndex], rating, today);
  pendingReviews.push_back(anki::ReviewUpdate{updated, rating});
  stats.doneToday = static_cast<uint16_t>(std::min<uint32_t>(65535u, stats.doneToday + 1u));
  stats.totalReviews++;
  if (stats.streakDays == 0) stats.streakDays = 1;
  sessionReviewed++;

  if (rating == anki::Rating::Again && queue.size() < anki::MAX_SESSION_CARDS + 10) {
    // Re-queue lapsed card a couple slots later in this session (classic Anki learning step).
    const size_t insertAt = std::min(queue.size(), currentIndex + 3);
    queue.insert(queue.begin() + static_cast<std::ptrdiff_t>(insertAt), updated);
  }

  currentIndex++;
  answerRevealed = false;
  partialFlipPending = false;
  if (currentIndex >= queue.size()) {
    flushPendingReviews();
    reloadDecks();
    mode = Mode::SessionDone;
  } else if (pendingReviews.size() >= 10) {
    // Periodic checkpoint on long study sessions without rewriting on every single rating.
    flushPendingReviews();
  }
  requestUpdate();
}

void AnkiActivity::loop() {
  if (mode == Mode::DeckList) {
    const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
    const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);

    if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
      finishAfterBackPress();
      return;
    }
    if (!decks.empty()) {
      if (mappedInput.wasPressed(navDown)) {
        selectedDeck = (selectedDeck + 1) % static_cast<int>(decks.size());
        requestUpdate();
        return;
      }
      if (mappedInput.wasPressed(navUp)) {
        selectedDeck = (selectedDeck + static_cast<int>(decks.size()) - 1) % static_cast<int>(decks.size());
        requestUpdate();
        return;
      }
      if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
        startDeck(selectedDeck);
        return;
      }
    }
    // Right (>) exports Anki summary & recent review log as a Zero-Wi-Fi scannable QR code.
    if (mappedInput.wasPressed(mappedInput.menuButton(MappedInputManager::Button::Right))) {
      char summaryBuf[192];
      std::snprintf(summaryBuf, sizeof(summaryBuf),
                    "{\"type\":\"anki_export\",\"doneToday\":%u,\"goal\":%u,\"streak\":%u,\"totalReviews\":%lu,\"decks\":%u}",
                    static_cast<unsigned>(stats.doneToday), static_cast<unsigned>(stats.dailyGoal),
                    static_cast<unsigned>(stats.streakDays), static_cast<unsigned long>(stats.totalReviews),
                    static_cast<unsigned>(decks.size()));
      std::string payload = summaryBuf;
      std::string recentReviews;
      if (Storage.readFileToString("ANKI", anki::REVIEWS_LOG_FILE, 1024, recentReviews) && !recentReviews.empty()) {
        payload += "\n";
        payload += recentReviews;
      }
      auto qrAct = makeUniqueNoThrow<apps::QrExportActivity>(renderer, mappedInput, "Anki QR Export",
                                                             std::move(payload), "Scan with phone (no Wi-Fi needed)");
      if (qrAct) {
        startActivityForResult(std::move(qrAct), [this](const ActivityResult&) { requestUpdate(); });
      }
      return;
    }
    return;
  }

  if (mode == Mode::SessionDone) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Back) ||
        mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      reloadDecks();
      mode = Mode::DeckList;
      requestUpdate();
    }
    return;
  }

  // Study mode
  if (!answerRevealed) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
      flushPendingReviews();
      reloadDecks();
      mode = Mode::DeckList;
      partialFlipPending = false;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Confirm) ||
        mappedInput.wasPressed(MappedInputManager::Button::NavNext) ||
        mappedInput.wasPressed(MappedInputManager::Button::Right) ||
        mappedInput.wasPressed(MappedInputManager::Button::Down)) {
      answerRevealed = true;
      partialFlipPending = true;
      requestUpdate();
      return;
    }
  } else {
    // Bluetooth / remote controls on the Answer face:
    //   Back           -> return cleanly to Deck List
    //   Previous       -> Again (missed / re-queue)
    //   AltPrevious    -> Hard (PrevChapter on 4+ button remotes)
    //   Confirm / Next -> Good (1-button Spacebar & 2-button clicker forward flow)
    //   AltNext        -> Easy (NextChapter on 4+ button remotes)
    switch (mappedInput.remoteButton()) {
      case RemoteButton::Back:
        flushPendingReviews();
        reloadDecks();
        mode = Mode::DeckList;
        partialFlipPending = false;
        requestUpdate();
        return;
      case RemoteButton::Previous:
        applyRating(anki::Rating::Again);
        return;
      case RemoteButton::AltPrevious:
        applyRating(anki::Rating::Hard);
        return;
      case RemoteButton::Confirm:
      case RemoteButton::Next:
        applyRating(anki::Rating::Good);
        return;
      case RemoteButton::AltNext:
        applyRating(anki::Rating::Easy);
        return;
      default:
        break;
    }

    // Physical side buttons exit cleanly back to Deck List while bottom 4 buttons map directly to Again / Hard / Good / Easy.
    if (mappedInput.wasPressed(MappedInputManager::Button::Up) ||
        mappedInput.wasPressed(MappedInputManager::Button::Down)) {
      flushPendingReviews();
      reloadDecks();
      mode = Mode::DeckList;
      partialFlipPending = false;
      requestUpdate();
      return;
    }
    const int hwBtn = mappedInput.getPressedFrontButton();
    if (hwBtn == HalGPIO::BTN_BACK) {
      applyRating(anki::Rating::Again);
      return;
    }
    if (hwBtn == HalGPIO::BTN_CONFIRM) {
      applyRating(anki::Rating::Hard);
      return;
    }
    if (hwBtn == HalGPIO::BTN_LEFT) {
      applyRating(anki::Rating::Good);
      return;
    }
    if (hwBtn == HalGPIO::BTN_RIGHT) {
      applyRating(anki::Rating::Easy);
      return;
    }
  }
}

void AnkiActivity::drawWrappedCenteredText(const std::string& text, const int fontId, const int x, const int y,
                                           const int w, const int maxH, const bool bold) {
  // Check if the first paragraph is a pure built-in Hanzi line (e.g. "水", "你好") so we render it
  // large and crisp on e-ink even when no SD CJK font is installed.
  const size_t firstNl = text.find('\n');
  const std::string firstLine = (firstNl == std::string::npos) ? text : text.substr(0, firstNl);
  std::vector<const uint8_t*> hanziGlyphs;
  if (extractHanziLineGlyphs(firstLine, hanziGlyphs)) {
    const std::string rest = (firstNl == std::string::npos) ? "" : text.substr(firstNl + 1);
    const int lineH = renderer.getLineHeight(fontId) + 6;
    const auto restLines =
        rest.empty() ? std::vector<std::string>{}
                     : wrapLines(renderer, fontId, rest, w, static_cast<size_t>(std::max(1, maxH / lineH)));
    const int restH = restLines.empty() ? 0 : (14 + static_cast<int>(restLines.size()) * lineH);
    const int availHanziH = std::max(anki::HANZI_GLYPH_SIZE, maxH - restH);

    int scale = 1;
    const int maxScale = (bold && hanziGlyphs.size() == 1) ? 3 : 2;
    for (int s = maxScale; s >= 1; --s) {
      const int gPx = anki::HANZI_GLYPH_SIZE * s;
      const int gap = 10 * s;
      const int totalW = static_cast<int>(hanziGlyphs.size()) * gPx +
                         static_cast<int>(hanziGlyphs.size() - 1) * gap;
      if (gPx <= availHanziH && totalW <= w) {
        scale = s;
        break;
      }
    }

    const int gPx = anki::HANZI_GLYPH_SIZE * scale;
    const int gap = 10 * scale;
    const int totalW =
        static_cast<int>(hanziGlyphs.size()) * gPx + static_cast<int>(hanziGlyphs.size() - 1) * gap;
    const int totalH = gPx + restH;
    int curY = y + std::max(0, (maxH - totalH) / 2);
    int curX = x + std::max(0, (w - totalW) / 2);
    for (const uint8_t* bm : hanziGlyphs) {
      drawHanziBitmap(renderer, bm, curX, curY, scale);
      curX += gPx + gap;
    }

    if (!restLines.empty()) {
      curY += gPx + 14;
      const EpdFontFamily::Style style = bold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
      for (const auto& line : restLines) {
        const int tw = renderer.getTextWidth(fontId, line.c_str(), style);
        const int drawX = x + std::max(0, (w - tw) / 2);
        renderer.drawText(fontId, drawX, curY, line.c_str(), true, style);
        curY += lineH;
      }
    }
    return;
  }

  const int lineH = renderer.getLineHeight(fontId) + 6;
  const size_t maxLines = static_cast<size_t>(std::max(1, maxH / std::max(12, lineH)));
  const auto lines = wrapLines(renderer, fontId, text, w, maxLines);
  if (lines.empty()) return;

  const int totalH = static_cast<int>(lines.size()) * lineH;
  int curY = y + std::max(0, (maxH - totalH) / 2);
  const int fontToUse = bold ? UI_12_FONT_ID : fontId;
  const EpdFontFamily::Style style = bold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
  for (const auto& line : lines) {
    const int tw = renderer.getTextWidth(fontToUse, line.c_str(), style);
    const int drawX = x + std::max(0, (w - tw) / 2);
    renderer.drawText(fontToUse, drawX, curY, line.c_str(), true, style);
    curY += lineH;
  }
}

void AnkiActivity::renderDeckList() {
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int headerY = safe.y + 8;

  // Header
  renderer.drawText(UI_12_FONT_ID, safe.x + OUTER_X, headerY, "Anki Decks", true, EpdFontFamily::BOLD);
  char goalBuf[40];
  snprintf(goalBuf, sizeof(goalBuf), "%u/%u today  %ud streak", static_cast<unsigned>(stats.doneToday),
           static_cast<unsigned>(stats.dailyGoal), static_cast<unsigned>(stats.streakDays));
  const int gw = renderer.getTextWidth(SMALL_FONT_ID, goalBuf);
  renderer.drawText(SMALL_FONT_ID, safe.x + safe.width - OUTER_X - gw, headerY + 6, goalBuf, true);

  const int dividerY = headerY + renderer.getLineHeight(UI_12_FONT_ID) + 10;
  renderer.drawLine(safe.x + OUTER_X, dividerY, safe.x + safe.width - OUTER_X, dividerY, true);

  const int listTop = dividerY + 14;
  const int listBottom = safe.y + safe.height - metrics.buttonHintsHeight - 12;
  const int contentW = safe.width - OUTER_X * 2;

  if (decks.empty()) {
    const int boxH = 190;
    const int boxY = listTop + std::max(10, (listBottom - listTop - boxH) / 2);
    renderer.drawRoundedRect(safe.x + OUTER_X, boxY, contentW, boxH, 2, CARD_RADIUS, true);
    drawWrappedCenteredText(
        "No flashcard decks yet.\n\nDrop .tsv, .csv, or .txt files into /flashcards on the SD card, or import .apkg decks via the Companion App.",
        UI_10_FONT_ID, safe.x + OUTER_X + 18, boxY + 14, contentW - 36, boxH - 28, false);
  } else {
    const int rowH = 66;
    const int rowGap = 10;
    const int maxVisible = std::max(1, (listBottom - listTop) / (rowH + rowGap));
    const int startIdx = std::max(0, selectedDeck - maxVisible + 1);
    int y = listTop;
    for (int i = startIdx; i < static_cast<int>(decks.size()) && (i - startIdx) < maxVisible; ++i) {
      const auto& d = decks[i];
      const bool sel = (i == selectedDeck);
      const bool textFg = efficientui::drawSelectableCard(renderer, safe.x + OUTER_X, y, contentW, rowH, 10, sel,
                                                          /*drawUnselectedBorder=*/true, /*unselectedBorderWidth=*/1,
                                                          /*fillUnselectedWhite=*/true);
      char badge[40];
      if (d.due == 0 && d.newCount == 0) {
        snprintf(badge, sizeof(badge), "All caught up");
      } else {
        snprintf(badge, sizeof(badge), "%u due  %u new", static_cast<unsigned>(d.due),
                 static_cast<unsigned>(d.newCount));
      }
      const int bw = renderer.getTextWidth(UI_10_FONT_ID, badge);
      const int titleMaxW = std::max(40, contentW - 14 - 14 - 12 - bw);
      const std::string title = renderer.truncatedText(UI_12_FONT_ID, d.name.c_str(), titleMaxW, EpdFontFamily::BOLD);
      renderer.drawText(UI_12_FONT_ID, safe.x + OUTER_X + 14, y + 10, title.c_str(), textFg, EpdFontFamily::BOLD);

      char sub[48];
      snprintf(sub, sizeof(sub), "%u cards total", static_cast<unsigned>(d.total));
      const std::string subTrunc = renderer.truncatedText(SMALL_FONT_ID, sub, titleMaxW);
      renderer.drawText(SMALL_FONT_ID, safe.x + OUTER_X + 14, y + 40, subTrunc.c_str(), textFg);

      renderer.drawText(UI_10_FONT_ID, safe.x + OUTER_X + contentW - 14 - bw, y + 22, badge, textFg);
      y += rowH + rowGap;
    }
  }

  const bool sideHoriz = mappedInput.usesHorizontalSideButtonsInMenus();
  const auto hints = mappedInput.mapMenuHints(tr(STR_BACK), decks.empty() ? "" : "Study",
                                              sideHoriz ? tr(STR_DIR_UP) : "^", sideHoriz ? tr(STR_DIR_DOWN) : "v", "",
                                              "QR>");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void AnkiActivity::renderStudyCard() {
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int contentW = safe.width - OUTER_X * 2;
  const int headerY = safe.y + 8;

  // Header: deck name + remaining count
  const size_t remaining = (currentIndex < queue.size()) ? (queue.size() - currentIndex) : 0;
  char remBuf[36];
  snprintf(remBuf, sizeof(remBuf), "%u left  %u/%u", static_cast<unsigned>(remaining),
           static_cast<unsigned>(stats.doneToday), static_cast<unsigned>(stats.dailyGoal));
  const int rw = renderer.getTextWidth(SMALL_FONT_ID, remBuf);
  const std::string deckTitle =
      renderer.truncatedText(UI_10_FONT_ID, activeDeck.name.c_str(), std::max(40, contentW - rw - 12),
                             EpdFontFamily::BOLD);
  renderer.drawText(UI_10_FONT_ID, safe.x + OUTER_X, headerY, deckTitle.c_str(), true, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, safe.x + OUTER_X + contentW - rw, headerY + 3, remBuf, true);

  // Progress bar
  const int barY = headerY + renderer.getLineHeight(UI_10_FONT_ID) + 8;
  renderer.drawRoundedRect(safe.x + OUTER_X, barY, contentW, 6, 1, 3, true);
  if (!queue.empty()) {
    const int fillW = static_cast<int>((static_cast<uint32_t>(currentIndex) * (contentW - 2)) / queue.size());
    if (fillW > 2) renderer.fillRect(safe.x + OUTER_X + 1, barY + 1, fillW, 4, true);
  }

  // Main Card Box
  const int cardTop = barY + 16;
  const int cardBottom = safe.y + safe.height - metrics.buttonHintsHeight - 14;
  const int cardH = std::max(160, cardBottom - cardTop);
  const Rect cardRect{safe.x + OUTER_X, cardTop, contentW, cardH};

  efficientui::drawStaticCard(renderer, cardRect.x, cardRect.y, cardRect.width, cardRect.height, CARD_RADIUS, 2,
                              /*fillWhite=*/true);

  const anki::Card& card = queue[currentIndex];
  const bool isCloze = (card.front.find("{{c") != std::string::npos);
  const std::string frontDisplay = anki::formatClozeText(card.front, false);
  const std::string backDisplay =
      (card.back.empty() && isCloze) ? anki::formatClozeText(card.front, true) : anki::formatClozeText(card.back, true);

  if (!answerRevealed) {
    renderer.drawText(SMALL_FONT_ID, cardRect.x + 16, cardRect.y + 12, "QUESTION", true);
    drawWrappedCenteredText(frontDisplay, UI_12_FONT_ID, cardRect.x + 18, cardRect.y + 38, cardRect.width - 36,
                            cardRect.height - 84, true);
    const char* prompt = "Press Select to show answer";
    const int pw = renderer.getTextWidth(SMALL_FONT_ID, prompt);
    renderer.drawText(SMALL_FONT_ID, cardRect.x + (cardRect.width - pw) / 2, cardRect.y + cardRect.height - 28, prompt,
                      true);

    const auto labels = mappedInput.mapLabels("Menu", "Flip", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  } else {
    // Top third: compact question reminder
    const int qH = (cardRect.height * 33) / 100;
    renderer.drawText(SMALL_FONT_ID, cardRect.x + 16, cardRect.y + 10, "QUESTION", true);
    drawWrappedCenteredText(frontDisplay, UI_10_FONT_ID, cardRect.x + 18, cardRect.y + 28, cardRect.width - 36,
                            std::max(40, qH - 34), false);

    const int midY = cardRect.y + qH;
    renderer.drawLine(cardRect.x + 16, midY, cardRect.x + cardRect.width - 16, midY, true);

    // Bottom two thirds: Answer
    renderer.drawText(SMALL_FONT_ID, cardRect.x + 16, midY + 10, "ANSWER", true);
    drawWrappedCenteredText(backDisplay, UI_12_FONT_ID, cardRect.x + 18, midY + 30, cardRect.width - 36,
                            std::max(60, cardRect.y + cardRect.height - (midY + 68)), true);

    // Compute exact SM-2 interval previews inside card footer (keeps bottom 4 pills crisp)
    const int32_t today = anki::currentEpochDay();
    char ivl1[12], ivl2[12], ivl3[12], ivl4[12];
    anki::formatInterval(anki::computeNextSchedule(card, anki::Rating::Again, today).interval, ivl1, sizeof(ivl1));
    anki::formatInterval(anki::computeNextSchedule(card, anki::Rating::Hard, today).interval, ivl2, sizeof(ivl2));
    anki::formatInterval(anki::computeNextSchedule(card, anki::Rating::Good, today).interval, ivl3, sizeof(ivl3));
    anki::formatInterval(anki::computeNextSchedule(card, anki::Rating::Easy, today).interval, ivl4, sizeof(ivl4));

    char ivlRow[72];
    snprintf(ivlRow, sizeof(ivlRow), "Again %s  ·  Hard %s  ·  Good %s  ·  Easy %s", ivl1, ivl2, ivl3, ivl4);
    const int ivlW = renderer.getTextWidth(SMALL_FONT_ID, ivlRow);
    renderer.drawText(SMALL_FONT_ID, cardRect.x + std::max(12, (cardRect.width - ivlW) / 2),
                      cardRect.y + cardRect.height - 26, ivlRow, true);
    GUI.drawButtonHints(renderer, "Again", "Hard", "Good", "Easy");
  }

  lastCardAndHintsRect = Rect{0, cardRect.y, renderer.getScreenWidth(), renderer.getScreenHeight() - cardRect.y};
  if (partialFlipPending) {
    partialFlipPending = false;
    renderer.displayRegion(lastCardAndHintsRect.x, lastCardAndHintsRect.y, lastCardAndHintsRect.width,
                           lastCardAndHintsRect.height, HalDisplay::FAST_REFRESH);
  } else {
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  }
}

void AnkiActivity::renderSessionDone() {
  renderer.clearScreen();
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int contentW = safe.width - OUTER_X * 2;
  const int boxH = 220;
  const int boxY = safe.y + std::max(24, (safe.height - metrics.buttonHintsHeight - boxH) / 2);

  renderer.drawRoundedRect(safe.x + OUTER_X, boxY, contentW, boxH, 2, CARD_RADIUS, true);

  char msg[160];
  if (sessionReviewed > 0) {
    snprintf(msg, sizeof(msg), "%s\n\nSession complete!\n%u reviewed · %u/%u today · %ud streak",
             activeDeck.name.c_str(), static_cast<unsigned>(sessionReviewed), static_cast<unsigned>(stats.doneToday),
             static_cast<unsigned>(stats.dailyGoal), static_cast<unsigned>(stats.streakDays));
  } else {
    snprintf(msg, sizeof(msg), "%s\n\nNo cards due right now.\n%u/%u today · %ud streak", activeDeck.name.c_str(),
             static_cast<unsigned>(stats.doneToday), static_cast<unsigned>(stats.dailyGoal),
             static_cast<unsigned>(stats.streakDays));
  }
  drawWrappedCenteredText(msg, UI_12_FONT_ID, safe.x + OUTER_X + 18, boxY + 18, contentW - 36, boxH - 36, false);

  const auto labels = mappedInput.mapLabels("Menu", "Decks", "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void AnkiActivity::render(RenderLock&&) {
  switch (mode) {
    case Mode::DeckList:
      renderDeckList();
      break;
    case Mode::Study:
      renderStudyCard();
      break;
    case Mode::SessionDone:
      renderSessionDone();
      break;
  }
}
