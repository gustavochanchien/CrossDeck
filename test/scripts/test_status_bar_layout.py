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

    # 3. X3 (528px) layout regression checks (Issue #91: L-07, L-13, L-28).
    tokens_h = (REPO / "src" / "components" / "UIThemeTokens.h").read_text(encoding="utf-8")
    text_act_cpp = (REPO / "src" / "activities" / "settings" / "TextSettingsActivity.cpp").read_text(encoding="utf-8")
    wifi_cpp = (REPO / "src" / "activities" / "network" / "WifiSelectionActivity.cpp").read_text(encoding="utf-8")
    web_cpp = (REPO / "src" / "activities" / "network" / "CrossPointWebServerActivity.cpp").read_text(encoding="utf-8")
    lib_cpp = (REPO / "src" / "activities" / "library" / "LibraryListActivity.cpp").read_text(encoding="utf-8")
    p2p_cpp = (REPO / "src" / "apps" / "P2pUi.cpp").read_text(encoding="utf-8")
    settings_act_cpp = (REPO / "src" / "activities" / "settings" / "SettingsActivity.cpp").read_text(encoding="utf-8")
    bench_cpp = (REPO / "src" / "apps" / "BenchmarkActivity.cpp").read_text(encoding="utf-8")

    # L-07: TextSettings preview insets away from edge side-button hint pills on X3.
    assert "metrics_.sideButtonHintsWidth + 4" in text_act_cpp
    # L-13: Universal X3 list/scroll inset, crisp Wi-Fi signal icons, Forget confirmation, Hotspot spacing.
    assert "metrics.sideButtonHintsWidth + 4" in tokens_h
    assert "tokens.listScrollInset = std::max<int16_t>(tokens.listScrollInset, sideClearance);" in tokens_h
    assert "SIGNAL_BAR_ICONS" in wifi_cpp and '"||||"' not in wifi_cpp
    assert "props.partialTrailingRow = false;" in wifi_cpp
    assert "completeForgetPrompt(" in wifi_cpp
    assert "WifiSelectionState::FORGET_PROMPT" in wifi_cpp
    assert "const int wifiBlockH =" in web_cpp and "const int urlBlockH =" in web_cpp
    assert "startY + 114" not in web_cpp and "startY + 100" not in web_cpp
    # L-28: Subtitle-first truncation in P2P game headers, Library non-clipping, Hotspot Name hint, Benchmark hints.
    tab_list_cpp = (REPO / "src" / "activities" / "UiTabListActivity.cpp").read_text(encoding="utf-8")
    assert "void drawGameHeader(" in p2p_cpp
    assert "renderer.truncatedText(SMALL_FONT_ID, subtitle, maxSubW)" in p2p_cpp
    assert "tabPillMaxPad = 4;" in lib_cpp
    assert "tabPillMaxPad > 0 && !metrics.tabPillFullSlot" in tab_list_cpp
    assert "props.partialTrailingRow = false;" in lib_cpp
    assert "settings[selected].type == SettingType::STRING" in settings_act_cpp
    assert "upDownLbl, upDownLbl" not in bench_cpp

    # Compile and exercise real FreeInkUI tabBar() and list() at X3 portrait width (528px).
    x3_harness = r"""
#include <FreeInkUI.h>
#include <EpdFont.h>
#include <builtinFonts/ubuntu_10_regular.h>
#include <builtinFonts/ubuntu_12_regular.h>
#include <cassert>
#include <iostream>
#include <string>
#include <vector>

namespace fui = freeink::ui;

struct TestTarget : fui::DrawTarget {
  struct DrawnText { fui::Rect rect; std::string text; };
  std::vector<DrawnText> texts;
  std::vector<fui::Rect> bitmaps;
  std::vector<fui::Rect> fills;
  fui::Rect clip{0, 0, 32767, 32767};
  fui::Rect clipRect() const override { return clip; }
  bool setClipRect(fui::Rect r) override { clip = r; return true; }
  fui::Size measureText(fui::FontId font, const char* text, fui::TextStyle) const override {
    EpdFont epd(font == 0 ? &ubuntu_10_regular : &ubuntu_12_regular);
    int w = 0, h = 0;
    epd.getTextDimensions(text, &w, &h);
    return {static_cast<int16_t>(w), lineHeight(font)};
  }
  int16_t lineHeight(fui::FontId font) const override {
    return font == 0 ? ubuntu_10_regular.advanceY : ubuntu_12_regular.advanceY;
  }
  void fill(fui::Rect r, fui::Paint, uint8_t, uint8_t) override { fills.push_back(r); }
  void stroke(fui::Rect, fui::Paint, uint8_t, uint8_t, uint8_t) override {}
  void line(fui::Point, fui::Point, uint8_t, fui::Paint) override {}
  void triangle(fui::Point, fui::Point, fui::Point, fui::Paint) override {}
  void text(fui::Rect r, const char* t, fui::TextStyle) override { texts.push_back({r, t}); }
  void bitmap(fui::Rect r, fui::BitmapRef, fui::BitmapMode, fui::Paint, fui::Rotation) override {
    bitmaps.push_back(r);
  }
};

int main() {
  constexpr int16_t kX3W = 528;
  constexpr int16_t kX3H = 792;
  constexpr int16_t kSideClear = 34;

  // 1) Library 4-tab bar at 528px X3 width (Lyra tabPillMaxPad=4 and RoundedRaff full-slot):
  //    "Favorites" + sort indicator must never be squeezed below its full text width.
  for (int16_t pad : {int16_t{4}, int16_t{0}}) {
    TestTarget target;
    fui::DeviceContext dev;
    dev.width = kX3W;
    dev.height = kX3H;
    fui::InputSnapshot in;
    fui::InteractionBuffer<16> ix;
    fui::Frame<16> frame(target, dev, in, ix);

    fui::TabItem tabs[4];
    tabs[0] = { "Recent", {}, {}, 0, false, true, fui::TabIndicator::None };
    tabs[1] = { "Title", {}, {}, 1, false, true, fui::TabIndicator::None };
    tabs[2] = { "Author", {}, {}, 2, false, true, fui::TabIndicator::None };
    tabs[3] = { "Favorites", {}, {}, 3, true, true, fui::TabIndicator::Down };

    fui::TabBarProps props;
    props.tabs = tabs;
    props.count = 4;
    props.action = 1;
    props.text.font = (pad == 0) ? 1 : 0;  // bodyText (RoundedRaff) vs smallText (Lyra)
    props.gap = (pad == 0) ? 0 : 8;
    props.tabInset = (pad == 0) ? fui::Insets{4, 2, 7, 2} : fui::Insets{2, 2, 4, 2};
    props.contentInset = fui::Insets{2, pad, 2, pad};
    fui::tabBar(frame, fui::Rect{20, 94, static_cast<int16_t>(kX3W - 40), 45}, props);

    assert(target.texts.size() == 4);
    for (const auto& dt : target.texts) {
      const int16_t needed = target.measureText(props.text.font, dt.text.c_str(), props.text).width;
      assert(dt.rect.width >= needed);
    }
  }

  // 2) Wi-Fi list at 528px X3 width with X3 side-hint clearance (34px) and crisp 16x14 valueIcon:
  //    rows, labels, signal bar bitmap, and scroll track must stay strictly inside [34, 494].
  {
    TestTarget target;
    fui::DeviceContext dev;
    dev.width = kX3W;
    dev.height = kX3H;
    fui::InputSnapshot in;
    fui::InteractionBuffer<32> ix;
    fui::Frame<32> frame(target, dev, in, ix);

    static const uint8_t dummyBits[28] = {0xEE};
    const fui::BitmapRef sigIcon{dummyBits, 16, 14, fui::BitmapFormat::BW1, true};
    std::vector<fui::ListItem> items(20);
    for (size_t i = 0; i < items.size(); ++i) {
      items[i].label = "HomeNetwork_24G  + *";
      items[i].valueIcon = &sigIcon;
      items[i].actionValue = static_cast<int16_t>(i);
    }

    fui::ListProps props;
    props.items = items.data();
    props.count = static_cast<uint16_t>(items.size());
    props.selectedIndex = 0;
    props.action = 1;
    props.rowHeight = 40;
    props.rowGap = 0;
    props.rowInset = kSideClear;
    props.sidePadding = 8;
    props.valueInset = 8;
    props.scrollIndicator = true;
    props.scrollIndicatorWidth = 4;
    props.scrollIndicatorInset = kSideClear;
    props.partialTrailingRow = false;
    fui::list(frame, fui::Rect{0, 158, kX3W, 560}, props);

    assert(!target.texts.empty());
    assert(!target.bitmaps.empty());
    assert(target.texts.size() == target.bitmaps.size());
    for (size_t i = 0; i < target.texts.size(); ++i) {
      const auto& dt = target.texts[i];
      const auto& bm = target.bitmaps[i];
      assert(dt.rect.x >= kSideClear);
      assert(dt.rect.right() <= bm.x);
      assert(bm.x >= kSideClear);
      assert(bm.right() <= kX3W - kSideClear);
      assert(bm.width == 16 && bm.height == 14);
    }
    // Scroll track stays inside [34, 494].
    bool foundTrack = false;
    for (const auto& f : target.fills) {
      if (f.width == 4 && f.height == 560) {
        assert(f.x >= kSideClear && f.right() <= kX3W - kSideClear);
        foundTrack = true;
      }
    }
    assert(foundTrack);
  }

  std::cout << "X3LayoutRegression528px PASSED\n";
  return 0;
}
"""
    with tempfile.TemporaryDirectory() as tmp:
        src_path = Path(tmp) / "test_x3_layout.cpp"
        bin_path = Path(tmp) / "test_x3_layout"
        src_path.write_text(x3_harness, encoding="utf-8")
        subprocess.run(
            [
                "c++",
                "-std=c++17",
                "-I",
                str(REPO / "freeink-sdk/libs/ui/FreeInkUI/include"),
                "-I",
                str(REPO / "lib/EpdFont"),
                "-I",
                str(REPO / "lib/Utf8"),
                "-I",
                str(REPO / "src"),
                str(REPO / "freeink-sdk/libs/ui/FreeInkUI/src/FreeInkUI.cpp"),
                str(REPO / "lib/EpdFont/EpdFont.cpp"),
                str(REPO / "lib/Utf8/Utf8.cpp"),
                str(src_path),
                "-o",
                str(bin_path),
            ],
            check=True,
        )
        subprocess.run([str(bin_path)], check=True)


if __name__ == "__main__":
    main()
