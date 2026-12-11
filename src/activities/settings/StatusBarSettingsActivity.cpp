#include "StatusBarSettingsActivity.h"

#include <GfxRenderer.h>
#include <HalClock.h>
#include <I18n.h>

#include <cstring>
#include <memory>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace fui = freeink::ui;

namespace {
// Menu items in their natural order. Button guides appear on button-driven
// boards with 4 front keys; clock position appears when an RTC is present.
enum MenuItem : uint8_t {
  ITEM_PRESET = 0,
  ITEM_BUTTON_HINTS,
  ITEM_CHAPTER_PAGE_COUNT,
  ITEM_BOOK_PROGRESS_PERCENTAGE,
  ITEM_PROGRESS_BAR,
  ITEM_PROGRESS_BAR_THICKNESS,
  ITEM_TITLE,
  ITEM_BATTERY,
  ITEM_XTC_STATUS_BAR,
  ITEM_CLOCK,  // RTC boards only
  ITEM_COUNT
};

static_assert(ITEM_COUNT == StatusBarSettingsActivity::MAX_STATUS_BAR_ITEMS,
              "keep StatusBarSettingsActivity::MAX_STATUS_BAR_ITEMS in sync with ITEM_COUNT");

const StrId menuNames[ITEM_COUNT] = {
    StrId::STR_STATUS_BAR_PRESET,
    StrId::STR_STATUS_BAR_BUTTON_HINTS,
    StrId::STR_CHAPTER_PAGE_COUNT,
    StrId::STR_BOOK_PROGRESS_PERCENTAGE,
    StrId::STR_PROGRESS_BAR,
    StrId::STR_PROGRESS_BAR_THICKNESS,
    StrId::STR_TITLE,
    StrId::STR_BATTERY,
    StrId::STR_XTC_STATUS_BAR,
    StrId::STR_CLOCK,
};

constexpr int BUTTON_PRESET_COUNT = 5;
const uint8_t buttonPresetValues[BUTTON_PRESET_COUNT] = {
    CrossPointSettings::STATUS_BAR_PRESET_BUTTON_GUIDES,
    CrossPointSettings::STATUS_BAR_PRESET_STANDARD,
    CrossPointSettings::STATUS_BAR_PRESET_CLEAN,
    CrossPointSettings::STATUS_BAR_PRESET_PROGRESS_ONLY,
    CrossPointSettings::STATUS_BAR_PRESET_HIDDEN,
};
const StrId buttonPresetNames[BUTTON_PRESET_COUNT] = {
    StrId::STR_STATUS_BAR_PRESET_BUTTON_GUIDES,
    StrId::STR_STATUS_BAR_PRESET_STANDARD,
    StrId::STR_STATUS_BAR_PRESET_CLEAN,
    StrId::STR_PROGRESS_BAR,
    StrId::STR_HIDE,
};

constexpr int TOUCH_PRESET_COUNT = 4;
const uint8_t touchPresetValues[TOUCH_PRESET_COUNT] = {
    CrossPointSettings::STATUS_BAR_PRESET_STANDARD,
    CrossPointSettings::STATUS_BAR_PRESET_CLEAN,
    CrossPointSettings::STATUS_BAR_PRESET_PROGRESS_ONLY,
    CrossPointSettings::STATUS_BAR_PRESET_HIDDEN,
};
const StrId touchPresetNames[TOUCH_PRESET_COUNT] = {
    StrId::STR_STATUS_BAR_PRESET_STANDARD,
    StrId::STR_STATUS_BAR_PRESET_CLEAN,
    StrId::STR_PROGRESS_BAR,
    StrId::STR_HIDE,
};

constexpr int BUTTON_HINTS_ITEMS = CrossPointSettings::STATUS_BAR_BUTTON_HINTS_COUNT;
const StrId buttonHintsNames[BUTTON_HINTS_ITEMS] = {
    StrId::STR_STATE_OFF, StrId::STR_STATUS_BAR_HINTS_INLINE, StrId::STR_STATUS_BAR_HINTS_ALIGNED};

constexpr int PROGRESS_BAR_ITEMS = 3;
const StrId progressBarNames[PROGRESS_BAR_ITEMS] = {StrId::STR_BOOK, StrId::STR_CHAPTER, StrId::STR_HIDE};

constexpr int PROGRESS_BAR_THICKNESS_ITEMS = 3;
const StrId progressBarThicknessNames[PROGRESS_BAR_THICKNESS_ITEMS] = {
    StrId::STR_PROGRESS_BAR_THIN, StrId::STR_PROGRESS_BAR_MEDIUM, StrId::STR_PROGRESS_BAR_THICK};

constexpr int TITLE_ITEMS = 3;
const StrId titleNames[TITLE_ITEMS] = {StrId::STR_BOOK, StrId::STR_CHAPTER, StrId::STR_HIDE};

constexpr int XTC_STATUS_BAR_ITEMS = 3;
const StrId xtcStatusBarNames[XTC_STATUS_BAR_ITEMS] = {StrId::STR_HIDE, StrId::STR_BOTTOM, StrId::STR_TOP};

constexpr int STATUS_BAR_CLOCK_ITEMS = CrossPointSettings::STATUS_BAR_CLOCK_MODE_COUNT;
const StrId statusBarClockNames[STATUS_BAR_CLOCK_ITEMS] = {StrId::STR_HIDE, StrId::STR_DIR_RIGHT, StrId::STR_DIR_LEFT};

const int verticalPreviewTextPadding = 40;
}  // namespace

