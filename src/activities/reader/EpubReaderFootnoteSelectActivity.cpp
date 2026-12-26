#include "EpubReaderFootnoteSelectActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace {
constexpr unsigned long WORD_REPEAT_START_MS = 500;
constexpr unsigned long WORD_REPEAT_INTERVAL_MS = 500;
constexpr int kCardSideMargin = 10;
constexpr int kCardPadX = 10;
constexpr int kCardPadY = 8;
constexpr int kCardHeaderGap = 4;
constexpr int kCardCornerRadius = 8;
constexpr int kMaxPreviewLines = 4;
constexpr int kTouchHitPad = 10;

bool endsWithEllipsis(const std::string& s) {
  if (s.size() >= 3 && s.compare(s.size() - 3, 3, "...") == 0) return true;
  if (s.size() >= 3 && s.compare(s.size() - 3, 3, "\xE2\x80\xA6") == 0) return true;
  return false;
}

bool rangesOverlap(const int aStart, const int aLen, const int bStart, const int bLen) {
  return aStart < bStart + bLen && bStart < aStart + aLen;
}
}  // namespace

void EpubReaderFootnoteSelectActivity::onEnter() {
  Activity::onEnter();
  snapshot = makeUniqueNoThrow<uint8_t[]>(SNAPSHOT_CAPACITY);
  buildFootnoteLinks();

  if (!initialHref.empty()) {
    for (size_t i = 0; i < footnoteLinks.size(); i++) {
      if (strcmp(footnoteLinks[i].footnote->href, initialHref.c_str()) == 0) {
        selected = static_cast<int>(i);
        break;
      }
    }
  }

  loadSelectedPreview();

  // If the page has a single footnote whose target cannot be extracted into
  // plain text (e.g. image-only or malformed target), fall back immediately to
  // the existing jump-and-return navigation flow.
  if (footnoteLinks.size() == 1 && !previewAvailable) {
    performJump();
    return;
  }

  requestUpdate();
}

void EpubReaderFootnoteSelectActivity::buildFootnoteLinks() {
  footnoteLinks.clear();
  if (!page) return;
  footnoteLinks.reserve(page->footnotes.size());

  // Match each footnote entry to its PageLink on this page. Footnote links
  // and footnote entries share the same href, so we can cross-reference them.
  for (const auto& footnote : page->footnotes) {
    const auto link = std::find_if(page->links.begin(), page->links.end(), [&footnote](const PageLink& candidate) {
      return strcmp(candidate.href, footnote.href) == 0;
    });
    if (link != page->links.end()) {
      footnoteLinks.push_back({&*link, &footnote});
    }
  }
}

void EpubReaderFootnoteSelectActivity::loadSelectedPreview() {
  if (footnoteLinks.empty() || selected < 0 || selected >= static_cast<int>(footnoteLinks.size())) {
    previewText.clear();
    previewTruncated = false;
    previewAvailable = false;
    previewLoadedIdx = -1;
    return;
  }
  if (previewLoadedIdx == selected) return;

  previewLoadedIdx = selected;
  previewText.clear();
  previewTruncated = false;
  previewAvailable = false;

  if (epub) {
    previewAvailable = epub->extractFootnotePreview(footnoteLinks[selected].footnote->href, currentSpineIndex,
                                                    previewText, previewTruncated);
  }
}

void EpubReaderFootnoteSelectActivity::performJump() {
  if (footnoteLinks.empty()) return;
  ActivityResult result;
  result.data = FootnoteResult{footnoteLinks[selected].footnote->href};
  setResult(std::move(result));
  finish();
}

void EpubReaderFootnoteSelectActivity::cancelSelection() {
  ActivityResult result;
  result.isCancelled = true;
  setResult(std::move(result));
  finish();
}

