#!/usr/bin/env python3
"""Host regression tests for reader status bar presets, in-book access, and compact button guides."""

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
    settings_list_h = (REPO / "src" / "SettingsList.h").read_text(encoding="utf-8")
    settings_list_cpp = (REPO / "src" / "SettingsList.cpp").read_text(encoding="utf-8")
    sb_act_h = (REPO / "src" / "activities" / "settings" / "StatusBarSettingsActivity.h").read_text(encoding="utf-8")
    sb_act_cpp = (REPO / "src" / "activities" / "settings" / "StatusBarSettingsActivity.cpp").read_text(encoding="utf-8")
    reader_menu_h = (REPO / "src" / "activities" / "reader" / "EpubReaderMenuActivity.h").read_text(encoding="utf-8")
    reader_menu_cpp = (REPO / "src" / "activities" / "reader" / "EpubReaderMenuActivity.cpp").read_text(encoding="utf-8")
    epub_cpp = (REPO / "src" / "activities" / "reader" / "EpubReaderActivity.cpp").read_text(encoding="utf-8")
    base_theme_cpp = (REPO / "src" / "components" / "themes" / "BaseTheme.cpp").read_text(encoding="utf-8")
    ui_theme_cpp = (REPO / "src" / "components" / "UITheme.cpp").read_text(encoding="utf-8")
    english_yaml = (REPO / "lib" / "I18n" / "translations" / "english.yaml").read_text(encoding="utf-8")

    # 1. Static invariants across settings, UI, in-book menu, and i18n.
    assert '"statusBarButtonHints"' in settings_list_cpp
    assert "case StrId::STR_STATUS_BAR_BUTTON_HINTS:" in settings_list_h
    assert "!BoardConfig::hasTouch() && BoardConfig::hasHorizontalKeys()" in settings_cpp
    assert "BaseTheme::statusBarAlignedHintsHeight" in ui_theme_cpp
    assert "statusBarHints::computeInlineHintsLayout" in base_theme_cpp
    assert "statusBarHints::computeAlignedHintsCenters" in base_theme_cpp
    assert "STATUS_BAR," in reader_menu_h
    assert "MenuAction::STATUS_BAR" in reader_menu_cpp
    assert "case EpubReaderMenuActivity::MenuAction::STATUS_BAR:" in epub_cpp
    assert "case MA::STATUS_BAR:" in epub_cpp
    assert "StatusBarSettingsActivity" in epub_cpp
    assert "ITEM_PRESET" in sb_act_cpp and "ITEM_BUTTON_HINTS" in sb_act_cpp
    assert "MAX_STATUS_BAR_ITEMS = 10" in sb_act_h
    for key in (
        "STR_STATUS_BAR:",
        "STR_STATUS_BAR_PRESET:",
        "STR_STATUS_BAR_PRESET_STANDARD:",
        "STR_STATUS_BAR_PRESET_BUTTON_GUIDES:",
        "STR_STATUS_BAR_PRESET_CLEAN:",
        "STR_STATUS_BAR_BUTTON_HINTS:",
        "STR_STATUS_BAR_HINTS_INLINE:",
        "STR_STATUS_BAR_HINTS_ALIGNED:",
    ):
        assert key in english_yaml, f"Missing i18n key {key}"

    # 2. Extract and compile production preset helpers + StatusBarButtonHints.h.
    enums_block = extract_between(
        settings_h,
        "  enum STATUS_BAR_PROGRESS_BAR {",
        "  // Auto follows the timezone's baked DST rule",
    )
    fields_and_presets_block = extract_between(
        settings_h,
        "  // Status bar settings",
        "  // LEGACY, kept for migration only: quarter-hour UTC offset",
    )
    spec_block = extract_between(
        settings_h,
        "  struct StatusBarSpec {",
        "  StatusBarSpec statusBarSpec() const;",
    )

    harness = (
        r"""
#include <array>
#include <cassert>
#include <cstdint>
#include <iostream>

#include "util/StatusBarButtonHints.h"

namespace BoardConfig {
bool touch = false;
bool horizontalKeys = true;
bool hasTouch() { return touch; }
bool hasHorizontalKeys() { return horizontalKeys; }
}  // namespace BoardConfig

struct CrossPointSettings {
"""
        + enums_block
        + "\n"
        + fields_and_presets_block
        + "\n"
        + spec_block
        + r"""
};

int main() {
  using namespace statusBarHints;

  // --- Preset detection and application ---
  // Fresh defaults enable the aligned bottom-row button guides on button boards
  // while keeping touch boards on Standard (effectiveHints = OFF).
  CrossPointSettings s;
  assert(s.statusBarButtonHints == CrossPointSettings::STATUS_BAR_HINTS_ALIGNED);
  assert(s.statusBarPresetIndex(true) == CrossPointSettings::STATUS_BAR_PRESET_BUTTON_GUIDES);
  assert(s.statusBarPresetIndex(false) == CrossPointSettings::STATUS_BAR_PRESET_STANDARD);

  // Standard preset: full status bar without button guides.
  s.applyStatusBarPreset(CrossPointSettings::STATUS_BAR_PRESET_STANDARD);
  assert(s.statusBarBattery == 1);
  assert(s.statusBarTitle == CrossPointSettings::CHAPTER_TITLE);
  assert(s.statusBarChapterPageCount == 1);
  assert(s.statusBarBookProgressPercentage == 1);
  assert(s.statusBarButtonHints == CrossPointSettings::STATUS_BAR_HINTS_OFF);
  assert(s.statusBarPresetIndex(true) == CrossPointSettings::STATUS_BAR_PRESET_STANDARD);
  assert(s.statusBarPresetIndex(false) == CrossPointSettings::STATUS_BAR_PRESET_STANDARD);

  // Clean preset: battery + book % + thin book progress bar, no title/pages/hints.
  s.applyStatusBarPreset(CrossPointSettings::STATUS_BAR_PRESET_CLEAN);
  assert(s.statusBarBattery == 1);
  assert(s.statusBarBookProgressPercentage == 1);
  assert(s.statusBarChapterPageCount == 0);
  assert(s.statusBarTitle == CrossPointSettings::HIDE_TITLE);
  assert(s.statusBarProgressBar == CrossPointSettings::BOOK_PROGRESS);
  assert(s.statusBarProgressBarThickness == CrossPointSettings::PROGRESS_BAR_THIN);
  assert(s.statusBarButtonHints == CrossPointSettings::STATUS_BAR_HINTS_OFF);
  assert(s.statusBarPresetIndex(true) == CrossPointSettings::STATUS_BAR_PRESET_CLEAN);
  assert(s.statusBarPresetIndex(false) == CrossPointSettings::STATUS_BAR_PRESET_CLEAN);

  // Button Guides preset: full status bar (battery + chapter title + pages + book %) + aligned bottom row.
  s.applyStatusBarPreset(CrossPointSettings::STATUS_BAR_PRESET_BUTTON_GUIDES);
  assert(s.statusBarBattery == 1);
  assert(s.statusBarTitle == CrossPointSettings::CHAPTER_TITLE);
  assert(s.statusBarBookProgressPercentage == 1);
  assert(s.statusBarChapterPageCount == 1);
  assert(s.statusBarButtonHints == CrossPointSettings::STATUS_BAR_HINTS_ALIGNED);
  assert(s.statusBarPresetIndex(true) == CrossPointSettings::STATUS_BAR_PRESET_BUTTON_GUIDES);
  // Touch board masks button hints off so the same underlying fields resolve cleanly to Standard.
  assert(s.statusBarPresetIndex(false) == CrossPointSettings::STATUS_BAR_PRESET_STANDARD);

  // Progress-bar-only preset: thin book progress bar, zero text/clock.
  s.statusBarClock = CrossPointSettings::STATUS_BAR_CLOCK_LEFT;
  s.applyStatusBarPreset(CrossPointSettings::STATUS_BAR_PRESET_PROGRESS_ONLY);
  assert(s.statusBarBattery == 0);
  assert(s.statusBarBookProgressPercentage == 0);
  assert(s.statusBarChapterPageCount == 0);
  assert(s.statusBarTitle == CrossPointSettings::HIDE_TITLE);
  assert(s.statusBarProgressBar == CrossPointSettings::BOOK_PROGRESS);
  assert(s.statusBarProgressBarThickness == CrossPointSettings::PROGRESS_BAR_THIN);
  assert(s.statusBarClock == CrossPointSettings::STATUS_BAR_CLOCK_HIDE);
  assert(s.statusBarPresetIndex(true) == CrossPointSettings::STATUS_BAR_PRESET_PROGRESS_ONLY);

  // Hidden preset: everything off.
  s.applyStatusBarPreset(CrossPointSettings::STATUS_BAR_PRESET_HIDDEN);
  assert(s.statusBarProgressBar == CrossPointSettings::HIDE_PROGRESS);
  assert(s.statusBarPresetIndex(true) == CrossPointSettings::STATUS_BAR_PRESET_HIDDEN);

  // Customizing a single toggle (e.g. inline hints on Hidden, or inline hints on Button Guides) transitions to Custom.
  s.statusBarButtonHints = CrossPointSettings::STATUS_BAR_HINTS_ALIGNED;
  assert(s.statusBarPresetIndex(true) == CrossPointSettings::STATUS_BAR_PRESET_CUSTOM);
  s.applyStatusBarPreset(CrossPointSettings::STATUS_BAR_PRESET_BUTTON_GUIDES);
  s.statusBarButtonHints = CrossPointSettings::STATUS_BAR_HINTS_INLINE;
  assert(s.statusBarPresetIndex(true) == CrossPointSettings::STATUS_BAR_PRESET_CUSTOM);

  // StatusBarSpec textLaneVisible reflects inline hints without breaking aligned-only mode.
  CrossPointSettings::StatusBarSpec spec;
  assert(!spec.textLaneVisible(true));
  spec.buttonHintsMode = CrossPointSettings::STATUS_BAR_HINTS_ALIGNED;
  assert(!spec.textLaneVisible(true));
  assert(spec.showsAlignedButtonHints());
  assert(!spec.showsInlineButtonHints());
  spec.buttonHintsMode = CrossPointSettings::STATUS_BAR_HINTS_INLINE;
  assert(spec.textLaneVisible(false));
  assert(spec.showsInlineButtonHints());

  // --- Button role resolution across CrossDeck layouts and orientations ---
  const std::array<uint8_t, 4> xteinkOrder = {0, 1, 2, 3};
  // CrossDeck default: Left=0, Confirm=1, Back=2, Right=3
  auto roles = resolveReaderButtonRoles(xteinkOrder, 2, 1, 0, 3, false, false);
  assert((roles == std::array<ReaderButtonRole, 4>{ReaderButtonRole::Prev, ReaderButtonRole::Menu,
                                                   ReaderButtonRole::Back, ReaderButtonRole::Next}));

  // Portrait inverted with orientation follow: viewer left is Prev, right is Next.
  auto invRoles = resolveReaderButtonRoles(xteinkOrder, 2, 1, 0, 3, true, true);
  assert((invRoles == std::array<ReaderButtonRole, 4>{ReaderButtonRole::Prev, ReaderButtonRole::Back,
                                                      ReaderButtonRole::Menu, ReaderButtonRole::Next}));

  // Left / Back / Select / Right (< ↩ o >)
  auto lbcr = resolveReaderButtonRoles(xteinkOrder, 1, 2, 0, 3, false, false);
  assert((lbcr == std::array<ReaderButtonRole, 4>{ReaderButtonRole::Prev, ReaderButtonRole::Back,
                                                  ReaderButtonRole::Menu, ReaderButtonRole::Next}));

  // CrossPoint classic: Back / Confirm / Left / Right
  auto classic = resolveReaderButtonRoles(xteinkOrder, 0, 1, 2, 3, false, false);
  assert((classic == std::array<ReaderButtonRole, 4>{ReaderButtonRole::Back, ReaderButtonRole::Menu,
                                                     ReaderButtonRole::Prev, ReaderButtonRole::Next}));

  // OnePage physical order {0, 2, 3, 1}
  const std::array<uint8_t, 4> onePageOrder = {0, 2, 3, 1};
  auto onePage = resolveReaderButtonRoles(onePageOrder, 0, 1, 2, 3, false, false);
  assert((onePage == std::array<ReaderButtonRole, 4>{ReaderButtonRole::Back, ReaderButtonRole::Prev,
                                                     ReaderButtonRole::Next, ReaderButtonRole::Menu}));

  // --- Collision-free layout solver across X4 (480px), X3 (528px), and Landscape (800px) ---
  // 1) X4 portrait, Clean + Inline hints (no title, battery 85% [6..62], book % 75% [442..475]):
  //    Should align directly above the 4 physical buttons with ticks!
  auto x4AlignedInline = computeInlineHintsLayout(480, 0, 62, 442, true, false);
  assert(x4AlignedInline.visible);
  assert(!x4AlignedInline.drawPill);
  assert(x4AlignedInline.drawTicks);
  assert((x4AlignedInline.iconCenterX == std::array<int, 4>{98, 186, 294, 382}));
  assert(x4AlignedInline.iconCenterX[0] - kHintIconSize / 2 >= 62 + kMinAlignedGap);
  assert(x4AlignedInline.iconCenterX[3] + kHintIconSize / 2 <= 442 - kMinAlignedGap);

  // 2) X4 portrait, no title, but wide right cluster (120/340 85% -> rightClusterLeft = 371):
  //    Aligned btn4 (382) would collide, so solver must fall back to centered pill without overlap!
  auto x4NarrowFallback = computeInlineHintsLayout(480, 0, 69, 371, true, false);
  assert(x4NarrowFallback.visible);
  assert(x4NarrowFallback.drawPill);
  assert(!x4NarrowFallback.drawTicks);
  assert(x4NarrowFallback.pillX >= 69 + kMinClusterGap);
  assert(x4NarrowFallback.pillX + x4NarrowFallback.pillWidth <= 371 - kMinClusterGap);

  // 3) X4 portrait, Button Guides preset (with title, battery [6..62], book % [442..475]):
  //    Places compact pill to left of 75% and reserves width so title never overlaps!
  auto x4WithTitle = computeInlineHintsLayout(480, 0, 62, 442, true, true);
  assert(x4WithTitle.visible);
  assert(x4WithTitle.drawPill);
  assert(x4WithTitle.pillX + x4WithTitle.pillWidth == 442 - kMinClusterGap);
  assert(x4WithTitle.reserveRightPx == kMinClusterGap + kPillWidth);
  assert(x4WithTitle.pillX > 62 + 200);  // Leaves >200px for title

  // 4) X3 portrait (528px) with all elements on (battery + clock + bookmark + 12/34 85% + title):
  auto x3Full = computeInlineHintsLayout(528, 0, 141, 419, true, true);
  assert(x3Full.visible);
  assert(x3Full.drawPill);
  assert(x3Full.pillX > 141 + 150);  // Plenty of title room on X3

  // 5) Landscape (800px) with and without title:
  auto landNoTitle = computeInlineHintsLayout(800, 1, 69, 710, true, false);
  assert(landNoTitle.visible && landNoTitle.drawPill);
  auto landAligned = computeAlignedHintsCenters(800, 1);
  assert((landAligned == std::array<int, 4>{310, 370, 430, 490}));

  // 6) PortraitInverted aligned centers mirror symmetrically on X4 (480px) and X3 (528px):
  auto x4Inv = computeAlignedHintsCenters(480, 2);
  assert((x4Inv == std::array<int, 4>{97, 185, 293, 381}));
  auto x3Inv = computeAlignedHintsCenters(528, 2);
  assert((x3Inv == std::array<int, 4>{104, 196, 330, 422}));

  // --- Verify 9x9 icon bitmap sanity & Prev/Next symmetry ---
  for (int icon = 0; icon < 4; ++icon) {
    int litPixels = 0;
    for (int r = 0; r < kHintIconSize; ++r) {
      assert(kIconRows[icon][r] < (1u << kHintIconSize));
      for (int c = 0; c < kHintIconSize; ++c) {
        if ((kIconRows[icon][r] & (1u << c)) != 0) ++litPixels;
      }
    }
    assert(litPixels >= 16);
  }
  for (int r = 0; r < kHintIconSize; ++r) {
    uint16_t mirroredPrev = 0;
    for (int c = 0; c < kHintIconSize; ++c) {
      if ((kIconRows[0][r] & (1u << c)) != 0) {
        mirroredPrev |= static_cast<uint16_t>(1u << (kHintIconSize - 1 - c));
      }
    }
    assert(mirroredPrev == kIconRows[1][r]);
  }
  // Menu icon (≡): three distinct horizontal bars separated by blank rows.
  int menuBarRows = 0;
  for (int r = 0; r < kHintIconSize; ++r) {
    if (kIconRows[2][r] != 0) {
      ++menuBarRows;
      assert(r == 0 || kIconRows[2][r - 1] == 0);
    }
    assert(kIconRows[2][r] == kIconRows[2][kHintIconSize - 1 - r]);
  }
  assert(menuBarRows == 3);

  std::cout << "StatusBarLayoutRegression PASSED\n";
  return 0;
}
"""
    )

    with tempfile.TemporaryDirectory() as tmp:
        src_path = Path(tmp) / "test_status_bar_layout.cpp"
        bin_path = Path(tmp) / "test_status_bar_layout"
        src_path.write_text(harness, encoding="utf-8")

        clt_cxx = Path("/Library/Developer/CommandLineTools/usr/bin/c++")
        clt_sdk = Path("/Library/Developer/CommandLineTools/SDKs/MacOSX.sdk")
        cmd = [str(clt_cxx) if clt_cxx.exists() else "c++"]
        if clt_cxx.exists() and clt_sdk.exists():
            cmd.extend(["-isysroot", str(clt_sdk)])
        cmd.extend(["-std=c++17", "-Wall", "-Wextra", "-Werror", f"-I{REPO / 'src'}", str(src_path), "-o", str(bin_path)])
        subprocess.run(cmd, check=True)
        subprocess.run([str(bin_path)], check=True)


if __name__ == "__main__":
    main()
