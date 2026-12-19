#include "SetupWizardActivity.h"

#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>
#include <iterator>

#include "CrossPointSettings.h"
#include "I18nKeys.h"
#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/EfficientUi.h"

namespace fui = freeink::ui;

namespace {

constexpr int kPreviewPanelHeight = 148;
constexpr int kPreviewBottomGap = 14;

constexpr StrId kControlPresetLabels[5] = {
    StrId::STR_FRONT_LAYOUT_LCBR, StrId::STR_FRONT_LAYOUT_LBCR, StrId::STR_FRONT_LAYOUT_BCLR,
    StrId::STR_FRONT_LAYOUT_LRBC, StrId::STR_FRONT_LAYOUT_BCRL,
};

constexpr StrId kKeyboardStyleLabels[3] = {
    StrId::STR_KB_STYLE_STANDARD,
    StrId::STR_KB_STYLE_HUFFMAN,
    StrId::STR_KB_STYLE_DPAD_QWERTY,
};

constexpr StrId kKeyboardStyleDescs[3] = {
    StrId::STR_SETUP_KB_DESC_STANDARD,
    StrId::STR_SETUP_KB_DESC_HUFFMAN,
    StrId::STR_SETUP_KB_DESC_DPAD,
};

constexpr StrId kDisplayModeLabels[2] = {
    StrId::STR_EFFICIENT_MODE,
    StrId::STR_SETUP_MODE_STANDARD,
};

constexpr StrId kDisplayModeDescs[2] = {
    StrId::STR_SETUP_MODE_DESC_EFFICIENT,
    StrId::STR_SETUP_MODE_DESC_STANDARD,
};

void drawFittedCenteredLabel(const GfxRenderer& renderer, const int x, const int y, const int w, const int h,
                             const char* text, const int primaryFont, const int fallbackFont,
                             const EpdFontFamily::Style style = EpdFontFamily::REGULAR) {
  if (!text || text[0] == '\0') return;
  const int maxW = std::max(8, w - 8);
  int fontId = primaryFont;
  int textW = renderer.getTextWidth(fontId, text, style);
  if (textW > maxW && fallbackFont != primaryFont) {
    fontId = fallbackFont;
    textW = renderer.getTextWidth(fontId, text, style);
  }
  const int lineH = renderer.getLineHeight(fontId);
  const int ty = y + (h - lineH) / 2;
  if (textW <= maxW) {
    renderer.drawText(fontId, x + (w - textW) / 2, ty, text, true, style);
  } else {
    const auto truncated = renderer.truncatedText(fontId, text, maxW, style);
    const int truncW = renderer.getTextWidth(fontId, truncated.c_str(), style);
    renderer.drawText(fontId, x + (w - truncW) / 2, ty, truncated.c_str(), true, style);
  }
}

}  // namespace

SetupWizardActivity::SetupWizardActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const bool firstBoot)
    : UiListActivity("SetupWizard", renderer, mappedInput), firstBoot(firstBoot) {}

bool SetupWizardActivity::hasButtonSteps() { return !BoardConfig::hasTouch() && BoardConfig::hasHorizontalKeys(); }

bool SetupWizardActivity::isLastStep() const { return step == Step::DisplayMode; }

int SetupWizardActivity::listCount() const {
  switch (step) {
    case Step::Language:
      return kLangCount;
    case Step::Controls:
      return kControlPresetCount + (hasCustomControls ? 1 : 0);
    case Step::Keyboard:
      return kKeyboardStyleCount;
    case Step::DisplayMode:
      return kDisplayModeCount;
  }
  return kLangCount;
}

void SetupWizardActivity::onEnter() {
  UiListActivity::onEnter();
  step = Step::Language;
  madeChanges = false;
  hasCustomControls = SETTINGS.frontButtonPresetIndex() >= kControlPresetCount;
  enterStep(Step::Language);
}

void SetupWizardActivity::onExit() {
  if (firstBoot) {
    SETTINGS.setupCompleted = 1;
  }
  if (firstBoot || madeChanges) {
    SETTINGS.saveToFile();
    madeChanges = false;
  }
  UiListActivity::onExit();
}