StrId StatusBarSettingsActivity::presetLabelId(const uint8_t preset) {
  switch (preset) {
    case CrossPointSettings::STATUS_BAR_PRESET_STANDARD:
      return StrId::STR_STATUS_BAR_PRESET_STANDARD;
    case CrossPointSettings::STATUS_BAR_PRESET_BUTTON_GUIDES:
      return StrId::STR_STATUS_BAR_PRESET_BUTTON_GUIDES;
    case CrossPointSettings::STATUS_BAR_PRESET_CLEAN:
      return StrId::STR_STATUS_BAR_PRESET_CLEAN;
    case CrossPointSettings::STATUS_BAR_PRESET_PROGRESS_ONLY:
      return StrId::STR_PROGRESS_BAR;
    case CrossPointSettings::STATUS_BAR_PRESET_HIDDEN:
      return StrId::STR_HIDE;
    default:
      return StrId::STR_CUSTOM;
  }
}

StatusBarSettingsActivity::StatusBarSettingsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiListActivity("StatusBarSettings", renderer, mappedInput) {}

void StatusBarSettingsActivity::onEnter() {
  UiListActivity::onEnter();

  visibleItemCount = 0;
  const auto addItem = [this](const MenuItem item) {
    if (visibleItemCount < MAX_STATUS_BAR_ITEMS) {
      visibleItems_[visibleItemCount++] = item;
    }
  };
  addItem(ITEM_PRESET);
  if (!BaseTheme::buttonHintsHidden()) {
    addItem(ITEM_BUTTON_HINTS);
  }
  addItem(ITEM_CHAPTER_PAGE_COUNT);
  addItem(ITEM_BOOK_PROGRESS_PERCENTAGE);
  addItem(ITEM_PROGRESS_BAR);
  addItem(ITEM_PROGRESS_BAR_THICKNESS);
  addItem(ITEM_TITLE);
  addItem(ITEM_BATTERY);
  addItem(ITEM_XTC_STATUS_BAR);
  if (halClock.isAvailable()) {
    addItem(ITEM_CLOCK);
  }

  // Clamp enum fields in case of corrupt/migrated data
  if (SETTINGS.statusBarButtonHints >= BUTTON_HINTS_ITEMS) {
    SETTINGS.statusBarButtonHints = CrossPointSettings::STATUS_BAR_HINTS_ALIGNED;
  }

  if (SETTINGS.statusBarProgressBar >= PROGRESS_BAR_ITEMS) {
    SETTINGS.statusBarProgressBar = CrossPointSettings::STATUS_BAR_PROGRESS_BAR::HIDE_PROGRESS;
  }

  if (SETTINGS.statusBarProgressBarThickness >= PROGRESS_BAR_THICKNESS_ITEMS) {
    SETTINGS.statusBarProgressBarThickness = CrossPointSettings::STATUS_BAR_PROGRESS_BAR_THICKNESS::PROGRESS_BAR_NORMAL;
  }

  if (SETTINGS.statusBarTitle >= TITLE_ITEMS) {
    SETTINGS.statusBarTitle = CrossPointSettings::STATUS_BAR_TITLE::HIDE_TITLE;
  }

  if (SETTINGS.xtcStatusBarMode >= XTC_STATUS_BAR_ITEMS) {
    SETTINGS.xtcStatusBarMode = CrossPointSettings::XTC_STATUS_BAR_MODE::XTC_STATUS_BAR_HIDE;
  }

  if (SETTINGS.statusBarClock >= STATUS_BAR_CLOCK_ITEMS) {
    SETTINGS.statusBarClock = CrossPointSettings::STATUS_BAR_CLOCK_MODE::STATUS_BAR_CLOCK_HIDE;
  }

  // Labels never change (unlike the values, which track live SETTINGS
  // state), so they're set once here rather than every buildScreen() call.
  for (int i = 0; i < visibleItemCount; i++) {
    rowItems_[i] = fui::ListItem{};
    rowItems_[i].label = I18N.get(menuNames[visibleItems_[i]]);
    rowItems_[i].actionValue = static_cast<int16_t>(i);
  }
}

