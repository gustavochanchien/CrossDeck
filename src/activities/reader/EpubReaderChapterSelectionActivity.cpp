#include "EpubReaderChapterSelectionActivity.h"

#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <I18n.h>

#include <string>

#include "MappedInputManager.h"
#include "components/UIScale.h"
#include "components/UITheme.h"

namespace fui = freeink::ui;

EpubReaderChapterSelectionActivity::EpubReaderChapterSelectionActivity(GfxRenderer& renderer,
                                                                       MappedInputManager& mappedInput,
                                                                       const std::shared_ptr<Epub>& epub,
                                                                       const int currentTocIndex)
    : UiListActivity("EpubReaderChapterSelection", renderer, mappedInput),
      epub(epub),
      currentTocIndex(currentTocIndex) {}

void EpubReaderChapterSelectionActivity::onEnter() {
  UiListActivity::onEnter();

  // The reader underneath pins its page-render glyph arenas while this
  // overlay is up. clearCache() is heap-adaptive: below the retention floor
  // it frees them (the next page render's PrewarmScope rebuilds them at
  // normal page-turn cost), giving this list room to keep every row's
  // fallback glyphs resident — otherwise each repaint re-reads the visible
  // rows' glyphs from SD.
  if (auto* fcm = renderer.getFontCacheManager()) {
    fcm->clearCache();
  }

  if (!epub) {
    return;
  }

  // Initialize collapsible tree (zero-overhead flat pass-through for single-level TOCs)
  // and focus the visible row for currentTocIndex with its ancestor chain expanded.
  const int initialVisible = tocTree.init(
      epub->getTocItemsCount(), [this](const int i) { return epub->getTocItem(i).level; }, currentTocIndex);
  invalidateTocWindow();
  nav.selected = initialVisible;
}

void EpubReaderChapterSelectionActivity::onExit() {
  UiListActivity::onExit();
  tocTree.clear();
  invalidateTocWindow();
}

void EpubReaderChapterSelectionActivity::invalidateTocWindow() {
  windowStart = -1;
  windowCount = 0;
}

// Materialize the ListItem/label window starting at `start` (clamped). TOC
// entries are SD LUT reads (getTocItem), so this runs only when the viewport
// leaves the current window. Finishes with a batch prewarm of the window's
// CJK fallback glyphs -- one bounded SD pass per list page; repaints inside
// the window stay RAM-only.
void EpubReaderChapterSelectionActivity::refreshTocWindow(const int start) {
  const int total = listCount();
  int clamped = start;
  if (clamped > total - TOC_WINDOW) clamped = total - TOC_WINDOW;
  if (clamped < 0) clamped = 0;
  if (clamped == windowStart) return;

  windowCount = total - clamped < TOC_WINDOW ? total - clamped : TOC_WINDOW;
  for (int i = 0; i < windowCount; i++) {
    const int visIdx = clamped + i;
    const int rawIdx = tocTree.rawIndex(visIdx);
    const auto tocItem = epub->getTocItem(rawIdx >= 0 ? rawIdx : visIdx);
    std::string indent(tocItem.level > 0 ? (tocItem.level - 1) * 2 : 0, ' ');
    windowLabels[i] = indent + tocTree.indicatorFor(rawIdx) + tocItem.title;
    fui::ListItem item;
    item.label = windowLabels[i].c_str();
    item.actionValue = static_cast<int16_t>(visIdx);
    windowItems[i] = item;
  }
  windowStart = clamped;

  struct PrewarmCtx {
    const std::string* labels;
    int count;
  } prewarmCtx{windowLabels, windowCount};
  renderer.prewarmFallbackText(
      uiScaleSpec().bodyFontId,
      [](const void* ctx, uint32_t i) -> const char* {
        const auto* c = static_cast<const PrewarmCtx*>(ctx);
        return i < static_cast<uint32_t>(c->count) ? c->labels[i].c_str() : nullptr;
      },
      &prewarmCtx, static_cast<uint32_t>(windowCount));
}