bool SetupWizardActivity::handleHomeGesture() {
  if (!firstBoot) {
    if (madeChanges) {
      SETTINGS.saveToFile();
      madeChanges = false;
    }
    return false;
  }
  finishWizard(/*saveSettings=*/true);
  return true;
}

void SetupWizardActivity::enterStep(const Step nextStep) {
  step = nextStep;
  nav.reset();
  renderer.suppressFastUiForNextRefresh();

  switch (step) {
    case Step::Language: {
      const auto currentLang = static_cast<uint8_t>(I18N.getLanguage());
      const auto* begin = std::begin(SORTED_LANGUAGE_INDICES);
      const auto* end = std::end(SORTED_LANGUAGE_INDICES);
      const auto* it = std::find(begin, end, currentLang);
      nav.selected = (it != end) ? static_cast<int>(std::distance(begin, it)) : 0;
      break;
    }
    case Step::Controls: {
      const uint8_t preset = SETTINGS.frontButtonPresetIndex();
      hasCustomControls = (preset >= kControlPresetCount);
      nav.selected = preset < kControlPresetCount ? static_cast<int>(preset) : static_cast<int>(kCustomControlRow);
      break;
    }
    case Step::Keyboard: {
      nav.selected = SETTINGS.keyboardStyle < kKeyboardStyleCount ? static_cast<int>(SETTINGS.keyboardStyle) : 0;
      break;
    }
    case Step::DisplayMode: {
      // On first boot highlight Efficient Mode (Recommended) first; on relaunch
      // from Settings highlight the currently active display mode.
      nav.selected = firstBoot ? 0 : (SETTINGS.efficientMode != 0 ? 0 : 1);
      break;
    }
  }

  rebuildRowsForCurrentStep();
  closeRouting();
}

void SetupWizardActivity::rebuildRowsForCurrentStep() {
  switch (step) {
    case Step::Language: {
      const auto currentLang = static_cast<uint8_t>(I18N.getLanguage());
      for (int i = 0; i < kLangCount; ++i) {
        fui::ListItem item;
        item.label = I18N.getLanguageName(static_cast<Language>(SORTED_LANGUAGE_INDICES[i]));
        if (SORTED_LANGUAGE_INDICES[i] == currentLang) {
          item.value = tr(STR_SELECTED);
        }
        item.actionValue = static_cast<int16_t>(i);
        rowItems[i] = item;
      }
      break;
    }
    case Step::Controls: {
      const uint8_t activePreset = SETTINGS.frontButtonPresetIndex();
      for (int i = 0; i < kControlPresetCount; ++i) {
        fui::ListItem item;
        item.label = I18N.get(kControlPresetLabels[i]);
        if (activePreset == static_cast<uint8_t>(i)) {
          item.value = tr(STR_SELECTED);
        } else if (i == CrossPointSettings::PRESET_LEFT_CONFIRM_BACK_RIGHT) {
          item.value = tr(STR_DEFAULT_VALUE);
        }
        item.actionValue = static_cast<int16_t>(i);
        rowItems[i] = item;
      }
      if (hasCustomControls) {
        fui::ListItem item;
        item.label = tr(STR_FRONT_LAYOUT_CUSTOM);
        item.value = tr(STR_SELECTED);
        item.actionValue = static_cast<int16_t>(kCustomControlRow);
        rowItems[kCustomControlRow] = item;
      }
      break;
    }
    case Step::Keyboard: {
      for (int i = 0; i < kKeyboardStyleCount; ++i) {
        fui::ListItem item;
        item.label = I18N.get(kKeyboardStyleLabels[i]);
        if (SETTINGS.keyboardStyle == static_cast<uint8_t>(i)) {
          item.value = tr(STR_SELECTED);
        } else if (i == CrossPointSettings::KEYBOARD_STANDARD) {
          item.value = tr(STR_DEFAULT_VALUE);
        }
        item.actionValue = static_cast<int16_t>(i);
        rowItems[i] = item;
      }
      break;
    }
    case Step::DisplayMode: {
      for (int i = 0; i < kDisplayModeCount; ++i) {
        fui::ListItem item;
        item.label = I18N.get(kDisplayModeLabels[i]);
        const bool isEfficientRow = (i == 0);
        const bool isCurrentlyActive = isEfficientRow ? (SETTINGS.efficientMode != 0) : (SETTINGS.efficientMode == 0);
        if (!firstBoot && isCurrentlyActive) {
          item.value = tr(STR_SELECTED);
        } else if (isEfficientRow) {
          item.value = tr(STR_SETUP_RECOMMENDED);
        }
        item.actionValue = static_cast<int16_t>(i);
        rowItems[i] = item;
      }
      break;
    }
  }
}

