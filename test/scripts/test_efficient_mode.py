#!/usr/bin/env python3
"""Regression & host benchmark verification suite for CrossDeck Efficient Mode."""

import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def read_text(rel_path: str) -> str:
    return (ROOT / rel_path).read_text(encoding="utf-8")


def test_settings_and_i18n():
    settings_h = read_text("src/CrossPointSettings.h")
    assert "uint8_t efficientMode = 0;" in settings_h, "efficientMode must default to 0 (Off)"

    settings_list = read_text("src/SettingsList.cpp")
    assert 'SettingInfo::Toggle(StrId::STR_EFFICIENT_MODE, &CrossPointSettings::efficientMode, "efficientMode"' in settings_list, (
        "efficientMode toggle missing from SettingsList.cpp"
    )

    english_yaml = read_text("lib/I18n/translations/english.yaml")
    assert 'STR_EFFICIENT_MODE: "Efficient Mode"' in english_yaml, "STR_EFFICIENT_MODE missing from english.yaml"

    i18n_keys = read_text("lib/I18n/I18nKeys.h")
    assert "STR_EFFICIENT_MODE" in i18n_keys, "I18nKeys.h was not regenerated for STR_EFFICIENT_MODE"

    settings_act = read_text("src/activities/settings/SettingsActivity.cpp")
    assert "&CrossPointSettings::efficientMode" in settings_act, "SettingsActivity must live-reload on efficientMode toggle"
    assert "const bool fastUi = efficientui::fastUiLutEnabled();" in settings_act, (
        "SettingsActivity must derive X3 fastUiMode from efficientui::fastUiLutEnabled()"
    )

    main_cpp = read_text("src/main.cpp")
    assert "const bool wantFastUi = efficientui::fastUiLutEnabled();" in main_cpp, (
        "main.cpp must derive X3 fastUiMode from efficientui::fastUiLutEnabled()"
    )


def test_efficient_mode_does_not_engage_turbo_lut():
    # Issue #95: Efficient Mode used to switch on the X3 6-frame Turbo UI LUT, which
    # ghosts until a ~340 ms settle scrub 1.2 s later that collided with button presses.
    efficient_ui = read_text("src/util/EfficientUi.h")
    start = efficient_ui.index("inline bool fastUiLutEnabled()")
    body = efficient_ui[start : efficient_ui.index("}", start)]
    assert "fastUiRefresh" in body, "fastUiLutEnabled() must follow the Fast UI Refresh setting"
    assert "efficientMode" not in body, "Efficient Mode must not engage the X3 Turbo UI LUT"

    coupled = "SETTINGS.fastUiRefresh != 0 || SETTINGS.efficientMode != 0"
    for rel_path in (
        "src/main.cpp",
        "src/activities/settings/SettingsActivity.cpp",
        "src/activities/settings/SetupWizardActivity.cpp",
    ):
        assert coupled not in read_text(rel_path), f"{rel_path} must use efficientui::fastUiLutEnabled()"


def test_turbo_settle_runs_off_the_input_loop():
    # The settle scrub busy-waits for the whole waveform; X3 buttons are polled from
    # the main loop, so it must run on the render task and yield to pending input.
    main_cpp = read_text("src/main.cpp")
    assert "display.runMaintenance()" not in main_cpp, "main loop must not block on display maintenance"
    assert "activityManager.requestDisplayMaintenance();" in main_cpp
    assert "runDisplayMaintenanceWhileAwake(userInput);" in main_cpp
    assert "gpio.rawInputActive()" in main_cpp[main_cpp.index("static void runDisplayMaintenanceWhileAwake") :][:600]

    act_mgr = read_text("src/activities/ActivityManager.cpp")
    loop_start = act_mgr.index("void ActivityManager::renderTaskLoop()")
    render_loop = act_mgr[loop_start : act_mgr.index("void ActivityManager::loop()")]
    assert "runRequestedDisplayMaintenance();" in render_loop, "render task must run requested maintenance"
    assert "xTaskNotify(renderTaskHandle, 0, eNoAction);" in act_mgr, (
        "maintenance nudge must not count as a render request"
    )