void EpubReaderFootnoteSelectActivity::drawHints() const {
  const auto labels = mappedInput.mapDirectionalLabels(tr(STR_BACK), tr(STR_OPEN), tr(STR_DIR_LEFT), tr(STR_DIR_RIGHT),
                                                       tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

void EpubReaderFootnoteSelectActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    cancelSelection();
    return;
  }

  if ((mappedInput.wasReleased(MappedInputManager::Button::Confirm) || mappedInput.wasPowerSingleClick()) &&
      !footnoteLinks.empty()) {
    performJump();
    return;
  }

  if (SETTINGS.touchReaderControls && mappedInput.hasTouch()) {
    int touchX = 0;
    int touchY = 0;
    if (mappedInput.wasScreenTapped(touchX, touchY)) {
      // Tapping inside the inline preview card opens the full footnote.
      if (hasCardRect && touchX >= prevCardX && touchX < prevCardX + prevCardW && touchY >= prevCardY &&
          touchY < prevCardY + prevCardH && !footnoteLinks.empty()) {
        performJump();
        return;
      }

      // Tapping another footnote reference switches preview in place; tapping
      // the already selected reference opens the full footnote.
      for (size_t i = 0; i < footnoteLinks.size(); i++) {
        const PageLink* link = footnoteLinks[i].link;
        const int lx = link->x + marginLeft - kTouchHitPad;
        const int ly = link->y + marginTop - kTouchHitPad;
        const int lw = link->width + kTouchHitPad * 2;
        const int lh = link->height + kTouchHitPad * 2;
        if (touchX >= lx && touchX < lx + lw && touchY >= ly && touchY < ly + lh) {
          if (static_cast<int>(i) == selected) {
            performJump();
          } else {
            selected = static_cast<int>(i);
            loadSelectedPreview();
            requestUpdate();
          }
          return;
        }
      }

      // Tapping empty page area dismisses the inline preview cleanly.
      cancelSelection();
      return;
    }
  }

  if (footnoteLinks.empty()) return;

  const bool hasNext = selected + 1 < static_cast<int>(footnoteLinks.size());
  const unsigned long now = millis();
  const bool repeat =
      mappedInput.getHeldTime() >= WORD_REPEAT_START_MS && now - lastHorizontalMoveTime >= WORD_REPEAT_INTERVAL_MS;
  const bool moveLeft = mappedInput.wasPressed(MappedInputManager::Button::ScreenLeft) ||
                        (repeat && mappedInput.isPressed(MappedInputManager::Button::ScreenLeft));
  const bool moveRight = mappedInput.wasPressed(MappedInputManager::Button::ScreenRight) ||
                         (repeat && mappedInput.isPressed(MappedInputManager::Button::ScreenRight));
  if ((moveLeft || mappedInput.wasPressed(MappedInputManager::Button::ScreenUp)) && selected > 0) {
    selected--;
    if (moveLeft) lastHorizontalMoveTime = now;
    loadSelectedPreview();
    requestUpdate();
  } else if ((moveRight || mappedInput.wasPressed(MappedInputManager::Button::ScreenDown)) && hasNext) {
    selected++;
    if (moveRight) lastHorizontalMoveTime = now;
    loadSelectedPreview();
    requestUpdate();
  }
}

bool EpubReaderFootnoteSelectActivity::drawHighlightWithSnapshot() {
  if (footnoteLinks.empty()) return false;
  const PageLink* link = footnoteLinks[selected].link;

  const int x = link->x + marginLeft;
  const int y = link->y + marginTop;
  int hx = x - 2;
  int hy = y - 2;
  int hw = link->width + 4;
  int hh = link->height + 4;

  if (hx < 0) {
    hw += hx;
    hx = 0;
  }
  if (hy < 0) {
    hh += hy;
    hy = 0;
  }

  bool saved = false;
  if (snapshot && hw > 0 && hh > 0) {
    saved = renderer.readFramebufferRegion(hx, hy, hw, hh, snapshot.get(), SNAPSHOT_CAPACITY) > 0;
  }
  snapshotX = static_cast<int16_t>(hx);
  snapshotY = static_cast<int16_t>(hy);
  snapshotW = static_cast<int16_t>(hw);
  snapshotH = static_cast<int16_t>(hh);
  snapshotIdx = saved ? selected : -1;

  renderer.fillRectDither(x, y, link->width, link->height, Color::LightGray, GfxRenderer::DitherMode::PreserveInk);
  renderer.drawRect(x - 2, y - 2, link->width + 4, link->height + 4, true);
  return saved;
}

