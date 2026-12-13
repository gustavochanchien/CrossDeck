#include "EndOfBookOptions.h"

#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalGPIO.h>
#include <I18n.h>

#include <cstdio>

#include "CrossPointSettings.h"
#include "ReaderUtils.h"
// ReaderUtils.h pulls in ActivityManager.h, which only forward-declares Activity while holding
// std::unique_ptr<Activity> members. Destroying that unique_ptr needs the complete type, so the
// definition must be visible here.
#include "activities/Activity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/ButtonNavigator.h"
#include "util/LibrarySeriesHelper.h"
#include "util/MangaLabelMode.h"
#include "util/NextBookFinder.h"

namespace fui = freeink::ui;

namespace {
constexpr fui::ActionId ACTION_ROW = 1;

// Display name without the file extension, mirroring the file browser rows
std::string displayName(const std::string& filename) {
  const auto pos = filename.rfind('.');
  return filename.substr(0, pos);
}
}  // namespace

EndOfBookOptions::EndOfBookOptions(GfxRenderer& renderer) : UiAppHost(renderer), renderer(renderer) {}

void EndOfBookOptions::loadOnce(const std::string& currentBookPath) {
  if (isLoaded.load(std::memory_order_acquire)) {
    return;
  }
  folder = FsHelpers::extractFolderPath(currentBookPath);
  names = NextBookFinder::findNextBooks(currentBookPath, MAX_SUGGESTIONS);
  selector.store(0, std::memory_order_relaxed);
  chapterEnd = FsHelpers::hasXtcExtension(currentBookPath) && library::isMangaSeriesFolderPath(folder);
  continueArmed = false;
  if (!names.empty()) {
    // One-time app setup on the render task, before the first render/route.
    resetUi();
    app.on(ACTION_ROW, &EndOfBookOptions::onRowEvent, this);
    app.setScreen(&EndOfBookOptions::listScreen, this);
    buildRowItems();
  }
  // Release-publish so the main task, which gates all access on isLoaded, never
  // observes a partially built list (rowItems/rowLabels included)
  isLoaded.store(true, std::memory_order_release);
}

// Populates rowLabels/rowItems from names + the trailing "Home" row. Called
// once here since names never changes after loadOnce() completes.
void EndOfBookOptions::buildRowItems() {
  rowCount = 0;
  std::string seriesName;
  const bool inMangaSeries = library::isMangaSeriesFolderPath(folder, &seriesName);
  for (const auto& name : names) {
    if (rowCount >= MAX_ROWS) break;
    rowLabels[rowCount] = inMangaSeries ? library::formatSeriesChapterLabel(name, "", seriesName) : displayName(name);
    fui::ListItem item;
    item.label = rowLabels[rowCount].c_str();
    item.actionValue = static_cast<int16_t>(rowCount);
    rowItems[rowCount] = item;
    rowCount++;
  }
  const auto addRow = [this](std::string label) {
    if (rowCount >= MAX_ROWS) return;
    rowLabels[rowCount] = std::move(label);
    fui::ListItem item;
    item.label = rowLabels[rowCount].c_str();
    item.actionValue = static_cast<int16_t>(rowCount);
    rowItems[rowCount] = item;
    rowCount++;
  };
  addRow(tr(STR_EOB_HOME));
  if (chapterEnd) {
    // The manga reader's Reading Labels toggle (as on Neko-Lite's home), cycled in place.
    char label[48];
    snprintf(label, sizeof(label), tr(STR_EOB_READING_LABELS_FORMAT),
             neko::mangaLabelModeName(neko::getMangaLabelMode()));
    addRow(label);
  }
}

bool EndOfBookOptions::menuActive() const { return isLoaded.load(std::memory_order_acquire) && !names.empty(); }

void EndOfBookOptions::setChapterStats(const chapterend::Stats& stats) { chapterend::formatSummary(stats, statsLines); }