bool StatusBarSettingsActivity::handleCustomInput() {
  return optionPopup.handleInput(mappedInput, [this] { requestUpdate(); });
}

void StatusBarSettingsActivity::activateIndex(const int index) {
  if (optionPopup.isActive()) return;
  nav.selected = index;
  // Activation opens a popup/sub-activity or repaints a new value; a lingering
  // flash would gray an unrelated row.
  app.clearTapFlash();
  handleSelection();
  requestUpdate();
}

void StatusBarSettingsActivity::handleSelection() {
  if (nav.selected < 0 || nav.selected >= visibleItemCount) return;
  switch (visibleItems_[nav.selected]) {
    case ITEM_PRESET: {
      const bool hasButtonHints = !BaseTheme::buttonHintsHidden();
      const uint8_t* values = hasButtonHints ? buttonPresetValues : touchPresetValues;
      const StrId* names = hasButtonHints ? buttonPresetNames : touchPresetNames;
      const int count = hasButtonHints ? BUTTON_PRESET_COUNT : TOUCH_PRESET_COUNT;
      const uint8_t curPreset = SETTINGS.statusBarPresetIndex(hasButtonHints);
      int curIdx = 0;
      for (int i = 0; i < count; ++i) {
        if (values[i] == curPreset) {
          curIdx = i;
          break;
        }
      }
      optionPopup.show(StrId::STR_STATUS_BAR_PRESET, names, count, curIdx, [values, count](int idx) {
        if (idx < 0 || idx >= count) return;
        SETTINGS.applyStatusBarPreset(values[idx]);
        SETTINGS.saveToFile();
      });
      return;
    }
    case ITEM_BUTTON_HINTS:
      optionPopup.show(StrId::STR_STATUS_BAR_BUTTON_HINTS, buttonHintsNames, BUTTON_HINTS_ITEMS,
                       SETTINGS.statusBarButtonHints, [](int idx) {
                         SETTINGS.statusBarButtonHints = static_cast<uint8_t>(idx);
                         SETTINGS.saveToFile();
                       });
      return;
    case ITEM_CHAPTER_PAGE_COUNT:
      SETTINGS.statusBarChapterPageCount = (SETTINGS.statusBarChapterPageCount + 1) % 2;
      break;
    case ITEM_BOOK_PROGRESS_PERCENTAGE:
      SETTINGS.statusBarBookProgressPercentage = (SETTINGS.statusBarBookProgressPercentage + 1) % 2;
      break;
    case ITEM_PROGRESS_BAR:
      optionPopup.show(StrId::STR_PROGRESS_BAR, progressBarNames, PROGRESS_BAR_ITEMS, SETTINGS.statusBarProgressBar,
                       [](int idx) {
                         SETTINGS.statusBarProgressBar = static_cast<uint8_t>(idx);
                         SETTINGS.saveToFile();
                       });
      return;
    case ITEM_PROGRESS_BAR_THICKNESS:
      optionPopup.show(StrId::STR_PROGRESS_BAR_THICKNESS, progressBarThicknessNames, PROGRESS_BAR_THICKNESS_ITEMS,
                       SETTINGS.statusBarProgressBarThickness, [](int idx) {
                         SETTINGS.statusBarProgressBarThickness = static_cast<uint8_t>(idx);
                         SETTINGS.saveToFile();
                       });
      return;
    case ITEM_TITLE:
      optionPopup.show(StrId::STR_TITLE, titleNames, TITLE_ITEMS, SETTINGS.statusBarTitle, [](int idx) {
        SETTINGS.statusBarTitle = static_cast<uint8_t>(idx);
        SETTINGS.saveToFile();
      });
      return;
    case ITEM_BATTERY:
      SETTINGS.statusBarBattery = (SETTINGS.statusBarBattery + 1) % 2;
      break;
    case ITEM_XTC_STATUS_BAR:
      optionPopup.show(StrId::STR_XTC_STATUS_BAR, xtcStatusBarNames, XTC_STATUS_BAR_ITEMS, SETTINGS.xtcStatusBarMode,
                       [](int idx) {
                         SETTINGS.xtcStatusBarMode = static_cast<uint8_t>(idx);
                         SETTINGS.saveToFile();
                       });
      return;
    case ITEM_CLOCK:
      SETTINGS.statusBarClock = (SETTINGS.statusBarClock + 1) % STATUS_BAR_CLOCK_ITEMS;
      break;
    default:
      return;
  }
  SETTINGS.saveToFile();
}