void EpubReaderFootnoteSelectActivity::drawPreviewCard(const int cardX, const int cardY, const int cardW,
                                                       const int cardH, const std::vector<std::string>& lines,
                                                       const bool showMoreHint) const {
  renderer.fillRoundedRect(cardX, cardY, cardW, cardH, kCardCornerRadius, Color::White);
  renderer.drawRoundedRect(cardX, cardY, cardW, cardH, 2, kCardCornerRadius, true);

  const int innerX = cardX + kCardPadX;
  const int innerW = cardW - kCardPadX * 2;
  int y = cardY + kCardPadY;

  // Header row: footnote marker (plus index when multiple footnotes exist) on
  // the left, and an explicit Open indicator on the right when truncated.
  char headerLeft[48];
  const char* num = (!footnoteLinks.empty() && footnoteLinks[selected].footnote->number[0] != '\0')
                        ? footnoteLinks[selected].footnote->number
                        : tr(STR_PREVIEW);
  if (footnoteLinks.size() > 1) {
    snprintf(headerLeft, sizeof(headerLeft), "%s (%d/%d)", num, selected + 1, static_cast<int>(footnoteLinks.size()));
  } else {
    snprintf(headerLeft, sizeof(headerLeft), "%s", num);
  }

  int rightReserved = 0;
  if (showMoreHint) {
    char moreLabel[32];
    snprintf(moreLabel, sizeof(moreLabel), "... %s >", tr(STR_OPEN));
    const int moreW = renderer.getTextWidth(SMALL_FONT_ID, moreLabel, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, cardX + cardW - kCardPadX - moreW, y, moreLabel, true, EpdFontFamily::BOLD);
    rightReserved = moreW + 8;
  }

  const int leftMaxW = std::max(24, innerW - rightReserved);
  const std::string clippedHeader = renderer.truncatedText(SMALL_FONT_ID, headerLeft, leftMaxW, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, innerX, y, clippedHeader.c_str(), true, EpdFontFamily::BOLD);

  const int headerH = renderer.getLineHeight(SMALL_FONT_ID);
  y += headerH + kCardHeaderGap;

  const int bodyLineH = renderer.getLineHeight(UI_10_FONT_ID);
  for (const auto& line : lines) {
    renderer.drawText(UI_10_FONT_ID, innerX, y, line.c_str(), true);
    y += bodyLineH;
  }
}