void SetupWizardActivity::finishWizard(const bool saveSettings) {
  if (firstBoot) {
    SETTINGS.setupCompleted = 1;
  }
  if (firstBoot || saveSettings || madeChanges) {
    SETTINGS.saveToFile();
    madeChanges = false;
  }
  renderer.suppressFastUiForNextRefresh();
  if (firstBoot) {
    onGoHome();
  } else {
    finish();
  }
}

void SetupWizardActivity::activateIndex(const int index) {
  if (index < 0 || index >= listCount()) return;
  app.clearTapFlash();
  nav.selected = index;

  switch (step) {
    case Step::Language: {
      const uint8_t langIndex = SORTED_LANGUAGE_INDICES[index];
      {
        RenderLock lock(*this);
        I18N.setLanguage(static_cast<Language>(langIndex));
        SETTINGS.language = langIndex;
        madeChanges = true;
        enterStep(hasButtonSteps() ? Step::Controls : Step::DisplayMode);
      }
      requestUpdate();
      break;
    }
    case Step::Controls: {
      {
        RenderLock lock(*this);
        if (!(hasCustomControls && index == kCustomControlRow)) {
          SETTINGS.applyFrontButtonPreset(static_cast<uint8_t>(index));
          SETTINGS.crossdeckNavVersion = 2;
          hasCustomControls = false;
          madeChanges = true;
        }
        enterStep(Step::Keyboard);
      }
      requestUpdate();
      break;
    }
    case Step::Keyboard: {
      {
        RenderLock lock(*this);
        SETTINGS.keyboardStyle = static_cast<uint8_t>(index);
        madeChanges = true;
        enterStep(Step::DisplayMode);
      }
      requestUpdate();
      break;
    }
    case Step::DisplayMode: {
      {
        RenderLock lock(*this);
        SETTINGS.efficientMode = (index == 0) ? 1 : 0;
        madeChanges = true;
        UITheme::getInstance().reload();
        if (CrossPointSettings::fastUiRefreshSupported()) {
          const bool fastUi = efficientui::fastUiLutEnabled();
          display.setFastUiMode(fastUi);
          renderer.setAdaptiveFastUi(fastUi);
        }
      }
      finishWizard(/*saveSettings=*/true);
      break;
    }
  }
}

void SetupWizardActivity::onBackButton() {
  app.clearTapFlash();
  switch (step) {
    case Step::Language:
      finishWizard(/*saveSettings=*/false);
      return;
    case Step::Controls: {
      RenderLock lock(*this);
      enterStep(Step::Language);
      break;
    }
    case Step::Keyboard: {
      RenderLock lock(*this);
      enterStep(Step::Controls);
      break;
    }
    case Step::DisplayMode: {
      RenderLock lock(*this);
      enterStep(hasButtonSteps() ? Step::Keyboard : Step::Language);
      break;
    }
  }
  requestUpdate();
}

const char* SetupWizardActivity::stepSubtitle() const {
  switch (step) {
    case Step::Language:
      return tr(STR_SETUP_CHOOSE_LANGUAGE);
    case Step::Controls:
      return tr(STR_SETUP_CHOOSE_CONTROLS);
    case Step::Keyboard:
      return tr(STR_SETUP_CHOOSE_KEYBOARD);
    case Step::DisplayMode:
      return tr(STR_SETUP_CHOOSE_DISPLAY_MODE);
  }
  return tr(STR_SETUP_CHOOSE_LANGUAGE);
}