void EpubReaderChapterSelectionActivity::activateIndex(const int index) {
  if (index < 0 || index >= listCount()) {
    return;
  }
  const int rawIdx = tocTree.rawIndex(index);
  if (rawIdx < 0) return;

  const auto tocItem = epub->getTocItem(rawIdx);
  if (tocItem.spineIndex == -1) {
    // Container-only parent: toggle expand/collapse instead of cancelling out of TOC.
    if (tocTree.toggle(rawIdx)) {
      nav.selected = tocTree.visibleIndexOf(rawIdx);
      invalidateTocWindow();
      requestUpdate();
      return;
    }
    app.clearTapFlash();
    nav.selected = index;
    ActivityResult result;
    result.isCancelled = true;
    setResult(std::move(result));
    finish();
  } else {
    // The activated row leaves this screen (finish); a lingering flash would gray
    // an unrelated element on the next render.
    app.clearTapFlash();
    nav.selected = index;
    setResult(ChapterResult{tocItem.spineIndex, tocItem.anchor});
    finish();
  }
}

void EpubReaderChapterSelectionActivity::onRowLongPress(const int index) {
  if (!tocTree.isNested() || index < 0 || index >= listCount()) return;
  const int rawIdx = tocTree.rawIndex(index);
  if (tocTree.toggle(rawIdx)) {
    nav.selected = tocTree.visibleIndexOf(rawIdx);
    invalidateTocWindow();
    requestUpdate();
  }
}

bool EpubReaderChapterSelectionActivity::handleButtons() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    ActivityResult result;
    result.isCancelled = true;
    setResult(std::move(result));
    finish();
    return true;
  }

  if (!epub) {
    return true;
  }

  if (tocTree.isNested() && listCount() > 0) {
    const int rawIdx = tocTree.rawIndex(nav.selected);
    if (mappedInput.wasPressed(MappedInputManager::Button::Right)) {
      if (tocTree.expand(rawIdx)) {
        nav.selected = tocTree.visibleIndexOf(rawIdx);
        invalidateTocWindow();
        requestUpdate();
      }
      return true;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Left)) {
      if (tocTree.collapse(rawIdx)) {
        nav.selected = tocTree.visibleIndexOf(rawIdx);
        invalidateTocWindow();
        requestUpdate();
      } else {
        const int parentRaw = tocTree.parentOf(rawIdx);
        if (parentRaw >= 0) {
          nav.selected = tocTree.visibleIndexOf(parentRaw);
          requestUpdate();
        }
      }
      return true;
    }
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    activateIndex(nav.selected);
    return true;
  }

  return false;
}

void EpubReaderChapterSelectionActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  // Content: the safe area minus the header band drawChrome paints the title in.
  screen.setContentMarginFromScreen(fui::Insets{
      static_cast<int16_t>(safe.y + metrics.topPadding + metrics.headerHeight),
      static_cast<int16_t>(renderer.getScreenWidth() - (safe.x + safe.width)),
      static_cast<int16_t>(renderer.getScreenHeight() - (safe.y + safe.height)), static_cast<int16_t>(safe.x)});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  if (!epub) {
    return;
  }
  if (listCount() == 0) {
    screen.centeredText(tr(STR_NO_CHAPTERS), screen.theme().bodyText);
    return;
  }

  fui::ListProps props;
  props.count = static_cast<uint16_t>(listCount());
  props.action = ACTION_ROW;
  props.inputMask = tocTree.isNested() ? (fui::InputTouch | fui::InputLongPress) : fui::InputTouch;
  syncListViewport(screen, props);
  // Materialize the row window for the final viewport (syncListViewport just
  // applied follow/clamping to nav.top) and hand list() the window with its
  // absolute base index.
  refreshTocWindow(nav.top);
  props.items = windowItems;
  props.itemsWindowFirst = static_cast<uint16_t>(windowStart);
  screen.list(props);
}

void EpubReaderChapterSelectionActivity::drawChrome() {
  GUI.drawHeader(renderer, UITheme::getInstance().getHeaderRect(renderer, true, false), tr(STR_SELECT_CHAPTER));
}