EndOfBookOptions::Layout EndOfBookOptions::layout(const Rect& safe) const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  Layout out{};
  // The summary needs the room: chapter mode starts the title higher.
  out.titleY = safe.y + (chapterEnd ? safe.height / 16 : safe.height / 8);
  out.statsY = out.titleY + renderer.getLineHeight(UI_12_FONT_ID) + metrics.verticalSpacing;
  const int statsHeight = chapterEnd ? chapterend::summaryHeight(renderer, statsLines) : 0;
  out.subtitleY = out.statsY + (statsHeight > 0 ? statsHeight + metrics.verticalSpacing * 2 : 0);
  out.listTop = out.subtitleY + renderer.getLineHeight(UI_10_FONT_ID) + metrics.verticalSpacing * 2;
  return out;
}

EndOfBookOptions::Action EndOfBookOptions::activateSelection(const int selectedIndex, std::string* openPath) {
  if (selectedIndex == labelsRowIndex()) {
    neko::cycleAndSaveMangaLabelMode(1);
    rowsDirty.store(true, std::memory_order_release);
    return Action::Redraw;
  }
  if (selectedIndex < static_cast<int>(names.size())) {
    if (openPath) {
      *openPath = fullPath(selectedIndex);
    }
    return Action::OpenBook;
  }
  return Action::GoHome;  // "Home" entry selected
}

std::string EndOfBookOptions::fullPath(const size_t index) const {
  if (index >= names.size()) {
    return {};
  }
  return folder == "/" ? "/" + names[index] : folder + "/" + names[index];
}

void EndOfBookOptions::onRowEvent(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<EndOfBookOptions*>(user);
  if (event.value < 0 || event.value >= static_cast<int16_t>(self->rowCount)) return;
  self->selector.store(event.value, std::memory_order_relaxed);
  // The tapped row leaves this screen (open book or home); a lingering flash
  // would gray an unrelated element on the next render.
  self->app.clearTapFlash();
  self->tappedRow = event.value;
}