void SetupWizardActivity::drawChrome() {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int pageWidth = renderer.getScreenWidth();

  char stepBadge[8] = {};
  const unsigned totalSteps = hasButtonSteps() ? 4u : 2u;
  const unsigned currentStepNum =
      hasButtonSteps() ? (static_cast<unsigned>(step) + 1u) : (step == Step::Language ? 1u : 2u);
  snprintf(stepBadge, sizeof(stepBadge), "%u/%u", currentStepNum, totalSteps);

  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, tr(STR_SETUP_WELCOME),
                 stepBadge);
  GUI.drawSubHeader(renderer, Rect{0, metrics.topPadding + metrics.headerHeight, pageWidth, metrics.tabBarHeight},
                    stepSubtitle());
}

void SetupWizardActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int topMargin = safe.y + metrics.topPadding + metrics.headerHeight + metrics.tabBarHeight;
  int bottomMargin = renderer.getScreenHeight() - (safe.y + safe.height);
  if (step != Step::Language) {
    bottomMargin += kPreviewPanelHeight + kPreviewBottomGap + metrics.verticalSpacing;
  }

  screen.setContentMarginFromScreen(fui::Insets{
      static_cast<int16_t>(topMargin),
      static_cast<int16_t>(renderer.getScreenWidth() - (safe.x + safe.width)),
      static_cast<int16_t>(bottomMargin),
      static_cast<int16_t>(safe.x),
  });
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  fui::ListProps props;
  props.items = rowItems;
  props.count = static_cast<uint16_t>(listCount());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;  // physical buttons stay in loop()
  props.valueInset = 8;
  props.labelText = mappedInput.hasTouch() ? screen.theme().bodyText : screen.theme().smallText;
  props.labelText.maxLines = 2;
  syncListViewport(screen, props);
  screen.list(props);
}

void SetupWizardActivity::drawControlsPreview(const Rect& card) const {
  efficientui::drawStaticCard(renderer, card.x, card.y, card.width, card.height, 8, 1, /*fillWhite=*/true);

  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  drawFittedCenteredLabel(renderer, card.x + 8, card.y + 8, card.width - 16, smallH + 2, tr(STR_FRONT_BUTTONS_SHORT),
                          SMALL_FONT_ID, SMALL_FONT_ID);

  const int selected = nav.selected;
  uint8_t hwBack = 0, hwConfirm = 0, hwLeft = 0, hwRight = 0;
  if (hasCustomControls && selected == kCustomControlRow) {
    hwBack = SETTINGS.frontButtonBack;
    hwConfirm = SETTINGS.frontButtonConfirm;
    hwLeft = SETTINGS.frontButtonLeft;
    hwRight = SETTINGS.frontButtonRight;
  } else {
    const uint8_t preset = (selected >= 0 && selected < kControlPresetCount)
                               ? static_cast<uint8_t>(selected)
                               : CrossPointSettings::PRESET_LEFT_CONFIRM_BACK_RIGHT;
    CrossPointSettings::frontButtonsForPreset(preset, hwBack, hwConfirm, hwLeft, hwRight);
  }

  const auto roleForHw = [&](const uint8_t hw) -> const char* {
    if (hw == hwBack) return tr(STR_KB_BACK_SHORT);
    if (hw == hwConfirm) return tr(STR_SELECT);
    if (hw == hwLeft) return tr(STR_DIR_LEFT);
    if (hw == hwRight) return tr(STR_DIR_RIGHT);
    return "-";
  };

  const auto buttons = MappedInputManager::frontButtonsInPhysicalOrder();
  constexpr int padX = 12;
  constexpr int gap = 8;
  const int keyW = (card.width - padX * 2 - gap * 3) / 4;
  const int keyY = card.y + 14 + smallH + 8;
  const int keyH = card.height - (keyY - card.y) - 14;
  const int r = efficientui::radius(6);

  for (int i = 0; i < 4; ++i) {
    const int kx = card.x + padX + i * (keyW + gap);
    renderer.drawRoundedRect(kx, keyY, keyW, keyH, 2, r, true);

    char numBuf[2] = {static_cast<char>('1' + i), '\0'};
    drawFittedCenteredLabel(renderer, kx, keyY + 5, keyW, smallH, numBuf, SMALL_FONT_ID, SMALL_FONT_ID);
    renderer.drawLine(kx + 10, keyY + smallH + 8, kx + keyW - 10, keyY + smallH + 8, 1, true);

    const int roleY = keyY + smallH + 10;
    const int roleH = std::max(16, keyH - smallH - 14);
    drawFittedCenteredLabel(renderer, kx + 2, roleY, keyW - 4, roleH, roleForHw(buttons[i]), UI_10_FONT_ID,
                            SMALL_FONT_ID, EpdFontFamily::BOLD);
  }
}