void EpubReaderFootnoteSelectActivity::render(RenderLock&&) {
  loadSelectedPreview();

  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, /*hasFrontButtonHints=*/true,
                                                             /*hasSideButtonHints=*/false);
  const int cardW = std::max(120, safe.width - kCardSideMargin * 2);
  const int cardX = safe.x + (safe.width - cardW) / 2;
  const int innerW = std::max(40, cardW - kCardPadX * 2);

  std::vector<std::string> lines;
  bool displayTruncated = previewTruncated;
  if (previewAvailable && !previewText.empty()) {
    lines = renderer.wrappedText(UI_10_FONT_ID, previewText.c_str(), innerW, kMaxPreviewLines + 1);
    if (static_cast<int>(lines.size()) > kMaxPreviewLines) {
      displayTruncated = true;
      lines.resize(kMaxPreviewLines);
    }
    if (displayTruncated && !lines.empty() && !endsWithEllipsis(lines.back())) {
      std::string withEllipsis = lines.back() + "...";
      if (renderer.getTextWidth(UI_10_FONT_ID, withEllipsis.c_str()) <= innerW) {
        lines.back() = std::move(withEllipsis);
      } else {
        // Trim cleanly via truncatedText by adding a space + dummy tail so it
        // emits its own UTF-8 ellipsis within innerW.
        lines.back() = renderer.truncatedText(UI_10_FONT_ID, (lines.back() + " ...").c_str(), innerW);
      }
    }
  } else if (!footnoteLinks.empty()) {
    displayTruncated = true;
    lines.push_back(renderer.truncatedText(UI_10_FONT_ID, tr(STR_OPEN), innerW));
  }

  const int headerH = renderer.getLineHeight(SMALL_FONT_ID);
  const int bodyLineH = renderer.getLineHeight(UI_10_FONT_ID);
  const int cardH = kCardPadY + headerH + kCardHeaderGap + static_cast<int>(lines.size()) * bodyLineH + kCardPadY;

  int cardY = safe.y + safe.height - cardH - 6;
  if (!footnoteLinks.empty()) {
    const PageLink* link = footnoteLinks[selected].link;
    const int linkTop = link->y + marginTop - 2;
    const int linkH = link->height + 4;
    if (rangesOverlap(linkTop, linkH, cardY, cardH)) {
      const int topCandidate = safe.y + 8;
      if (!rangesOverlap(linkTop, linkH, topCandidate, cardH)) {
        cardY = topCandidate;
      }
    }
  }

  // Differential fast path: safe when only the highlight moved, the new card
  // fully covers the previous card's pixels, and neither highlight touched the
  // old card area.
  bool canUseFastPath = snapshotIdx >= 0 && !footnoteLinks.empty() && selected != snapshotIdx && hasCardRect &&
                        cardY <= prevCardY && (cardY + cardH) >= (prevCardY + prevCardH);
  if (canUseFastPath) {
    const PageLink* nextLink = footnoteLinks[selected].link;
    const int nextY = nextLink->y + marginTop - 2;
    const int nextH = nextLink->height + 4;
    if (rangesOverlap(snapshotY, snapshotH, prevCardY, prevCardH) ||
        rangesOverlap(nextY, nextH, prevCardY, prevCardH)) {
      canUseFastPath = false;
    }
  }

  if (canUseFastPath) {
    renderer.writeFramebufferRegion(snapshotX, snapshotY, snapshotW, snapshotH, snapshot.get());
    if (drawHighlightWithSnapshot()) {
      if (!lines.empty()) {
        drawPreviewCard(cardX, cardY, cardW, cardH, lines, displayTruncated);
        prevCardX = static_cast<int16_t>(cardX);
        prevCardY = static_cast<int16_t>(cardY);
        prevCardW = static_cast<int16_t>(cardW);
        prevCardH = static_cast<int16_t>(cardH);
        hasCardRect = true;
      }
      drawHints();
      renderer.displayBuffer(HalDisplay::FAST_REFRESH);
      return;
    }
    // Snapshot failed — fall through to a full repaint.
  }

  renderer.clearScreen();

  // Render the page underneath
  if (page) {
    const GfxRenderer::CrispBwTextScope crispBwScope(renderer, !SETTINGS.textAntiAliasing);
    page->render(renderer, SETTINGS.getReaderFontId(), marginLeft, marginTop);
  }

  if (!footnoteLinks.empty()) {
    drawHighlightWithSnapshot();
  }

  if (!lines.empty()) {
    drawPreviewCard(cardX, cardY, cardW, cardH, lines, displayTruncated);
    prevCardX = static_cast<int16_t>(cardX);
    prevCardY = static_cast<int16_t>(cardY);
    prevCardW = static_cast<int16_t>(cardW);
    prevCardH = static_cast<int16_t>(cardH);
    hasCardRect = true;
  } else {
    hasCardRect = false;
  }

  drawHints();

  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