EndOfBookOptions::Action EndOfBookOptions::handleMenuInput(const MappedInputManager& input, std::string* openPath) {
  // Touch goes through the FreeInkApp: render() registered the row hit rects;
  // route the snapshot and let onRowEvent record the tapped row.
  tappedRow = -1;
  const auto route = routeTouch(input);
  // cppcheck can't see that route() dispatches into onRowEvent (registered via
  // app.on(ACTION_ROW, ...)), which sets tappedRow, so it flags this as always false.
  // cppcheck-suppress knownConditionTrueFalse
  if (route && tappedRow >= 0) {
    return activateSelection(tappedRow, openPath);
  }
  if (route.routed && app.invalidated()) {
    return Action::Redraw;
  }

  const int selectedIndex = selector.load(std::memory_order_relaxed);
  const int itemCount = this->itemCount();  // + "Home" (and, for chapters, "Reading Labels")
  const bool usePress = SETTINGS.longPressButtonBehavior == CrossPointSettings::OFF;
  const auto triggered = [&](const MappedInputManager::Button button) {
    return usePress ? input.wasPressed(button) : input.wasReleased(button);
  };

  if (chapterEnd) {
    // Chapter mode: the side page-forward button (the one the reader was turning pages
    // with; page-back when the chapter ended zoomed in, where turns run right to left)
    // opens the selection on release, and the other side button returns to the last
    // page. The front buttons move the selection (Up / Down), keeping the reader's
    // press/release rule below. A page turner's Next click also continues.
    using Button = MappedInputManager::Button;
    const auto front = ReaderUtils::getFrontPageTurnButtons(input);
    Button continueSide = continueReversed.load(std::memory_order_relaxed) ? Button::PageBack : Button::PageForward;
    if (SETTINGS.sideButtonLayout == CrossPointSettings::NEXT_NEXT) continueSide = Button::PageForward;
    if (SETTINGS.sideButtonLayout == CrossPointSettings::PREV_PREV) continueSide = Button::PageBack;
    const Button otherSide = continueSide == Button::PageForward ? Button::PageBack : Button::PageForward;
    // A remote's Next is one click (press and release in one frame) that also reaches
    // the front Right button: it continues and must not move the selection too.
    const bool remoteNext = input.remoteButton() == RemoteButton::Next;
    chapterend::KeyFrame frame;
    frame.confirmReleased = input.wasReleased(Button::Confirm);
    frame.continuePressed = input.wasPressed(continueSide) || remoteNext;
    frame.continueReleased = input.wasReleased(continueSide) || remoteNext;
    frame.previousTriggered = !remoteNext && triggered(front.previous);
    frame.nextTriggered = !remoteNext && triggered(front.next);
    frame.backShortReleased = (input.wasReleased(Button::Back) && input.getHeldTime() < ReaderUtils::GO_HOME_MS) ||
                              input.wasReleased(otherSide);
    switch (chapterend::routeMenuKeys(frame, continueArmed)) {
      case chapterend::MenuKey::Activate:
        return activateSelection(selectedIndex, openPath);
      case chapterend::MenuKey::LastPage:
        return Action::LastPage;
      case chapterend::MenuKey::Previous:
        selector.store(ButtonNavigator::previousIndex(selectedIndex, itemCount), std::memory_order_relaxed);
        return Action::Redraw;
      case chapterend::MenuKey::Next:
        selector.store(ButtonNavigator::nextIndex(selectedIndex, itemCount), std::memory_order_relaxed);
        return Action::Redraw;
      case chapterend::MenuKey::None:
        return Action::None;
    }
    return Action::None;
  }

  if (input.wasReleased(MappedInputManager::Button::Confirm)) {
    return activateSelection(selectedIndex, openPath);
  }

  // Short-press Back returns to the last page; a long press falls through to the
  // reader's own handler (file browser). Home is reached through the list's Home entry.
  if (input.wasReleased(MappedInputManager::Button::Back) && input.getHeldTime() < ReaderUtils::GO_HOME_MS) {
    return Action::LastPage;
  }

  // Selection movement on the standard list navigation buttons (side Up/Down plus front
  // Left/Right, orientation swap included). It follows the reader's page-turn semantics
  // (press-triggered by default, release-triggered when a long-press behavior is
  // configured, same rule as ReaderUtils::detectPageTurn). This matters on entry: with
  // press-triggered turns, the press that turned the final page already fired in the
  // reader, and its release must not double-fire into this menu.
  if (triggered(MappedInputManager::Button::NavPrevious)) {
    selector.store(ButtonNavigator::previousIndex(selectedIndex, itemCount), std::memory_order_relaxed);
    return Action::Redraw;
  }
  if (triggered(MappedInputManager::Button::NavNext)) {
    selector.store(ButtonNavigator::nextIndex(selectedIndex, itemCount), std::memory_order_relaxed);
    return Action::Redraw;
  }
  return Action::None;
}

void EndOfBookOptions::listScreen(UiScreen& screen, void* user) {
  static_cast<EndOfBookOptions*>(user)->buildListScreen(screen);
}

void EndOfBookOptions::buildListScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  // Same layout as render(): the list band starts under the title/summary/subtitle it
  // draws, and stops above the button hints (the safe-area bottom edge).
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int listTop = layout(safe).listTop;
  screen.setContentMarginFromScreen(fui::Insets{
      static_cast<int16_t>(listTop), static_cast<int16_t>(renderer.getScreenWidth() - (safe.x + safe.width)),
      static_cast<int16_t>(renderer.getScreenHeight() - (safe.y + safe.height) + metrics.verticalSpacing),
      static_cast<int16_t>(safe.x)});

  // rowLabels/rowItems were built once in loadOnce() (see buildRowItems())
  // and reused here on every repaint.
  fui::ListProps props;
  props.items = rowItems;
  props.count = static_cast<uint16_t>(rowCount);
  props.selectedIndex = static_cast<int16_t>(selector.load(std::memory_order_relaxed));
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;  // physical buttons stay in handleMenuInput()
  screen.list(props);
}