void SetupWizardActivity::drawKeyboardPreview(const Rect& card) const {
  efficientui::drawStaticCard(renderer, card.x, card.y, card.width, card.height, 8, 1, /*fillWhite=*/true);

  const int selected = nav.selected;
  const int idx = (selected >= 0 && selected < kKeyboardStyleCount) ? selected : 0;

  // Compact visual silhouette at the top of the card showing each keyboard's structure.
  const int diagY = card.y + 12;
  const int diagH = 38;
  const int keyR = efficientui::radius(3);
  if (idx == CrossPointSettings::KEYBOARD_HUFFMAN) {
    constexpr int gap = 8;
    const int totalW = std::min(card.width - 32, 320);
    const int startX = card.x + (card.width - totalW) / 2;
    const int keyW = (totalW - gap * 3) / 4;
    for (int i = 0; i < 4; ++i) {
      const int kx = startX + i * (keyW + gap);
      renderer.drawRoundedRect(kx, diagY + 4, keyW, diagH - 8, 2, efficientui::radius(5), true);
      char numBuf[2] = {static_cast<char>('1' + i), '\0'};
      drawFittedCenteredLabel(renderer, kx, diagY + 4, keyW, diagH - 8, numBuf, SMALL_FONT_ID, SMALL_FONT_ID,
                              EpdFontFamily::BOLD);
    }
  } else if (idx == CrossPointSettings::KEYBOARD_DPAD_QWERTY) {
    const int totalW = std::min(card.width - 32, 320);
    const int startX = card.x + (card.width - totalW) / 2;
    const int dpadW = 72;
    const int cx = startX + dpadW / 2;
    const int cy = diagY + diagH / 2;
    renderer.drawRoundedRect(cx - 10, diagY + 2, 20, diagH - 4, 1, keyR, true);
    renderer.drawRoundedRect(startX + 10, cy - 8, dpadW - 20, 16, 1, keyR, true);

    const int gridX = startX + dpadW + 14;
    const int gridW = totalW - dpadW - 14;
    constexpr int cols = 7;
    constexpr int gap = 4;
    const int kw = (gridW - gap * (cols - 1)) / cols;
    for (int r = 0; r < 2; ++r) {
      for (int c = 0; c < cols; ++c) {
        const int kx = gridX + c * (kw + gap);
        const int ky = diagY + 3 + r * 17;
        const bool focus = (r == 0 && c == 2);
        renderer.drawRoundedRect(kx, ky, kw, 13, focus ? 2 : 1, keyR, true);
      }
    }
  } else {
    const int totalW = std::min(card.width - 32, 320);
    const int startX = card.x + (card.width - totalW) / 2;
    constexpr int cols = 9;
    constexpr int gap = 4;
    const int kw = (totalW - gap * (cols - 1)) / cols;
    for (int r = 0; r < 2; ++r) {
      for (int c = 0; c < cols; ++c) {
        const int kx = startX + c * (kw + gap);
        const int ky = diagY + 3 + r * 17;
        const bool focus = (r == 0 && c == 0);
        if (focus && !efficientui::enabled()) {
          renderer.fillRoundedRect(kx, ky, kw, 13, keyR, Color::Black);
        } else {
          renderer.drawRoundedRect(kx, ky, kw, 13, focus ? 2 : 1, keyR, true);
        }
      }
    }
  }

  const int textTop = diagY + diagH + 8;
  const Rect descBounds{card.x + 14, textTop, card.width - 28, std::max(24, card.y + card.height - textTop - 10)};
  UITheme::drawCenteredWrappedText(renderer, descBounds, UI_10_FONT_ID, I18N.get(kKeyboardStyleDescs[idx]), 3, true,
                                   EpdFontFamily::REGULAR, UITheme::TextVerticalAlignment::CENTER);
}