def test_theme_tokens_and_popup_visibility():
    tokens_h = read_text("src/components/UIThemeTokens.h")
    assert "SETTINGS.efficientMode != 0" in tokens_h
    assert "fui::SelectionStyle::Triangle" in tokens_h, "Efficient Mode must switch FreeInkUI lists to Triangle"
    assert "std::max<int16_t>(tokens.listSidePadding, 18)" in tokens_h, (
        "listSidePadding must be >= 18 so the 12px selection triangle does not overlap row icons/labels"
    )
    assert "tokens.listRowRadius = 0;" in tokens_h

    base_theme = read_text("src/components/themes/BaseTheme.cpp")
    # Ensure popup progress bar forces black foreground when Efficient Mode makes popup interior white
    assert "const bool useRoundedPopup = metrics.popupCornerRadius > 0 && SETTINGS.efficientMode == 0;" in base_theme
    assert "const bool outlineBlack = useRoundedPopup ? metrics.popupProgressOutlineInverted : true;" in base_theme
    assert "const bool fillBlack = useRoundedPopup ? metrics.popupProgressFillInverted : true;" in base_theme


def test_sd_io_caches():
    hub_h = read_text("src/components/HubHomeUi.h")
    hub_cpp = read_text("src/components/HubHomeUi.cpp")
    home_cpp = read_text("src/activities/home/HomeActivity.cpp")
    assert "invalidateCoverCache()" in hub_h
    assert "cachedCoverBuf" in hub_h
    assert "makeUniqueNoThrow<uint8_t[]>" in hub_cpp, "Hub cover cache must use makeUniqueNoThrow (ESP32-C3 safe)"
    assert "hubHomeUi->invalidateCoverCache()" in home_cpp, "HomeActivity must invalidate Hub cover cache on cover reload"

    drawer_h = read_text("src/apps/AppDrawerActivity.h")
    drawer_cpp = read_text("src/apps/AppDrawerActivity.cpp")
    assert "void filterItems();" in drawer_h
    assert "if (efficientui::enabled()) {\n      filterItems();" in drawer_cpp, (
        "AppDrawer tab switching must avoid reloadAll() SD rescan in Efficient Mode"
    )

    neko_h = read_text("src/apps/NekoLiteActivity.h")
    neko_cpp = read_text("src/apps/NekoLiteActivity.cpp")
    assert "chapterDownloadedCache" in neko_h
    assert "rebuildChapterDownloadedCache()" in neko_h
    assert "chapterDownloadedCache.size() == chapterList.size()" in neko_cpp, (
        "NekoLite chapter list must read downloaded badge from RAM cache in Efficient Mode"
    )


def test_telemetry_and_analyzer():
    gfx_h = read_text("lib/GfxRenderer/GfxRenderer.h")
    gfx_cpp = read_text("lib/GfxRenderer/GfxRenderer.cpp")
    act_mgr = read_text("src/activities/ActivityManager.cpp")
    assert "struct FrameBench" in gfx_h
    assert "lastFrameBench()" in gfx_h
    assert "suppressFastUiForNextRefresh()" in gfx_h
    assert "setAdaptiveFastUi(" in gfx_h
    assert "lastFrameBench_.drawUs" in gfx_cpp
    assert "measureChangedTiles()" in gfx_cpp
    assert 'LOG_INF("UIBENCH"' in act_mgr
    assert "renderer.suppressFastUiForNextRefresh();" in act_mgr

    # Verify struct FrameBench is declared BEFORE member lastFrameBench_ in GfxRenderer.h
    assert gfx_h.index("struct FrameBench") < gfx_h.index("mutable FrameBench lastFrameBench_"), (
        "struct FrameBench must be declared before lastFrameBench_ member"
    )

    # Verify scripts/analyze_uibench.py parses logs and computes deltas
    sys.path.insert(0, str(ROOT / "scripts"))
    import analyze_uibench

    sample = [
        "[1000] [INF] [UIBENCH] screen=Home eff=0 mode=FAST draw_us=18500 epd_ms=340 total_ms=359\n",
        "[1400] [INF] [UIBENCH] screen=Home eff=0 mode=FAST draw_us=17500 epd_ms=338 total_ms=356\n",
        "[2000] [INF] [UIBENCH] screen=Home eff=1 mode=FAST draw_us=6200 epd_ms=145 total_ms=151\n",
        "[2200] [INF] [UIBENCH] screen=Home eff=1 mode=FAST draw_us=6000 epd_ms=142 total_ms=148\n",
    ]
    recs = analyze_uibench.parse_lines(sample)
    assert len(recs) == 4, f"Expected 4 UIBENCH records, got {len(recs)}"
    report = analyze_uibench.format_report(recs)
    assert "Home" in report and "OVERALL DELTA" in report, "Analyzer report missing expected sections"