std::string StatusBarSettingsActivity::rowValueText(const int index) {
  if (index < 0 || index >= visibleItemCount) return "";
  switch (visibleItems_[index]) {
    case ITEM_PRESET:
      return I18N.get(presetLabelId(SETTINGS.statusBarPresetIndex(!BaseTheme::buttonHintsHidden())));
    case ITEM_BUTTON_HINTS:
      return I18N.get(buttonHintsNames[SETTINGS.statusBarButtonHints]);
    case ITEM_PROGRESS_BAR:
      return I18N.get(progressBarNames[SETTINGS.statusBarProgressBar]);
    case ITEM_PROGRESS_BAR_THICKNESS:
      return I18N.get(progressBarThicknessNames[SETTINGS.statusBarProgressBarThickness]);
    case ITEM_TITLE:
      return I18N.get(titleNames[SETTINGS.statusBarTitle]);
    case ITEM_XTC_STATUS_BAR:
      return I18N.get(xtcStatusBarNames[SETTINGS.xtcStatusBarMode]);
    case ITEM_CLOCK:
      return I18N.get(statusBarClockNames[SETTINGS.statusBarClock]);
    default:
      return "";
  }
}

void StatusBarSettingsActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  // Reserve the bottom band for the live status-bar preview footer (label +
  // bar) so the list never runs underneath it, plus the button-hints row below.
  // The preview is pinned directly above the hints (see render()), so the band
  // is just the bar + its label, not a floating gap.
  const int statusBarHeight = UITheme::getInstance().getStatusBarHeight();
  const auto previewFooter =
      static_cast<int16_t>(statusBarHeight + verticalPreviewTextPadding + metrics.verticalSpacing);
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight + previewFooter), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  // rowItems_'s labels/actionValue were set once in onEnter(); only the live
  // value text needs refreshing here, by assigning into the existing
  // rowValues_ strings (no array growth) rather than building a new
  // items/values vector on every render.
  for (int i = 0; i < visibleItemCount; i++) {
    rowValues_[i] = rowValueText(i);
    rowItems_[i].toggle = false;
    rowItems_[i].value = rowValues_[i].empty() ? nullptr : rowValues_[i].c_str();
    switch (visibleItems_[i]) {
      case ITEM_CHAPTER_PAGE_COUNT:
        GUI.setCheckboxRow(rowItems_[i], SETTINGS.statusBarChapterPageCount);
        break;
      case ITEM_BOOK_PROGRESS_PERCENTAGE:
        GUI.setCheckboxRow(rowItems_[i], SETTINGS.statusBarBookProgressPercentage);
        break;
      case ITEM_BATTERY:
        GUI.setCheckboxRow(rowItems_[i], SETTINGS.statusBarBattery);
        break;
      default:
        break;
    }
  }

  fui::ListProps props;
  props.items = rowItems_;
  props.count = static_cast<uint16_t>(visibleItemCount);
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;  // physical buttons stay in loop()
  props.valueInset = 8;               // air between the value and the row edge
  props.labelText = screen.theme().smallText;
  props.labelText.maxLines = 2;  // also the explicitly-set marker, see SettingsActivity
  syncListViewport(screen, props);
  screen.list(props);
}

void StatusBarSettingsActivity::render(RenderLock&&) {
  if (optionPopup.processRender(renderer, mappedInput)) return;

  renderer.clearScreen();

  auto metrics = UITheme::getInstance().getMetrics();
  const auto pageWidth = renderer.getScreenWidth();

  // Header via GUI.drawHeader (already FreeInkUI-themed) for the battery
  // indicator; the list renders through the app; the preview stays raw.
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, tr(STR_CUSTOMISE_STATUS_BAR));

  renderUi();

  const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_TOGGLE), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);

  std::string title;
  if (SETTINGS.statusBarTitle == CrossPointSettings::STATUS_BAR_TITLE::BOOK_TITLE) {
    title = tr(STR_EXAMPLE_BOOK);
  } else if (SETTINGS.statusBarTitle == CrossPointSettings::STATUS_BAR_TITLE::CHAPTER_TITLE) {
    title = tr(STR_EXAMPLE_CHAPTER);
  }

  // Anchor the preview as a footer directly above the button hints.
  GUI.drawStatusBar(renderer, 75, 8, 32, title, metrics.buttonHintsHeight, 0, false);

  renderer.drawCenteredText(UI_10_FONT_ID,
                            renderer.getScreenHeight() - UITheme::getInstance().getStatusBarHeight() -
                                metrics.buttonHintsHeight - verticalPreviewTextPadding,
                            tr(STR_PREVIEW));

  renderer.displayBuffer();
}