void SetupWizardActivity::drawDisplayModePreview(const Rect& card) const {
  efficientui::drawStaticCard(renderer, card.x, card.y, card.width, card.height, 8, 1, /*fillWhite=*/true);

  const int selected = nav.selected;
  const int idx = (selected >= 0 && selected < kDisplayModeCount) ? selected : 0;
  const bool previewEfficient = (idx == 0);

  // Compact visual silhouette comparing list pointer + card highlight in each mode.
  const int diagY = card.y + 12;
  const int diagH = 44;
  const int totalW = std::min(card.width - 36, 336);
  const int startX = card.x + (card.width - totalW) / 2;
  const int leftW = (totalW - 16) / 2;
  const int rightX = startX + leftW + 16;
  const int rightW = totalW - leftW - 16;

  // Left miniature: 2-row list highlight (Triangle vs Filled Pill)
  if (previewEfficient) {
    const int triY = diagY + 11;
    const int triX[3] = {startX + 4, startX + 13, startX + 4};
    const int triYs[3] = {triY - 6, triY, triY + 6};
    renderer.fillPolygon(triX, triYs, 3, true);
    renderer.fillRect(startX + 18, diagY + 8, leftW - 28, 5, true);
    renderer.drawLine(startX + 4, diagY + 21, startX + leftW - 4, diagY + 21, 1, true);
    renderer.fillRect(startX + 18, diagY + 30, leftW - 46, 4, true);
  } else {
    renderer.fillRoundedRect(startX, diagY + 2, leftW, 18, 5, Color::LightGray);
    renderer.fillRect(startX + 10, diagY + 8, leftW - 24, 5, true);
    renderer.drawLine(startX + 4, diagY + 23, startX + leftW - 4, diagY + 23, 1, true);
    renderer.fillRect(startX + 10, diagY + 31, leftW - 40, 4, true);
  }

  // Right miniature: selected card highlight (Hollow 3px + accent bar vs Solid Black fill)
  const bool cardFg = efficientui::drawSelectableCard(renderer, rightX, diagY + 2, rightW, diagH - 4, 8, true,
                                                      /*drawUnselectedBorder=*/true, /*unselectedBorderWidth=*/1,
                                                      /*fillUnselectedWhite=*/false, /*eff=*/previewEfficient);
  renderer.drawRect(rightX + 14, diagY + 10, 16, 16, 2, cardFg);
  renderer.fillRect(rightX + 38, diagY + 12, std::max(16, rightW - 52), 5, cardFg);
  renderer.fillRect(rightX + 38, diagY + 22, std::max(12, rightW - 72), 4, cardFg);

  const int textTop = diagY + diagH + 6;
  const Rect descBounds{card.x + 14, textTop, card.width - 28, std::max(24, card.y + card.height - textTop - 8)};
  UITheme::drawCenteredWrappedText(renderer, descBounds, UI_10_FONT_ID, I18N.get(kDisplayModeDescs[idx]), 3, true,
                                   EpdFontFamily::REGULAR, UITheme::TextVerticalAlignment::CENTER);
}

void SetupWizardActivity::drawFooter() {
  if (step != Step::Language) {
    const auto& metrics = UITheme::getInstance().getMetrics();
    const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
    const int padX = metrics.contentSidePadding;
    const Rect card{safe.x + padX, safe.y + safe.height - kPreviewBottomGap - kPreviewPanelHeight,
                    safe.width - padX * 2, kPreviewPanelHeight};
    if (step == Step::Controls) {
      drawControlsPreview(card);
    } else if (step == Step::Keyboard) {
      drawKeyboardPreview(card);
    } else if (step == Step::DisplayMode) {
      drawDisplayModePreview(card);
    }
  }

  const char* backLabel = (firstBoot && step == Step::Language) ? tr(STR_SETUP_SKIP) : tr(STR_BACK);
  const char* confirmLabel = isLastStep() ? tr(STR_DONE) : tr(STR_SETUP_NEXT);
  const bool sideHoriz = mappedInput.usesHorizontalSideButtonsInMenus();
  const auto hints = mappedInput.mapMenuHints(backLabel, confirmLabel, sideHoriz ? tr(STR_DIR_UP) : "^",
                                              sideHoriz ? tr(STR_DIR_DOWN) : "v");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
}
