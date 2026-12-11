#include "AppControlsActivity.h"

#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <Memory.h>

#include <algorithm>
#include <array>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "components/UITheme.h"

namespace fui = freeink::ui;

namespace {
constexpr std::array<AppControlScope, 6> kAppScopes = {
    AppControlScope::Home,     AppControlScope::Keyboard, AppControlScope::Reader,
    AppControlScope::NekoLite, AppControlScope::Anki,     AppControlScope::GamesAndApps,
};

constexpr std::array<StrId, 6> kFrontOptions = {
    StrId::STR_USE_GLOBAL_DEFAULT,
    StrId::STR_FRONT_LAYOUT_LCBR,
    StrId::STR_FRONT_LAYOUT_LBCR,
    StrId::STR_FRONT_LAYOUT_BCLR,
    StrId::STR_FRONT_LAYOUT_LRBC,
    StrId::STR_FRONT_LAYOUT_BCRL,
};

constexpr std::array<StrId, 4> kSideOptions = {
    StrId::STR_USE_GLOBAL_DEFAULT,
    StrId::STR_MENU_SIDE_AUTO,
    StrId::STR_MENU_SIDE_LR,
    StrId::STR_MENU_SIDE_UD,
};
}  // namespace

AppControlsActivity::AppControlsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                         const AppControlScope scope)
    : UiListActivity("AppControls", renderer, mappedInput), scope_(scope) {}

void AppControlsActivity::onEnter() {
  UiListActivity::onEnter();
  rebuildRows();
}

StrId AppControlsActivity::scopeLabelId(const AppControlScope scope) {
  switch (scope) {
    case AppControlScope::Home:
      return StrId::STR_APP_SCOPE_HOME;
    case AppControlScope::Keyboard:
      return StrId::STR_APP_SCOPE_KEYBOARD;
    case AppControlScope::Reader:
      return StrId::STR_APP_SCOPE_READER;
    case AppControlScope::NekoLite:
      return StrId::STR_APP_SCOPE_NEKO;
    case AppControlScope::Anki:
      return StrId::STR_APP_SCOPE_ANKI;
    case AppControlScope::GamesAndApps:
      return StrId::STR_APP_SCOPE_APPS;
    default:
      return StrId::STR_PER_APP_CONTROLS;
  }
}

StrId AppControlsActivity::frontPresetLabelId(const uint8_t preset) {
  switch (preset) {
    case CrossPointSettings::PRESET_LEFT_CONFIRM_BACK_RIGHT:
      return StrId::STR_FRONT_LAYOUT_LCBR;
    case CrossPointSettings::PRESET_LEFT_BACK_CONFIRM_RIGHT:
      return StrId::STR_FRONT_LAYOUT_LBCR;
    case CrossPointSettings::PRESET_BACK_CONFIRM_LEFT_RIGHT:
      return StrId::STR_FRONT_LAYOUT_BCLR;
    case CrossPointSettings::PRESET_LEFT_RIGHT_BACK_CONFIRM:
      return StrId::STR_FRONT_LAYOUT_LRBC;
    case CrossPointSettings::PRESET_BACK_CONFIRM_RIGHT_LEFT:
      return StrId::STR_FRONT_LAYOUT_BCRL;
    default:
      return StrId::STR_USE_GLOBAL_DEFAULT;
  }
}

StrId AppControlsActivity::sideAxisLabelId(const uint8_t axis) {
  switch (axis) {
    case CrossPointSettings::MENU_SIDE_AUTO:
      return StrId::STR_MENU_SIDE_AUTO;
    case CrossPointSettings::MENU_SIDE_LEFT_RIGHT:
      return StrId::STR_MENU_SIDE_LR;
    case CrossPointSettings::MENU_SIDE_UP_DOWN:
      return StrId::STR_MENU_SIDE_UD;
    default:
      return StrId::STR_USE_GLOBAL_DEFAULT;
  }
}