void EndOfBookOptions::render(GfxRenderer& renderer, const MappedInputManager& input) {
  const auto& metrics = UITheme::getInstance().getMetrics();

  if (!menuActive()) {
    // No suggestions: the historical plain end screen. 3/8 of the screen height matches
    // the previous fixed position on the 480x800 panel and scales to other resolutions.
    // A manga chapter (the last one on the card) adds its summary underneath.
    const int titleY = renderer.getScreenHeight() * 3 / 8;
    renderer.drawCenteredText(UI_12_FONT_ID, titleY, chapterMode() ? tr(STR_EOB_END_OF_CHAPTER) : tr(STR_END_OF_BOOK),
                              true, EpdFontFamily::BOLD);
    if (chapterMode()) {
      const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
      chapterend::drawSummary(renderer, safe,
                              titleY + renderer.getLineHeight(UI_12_FONT_ID) + metrics.verticalSpacing * 2, statsLines);
    }
    return;
  }

  // Suggestion menu: title, list (+ Home entry) and button hints. The hints are drawn at
  // the physical front buttons, which is a logical side/top edge in the rotated
  // orientations — lay out inside the safe area so nothing hides behind them. Vertical
  // positions derive from the safe-area height and font line heights so other panel
  // resolutions scale (review request on #2532).
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const Layout lay = layout(safe);

  UITheme::drawCenteredText(renderer, safe, UI_12_FONT_ID, lay.titleY,
                            chapterEnd ? tr(STR_EOB_END_OF_CHAPTER) : tr(STR_END_OF_BOOK), true, EpdFontFamily::BOLD);
  if (chapterEnd) {
    chapterend::drawSummary(renderer, safe, lay.statsY, statsLines);
  }
  UITheme::drawCenteredText(renderer, safe, UI_10_FONT_ID, lay.subtitleY, tr(STR_EOB_CONTINUE_WITH));

  // The Reading Labels row changed on the main task; rebuild the rows here, on the
  // render task that owns them, before the list draws.
  if (rowsDirty.exchange(false, std::memory_order_acq_rel)) buildRowItems();

  // The list renders through the FreeInkApp so its rows register touch hit
  // rects; renderUi re-derives the device context, picking up any rotation
  // since construction (reader menu rotate).
  renderUi();

  if (chapterEnd) {
    const auto labels = input.mapLabels(tr(STR_BACK), tr(STR_OPEN), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    drawChapterSideHints(input);
    return;
  }
  const auto labels = input.mapLabels(tr(STR_BACK), tr(STR_OPEN), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

// Labels the side buttons the way handleMenuInput routes them: the continue side reads
// "Continue" (or "Select" off the chapter rows), the other side "Last page". Same
// top/bottom placement per layout as the reader's own side hints.
void EndOfBookOptions::drawChapterSideHints(const MappedInputManager& input) const {
  (void)input;
  using Button = MappedInputManager::Button;
  Button continueSide = continueReversed.load(std::memory_order_relaxed) ? Button::PageBack : Button::PageForward;
  if (SETTINGS.sideButtonLayout == CrossPointSettings::NEXT_NEXT) continueSide = Button::PageForward;
  if (SETTINGS.sideButtonLayout == CrossPointSettings::PREV_PREV) continueSide = Button::PageBack;
  const bool onChapter = selector.load(std::memory_order_relaxed) < static_cast<int>(names.size());
  const char* continueLabel = onChapter ? tr(STR_EOB_CONTINUE) : tr(STR_SELECT);
  const auto labelFor = [&](const Button button) { return button == continueSide ? continueLabel : tr(STR_EOB_LAST_PAGE); };
  const char* top = "";
  const char* bottom = "";
  switch (SETTINGS.sideButtonLayout) {
    case CrossPointSettings::PREV_NEXT:
      top = labelFor(Button::PageBack);
      bottom = labelFor(Button::PageForward);
      break;
    case CrossPointSettings::NEXT_PREV:
      top = labelFor(Button::PageForward);
      bottom = labelFor(Button::PageBack);
      break;
    case CrossPointSettings::NEXT_NEXT:
      top = bottom = labelFor(Button::PageForward);
      break;
    case CrossPointSettings::PREV_PREV:
      top = bottom = labelFor(Button::PageBack);
      break;
    default:
      return;  // side buttons disabled
  }
  GUI.drawSideButtonHints(renderer, top, bottom);
}
