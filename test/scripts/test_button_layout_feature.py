#!/usr/bin/env python3
"""Host regression tests for CrossDeck's configurable button layout & menu side-key feature."""

from pathlib import Path
import subprocess
import tempfile

REPO = Path(__file__).resolve().parents[2]


def extract_between(src: str, start_marker: str, end_marker: str) -> str:
    start = src.index(start_marker)
    end = src.index(end_marker, start)
    return src[start:end]


def main() -> None:
    settings_h = (REPO / "src" / "CrossPointSettings.h").read_text(encoding="utf-8")
    settings_cpp = (REPO / "src" / "CrossPointSettings.cpp").read_text(encoding="utf-8")
    mapped_cpp = (REPO / "src" / "MappedInputManager.cpp").read_text(encoding="utf-8")
    settings_act = (REPO / "src" / "activities" / "settings" / "SettingsActivity.cpp").read_text(encoding="utf-8")
    settings_html = (REPO / "src" / "network" / "html" / "SettingsPage.html").read_text(encoding="utf-8")
    lyra_cpp = (REPO / "src" / "components" / "themes" / "lyra" / "LyraTheme.cpp").read_text(encoding="utf-8")
    base_cpp = (REPO / "src" / "components" / "themes" / "BaseTheme.cpp").read_text(encoding="utf-8")
    home_cpp = (REPO / "src" / "activities" / "home" / "HomeActivity.cpp").read_text(encoding="utf-8")
    kb_cpp = (REPO / "src" / "activities" / "util" / "KeyboardEntryActivity.cpp").read_text(encoding="utf-8")
    tab_cpp = (REPO / "src" / "activities" / "UiTabListActivity.cpp").read_text(encoding="utf-8")
    lib_cpp = (REPO / "src" / "activities" / "library" / "LibraryListActivity.cpp").read_text(encoding="utf-8")
    wifi_cpp = (REPO / "src" / "activities" / "network" / "WifiSelectionActivity.cpp").read_text(encoding="utf-8")
    pct_cpp = (REPO / "src" / "activities" / "reader" / "EpubReaderPercentSelectionActivity.cpp").read_text(
        encoding="utf-8"
    )
    ivl_cpp = (REPO / "src" / "activities" / "util" / "IntervalSelectionActivity.cpp").read_text(encoding="utf-8")
    qr_exp_cpp = (REPO / "src" / "apps" / "QrExportActivity.cpp").read_text(encoding="utf-8")

    # 1. Static invariants: persistence, one-time migration, settings UI, web UI, upright edge arrows.
    assert 'doc["crossdeckNavVersion"] = crossdeckNavVersion;' in settings_cpp
    assert 'doc["crossdeckNavVersion"] | (uint8_t)0' in settings_cpp
    assert "applyFrontButtonPreset(PRESET_LEFT_CONFIRM_BACK_RIGHT);" in settings_cpp
    assert '"frontButtonPreset"' in settings_act
    assert "&CrossPointSettings::menuNavAxis" in settings_act
    assert "'frontButtonPreset'" in settings_html
    assert "'menuNavAxis'" in settings_html
    assert "label[1] == '\\0'" in lyra_cpp
    assert "label[1] == '\\0'" in base_cpp
    assert "mappedInput.menuButton(MappedInputManager::Button::Up)" in home_cpp
    assert "mappedInput.mapDirectionalMenuHints(" in home_cpp
    assert "mappedInput.menuButton(MappedInputManager::Button::Up)" in kb_cpp
    assert "mappedInput.mapDirectionalMenuHints(" in kb_cpp
    assert "mappedInput.menuButton(MappedInputManager::Button::Left)" in tab_cpp
    assert "mappedInput.menuButton(MappedInputManager::Button::Left)" in lib_cpp
    assert "mappedInput.menuButton(MappedInputManager::Button::Up)" in wifi_cpp
    assert "mappedInput.mapMenuHints(" in wifi_cpp
    assert "mappedInput.usesHorizontalSideButtonsInMenus()" in pct_cpp
    assert "mappedInput.usesHorizontalSideButtonsInMenus()" in ivl_cpp
    assert "mappedInput.menuButton(MappedInputManager::Button::Left)" in qr_exp_cpp

    # Every app and activity must route side button hints through mapMenuHints/mapDirectionalMenuHints
    # rather than hardcoding "<" / ">" or "QR>".
    for cpp_path in list((REPO / "src" / "apps").glob("*.cpp")) + list((REPO / "src" / "activities").rglob("*.cpp")):
        text = cpp_path.read_text(encoding="utf-8")
        assert 'drawSideButtonHints(renderer, "<", ">")' not in text, f"Hardcoded side hints in {cpp_path}"
        assert 'drawSideButtonHints(renderer, "", "QR>")' not in text, f"Hardcoded side hints in {cpp_path}"

    # 2. Extract and compile production preset + menuButton + mapLabels methods.
    enums_block = extract_between(
        settings_h,
        "  enum FRONT_BUTTON_HARDWARE {",
        "  // Side button layout options",
    )
    helpers_block = extract_between(
        settings_h,
        "  static bool useHorizontalSideButtonsForAxis(",
        "  // Reader font settings",
    )
    map_labels_block = extract_between(
        mapped_cpp,
        "MappedInputManager::Labels MappedInputManager::mapLabels(",
        "int MappedInputManager::getPressedFrontButton()",
    )
    menu_button_block = mapped_cpp[mapped_cpp.index("bool MappedInputManager::hasEdgeSideButtons()") :]
    app_controls_cpp = (REPO / "src" / "util" / "AppControls.cpp").read_text(encoding="utf-8")
    app_controls_core = extract_between(
        app_controls_cpp,
        "AppControlScope AppControlsStore::scopeForActivity(",
        "bool AppControlsStore::loadFromFile()",
    )

    hal_stub = r"""
#pragma once
#include <cstdint>
struct HalGPIO {
  enum { BTN_BACK = 0, BTN_CONFIRM = 1, BTN_LEFT = 2, BTN_RIGHT = 3, BTN_UP = 4, BTN_DOWN = 5, BTN_POWER = 6 };
  bool edgeSideButtons = true;
  bool touch = false;
  bool hasTouch() const { return touch; }
  bool hasEdgeSideButtons() const { return edgeSideButtons; }
  bool isPressed(uint8_t) const { return false; }
  bool wasReleased(uint8_t) const { return false; }
  bool isPowerButtonPhysicallyPressed() const { return false; }
};
"""

    harness = (
        r"""
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>

namespace BoardConfig {
  bool onePage = false;
  bool isOnePage() { return onePage; }
}

#define private public
#include "MappedInputManager.h"
#undef private

static bool isValidScope(AppControlScope scope) {
  const auto idx = static_cast<size_t>(scope);
  return idx > 0 && idx < AppControlsStore::SCOPE_COUNT;
}

class GfxRenderer {
 public:
  enum Orientation { Portrait, LandscapeClockwise, PortraitInverted, LandscapeCounterClockwise };
  Orientation orientation = Portrait;
  Orientation getOrientation() const { return orientation; }
};

struct CrossPointSettings {
"""
        + enums_block
        + r"""
  uint8_t menuNavAxis = MENU_SIDE_AUTO;
  uint8_t frontButtonBack = DEFAULT_FRONT_BTN_BACK;
  uint8_t frontButtonConfirm = DEFAULT_FRONT_BTN_CONFIRM;
  uint8_t frontButtonLeft = DEFAULT_FRONT_BTN_LEFT;
  uint8_t frontButtonRight = DEFAULT_FRONT_BTN_RIGHT;
"""
        + helpers_block
        + r"""
} SETTINGS;

"""
        + app_controls_core
        + r"""
bool MappedInputManager::isNavDirectionSwapped() const { return false; }
MappedInputManager::Button MappedInputManager::mapScreenDirection(Button b) const { return b; }
"""
        + map_labels_block
        + "\n"
        + menu_button_block
        + r"""

int main() {
  using Button = MappedInputManager::Button;
  HalGPIO gpio;
  GfxRenderer renderer;
  MappedInputManager input(gpio, renderer);

  // Default CrossDeck layout: Left (0), Select (1), Back (2), Right (3).
  assert(SETTINGS.frontButtonLeft == 0);
  assert(SETTINGS.frontButtonConfirm == 1);
  assert(SETTINGS.frontButtonBack == 2);
  assert(SETTINGS.frontButtonRight == 3);
  assert(SETTINGS.frontButtonPresetIndex() == CrossPointSettings::PRESET_LEFT_CONFIRM_BACK_RIGHT);

  // Bottom hints on X3 render left-to-right as [Up] [Select] [Resume] [Down].
  const auto defLabels = input.mapLabels("Resume", "Select", "Up", "Down");
  assert(std::strcmp(defLabels.btn1, "Up") == 0);
  assert(std::strcmp(defLabels.btn2, "Select") == 0);
  assert(std::strcmp(defLabels.btn3, "Resume") == 0);
  assert(std::strcmp(defLabels.btn4, "Down") == 0);

  // All 5 named presets round-trip and produce distinct physical orders.
  for (uint8_t p = 0; p < CrossPointSettings::PRESET_CUSTOM; ++p) {
    SETTINGS.applyFrontButtonPreset(p);
    assert(SETTINGS.frontButtonPresetIndex() == p);
    uint8_t seen = 0;
    seen |= 1u << SETTINGS.frontButtonBack;
    seen |= 1u << SETTINGS.frontButtonConfirm;
    seen |= 1u << SETTINGS.frontButtonLeft;
    seen |= 1u << SETTINGS.frontButtonRight;
    assert(seen == 0x0F);
  }

  // Classic CrossPoint preset produces [Resume] [Select] [Left] [Right].
  SETTINGS.applyFrontButtonPreset(CrossPointSettings::PRESET_BACK_CONFIRM_LEFT_RIGHT);
  const auto classicLabels = input.mapLabels("Resume", "Select", "Left", "Right");
  assert(std::strcmp(classicLabels.btn1, "Resume") == 0);
  assert(std::strcmp(classicLabels.btn2, "Select") == 0);
  assert(std::strcmp(classicLabels.btn3, "Left") == 0);
  assert(std::strcmp(classicLabels.btn4, "Right") == 0);

  // Arbitrary custom permutation reports PRESET_CUSTOM.
  SETTINGS.frontButtonBack = 3;
  SETTINGS.frontButtonConfirm = 2;
  SETTINGS.frontButtonLeft = 1;
  SETTINGS.frontButtonRight = 0;
  assert(SETTINGS.frontButtonPresetIndex() == CrossPointSettings::PRESET_CUSTOM);
  // Applying PRESET_CUSTOM is a no-op so it never clobbers a custom remap.
  SETTINGS.applyFrontButtonPreset(CrossPointSettings::PRESET_CUSTOM);
  assert(SETTINGS.frontButtonBack == 3 && SETTINGS.frontButtonRight == 0);

  // Auto mode uses horizontal side buttons on X3 (edge buttons) and vertical on X4 (stacked).
  SETTINGS.menuNavAxis = CrossPointSettings::MENU_SIDE_AUTO;
  gpio.edgeSideButtons = true;
  assert(input.usesHorizontalSideButtonsInMenus());
  assert(input.menuButton(Button::Left) == Button::Up);
  assert(input.menuButton(Button::Right) == Button::Down);
  assert(input.menuButton(Button::Up) == Button::Left);
  assert(input.menuButton(Button::Down) == Button::Right);
  assert(input.menuButton(Button::Back) == Button::Back);
  assert(input.menuButton(Button::Confirm) == Button::Confirm);

  gpio.edgeSideButtons = false;
  assert(!input.usesHorizontalSideButtonsInMenus());
  assert(input.menuButton(Button::Left) == Button::Left);
  assert(input.menuButton(Button::Right) == Button::Right);
  assert(input.menuButton(Button::Up) == Button::Up);
  assert(input.menuButton(Button::Down) == Button::Down);

  // Explicit overrides force horizontal or vertical side keys regardless of board.
  SETTINGS.menuNavAxis = CrossPointSettings::MENU_SIDE_LEFT_RIGHT;
  gpio.edgeSideButtons = false;
  assert(input.usesHorizontalSideButtonsInMenus());
  assert(input.menuButton(Button::Left) == Button::Up);

  SETTINGS.menuNavAxis = CrossPointSettings::MENU_SIDE_UP_DOWN;
  gpio.edgeSideButtons = true;
  assert(!input.usesHorizontalSideButtonsInMenus());
  assert(input.menuButton(Button::Left) == Button::Left);

  // Verify shared mapMenuHints & mapDirectionalMenuHints honor both Front Button Layout and Menu Side Keys.
  SETTINGS.applyFrontButtonPreset(CrossPointSettings::PRESET_LEFT_CONFIRM_BACK_RIGHT);
  SETTINGS.menuNavAxis = CrossPointSettings::MENU_SIDE_AUTO;
  gpio.edgeSideButtons = true;
  {
    const auto dirHints = input.mapDirectionalMenuHints("Back", "Select", "Up", "Down", "Left", "Right");
    assert(std::strcmp(dirHints.front.btn1, "Up") == 0);
    assert(std::strcmp(dirHints.front.btn2, "Select") == 0);
    assert(std::strcmp(dirHints.front.btn3, "Back") == 0);
    assert(std::strcmp(dirHints.front.btn4, "Down") == 0);
    assert(std::strcmp(dirHints.sideTop, "<") == 0);
    assert(std::strcmp(dirHints.sideBottom, ">") == 0);

    const auto customHints = input.mapMenuHints("Back", "Toggle", "Up", "Down", "<", "QR>");
    assert(std::strcmp(customHints.front.btn1, "Up") == 0);
    assert(std::strcmp(customHints.front.btn4, "Down") == 0);
    assert(std::strcmp(customHints.sideTop, "<") == 0);
    assert(std::strcmp(customHints.sideBottom, "QR>") == 0);
  }

  // Switching Menu Side Keys to Up/Down swaps front/side hints together with menuButton().
  SETTINGS.menuNavAxis = CrossPointSettings::MENU_SIDE_UP_DOWN;
  {
    const auto dirHints = input.mapDirectionalMenuHints("Back", "Select", "Up", "Down", "Left", "Right");
    assert(std::strcmp(dirHints.front.btn1, "Left") == 0);
    assert(std::strcmp(dirHints.front.btn2, "Select") == 0);
    assert(std::strcmp(dirHints.front.btn3, "Back") == 0);
    assert(std::strcmp(dirHints.front.btn4, "Right") == 0);
    assert(std::strcmp(dirHints.sideTop, "^") == 0);
    assert(std::strcmp(dirHints.sideBottom, "v") == 0);

    const auto customHints = input.mapMenuHints("Back", "Toggle", "Up", "Down", "<", "QR>");
    assert(std::strcmp(customHints.front.btn1, "<") == 0);
    assert(std::strcmp(customHints.front.btn4, "QR>") == 0);
    assert(std::strcmp(customHints.sideTop, "Up") == 0);
    assert(std::strcmp(customHints.sideBottom, "Down") == 0);
  }

  // Classic CrossPoint front layout + horizontal side keys routes Back/Select/Up/Down to physical order.
  SETTINGS.applyFrontButtonPreset(CrossPointSettings::PRESET_BACK_CONFIRM_LEFT_RIGHT);
  SETTINGS.menuNavAxis = CrossPointSettings::MENU_SIDE_LEFT_RIGHT;
  gpio.edgeSideButtons = false;
  {
    const auto dirHints = input.mapDirectionalMenuHints("Back", "Select", "Up", "Down", "Left", "Right");
    assert(std::strcmp(dirHints.front.btn1, "Back") == 0);
    assert(std::strcmp(dirHints.front.btn2, "Select") == 0);
    assert(std::strcmp(dirHints.front.btn3, "Up") == 0);
    assert(std::strcmp(dirHints.front.btn4, "Down") == 0);
    assert(std::strcmp(dirHints.sideTop, "<") == 0);
    assert(std::strcmp(dirHints.sideBottom, ">") == 0);
  }

  // Per-app control overrides: Keyboard can override global controls without affecting Home or Settings.
  SETTINGS.applyFrontButtonPreset(CrossPointSettings::PRESET_LEFT_CONFIRM_BACK_RIGHT);
  SETTINGS.menuNavAxis = CrossPointSettings::MENU_SIDE_AUTO;
  gpio.edgeSideButtons = true;
  APP_CONTROLS.resetAll();
  assert(AppControlsStore::scopeForActivity("KeyboardEntry") == AppControlScope::Keyboard);
  assert(AppControlsStore::scopeForActivity("Home") == AppControlScope::Home);
  assert(AppControlsStore::scopeForActivity("NekoLite") == AppControlScope::NekoLite);
  assert(AppControlsStore::scopeForActivity("Settings") == AppControlScope::Global);
  assert(AppControlsStore::scopeForActivity("AppControls") == AppControlScope::Global);
  assert(APP_CONTROLS.customScopeCount() == 0);

  // Override Keyboard to Classic front layout + Up/Down side keys.
  APP_CONTROLS.setFrontPreset(AppControlScope::Keyboard, CrossPointSettings::PRESET_BACK_CONFIRM_LEFT_RIGHT);
  APP_CONTROLS.setMenuNavAxis(AppControlScope::Keyboard, CrossPointSettings::MENU_SIDE_UP_DOWN);
  assert(APP_CONTROLS.customScopeCount() == 1);

  input.setActiveControlScope(AppControlScope::Home);
  assert(input.usesHorizontalSideButtonsInMenus());
  {
    const auto h = input.mapDirectionalMenuHints("Back", "Select", "Up", "Down", "Left", "Right");
    assert(std::strcmp(h.front.btn1, "Up") == 0);
    assert(std::strcmp(h.front.btn2, "Select") == 0);
    assert(std::strcmp(h.front.btn3, "Back") == 0);
    assert(std::strcmp(h.front.btn4, "Down") == 0);
    assert(std::strcmp(h.sideTop, "<") == 0);
  }

  input.setActiveControlScope(AppControlScope::Keyboard);
  assert(!input.usesHorizontalSideButtonsInMenus());
  {
    const auto h = input.mapDirectionalMenuHints("Back", "Select", "Up", "Down", "Left", "Right");
    assert(std::strcmp(h.front.btn1, "Back") == 0);
    assert(std::strcmp(h.front.btn2, "Select") == 0);
    assert(std::strcmp(h.front.btn3, "Left") == 0);
    assert(std::strcmp(h.front.btn4, "Right") == 0);
    assert(std::strcmp(h.sideTop, "^") == 0);
    assert(std::strcmp(h.sideBottom, "v") == 0);
  }

  // Resetting Keyboard restores global default automatically.
  APP_CONTROLS.resetScope(AppControlScope::Keyboard);
  assert(APP_CONTROLS.customScopeCount() == 0);
  assert(input.usesHorizontalSideButtonsInMenus());
  {
    const auto h = input.mapDirectionalMenuHints("Back", "Select", "Up", "Down", "Left", "Right");
    assert(std::strcmp(h.front.btn1, "Up") == 0);
    assert(std::strcmp(h.sideTop, "<") == 0);
  }

  return 0;
}
"""
    )

    with tempfile.TemporaryDirectory(prefix="button-layout-feature-") as directory:
        tmp = Path(directory)
        (tmp / "HalGPIO.h").write_text(hal_stub, encoding="utf-8")
        src_path = tmp / "test.cpp"
        bin_path = tmp / "test"
        src_path.write_text(harness, encoding="utf-8")
        subprocess.run(
            [
                "c++",
                "-std=c++20",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-I" + str(tmp),
                "-I" + str(REPO / "src"),
                str(src_path),
                "-o",
                str(bin_path),
            ],
            check=True,
        )
        subprocess.run([str(bin_path)], check=True)

    # Verify global BLE remote UI & Anki invariants so regressions cannot break remote navigation.
    act_h = (REPO / "src/activities/Activity.h").read_text(encoding="utf-8")
    assert "virtual bool acceptsRemoteInput() const { return true; }" in act_h
    for opt_out_rel in (
        "src/activities/settings/BleSettingsActivity.h",
        "src/activities/CatalogActivity.h",
        "src/activities/network/CrossPointWebServerActivity.h",
        "src/activities/network/WifiSelectionActivity.h",
        "src/activities/network/UsbDriveActivity.h",
        "src/activities/network/UsbSerialTransferActivity.h",
        "src/activities/settings/ButtonRemapActivity.h",
        "src/activities/settings/OtaUpdateActivity.h",
        "src/activities/settings/SdFirmwareUpdateActivity.h",
    ):
        opt_text = (REPO / opt_out_rel).read_text(encoding="utf-8")
        assert "acceptsRemoteInput() const override { return false; }" in opt_text, f"Missing BLE opt-out in {opt_out_rel}"

    anki_cpp = (REPO / "src/activities/anki/AnkiActivity.cpp").read_text(encoding="utf-8")
    for token in (
        "switch (mappedInput.remoteButton())",
        "case RemoteButton::Back:",
        "case RemoteButton::Previous:",
        "case RemoteButton::AltPrevious:",
        "case RemoteButton::AltNext:",
    ):
        assert token in anki_cpp, f"Missing Anki remote control handler: {token}"

    home_cpp = (REPO / "src/activities/home/HomeActivity.cpp").read_text(encoding="utf-8")
    assert "mappedInput.remoteButton()" in home_cpp and "RemoteButton::Next" in home_cpp

    print("ButtonLayoutFeatureTest PASSED")


if __name__ == "__main__":
    main()
