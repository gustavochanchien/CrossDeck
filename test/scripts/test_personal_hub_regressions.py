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


def check_webserver_heap_and_settings_capacity_guards() -> None:
    ws_src = strip_cpp_comments((ROOT / "src/network/CrossPointWebServer.cpp").read_text(encoding="utf-8"))
    assert "getBaseSettingsList(" not in ws_src, (
        "CrossPointWebServer.cpp must stream settings via forEachBaseSetting() instead of allocating "
        "std::vector<SettingInfo> via getBaseSettingsList() on the tight ESP32-C3 network heap."
    )
    assert "getSettingsList(" not in ws_src, (
        "CrossPointWebServer.cpp must stream settings via forEachBaseSetting() + filterSettingForDevice() "
        "instead of materializing getSettingsList()."
    )
    assert "readFileToString(\"ANKI\", anki::REVIEWS_LOG_FILE" not in ws_src, (
        "CrossPointWebServer::handleGetAnkiReviews() should stream reviews.jsonl via streamFileToClient()."
    )

    # Verify BASE_SETTINGS_CAPACITY matches unconditional + conditional add() count in SettingsList.cpp
    # so std::vector<SettingInfo>::push_back never doubles (33 KB contiguous alloc -> bad_alloc on C3).
    sl_cpp = (ROOT / "src/SettingsList.cpp").read_text(encoding="utf-8")
    sl_h = (ROOT / "src/SettingsList.h").read_text(encoding="utf-8")
    total_adds = 0
    scalable_adds = 0
    touch_adds = 0
    picco_adds = 0
    eego_adds = 0
    guard_stack: list[str] = []
    for raw_line in sl_cpp.splitlines():
        s = raw_line.strip()
        if s.startswith("#if"):
            guard_stack.append(s)
        elif s.startswith("#else") or s.startswith("#elif"):
            if guard_stack:
                guard_stack[-1] = s
        elif s.startswith("#endif"):
            if guard_stack:
                guard_stack.pop()
        elif s.startswith("add("):
            total_adds += 1
            joined = " ".join(guard_stack)
            if "CROSSINK_SCALABLE_FONTS" in joined:
                scalable_adds += 1
            elif "CROSSINK_APP_CAP_TOUCH" in joined:
                touch_adds += 1
            elif "FREEINK_DEVICE_PICCO" in joined:
                picco_adds += 1
            elif "FREEINK_DEVICE_EEGO_A4" in joined:
                eego_adds += 1
    x3_expected = total_adds - scalable_adds - touch_adds - picco_adds - eego_adds
    m_non_scalable = re.search(r"#else\s+inline constexpr size_t BASE_SETTINGS_CAPACITY\s*=\s*(\d+)", sl_h)
    m_scalable = re.search(r"#if CROSSINK_SCALABLE_FONTS\s+inline constexpr size_t BASE_SETTINGS_CAPACITY\s*=\s*(\d+)", sl_h)
    assert m_non_scalable and m_scalable, "Could not parse BASE_SETTINGS_CAPACITY in src/SettingsList.h"
    x3_cap = int(m_non_scalable.group(1)) + 4
    scalable_cap = int(m_scalable.group(1)) + 4
    assert x3_cap == x3_expected, (
        f"X3 getBaseSettingsCapacity()={x3_cap} != actual SettingsList.cpp count {x3_expected} "
        "(mismatch causes std::vector<SettingInfo> reallocation doubling and OOM crash on ESP32-C3)."
    )
    assert scalable_cap == x3_expected + scalable_adds, (
        f"Scalable getBaseSettingsCapacity()={scalable_cap} != expected {x3_expected + scalable_adds}"
    )


def check_web_offline_localstorage_notice() -> None:
    base_html = (ROOT / "web/templates/base.html").read_text(encoding="utf-8")
    assert "crossink.offlineNotice" in base_html and "Please turn on your device's Hotspot and connect." in base_html, (
        "web/templates/base.html must persist and display the localStorage offline Hotspot message."
    )
    handoff_js = (ROOT / "companion-app/pwa-handoff.js").read_text(encoding="utf-8")
    assert "crossink.offlineNotice" in handoff_js and "Please turn on your device's Hotspot and connect." in handoff_js, (
        "companion-app/pwa-handoff.js must define the localStorage offline Hotspot message."
    )
    comp_js = (ROOT / "companion-app/app.js").read_text(encoding="utf-8")
    assert "registerOfflineServiceWorker" in comp_js and "consumeHotspotHandoff" in comp_js, (
        "companion-app/app.js must register the offline PWA Service Worker and handle Hotspot handoff."
    )
    sw_js = (ROOT / "companion-app/sw.js").read_text(encoding="utf-8")
    assert "PRECACHE_URLS" in sw_js and "/app/vendor/sql-wasm.wasm" in sw_js, (
        "companion-app/sw.js must precache offline vendor assets including sql-wasm.wasm."
    )


def check_app_platform_and_wasm_guards() -> None:
    lib_json = (ROOT / "lib/wasm3/library.json").read_text(encoding="utf-8")
    assert "-DM3_IN_IRAM" in lib_json, (
        "lib/wasm3/library.json MUST define -DM3_IN_IRAM so wasm3 opcode handlers stay in Flash "
        "instead of consuming ESP32-C3 IRAM."
    )
    assert "d_m3MaxLinearMemoryPages=1" in lib_json, (
        "lib/wasm3/library.json must cap WASM linear memory to 1 page (64 KB) for ESP32-C3 SRAM."
    )

    share_py = (ROOT / "lib/EpdFont/scripts/share_builtin_tables.py").read_text(encoding="utf-8")
    assert '"x3"' in share_py or "'x3'" in share_py, (
        "lib/EpdFont/scripts/share_builtin_tables.py must include 'x3' so [env:x3] reclaims ~179 KB of font tables."
    )

    pio_ini = (ROOT / "platformio.ini").read_text(encoding="utf-8")
    assert "[env:x3]" in pio_ini and "CROSSINK_ENABLE_WASM_APPS=1" in pio_ini, (
        "platformio.ini must define [env:x3] with CROSSINK_ENABLE_WASM_APPS=1."
    )
    # Ensure [env:default] does NOT accidentally enable wasm3 on the shared x3-x4 build
    m_def = re.search(r"\[env:default\]([\s\S]*?)(?:\n\[env:|\Z)", pio_ini)
    assert m_def and "CROSSINK_ENABLE_WASM_APPS=1" not in m_def.group(1), (
        "[env:default] shared x3-x4 build must keep WASM runtime disabled to preserve flash headroom."
    )

    sample_wasm = ROOT / "examples/wasm-hello-counter/app.wasm"
    assert sample_wasm.is_file(), "Starter examples/wasm-hello-counter/app.wasm must exist."
    raw = sample_wasm.read_bytes()
    assert len(raw) >= 64 and raw[:4] == b"\x00asm", "Starter app.wasm must have valid \\0asm header."


def main() -> None:
    check_esp32c3_responsiveness_guards()
    check_fat32_home_stall_guards()
    check_settings_and_dashboard_defaults()
    check_uc8253_and_keyboard_guards()
    check_webserver_heap_and_settings_capacity_guards()
    check_web_offline_localstorage_notice()
    check_app_platform_and_wasm_guards()
    check_sync_anki_script_parity()
    print("ALL Personal Hub & ESP32-C3 regression guards PASSED.")


if __name__ == "__main__":
    main()