def test_host_cpp_framebuffer_benchmark():
    bench_src = ROOT / "test/efficient_mode_bench/efficient_mode_bench.cpp"
    stub_dir = ROOT / "test/efficient_mode_bench/stubs"
    assert bench_src.exists(), f"Missing benchmark source: {bench_src}"

    compiler = os.environ.get("CXX", "clang++")
    with tempfile.TemporaryDirectory() as tmpdir:
        exe = Path(tmpdir) / "efficient_mode_bench"
        cmd = [compiler, "-std=c++20", "-O2", f"-I{stub_dir}", str(bench_src), "-o", str(exe)]
        build = subprocess.run(cmd, capture_output=True, text=True)
        assert build.returncode == 0, f"Benchmark build failed:\n{build.stderr}"

        run = subprocess.run([str(exe), "--assert"], capture_output=True, text=True)
        print(run.stdout)
        assert run.returncode == 0, f"Benchmark assertions failed:\n{run.stderr}"


def test_setup_wizard_efficient_mode_step():
    wizard_h = read_text("src/activities/settings/SetupWizardActivity.h")
    wizard_cpp = read_text("src/activities/settings/SetupWizardActivity.cpp")
    settings_cpp = read_text("src/activities/settings/SettingsActivity.cpp")
    main_cpp = read_text("src/main.cpp")
    english_yaml = read_text("lib/I18n/translations/english.yaml")

    assert "DisplayMode = 3" in wizard_h, "SetupWizardActivity must include DisplayMode step"
    assert "drawDisplayModePreview" in wizard_h and "drawDisplayModePreview" in wizard_cpp
    assert "StrId::STR_EFFICIENT_MODE" in wizard_cpp and "StrId::STR_SETUP_MODE_STANDARD" in wizard_cpp
    assert "SETTINGS.efficientMode = (index == 0) ? 1 : 0;" in wizard_cpp, (
        "Efficient Mode must be index 0 (first / recommended option) in SetupWizardActivity"
    )
    assert "STR_SETUP_RECOMMENDED" in wizard_cpp and "STR_SETUP_RECOMMENDED" in english_yaml
    assert "renderer.setAdaptiveFastUi(fastUi);" in wizard_cpp
    assert "SettingAction::SetupWizard" in settings_cpp
    assert "activityManager.goToSetupWizard();" in main_cpp


def main():
    tests = [
        test_settings_and_i18n,
        test_efficient_mode_does_not_engage_turbo_lut,
        test_turbo_settle_runs_off_the_input_loop,
        test_theme_tokens_and_popup_visibility,
        test_sd_io_caches,
        test_telemetry_and_analyzer,
        test_setup_wizard_efficient_mode_step,
        test_host_cpp_framebuffer_benchmark,
    ]
    for fn in tests:
        fn()
        print(f"PASS: {fn.__name__}")
    print("ALL EFFICIENT MODE TESTS PASSED")


if __name__ == "__main__":
    main()