std::string AppControlsActivity::scopeSummary(const AppControlScope scope) const {
  const auto& ov = APP_CONTROLS.get(scope);
  if (ov.isDefault()) {
    return tr(STR_USE_GLOBAL_DEFAULT);
  }
  if (ov.frontPreset != AppControlOverride::INHERIT && ov.menuNavAxis != AppControlOverride::INHERIT) {
    return tr(STR_FRONT_LAYOUT_CUSTOM);
  }
  if (ov.menuNavAxis != AppControlOverride::INHERIT) {
    return I18N.get(sideAxisLabelId(ov.menuNavAxis));
  }
  return I18N.get(frontPresetLabelId(ov.frontPreset));
}

void AppControlsActivity::rebuildRows() {
  rowItems_.clear();
  rowValues_.clear();

  if (scope_ == AppControlScope::Global) {
    const bool hasCustom = APP_CONTROLS.customScopeCount() > 0;
    const size_t total = kAppScopes.size() + (hasCustom ? 1 : 0);
    rowValues_.assign(total, std::string());
    rowItems_.reserve(total);
    for (size_t i = 0; i < kAppScopes.size(); ++i) {
      fui::ListItem item;
      item.label = I18N.get(scopeLabelId(kAppScopes[i]));
      item.actionValue = static_cast<int16_t>(i);
      rowItems_.push_back(item);
    }
    if (hasCustom) {
      fui::ListItem resetItem;
      resetItem.label = tr(STR_RESET_ALL_TO_GLOBAL);
      resetItem.actionValue = static_cast<int16_t>(kAppScopes.size());
      rowItems_.push_back(resetItem);
    }
  } else {
    const bool showFront = !BoardConfig::hasTouch() && BoardConfig::hasHorizontalKeys();
    const size_t total = showFront ? 3 : 2;
    rowValues_.assign(total, std::string());
    rowItems_.reserve(total);

    int16_t idx = 0;
    if (showFront) {
      fui::ListItem frontItem;
      frontItem.label = tr(STR_FRONT_BUTTONS_SHORT);
      frontItem.actionValue = idx++;
      rowItems_.push_back(frontItem);
    }
    fui::ListItem sideItem;
    sideItem.label = tr(STR_SIDE_KEYS_SHORT);
    sideItem.actionValue = idx++;
    rowItems_.push_back(sideItem);

    fui::ListItem resetItem;
    resetItem.label = tr(STR_RESET_TO_GLOBAL);
    resetItem.actionValue = idx++;
    rowItems_.push_back(resetItem);
  }

  if (nav.selected >= static_cast<int>(rowItems_.size())) {
    nav.selected = rowItems_.empty() ? 0 : static_cast<int>(rowItems_.size()) - 1;
  }
}

const char* AppControlsActivity::headerTitle() const {
  return I18N.get(scopeLabelId(scope_));
}

bool AppControlsActivity::handleCustomInput() {
  return optionPopup_.handleInput(mappedInput, [this] { requestUpdate(); });
}

