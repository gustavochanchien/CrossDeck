#!/usr/bin/env python3
"""Host regression tests for CrossDeck's multilanguage custom keyboards & first-boot Setup Wizard."""

from pathlib import Path
import os
import re
import subprocess
import tempfile

REPO = Path(__file__).resolve().parents[2]


def extract_between(src: str, start_marker: str, end_marker: str) -> str:
    start = src.index(start_marker)
    end = src.index(end_marker, start)
    return src[start:end]


def main() -> None:
    kb_h = (REPO / "src" / "activities" / "util" / "KeyboardEntryActivity.h").read_text(encoding="utf-8")
    kb_cpp = (REPO / "src" / "activities" / "util" / "KeyboardEntryActivity.cpp").read_text(encoding="utf-8")
    settings_h = (REPO / "src" / "CrossPointSettings.h").read_text(encoding="utf-8")
    settings_cpp = (REPO / "src" / "CrossPointSettings.cpp").read_text(encoding="utf-8")
    main_cpp = (REPO / "src" / "main.cpp").read_text(encoding="utf-8")
    act_mgr_cpp = (REPO / "src" / "activities" / "ActivityManager.cpp").read_text(encoding="utf-8")
    settings_act_h = (REPO / "src" / "activities" / "settings" / "SettingsActivity.h").read_text(encoding="utf-8")
    settings_act_cpp = (REPO / "src" / "activities" / "settings" / "SettingsActivity.cpp").read_text(encoding="utf-8")
    wizard_h = (REPO / "src" / "activities" / "settings" / "SetupWizardActivity.h").read_text(encoding="utf-8")
    wizard_cpp = (REPO / "src" / "activities" / "settings" / "SetupWizardActivity.cpp").read_text(encoding="utf-8")

    # 0. Default keyboard style stays Standard; Setup Wizard offers choosing Huffman/D-Pad on first boot.
    assert "uint8_t keyboardStyle = KEYBOARD_STANDARD;" in settings_h, "Default keyboardStyle must be KEYBOARD_STANDARD"
    assert "uint8_t setupCompleted = 0;" in settings_h, "Fresh SD cards must default setupCompleted to 0"
    assert 'doc["setupCompleted"] = setupCompleted;' in settings_cpp, "setupCompleted must persist in settings.json"
    assert 'setupCompleted = (doc["setupCompleted"] | static_cast<uint8_t>(1)) ? 1 : 0;' in settings_cpp, (
        "Existing settings.json files without setupCompleted must default to 1 (upgrade-safe)"
    )
    assert "mappedInput.hasTouch() || !BoardConfig::hasHorizontalKeys()" in kb_cpp, (
        "Touch boards and 3-button boards without horizontal keys must fall back to Standard keyboard"
    )

    # 0b. Setup Wizard wiring & board-safe step invariants.
    assert "Step::Language" in wizard_cpp and "Step::Controls" in wizard_cpp and "Step::Keyboard" in wizard_cpp
    assert "!BoardConfig::hasTouch() && BoardConfig::hasHorizontalKeys()" in wizard_cpp
    assert "mappedInput.mapMenuHints(" in wizard_cpp
    assert "SETTINGS.setupCompleted == 0" in main_cpp and "activityManager.goToSetupWizard();" in main_cpp
    assert "SetupWizardActivity" in act_mgr_cpp and "void ActivityManager::goToSetupWizard()" in act_mgr_cpp
    assert "SetupWizard," in settings_act_h
    assert "SettingAction::SetupWizard" in settings_act_cpp
    assert "STR_SETUP_WIZARD" in settings_act_cpp
    assert "handleHomeGesture()" in wizard_h and "handleHomeGesture()" in wizard_cpp

    # 1. Anti-ghosting & refresh policy invariants (no mid-typing full-screen flashes every ~3 chars).
    streak_match = re.search(r"ANTI_GHOST_STREAK\s*=\s*(\d+)", kb_h)
    idle_match = re.search(r"ANTI_GHOST_IDLE_MS\s*=\s*(\d+)", kb_h)
    assert streak_match and int(streak_match.group(1)) >= 40, "ANTI_GHOST_STREAK too low (causes mid-typing flashes)"
    assert idle_match and int(idle_match.group(1)) >= 2000, "ANTI_GHOST_IDLE_MS too short (flashes between words)"

    assert "cleanRefreshPending.store(false, std::memory_order_release);" in kb_cpp
    assert "cleanRefreshPending.store(activeKeyboardStyle != CrossPointSettings::KEYBOARD_STANDARD" not in kb_cpp

    cleanup_fn = extract_between(
        kb_cpp,
        "bool KeyboardEntryActivity::checkIdleSettleCleanup(",
        "void KeyboardEntryActivity::handleHuffmanFrontPress(",
    )
    assert "huffDepth > 0" in cleanup_fn, "Idle cleanup must never fire mid-letter in Huffman"
    # efficientui::fastUiLutEnabled() covers Fast UI Refresh and Efficient Mode (src/util/EfficientUi.h).
    assert "fastUiRefresh" in cleanup_fn or "fastUiLutEnabled" in cleanup_fn, \
        "Idle cleanup should defer to X3 Fast UI maintenance when active"

    huff_press_fn = extract_between(
        kb_cpp,
        "void KeyboardEntryActivity::handleHuffmanFrontPress(",
        "void KeyboardEntryActivity::loopHuffman(",
    )
    assert "cleanRefreshPending.store(true" not in huff_press_fn, (
        "Layer/shift/language taps in Huffman must stay on FAST_REFRESH instead of flashing HALF_REFRESH"
    )
    assert "hl::ACT_LANG" in huff_press_fn and "keyboard_layouts::next(layoutId)" in huff_press_fn, (
        "Huffman must support cycling enabled multilanguage keyboard layouts"
    )

    # 2. D-Pad QWERTY e-ink low-ghost selection & bottom-anchored tips invariants.
    assert "dpadStyles.selected.background = fui::Paint::solid(fui::Color::White);" in kb_cpp
    assert "dpadStyles.selected.foreground = fui::Paint::solid(fui::Color::Black);" in kb_cpp
    assert "dpadStyles.selected.borderWidth = 3;" in kb_cpp
    assert "props.keyRadius = 4;" in kb_cpp
    assert "const int ty = kbRect.y - tipsLh * 2 - 10;" in kb_cpp

    dpad_loop = extract_between(kb_cpp, "void KeyboardEntryActivity::loopDpadQwerty()", "void KeyboardEntryActivity::onComplete(")
    f2_press_block = extract_between(dpad_loop, "const bool isLayerKey =", "// Hold F2:")
    assert "cleanRefreshPending.store(true" not in f2_press_block, (
        "Shift/mode keys in D-Pad QWERTY must stay on FAST_REFRESH"
    )

    # 3. Multilanguage horizontal static-map + live 4-key action row Huffman layout invariants.
    render_huff = extract_between(
        kb_cpp,
        "void KeyboardEntryActivity::renderHuffman(",
        "void KeyboardEntryActivity::loopDpadQwerty()",
    )
    assert "const int barY = bodyBottom - kBarH;" in render_huff, "Live action row must be bottom-anchored"
    assert "const int mapY = barY - kGap - kMapH;" in render_huff, "Static reference map must sit above live bar"
    assert "leafCount == 4" in render_huff and "leafCount == 1" in render_huff, (
        "renderHuffman must support 1..4 direct leaves per column (incl. #+= Col 4 and Kazakh 42-letter cols)"
    )
    assert "alpha.needsUiFont" in render_huff, "Hebrew/Arabic must use UI_12_FONT_ID instead of NOTOSANS_18_FONT_ID"
    assert 'GUI.drawButtonHints(renderer, "1", "2", "3", "4");' in render_huff, "Bottom hints must stay static"
    assert "tr(STR_KB_BACK_SHORT)" in render_huff and "tr(STR_KB_DEL_SHORT)" in render_huff and "tr(STR_KB_SPACE_SHORT)" in render_huff

    # 4. Compile and run real HuffmanLayouts.cpp + geometry helpers on host.
    huff_geom = extract_between(
        kb_cpp,
        "size_t utf8CodePointCount(",
        "void drawUpChevron(",
    ) + "\n" + extract_between(
        kb_cpp,
        "uint8_t saturatingAddU8(",
        "void drawCenteredTextInRect(",
    )

    freeink_stub = r"""
#pragma once
#include <cstdint>
namespace freeink::ui {
enum class KeyboardLayoutId : uint8_t {
  QwertyEn,
  AzertyFr,
  QwertzDe,
  SpanishEs,
  CyrillicRu,
  CyrillicUk,
  CyrillicBe,
  CyrillicKk,
  HebrewIl,
  ArabicAr,
};
}  // namespace freeink::ui
"""

    harness = f"""
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "HuffmanLayouts.h"

struct Rect {{
  int x;
  int y;
  int width;
  int height;
}};

{huff_geom}

namespace hl = huffman_layouts;
using LayoutId = freeink::ui::KeyboardLayoutId;

static std::set<std::string> collectLayoutTokens(const hl::AlphaLayout& layout, const bool showLangKey) {{
  std::set<std::string> allTokens;
  for (int c = 0; c < 4; ++c) {{
    const hl::Column& col = layout.cols[c];
    for (int r = 0; r < 4; ++r) {{
      const bool hasLeaf = col.leaf[r] != nullptr;
      const bool hasSub = col.subIdx[r] >= 0;
      assert(hasLeaf != hasSub);  // Every slot must be exclusively a leaf OR a sub-branch.
      if (hasLeaf) {{
        const char* tok = hl::resolveLeafToken(layout, col.leaf[r], showLangKey);
        assert(tok && tok[0] != '\\0');
        assert(allTokens.insert(tok).second);  // No duplicate direct leaves.
      }} else {{
        assert(col.subIdx[r] < static_cast<int8_t>(layout.subCount));
        const hl::SubBranch& sb = layout.subs[col.subIdx[r]];
        assert(sb.shortLabel && sb.shortLabel[0] != '\\0');
        for (int k = 0; k < 4; ++k) {{
          const char* tok = hl::resolveLeafToken(layout, sb.leaves[k], showLangKey);
          assert(tok && tok[0] != '\\0');
          assert(allTokens.insert(tok).second);  // No duplicate tokens anywhere in layout!
        }}
      }}
    }}
  }}
  return allTokens;
}}

static void assertContainsAll(const std::set<std::string>& tokens, const std::vector<const char*>& required) {{
  for (const char* item : required) {{
    assert(tokens.count(item) == 1);
  }}
}}

int main() {{
  // A. Verify all 10 CrossDeck KeyboardLayoutIds have complete, duplicate-free, well-formed Huffman trees.
  const LayoutId allLayouts[] = {{
      LayoutId::QwertyEn, LayoutId::AzertyFr,   LayoutId::QwertzDe,   LayoutId::SpanishEs, LayoutId::CyrillicRu,
      LayoutId::CyrillicUk, LayoutId::CyrillicBe, LayoutId::CyrillicKk, LayoutId::HebrewIl,  LayoutId::ArabicAr,
  }};
  const std::string tokShift(1, hl::ACT_SHIFT);
  const std::string tokNum(1, hl::ACT_NUM);
  const std::string tokOk(1, hl::ACT_OK);
  const std::string tokLang(1, hl::ACT_LANG);

  for (const LayoutId id : allLayouts) {{
    const hl::AlphaLayout& alpha = hl::alphaLayoutFor(id);
    assert(alpha.isoTag && std::strlen(alpha.isoTag) == 2);

    // Multi-layout mode: ACT_LANG must be reachable along with ACT_NUM and ACT_OK (and ACT_SHIFT if cased).
    const auto multiTokens = collectLayoutTokens(alpha, /*showLangKey=*/true);
    assert(multiTokens.count(tokNum) == 1);
    assert(multiTokens.count(tokOk) == 1);
    assert(multiTokens.count(tokLang) == 1);
    if (alpha.hasCase) assert(multiTokens.count(tokShift) == 1);

    // Single-layout mode: ACT_LANG must NOT remain as a dead key anywhere.
    const auto singleTokens = collectLayoutTokens(alpha, /*showLangKey=*/false);
    assert(singleTokens.count(tokLang) == 0);
    assert(singleTokens.count(tokNum) == 1);
    assert(singleTokens.count(tokOk) == 1);
  }}

  // B. Verify script-specific alphabets & font flags for every language.
  // English, French, German, Spanish: all 26 a..z letters + language-specific diacritics.
  for (const LayoutId id : {{LayoutId::QwertyEn, LayoutId::AzertyFr, LayoutId::QwertzDe, LayoutId::SpanishEs}}) {{
    const hl::AlphaLayout& alpha = hl::alphaLayoutFor(id);
    assert(alpha.isLatin && alpha.hasCase && !alpha.needsUiFont);
    const auto toks = collectLayoutTokens(alpha, false);
    for (char ch = 'a'; ch <= 'z'; ++ch) {{
      assert(toks.count(std::string(1, ch)) == 1);
    }}
  }}
  assertContainsAll(collectLayoutTokens(hl::alphaLayoutFor(LayoutId::AzertyFr), false),
                    {{"é", "è", "ê", "à", "ç", "ù", "î", "ô"}});
  assertContainsAll(collectLayoutTokens(hl::alphaLayoutFor(LayoutId::QwertzDe), false),
                    {{"ä", "ö", "ü", "ß"}});
  assertContainsAll(collectLayoutTokens(hl::alphaLayoutFor(LayoutId::SpanishEs), false),
                    {{"á", "é", "í", "ó", "ú", "ü", "ñ", "¿"}});

  // Russian (33 letters)
  {{
    const auto& ru = hl::alphaLayoutFor(LayoutId::CyrillicRu);
    assert(!ru.isLatin && ru.hasCase && !ru.needsUiFont);
    assertContainsAll(collectLayoutTokens(ru, false),
                      {{"а", "б", "в", "г", "д", "е", "ё", "ж", "з", "и", "й", "к", "л", "м", "н", "о", "п",
                        "р", "с", "т", "у", "ф", "х", "ц", "ч", "ш", "щ", "ъ", "ы", "ь", "э", "ю", "я"}});
  }}
  // Ukrainian (33 letters incl. є і ї ґ)
  {{
    const auto& uk = hl::alphaLayoutFor(LayoutId::CyrillicUk);
    assert(!uk.isLatin && uk.hasCase && !uk.needsUiFont);
    assertContainsAll(collectLayoutTokens(uk, false),
                      {{"а", "б", "в", "г", "ґ", "д", "е", "є", "ж", "з", "и", "і", "ї", "й", "к", "л", "м",
                        "н", "о", "п", "р", "с", "т", "у", "ф", "х", "ц", "ч", "ш", "щ", "ь", "ю", "я"}});
  }}
  // Belarusian (32 letters incl. і ў ё)
  {{
    const auto& be = hl::alphaLayoutFor(LayoutId::CyrillicBe);
    assert(!be.isLatin && be.hasCase && !be.needsUiFont);
    assertContainsAll(collectLayoutTokens(be, false),
                      {{"а", "б", "в", "г", "д", "е", "ё", "ж", "з", "і", "й", "к", "л", "м", "н", "о",
                        "п", "р", "с", "т", "у", "ў", "ф", "х", "ц", "ч", "ш", "ы", "ь", "э", "ю", "я"}});
  }}
  // Kazakh (42 letters incl. ә ғ қ ң ө ұ ү һ і)
  {{
    const auto& kk = hl::alphaLayoutFor(LayoutId::CyrillicKk);
    assert(!kk.isLatin && kk.hasCase && !kk.needsUiFont);
    assertContainsAll(collectLayoutTokens(kk, false),
                      {{"а", "ә", "б", "в", "г", "ғ", "д", "е", "ё", "ж", "з", "и", "й", "к",
                        "қ", "л", "м", "н", "ң", "о", "ө", "п", "р", "с", "т", "у", "ұ", "ү",
                        "ф", "х", "һ", "ц", "ч", "ш", "щ", "ъ", "ы", "і", "ь", "э", "ю", "я"}});
  }}
  // Hebrew (22 letters + 5 final forms, caseless, needs UI_12 font)
  {{
    const auto& he = hl::alphaLayoutFor(LayoutId::HebrewIl);
    assert(!he.isLatin && !he.hasCase && he.needsUiFont);
    assertContainsAll(collectLayoutTokens(he, false),
                      {{"א", "ב", "ג", "ד", "ה", "ו", "ז", "ח", "ט", "י", "כ", "ך", "ל", "מ",
                        "ם", "נ", "ן", "ס", "ע", "פ", "ף", "צ", "ץ", "ק", "ר", "ש", "ת"}});
  }}
  // Arabic (28 base + hamza/taa marbuta/alef maksura forms, caseless, needs UI_12 font)
  {{
    const auto& ar = hl::alphaLayoutFor(LayoutId::ArabicAr);
    assert(!ar.isLatin && !ar.hasCase && ar.needsUiFont);
    assertContainsAll(collectLayoutTokens(ar, false),
                      {{"ا", "ب", "ت", "ث", "ج", "ح", "خ", "د", "ذ", "ر", "ز", "س", "ش", "ص",
                        "ض", "ط", "ظ", "ع", "غ", "ف", "ق", "ك", "ل", "م", "ن", "ه", "و", "ي",
                        "أ", "إ", "آ", "ء", "ة", "ى", "ؤ", "ئ"}});
  }}

  // C. Verify UTF-8 uppercasing across ASCII, Latin-1 accents (preserving ß), and RU/UK/BE/KK Cyrillic.
  char up[8];
  assert(std::strcmp(hl::uppercaseUtf8("e", up), "E") == 0);
  assert(std::strcmp(hl::uppercaseUtf8("é", up), "É") == 0);
  assert(std::strcmp(hl::uppercaseUtf8("ä", up), "Ä") == 0);
  assert(std::strcmp(hl::uppercaseUtf8("ñ", up), "Ñ") == 0);
  assert(std::strcmp(hl::uppercaseUtf8("ç", up), "Ç") == 0);
  assert(std::strcmp(hl::uppercaseUtf8("ß", up), "ß") == 0);  // Preserve German sharp s
  assert(std::strcmp(hl::uppercaseUtf8("а", up), "А") == 0);
  assert(std::strcmp(hl::uppercaseUtf8("я", up), "Я") == 0);
  assert(std::strcmp(hl::uppercaseUtf8("ё", up), "Ё") == 0);
  assert(std::strcmp(hl::uppercaseUtf8("є", up), "Є") == 0);
  assert(std::strcmp(hl::uppercaseUtf8("і", up), "І") == 0);
  assert(std::strcmp(hl::uppercaseUtf8("ї", up), "Ї") == 0);
  assert(std::strcmp(hl::uppercaseUtf8("ґ", up), "Ґ") == 0);
  assert(std::strcmp(hl::uppercaseUtf8("ў", up), "Ў") == 0);
  assert(std::strcmp(hl::uppercaseUtf8("ә", up), "Ә") == 0);
  assert(std::strcmp(hl::uppercaseUtf8("ғ", up), "Ғ") == 0);
  assert(std::strcmp(hl::uppercaseUtf8("қ", up), "Қ") == 0);
  assert(std::strcmp(hl::uppercaseUtf8("ң", up), "Ң") == 0);
  assert(std::strcmp(hl::uppercaseUtf8("ө", up), "Ө") == 0);
  assert(std::strcmp(hl::uppercaseUtf8("ұ", up), "Ұ") == 0);
  assert(std::strcmp(hl::uppercaseUtf8("ү", up), "Ү") == 0);
  assert(std::strcmp(hl::uppercaseUtf8("һ", up), "Һ") == 0);

  // D. Verify shared NUM_GRID and SYM_COLS/SYM_SUBS layers.
  std::set<std::string> numTokens;
  for (int c = 0; c < 4; ++c) {{
    for (int r = 0; r < 4; ++r) {{
      numTokens.insert(hl::NUM_GRID[c][r]);
    }}
  }}
  for (char d = '0'; d <= '9'; ++d) assert(numTokens.count(std::string(1, d)) == 1);
  assert(numTokens.count(std::string(1, hl::ACT_SYM)) == 1);
  assert(numTokens.count(std::string(1, hl::ACT_ABC)) == 1);

  std::set<std::string> symTokens;
  for (int c = 0; c < 4; ++c) {{
    for (int r = 0; r < 4; ++r) {{
      if (hl::SYM_COLS[c].leaf[r] != nullptr) {{
        symTokens.insert(hl::SYM_COLS[c].leaf[r]);
      }} else {{
        int8_t sub = hl::SYM_COLS[c].subIdx[r];
        assert(sub >= 0 && sub < 3);
        for (int k = 0; k < 4; ++k) symTokens.insert(hl::SYM_SUBS[sub].leaves[k]);
      }}
    }}
  }}
  assertContainsAll(symTokens, {{"@", "_", "?", "!", "#", "(", "~", "\\\\",
                                std::string(1, hl::ACT_NUM).c_str(), std::string(1, hl::ACT_ABC).c_str()}});
  assert(hl::SYM_SUBS[3].leaves[0][0] == hl::ACT_URL0 && hl::SYM_SUBS[3].leaves[3][0] == hl::ACT_URL3);

  // E. Verify compact display labels & UTF-8 codepoint counting.
  char scratch[10];
  assert(std::strcmp(hl::leafDisplayLabel("\\x06", 0, "FR", scratch), "https") == 0);
  assert(std::strcmp(hl::leafDisplayLabel("\\x09", 0, "FR", scratch), ".org") == 0);
  assert(std::strcmp(hl::leafDisplayLabel("\\x0A", 0, "FR", scratch), "FR") == 0);
  assert(std::strcmp(hl::leafDisplayLabel("\\x01", 2, "FR", scratch), "CAP*") == 0);
  assert(std::strcmp(hl::leafDisplayLabel("é", 1, "FR", scratch), "É") == 0);
  assert(utf8CodePointCount("e") == 1);
  assert(utf8CodePointCount("é") == 1);
  assert(utf8CodePointCount("я") == 1);
  assert(utf8CodePointCount("ש") == 1);
  assert(utf8CodePointCount("ب ع د س") == 7);

  // F. Verify X3 (528x792), X4 (480x800), and bezel-inset geometry.
  {{
    int xs[4], colW = 0;
    computeHuffCols(Rect{{0, 0, 528, 792}}, xs, colW);
    assert(colW == 104);
    assert(xs[0] >= 0);
    for (int i = 0; i < 3; ++i) assert(xs[i] + colW < xs[i + 1]);
    assert(xs[3] + colW <= 520);
  }}
  {{
    int xs[4], colW = 0;
    computeHuffCols(Rect{{0, 0, 480, 800}}, xs, colW);
    assert(colW == 98);
    assert(xs[0] >= 0);
    for (int i = 0; i < 3; ++i) assert(xs[i] + colW < xs[i + 1]);
    assert(xs[3] + colW <= 472);
    const int bodyBottom = 800 - 40 - 10;
    const int mapY = bodyBottom - 74 - 14 - 148;
    assert(mapY > 505);  // strictly below X4's stacked right side buttons!
  }}
  {{
    int xs[4], colW = 0;
    computeHuffCols(Rect{{12, 0, 456, 760}}, xs, colW);
    assert(xs[0] >= 12);
    for (int i = 0; i < 3; ++i) assert(xs[i] + colW < xs[i + 1]);
    assert(xs[3] + colW <= 12 + 456);
  }}

  assert(saturatingAddU8(250, 10) == 255);
  assert(saturatingAddU8(10, 6) == 16);

  std::printf("PASS: 10-language Huffman trees, UTF-8 uppercasing, geometry, e-ink invariants & Setup Wizard verified\\n");
  return 0;
}}
"""

    with tempfile.TemporaryDirectory() as tmpdir:
        tmp = Path(tmpdir)
        (tmp / "FreeInkUI.h").write_text(freeink_stub, encoding="utf-8")
        src_path = tmp / "test_custom_keyboards.cpp"
        bin_path = tmp / "test_custom_keyboards"
        src_path.write_text(harness, encoding="utf-8")
        cxx = os.environ.get("CXX", "c++")
        huff_dir = REPO / "src" / "activities" / "util"
        subprocess.run(
            [
                cxx,
                "-std=c++20",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-I" + str(tmp),
                "-I" + str(huff_dir),
                str(src_path),
                str(huff_dir / "HuffmanLayouts.cpp"),
                "-o",
                str(bin_path),
            ],
            check=True,
        )
        res = subprocess.run([str(bin_path)], check=True, capture_output=True, text=True)
        print(res.stdout.strip())


if __name__ == "__main__":
    main()
