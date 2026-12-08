#!/usr/bin/env python3
"""Static & helper regression checks for Personal Hub, X3 ESP32-C3 stability, and Anki tooling."""

import importlib.util
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def strip_cpp_comments(src: str) -> str:
    src = re.sub(r"/\*[\s\S]*?\*/", "", src)
    src = re.sub(r"//[^\n]*", "", src)
    return src


def check_esp32c3_responsiveness_guards() -> None:
    pm_src = strip_cpp_comments((ROOT / "lib/hal/HalPowerManager.cpp").read_text(encoding="utf-8"))
    assert "light_sleep_enable = true" not in pm_src, (
        "ESP32-C3 automatic light sleep breaks SAR ADC ladder buttons and USB-CDC; "
        "light_sleep_enable must remain false."
    )
    assert "light_sleep_enable = false" in pm_src, (
        "Expected explicit light_sleep_enable = false guard in HalPowerManager.cpp."
    )

    wake_src = strip_cpp_comments((ROOT / "lib/hal/InputWake.cpp").read_text(encoding="utf-8"))
    match = re.search(r"ANALOG_IDLE_POLL_MS\s*=\s*(\d+)", wake_src)
    assert match, "Expected ANALOG_IDLE_POLL_MS constant in lib/hal/InputWake.cpp"
    max_ms = int(match.group(1))
    assert max_ms <= 25, f"ANALOG_IDLE_POLL_MS={max_ms}ms is too slow and drops short button taps (must be <= 25ms)"


def check_fat32_home_stall_guards() -> None:
    home_src = strip_cpp_comments((ROOT / "src/activities/home/HomeActivity.cpp").read_text(encoding="utf-8"))
    hub_src = strip_cpp_comments((ROOT / "src/components/HubHomeUi.cpp").read_text(encoding="utf-8"))
    assert "Storage.usedBytes()" not in home_src, (
        "HomeActivity.cpp must not call Storage.usedBytes() (triggers 5s FAT32 freeClusterCount scan)."
    )
    assert "Storage.usedBytes()" not in hub_src, (
        "HubHomeUi.cpp must not call Storage.usedBytes() (triggers 5s FAT32 freeClusterCount scan)."
    )

    ws_src = strip_cpp_comments((ROOT / "src/network/CrossPointWebServer.cpp").read_text(encoding="utf-8"))
    assert "sdUsedCached" in ws_src, (
        "CrossPointWebServer::handleStatus() should cache sdUsedBytes to avoid stalling every poll."
    )


def check_settings_and_dashboard_defaults() -> None:
    settings_h = (ROOT / "src/CrossPointSettings.h").read_text(encoding="utf-8")
    assert "uint8_t sleepScreen = DASHBOARD_SLEEP;" in settings_h, (
        "Default sleepScreen must be DASHBOARD_SLEEP."
    )
    assert "uint8_t frontButtonLeft = FRONT_HW_BACK;" in settings_h, (
        "Bottom key pos 0 (far left) must be Up (frontButtonLeft = FRONT_HW_BACK)."
    )
    assert "uint8_t frontButtonConfirm = FRONT_HW_CONFIRM;" in settings_h, (
        "Bottom key pos 1 must be Select (frontButtonConfirm = FRONT_HW_CONFIRM)."
    )
    assert "uint8_t frontButtonBack = FRONT_HW_LEFT;" in settings_h, (
        "Bottom key pos 2 must be Back (frontButtonBack = FRONT_HW_LEFT)."
    )
    assert "uint8_t frontButtonRight = FRONT_HW_RIGHT;" in settings_h, (
        "Bottom key pos 3 (far right) must be Down (frontButtonRight = FRONT_HW_RIGHT)."
    )
    settings_list = (ROOT / "src/SettingsList.h").read_text(encoding="utf-8")
    assert "STR_FAST_UI_REFRESH" in settings_list, (
        "Fast UI Refresh must be exposed in SettingsList.h Display menu."
    )


def check_sync_anki_script_parity() -> None:
    script_path = ROOT / "scripts/sync_anki_x3.py"
    spec = importlib.util.spec_from_file_location("sync_anki_x3", script_path)
    mod = importlib.util.module_from_spec(spec)
    assert spec and spec.loader
    spec.loader.exec_module(mod)

    # Deck ID sanitization must match src/util/AnkiStore.cpp and companion-app/anki-tools.js
    assert mod.sanitize_deck_id("Spanish Core::Unit 1!") == "spanish_core_unit_1"
    assert mod.sanitize_deck_id("Japanese::Core 2k/6k!") == "japanese_core_2k_6k"
    assert mod.sanitize_deck_id("My-Deck") == "my-deck"
    assert mod.sanitize_deck_id("   !!!   ") == "deck"

    cleaned = mod.clean_html(
        "<style>.x{color:red}</style><div>Capital:<br><b>{{c1::Paris}}</b> &amp; Lyon [sound:a.mp3]</div>"
    )
    assert cleaned == "Capital:\n{{c1::Paris}} & Lyon", f"Unexpected clean_html output: {cleaned!r}"


def check_uc8253_and_keyboard_guards() -> None:
    uc_src = strip_cpp_comments(
        (ROOT / "freeink-sdk/libs/display/FreeInkDisplay/src/driver/Uc8253X3Driver.cpp").read_text(encoding="utf-8")
    )
    m = re.search(r"bool Uc8253X3Driver::displayRegion\([^)]*\)\s*\{([^}]*)\}", uc_src)
    assert m and "return false;" in m.group(1) and "CMD_PARTIAL_IN" not in m.group(1), (
        "Uc8253X3Driver::displayRegion() must fall back to full-frame display() on UC8253 "
        "to avoid PTL partial-window keyboard stalls."
    )

    kb_src = strip_cpp_comments((ROOT / "src/activities/util/KeyboardEntryActivity.cpp").read_text(encoding="utf-8"))
    assert "displayRegion(" not in kb_src, (
        "KeyboardEntryActivity.cpp should use renderer.displayBuffer() directly."
    )

    lyra_src = strip_cpp_comments((ROOT / "src/components/themes/lyra/LyraTheme.cpp").read_text(encoding="utf-8"))
    assert "label[1] == '\\0'" in lyra_src, (
        "LyraTheme::drawSideButtonHints must draw single-char X3 edge arrows (<, >) upright."
    )


def main() -> None:
    check_esp32c3_responsiveness_guards()
    check_fat32_home_stall_guards()
    check_settings_and_dashboard_defaults()
    check_uc8253_and_keyboard_guards()
    check_sync_anki_script_parity()
    print("ALL Personal Hub & ESP32-C3 regression guards PASSED.")


if __name__ == "__main__":
    main()