void AppControlsActivity::activateIndex(const int index) {
  if (optionPopup_.isActive()) return;
  if (index < 0 || index >= static_cast<int>(rowItems_.size())) return;
  app.clearTapFlash();
  nav.selected = index;

  if (scope_ == AppControlScope::Global) {
    if (index < static_cast<int>(kAppScopes.size())) {
      auto child = makeUniqueNoThrow<AppControlsActivity>(renderer, mappedInput, kAppScopes[index]);
      if (!child) return;
      startActivityForResult(std::move(child), [this](const ActivityResult&) {
        rebuildRows();
        requestUpdate();
      });
      return;
    }
    // Reset All to Global
    APP_CONTROLS.resetAll();
    APP_CONTROLS.saveToFile();
    rebuildRows();
    requestUpdate();
    return;
  }

  const bool showFront = !BoardConfig::hasTouch() && BoardConfig::hasHorizontalKeys();
  const int frontRow = showFront ? 0 : -1;
  const int sideRow = showFront ? 1 : 0;
  const int resetRow = showFront ? 2 : 1;

  if (index == frontRow) {
    const uint8_t cur = APP_CONTROLS.frontPresetOverride(scope_);
    const int curIdx = (cur < CrossPointSettings::PRESET_CUSTOM) ? static_cast<int>(cur) + 1 : 0;
    optionPopup_.show(StrId::STR_FRONT_BUTTONS_SHORT, kFrontOptions.data(), static_cast<int>(kFrontOptions.size()),
                      curIdx, [this](const int chosen) {
                        const uint8_t preset =
                            (chosen == 0) ? AppControlOverride::INHERIT : static_cast<uint8_t>(chosen - 1);
                        APP_CONTROLS.setFrontPreset(scope_, preset);
                        APP_CONTROLS.saveToFile();
                        rebuildRows();
                      });
    requestUpdate();
    return;
  }

  if (index == sideRow) {
    const uint8_t cur = APP_CONTROLS.menuNavAxisOverride(scope_);
    const int curIdx = (cur < CrossPointSettings::MENU_NAV_AXIS_COUNT) ? static_cast<int>(cur) + 1 : 0;
    optionPopup_.show(StrId::STR_SIDE_KEYS_SHORT, kSideOptions.data(), static_cast<int>(kSideOptions.size()), curIdx,
                      [this](const int chosen) {
                        const uint8_t axis =
                            (chosen == 0) ? AppControlOverride::INHERIT : static_cast<uint8_t>(chosen - 1);
                        APP_CONTROLS.setMenuNavAxis(scope_, axis);
                        APP_CONTROLS.saveToFile();
                        rebuildRows();
                      });
    requestUpdate();
    return;
  }

  if (index == resetRow) {
    APP_CONTROLS.resetScope(scope_);
    APP_CONTROLS.saveToFile();
    rebuildRows();
    requestUpdate();
  }
}

void AppControlsActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  if (scope_ == AppControlScope::Global) {
    for (size_t i = 0; i < kAppScopes.size() && i < rowValues_.size(); ++i) {
      rowValues_[i] = scopeSummary(kAppScopes[i]);
      rowItems_[i].value = rowValues_[i].c_str();
    }
    if (rowValues_.size() > kAppScopes.size()) {
      rowValues_[kAppScopes.size()].clear();
      rowItems_[kAppScopes.size()].value = nullptr;
    }
  } else {
    const auto& ov = APP_CONTROLS.get(scope_);
    const bool showFront = !BoardConfig::hasTouch() && BoardConfig::hasHorizontalKeys();
    size_t row = 0;
    if (showFront && row < rowValues_.size()) {
      rowValues_[row] = I18N.get(frontPresetLabelId(ov.frontPreset));
      rowItems_[row].value = rowValues_[row].c_str();
      ++row;
    }
    if (row < rowValues_.size()) {
      rowValues_[row] = I18N.get(sideAxisLabelId(ov.menuNavAxis));
      rowItems_[row].value = rowValues_[row].c_str();
      ++row;
    }
    if (row < rowValues_.size()) {
      rowValues_[row].clear();
      rowItems_[row].value = nullptr;
    }
  }

  fui::ListProps props;
  props.items = rowItems_.data();
  props.count = static_cast<uint16_t>(rowItems_.size());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  props.valueInset = 8;
  props.labelText = mappedInput.hasTouch() ? screen.theme().bodyText : screen.theme().smallText;
  props.labelText.maxLines = 2;
  syncListViewport(screen, props);
  screen.list(props);
}

void AppControlsActivity::drawFooter() {
  const bool sideHoriz = mappedInput.usesHorizontalSideButtonsInMenus();
  const auto hints =
      mappedInput.mapMenuHints(tr(STR_BACK), tr(STR_SELECT), sideHoriz ? tr(STR_DIR_UP) : "^",
                               sideHoriz ? tr(STR_DIR_DOWN) : "v");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
}

void AppControlsActivity::render(RenderLock&& lock) {
  if (optionPopup_.processRender(renderer, mappedInput)) return;
  UiListActivity::render(std::move(lock));
}
