#include "KeyboardEntryActivity.h"

#include <BidiUtils.h>
#include <BoardConfig.h>
#include <HalGPIO.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "CrossPointSettings.h"
#include "HapticFeedback.h"
#include "HuffmanLayouts.h"
#include "KeyboardLayoutSet.h"
#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/EfficientUi.h"

namespace fui = freeink::ui;

namespace {

constexpr fui::ActionId ACTION_KEY = 1;
constexpr int KEYBOARD_MIN_GAP = 6;
constexpr int KEYBOARD_PANEL_PADDING = 4;
constexpr int BUTTON_KEY_HEIGHT = 42;
constexpr int BUTTON_KEYBOARD_HINT_GAP = 4;

int keyboardGap(const ThemeMetrics& metrics) { return std::max(metrics.keyboardKeySpacing, KEYBOARD_MIN_GAP); }

int keyboardKeysHeight(const ThemeMetrics& metrics, const int rows, const bool hasTouch) {
  const int keyHeight = hasTouch ? metrics.keyboardKeyHeight : BUTTON_KEY_HEIGHT;
  return rows * keyHeight + (rows > 1 ? (rows - 1) * keyboardGap(metrics) : 0) + KEYBOARD_PANEL_PADDING * 2;
}

// ---------------------------------------------------------------------------
// URL layers. The SDK builtin layouts have no URL variant (":", "/", ".", the
// snippet panel), so these are app-defined tables over the same public
// KeyboardLayout structs. URLs are ASCII, so the letter rows are EN-arranged
// regardless of UI language.
// ---------------------------------------------------------------------------

constexpr uint8_t URL_KEY_WIDTH = 2;
constexpr uint8_t URL_WIDE_CONTROL_WIDTH = 3;

#define UK(label, output, value) \
  fui::KeyboardKey { label, output, fui::KeyKind::Normal, fui::StateNormal, value, URL_KEY_WIDTH, true, nullptr }
#define UKA(label, output, value, alt) \
  fui::KeyboardKey { label, output, fui::KeyKind::Normal, fui::StateNormal, value, URL_KEY_WIDTH, true, alt }
#define UKW(label, output, value, units) \
  fui::KeyboardKey { label, output, fui::KeyKind::Normal, fui::StateNormal, value, units *URL_KEY_WIDTH, true, nullptr }
#define UKS(label, kind, value, units) \
  fui::KeyboardKey { label, nullptr, kind, fui::StateNormal, value, units *URL_KEY_WIDTH, true, nullptr }
#define UK15(label, kind, value) \
  fui::KeyboardKey { label, nullptr, kind, fui::StateNormal, value, URL_WIDE_CONTROL_WIDTH, true, nullptr }

constexpr int16_t URL_PANEL_VALUE = -3;  // mirrors KeyboardEntryActivity::URL_PANEL_KEY

const fui::KeyboardKey URL_NUM_ROW[] = {UKA("1", "1", '1', "!"), UKA("2", "2", '2', "@"), UKA("3", "3", '3', "#"),
                                        UKA("4", "4", '4', "$"), UKA("5", "5", '5', "%"), UKA("6", "6", '6', "^"),
                                        UKA("7", "7", '7', "&"), UKA("8", "8", '8', "*"), UKA("9", "9", '9', "("),
                                        UKA("0", "0", '0', ")")};

const fui::KeyboardKey URL_ROW1[] = {UK("q", "q", 'q'), UK("w", "w", 'w'), UK("e", "e", 'e'), UK("r", "r", 'r'),
                                     UK("t", "t", 't'), UK("y", "y", 'y'), UK("u", "u", 'u'), UK("i", "i", 'i'),
                                     UK("o", "o", 'o'), UK("p", "p", 'p')};
const fui::KeyboardKey URL_ROW2[] = {UK("a", "a", 'a'), UK("s", "s", 's'), UK("d", "d", 'd'),
                                     UK("f", "f", 'f'), UK("g", "g", 'g'), UK("h", "h", 'h'),
                                     UK("j", "j", 'j'), UK("k", "k", 'k'), UK("l", "l", 'l')};
const fui::KeyboardKey URL_ROW3[] = {UK15(nullptr, fui::KeyKind::Shift, fui::QWERTY_KEY_SHIFT),
                                     UK("z", "z", 'z'),
                                     UK("x", "x", 'x'),
                                     UK("c", "c", 'c'),
                                     UK("v", "v", 'v'),
                                     UK("b", "b", 'b'),
                                     UK("n", "n", 'n'),
                                     UK("m", "m", 'm'),
                                     UK15("Del", fui::KeyKind::Delete, fui::QWERTY_KEY_BACKSPACE)};
// URLs have no spaces, so the URL bottom row spends the space slot on ":",
// "/", "." and the snippet-panel toggle instead (the legacy keyboard did the
// same with its "URL" key).
const fui::KeyboardKey URL_BOTTOM[] = {UKS("?123", fui::KeyKind::Mode, fui::QWERTY_KEY_MODE, 2),
                                       UK(":", ":", ':'),
                                       UK("/", "/", '/'),
                                       UK(".", ".", '.'),
                                       UKW("URL", nullptr, URL_PANEL_VALUE, 3),
                                       UKS("OK", fui::KeyKind::Ok, fui::QWERTY_KEY_ENTER, 2)};

const fui::KeyboardKey URL_SHIFT_ROW1[] = {UK("Q", "Q", 'Q'), UK("W", "W", 'W'), UK("E", "E", 'E'), UK("R", "R", 'R'),
                                           UK("T", "T", 'T'), UK("Y", "Y", 'Y'), UK("U", "U", 'U'), UK("I", "I", 'I'),
                                           UK("O", "O", 'O'), UK("P", "P", 'P')};
const fui::KeyboardKey URL_SHIFT_ROW2[] = {UK("A", "A", 'A'), UK("S", "S", 'S'), UK("D", "D", 'D'),
                                           UK("F", "F", 'F'), UK("G", "G", 'G'), UK("H", "H", 'H'),
                                           UK("J", "J", 'J'), UK("K", "K", 'K'), UK("L", "L", 'L')};
const fui::KeyboardKey URL_SHIFT_ROW3[] = {UK15(nullptr, fui::KeyKind::Shift, fui::QWERTY_KEY_SHIFT),
                                           UK("Z", "Z", 'Z'),
                                           UK("X", "X", 'X'),
                                           UK("C", "C", 'C'),
                                           UK("V", "V", 'V'),
                                           UK("B", "B", 'B'),
                                           UK("N", "N", 'N'),
                                           UK("M", "M", 'M'),
                                           UK15("Del", fui::KeyKind::Delete, fui::QWERTY_KEY_BACKSPACE)};

// Snippet keys: multi-character outputs, stable ids above the localized-key
// range so they never collide with layout key ids.
const fui::KeyboardKey URL_SNIP_ROW1[] = {UK("https://", "https://", 2001), UK("www.", "www.", 2002),
                                          UK(".com", ".com", 2003)};
const fui::KeyboardKey URL_SNIP_ROW2[] = {UK("http://", "http://", 2004), UK("192.168.", "192.168.", 2005),
                                          UK(".org", ".org", 2006)};
const fui::KeyboardKey URL_SNIP_ROW3[] = {UK("/opds", "/opds", 2007), UK(":8080", ":8080", 2008),
                                          UK(".net", ".net", 2009)};
const fui::KeyboardKey URL_SNIP_BOTTOM[] = {UKS("abc", fui::KeyKind::Mode, fui::QWERTY_KEY_MODE, 2),
                                            UKW("URL", nullptr, URL_PANEL_VALUE, 3),
                                            UK15("Del", fui::KeyKind::Delete, fui::QWERTY_KEY_BACKSPACE),
                                            UKS("OK", fui::KeyKind::Ok, fui::QWERTY_KEY_ENTER, 2)};

#undef UK
#undef UKA
#undef UKW
#undef UKS
#undef UK15

const fui::KeyboardRow URL_ROWS[] = {
    {URL_NUM_ROW, 10, 0}, {URL_ROW1, 10, 0}, {URL_ROW2, 9, 1}, {URL_ROW3, 9, 0}, {URL_BOTTOM, 6, 0}};
const fui::KeyboardRow URL_SHIFT_ROWS[] = {
    {URL_NUM_ROW, 10, 0}, {URL_SHIFT_ROW1, 10, 0}, {URL_SHIFT_ROW2, 9, 1}, {URL_SHIFT_ROW3, 9, 0}, {URL_BOTTOM, 6, 0}};
const fui::KeyboardRow URL_SNIP_ROWS[] = {
    {URL_SNIP_ROW1, 3, 0}, {URL_SNIP_ROW2, 3, 0}, {URL_SNIP_ROW3, 3, 0}, {URL_SNIP_BOTTOM, 4, 0}};

const fui::KeyboardLayout URL_LAYOUT{URL_ROWS, 5};
const fui::KeyboardLayout URL_SHIFT_LAYOUT{URL_SHIFT_ROWS, 5};
const fui::KeyboardLayout URL_SNIPPET_LAYOUT{URL_SNIP_ROWS, 4};

namespace hl = huffman_layouts;

size_t utf8CodePointCount(const char* s) {
  if (!s) return 0;
  size_t count = 0;
  for (const unsigned char* p = reinterpret_cast<const unsigned char*>(s); *p; ++p) {
    if ((*p & 0xC0) != 0x80) ++count;
  }
  return count;
}

void computeHuffCols(const Rect& content, int xs[4], int& colW) {
  if (content.x == 0 && content.width >= 520) {
    // Aligned over X3 calibrated 2+2 bottom physical button centers (105, 197, 331, 423).
    colW = 104;
    xs[0] = 36;
    xs[1] = 148;
    xs[2] = 276;
    xs[3] = 388;
    return;
  }

  // On X4 (480x800), the compact static map + live bar sits below the right side-button rail
  // (y > 505), so all 4 columns use the full panel width with calibrated 2+2 alignment.
  if (content.x == 0 && content.width >= 476) {
    colW = 98;
    xs[0] = 24;
    xs[1] = 130;
    xs[2] = 252;
    xs[3] = 358;
    return;
  }

  const int gridLeft = content.x + 8;
  const int gridRight = content.x + content.width - 8;
  const int gridW = std::max(200, gridRight - gridLeft);
  constexpr int pairGap = 6;
  constexpr int centerGap = 16;
  colW = (gridW - 2 * pairGap - centerGap) / 4;
  const int usedW = colW * 4 + 2 * pairGap + centerGap;
  const int startX = gridLeft + (gridW - usedW) / 2;
  xs[0] = startX;
  xs[1] = xs[0] + colW + pairGap;
  xs[2] = xs[1] + colW + centerGap;
  xs[3] = xs[2] + colW + pairGap;
}

void drawUpChevron(const GfxRenderer& renderer, const int cx, const int cy) {
  // Crisp 2px-thick upward chevron pointing directly at the static group card above.
  constexpr int halfW = 8;
  constexpr int halfH = 4;
  renderer.drawLine(cx - halfW, cy + halfH, cx, cy - halfH, 2, true);
  renderer.drawLine(cx, cy - halfH, cx + halfW, cy + halfH, 2, true);
}

void formatHuffPairRow(char* out, const size_t outSize, const hl::AlphaLayout& alpha, const char* a, const char* b,
                       const uint8_t shiftMode, const bool showLangKey, const char* langTag) {
  char s0[10], s1[10];
  const char* t0 = hl::resolveLeafToken(alpha, a, showLangKey);
  const char* t1 = hl::resolveLeafToken(alpha, b, showLangKey);
  std::snprintf(out, outSize, "%s  %s", hl::leafDisplayLabel(t0, shiftMode, langTag, s0),
                hl::leafDisplayLabel(t1, shiftMode, langTag, s1));
}

void formatHuffQuadRow(char* out, const size_t outSize, const hl::AlphaLayout& alpha, const char* const leaves[4],
                       const uint8_t shiftMode, const bool showLangKey, const char* langTag) {
  char s0[10], s1[10], s2[10], s3[10];
  const char* t0 = hl::resolveLeafToken(alpha, leaves[0], showLangKey);
  const char* t1 = hl::resolveLeafToken(alpha, leaves[1], showLangKey);
  const char* t2 = hl::resolveLeafToken(alpha, leaves[2], showLangKey);
  const char* t3 = hl::resolveLeafToken(alpha, leaves[3], showLangKey);
  std::snprintf(out, outSize, "%s %s %s %s", hl::leafDisplayLabel(t0, shiftMode, langTag, s0),
                hl::leafDisplayLabel(t1, shiftMode, langTag, s1), hl::leafDisplayLabel(t2, shiftMode, langTag, s2),
                hl::leafDisplayLabel(t3, shiftMode, langTag, s3));
}

void drawFittedCenteredText(const GfxRenderer& renderer, const int preferredFont, const int fallbackFont, const int x,
                            const int y, const int w, const int h, const char* text,
                            const EpdFontFamily::Style style = EpdFontFamily::BOLD) {
  if (!text || !*text) return;
  int fid = preferredFont;
  if (renderer.getTextWidth(fid, text, style) > w - 6) {
    fid = fallbackFont;
    if (fid != SMALL_FONT_ID && renderer.getTextWidth(fid, text, style) > w - 6) {
      fid = SMALL_FONT_ID;
    }
  }
  const int tw = renderer.getTextWidth(fid, text, style);
  const int th = renderer.getLineHeight(fid);
  renderer.drawText(fid, x + (w - tw) / 2, y + (h - th) / 2, text, true, style);
}

uint8_t saturatingAddU8(const uint8_t value, const uint8_t delta) {
  const int sum = static_cast<int>(value) + static_cast<int>(delta);
  return static_cast<uint8_t>(sum > 255 ? 255 : sum);
}

void drawCenteredTextInRect(const GfxRenderer& renderer, const int fontId, const int x, const int y, const int w,
                            const int h, const char* text, const bool black = true,
                            const EpdFontFamily::Style style = EpdFontFamily::REGULAR) {
  if (!text || !*text) return;
  const int tw = renderer.getTextWidth(fontId, text, style);
  const int th = renderer.getLineHeight(fontId);
  renderer.drawText(fontId, x + (w - tw) / 2, y + (h - th) / 2, text, black, style);
}

}  // namespace

void KeyboardEntryActivity::onEnter() {
  Activity::onEnter();
  cursorPos = text.length();
  // URL layers are EN-arranged app tables; everything else opens on the UI
  // language's layout, or on an enabled one if the user switched that off.
  layoutId = inputType == InputType::Url ? fui::KeyboardLayoutId::QwertyEn : keyboard_layouts::startingLayout();
  // The key only earns its slot in the bottom row with somewhere to go.
  const uint16_t enabledLayouts = keyboard_layouts::enabled();
  showLangKey = (enabledLayouts & (enabledLayouts - 1)) != 0;
  shifted = false;
  symbols = false;
  urlPanel = false;
  cursorMode = false;
  togglePos = false;
  passwordVisible = false;
  selRow = 0;
  selCol = 0;
  activeKeyboardStyle = (mappedInput.hasTouch() || !BoardConfig::hasHorizontalKeys())
                            ? CrossPointSettings::KEYBOARD_STANDARD
                            : SETTINGS.keyboardStyle;
  if (activeKeyboardStyle >= CrossPointSettings::KEYBOARD_STYLE_COUNT) {
    activeKeyboardStyle = CrossPointSettings::KEYBOARD_STANDARD;
  }
  if (activeKeyboardStyle == CrossPointSettings::KEYBOARD_DPAD_QWERTY) {
    // Start in the center of the letter row ('t') so any letter is within ~4 steps.
    selRow = 1;
    selCol = 4;
    clampSelection();
  }
  huffLayer = 0;
  huffDepth = 0;
  huffShiftMode = 0;
  huffF1Held = huffF1LongHandled = false;
  huffF4Held = huffF4LongHandled = huffF4InsertedChar = false;
  huffF4PrevDepth = 0;
  huffF4PrevLayer = 0;
  huffLHeld = huffLLongHandled = false;
  huffRHeld = huffRLongHandled = huffRInsertedChar = false;
  dpadF1Held = dpadF1LongHandled = false;
  dpadF2Held = dpadF2LongHandled = dpadF2InsertedNormal = false;
  dpadRepeatBtn = 0xFF;
  fastRefreshStreak = 0;
  lastKeyActivityMs = millis();
  cleanRefreshPending.store(false, std::memory_order_release);
  delPressCount = 0;
  hintVisible = false;
  hintShowTime = 0;
  rightHeld = false;
  rightLongHandled = false;
  savedCursorPos = 0;
  rightStartCursorPos = 0;
  touchRouter.reset();
  touchRouter.holdMs = TOUCH_LONG_PRESS_MS;
  touchRouter.overrideHoldMs = TOUCH_DEL_LONG_PRESS_MS;
  interactionsReady = false;
  requestUpdate();
}

void KeyboardEntryActivity::onExit() { Activity::onExit(); }

const fui::KeyboardLayout& KeyboardEntryActivity::currentLayout() const {
  if (symbols) return fui::builtinKeyboardLayout(layoutId, shifted, true);
  if (inputType == InputType::Url) {
    if (urlPanel) return URL_SNIPPET_LAYOUT;
    return shifted ? URL_SHIFT_LAYOUT : URL_LAYOUT;
  }
  return fui::builtinKeyboardLayout(layoutId, shifted, false, /*numberRow=*/true, showLangKey);
}

const fui::KeyboardKey* KeyboardEntryActivity::selectedKey() const {
  const fui::KeyboardLayout& layout = currentLayout();
  if (selRow < 0 || selRow >= layout.rowCount) return nullptr;
  const fui::KeyboardRow& row = layout.rows[selRow];
  if (selCol < 0 || selCol >= row.count) return nullptr;
  return &row.keys[selCol];
}

int KeyboardEntryActivity::selectedLogicalIndex() const {
  const fui::KeyboardLayout& layout = currentLayout();
  int index = 0;
  for (int r = 0; r < selRow && r < layout.rowCount; r++) {
    index += layout.rows[r].count;
  }
  return index + selCol;
}

void KeyboardEntryActivity::clampSelection() {
  const fui::KeyboardLayout& layout = currentLayout();
  if (layout.rowCount == 0) {
    selRow = 0;
    selCol = 0;
    return;
  }
  if (selRow < 0) selRow = 0;
  if (selRow >= layout.rowCount) selRow = layout.rowCount - 1;
  const int cols = layout.rows[selRow].count;
  if (selCol < 0) selCol = 0;
  if (selCol >= cols) selCol = cols > 0 ? cols - 1 : 0;
}

void KeyboardEntryActivity::moveSelectionRow(const int delta) {
  const fui::KeyboardLayout& layout = currentLayout();
  if (layout.rowCount == 0) return;
  const int oldCols = selRow < layout.rowCount ? layout.rows[selRow].count : 1;
  selRow = (selRow + delta + layout.rowCount) % layout.rowCount;
  const int newCols = layout.rows[selRow].count;
  // Proportional column mapping keeps vertical travel intuitive between rows
  // of different key counts (e.g. a 10-key letter row over a 6-key bottom row).
  if (oldCols > 0 && newCols > 0 && oldCols != newCols) {
    selCol = selCol * newCols / oldCols;
  }
  clampSelection();
}

void KeyboardEntryActivity::moveSelectionCol(const int delta) {
  const fui::KeyboardLayout& layout = currentLayout();
  if (selRow < 0 || selRow >= layout.rowCount) return;
  const int cols = layout.rows[selRow].count;
  if (cols <= 0) return;
  selCol = (selCol + delta + cols) % cols;
}

// Walk the whole grid in reading order: step along the row, and roll into the
// neighbouring row's near edge at either end. Keeps every key reachable from one
// button pair. Traversal is linear, so a far key costs proportionally many
// presses — add auto-repeat here if that becomes the complaint.
void KeyboardEntryActivity::moveSelectionLinear(const int delta) {
  const fui::KeyboardLayout& layout = currentLayout();
  if (layout.rowCount == 0 || selRow < 0 || selRow >= layout.rowCount) return;
  const int cols = layout.rows[selRow].count;
  if (cols <= 0) return;
  const int next = selCol + delta;
  if (next >= 0 && next < cols) {
    selCol = next;
    return;
  }
  selRow = (selRow + delta + layout.rowCount) % layout.rowCount;
  const int newCols = layout.rows[selRow].count;
  selCol = delta > 0 ? 0 : (newCols > 0 ? newCols - 1 : 0);
  clampSelection();
}

bool KeyboardEntryActivity::syncSelectionToValue(const int16_t value) {
  const fui::KeyboardLayout& layout = currentLayout();
  for (int r = 0; r < layout.rowCount; r++) {
    for (int c = 0; c < layout.rows[r].count; c++) {
      if (layout.rows[r].keys[c].value == value) {
        selRow = r;
        selCol = c;
        return true;
      }
    }
  }
  return false;
}

size_t KeyboardEntryActivity::utf8Prev(const std::string& s, size_t pos) {
  if (pos == 0) return 0;
  pos--;
  while (pos > 0 && (static_cast<uint8_t>(s[pos]) & 0xC0) == 0x80) pos--;
  return pos;
}

size_t KeyboardEntryActivity::utf8Next(const std::string& s, size_t pos) {
  if (pos >= s.length()) return s.length();
  pos++;
  while (pos < s.length() && (static_cast<uint8_t>(s[pos]) & 0xC0) == 0x80) pos++;
  return pos;
}

void KeyboardEntryActivity::insertUtf8(const char* out) {
  if (!out || !*out) return;
  const size_t n = strlen(out);
  RenderLock lock(*this);
  if (maxLength != 0 && text.length() + n > maxLength) return;
  if (cursorPos > text.length()) cursorPos = text.length();
  text.insert(cursorPos, out, n);
  cursorPos += n;
}

bool KeyboardEntryActivity::backspaceUtf8() {
  RenderLock lock(*this);
  if (text.empty() || cursorPos == 0) return false;
  const size_t prev = utf8Prev(text, cursorPos);
  text.erase(prev, cursorPos - prev);
  cursorPos = prev;
  return true;
}

bool KeyboardEntryActivity::activateValue(const int16_t value, const bool longPress) {
  switch (value) {
    case fui::QWERTY_KEY_SHIFT:
      delPressCount = 0;
      hintVisible = false;
      // Letters: case toggle. Symbols: pages between "?123" and "#+=".
      shifted = !shifted;
      clampSelection();
      return true;
    case fui::QWERTY_KEY_MODE:
      delPressCount = 0;
      hintVisible = false;
      if (urlPanel) {
        urlPanel = false;
      } else {
        symbols = !symbols;
        shifted = false;
      }
      clampSelection();
      return true;
    case fui::QWERTY_KEY_LANG: {
      delPressCount = 0;
      hintVisible = false;
      const fui::KeyboardLayoutId nextId = keyboard_layouts::next(layoutId);
      // The non-Latin tables draw the key even with one layout enabled; a
      // full-screen e-ink repaint for an unchanged keyboard costs a second.
      if (nextId == layoutId) return false;
      layoutId = nextId;
      // Shift is per-layer: carrying it across would strand the new layout in
      // upper case. Row widths differ between scripts (Cyrillic runs 12/11/11
      // against Latin's 10/9/9), so the selection has to be re-clamped.
      shifted = false;
      clampSelection();
      return true;
    }
    case URL_PANEL_KEY:
      delPressCount = 0;
      hintVisible = false;
      urlPanel = !urlPanel;
      symbols = false;
      shifted = false;
      clampSelection();
      return true;
    case fui::QWERTY_KEY_ENTER:
      onComplete(text);
      return false;
    case fui::QWERTY_KEY_BACKSPACE:
      if (longPress) {
        RenderLock lock(*this);
        text.clear();
        cursorPos = 0;
        return true;
      }
      delPressCount++;
      if (delPressCount >= 2) {
        hintVisible = true;
        hintShowTime = millis();
      }
      backspaceUtf8();
      return true;
    default: {
      delPressCount = 0;
      hintVisible = false;
      const fui::KeyboardLayout& layer = currentLayout();
      // keyboardAltOutputFor covers explicit alts and the letter case-flip.
      const char* out = longPress ? fui::keyboardAltOutputFor(layer, value) : nullptr;
      if (!out) out = fui::keyboardOutputFor(layer, value);
      if (!out) return false;
      insertUtf8(out);
      if (shifted && !symbols) {
        shifted = false;  // shift auto-releases after one character
        clampSelection();
      }
      return true;
    }
  }
}

bool KeyboardEntryActivity::clearAllOrAltOnSelected() {
  const fui::KeyboardKey* key = selectedKey();
  if (!key) return false;
  if (key->value == fui::QWERTY_KEY_BACKSPACE) {
    RenderLock lock(*this);
    text.clear();
    cursorPos = 0;
    return true;
  }
  // Explicit alts and the letter case-flip, same as touch long-press.
  const char* alt = fui::keyboardAltOutputFor(currentLayout(), key->value);
  if (alt) {
    insertUtf8(alt);
    return true;
  }
  return false;
}

std::string KeyboardEntryActivity::displayTextForCurrentState() const {
  std::string displayText = text;
  if (inputType != InputType::Password || passwordVisible) {
    return displayText;
  }

  // Keep byte offsets aligned with text, but never reveal a lone UTF-8 byte.
  const size_t revealEnd = cursorMode ? 0 : std::min(cursorPos, text.length());
  const size_t revealStart = utf8Prev(text, revealEnd);
  for (size_t i = 0; i < displayText.length(); i++) {
    if (i < revealStart || i >= revealEnd) {
      displayText[i] = '*';
    }
  }
  return displayText;
}

int KeyboardEntryActivity::measureRange(std::string& s, const int start, const int end) const {
  if (end <= start) return 0;
  // s[end] is writable even at s.length() (the terminator slot); only '\0' may
  // be written there, which is exactly what the measurement needs.
  const char saved = s[end];
  s[end] = '\0';
  const int width = renderer.getTextAdvanceX(UI_12_FONT_ID, s.c_str() + start, EpdFontFamily::REGULAR);
  s[end] = saved;
  return width;
}

bool KeyboardEntryActivity::rangeIsRtl(std::string& s, const int start, const int end) const {
  if (end <= start) return false;
  const char saved = s[end];
  s[end] = '\0';
  const bool isRtl = BidiUtils::detectParagraphLevel(s.c_str() + start, 0, end - start) != 0;
  s[end] = saved;
  return isRtl;
}

int KeyboardEntryActivity::lineBreakEnd(std::string& s, const int start, const int maxWidth) const {
  const int len = static_cast<int>(s.length());
  if (measureRange(s, start, len) <= maxWidth) return len;
  int lo = start + 1;
  int hi = len - 1;
  int best = start + 1;
  while (lo <= hi) {
    const int mid = lo + (hi - lo) / 2;
    if (measureRange(s, start, mid) <= maxWidth) {
      best = mid;
      lo = mid + 1;
    } else {
      hi = mid - 1;
    }
  }

  // The byte-index search can stop inside a character; snap back to a boundary,
  // keeping one whole character so the wrap loop always advances.
  const int firstCharEnd = static_cast<int>(utf8Next(s, static_cast<size_t>(start)));
  while (best > start && (static_cast<uint8_t>(s[best]) & 0xC0) == 0x80) best--;
  // Widths measured mid-character are unreliable, so the search can overshoot.
  while (best > firstCharEnd && measureRange(s, start, best) > maxWidth) {
    best = static_cast<int>(utf8Prev(s, static_cast<size_t>(best)));
  }
  return best < firstCharEnd ? firstCharEnd : best;
}

bool KeyboardEntryActivity::cursorPositionFromPoint(const int x, const int y, size_t& position) const {
  // Key taps are the overwhelmingly common case; they land on the keyboard,
  // never the text field, so skip the wrap/measure work entirely.
  if (y >= keyboardRect().y) return false;

  const auto& metrics = UITheme::getInstance().getMetrics();
  // Text and cursor hit-testing live in the same bezel-safe content box the
  // field underline (drawTextField) and keyboard use; deriving the margin from
  // getScreenWidth() instead offset taps from the glyphs by content.x on
  // inset panels (EEGO A4).
  const Rect content = UITheme::getContentArea(renderer);

  const int lineHeight = renderer.getLineHeight(UI_12_FONT_ID);
  const int inputStartY = metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing +
                          metrics.verticalSpacing * 4 + metrics.keyboardVerticalOffset;

  int availableWidth = content.width;
  if (gpio.deviceIsX3()) {
    availableWidth -= 2 * metrics.sideButtonHintsWidth;
  }
  const int effectiveMargin = (content.width - availableWidth * metrics.keyboardTextFieldWidthPercent / 100) / 2;
  const int textLeft = content.x + effectiveMargin;
  const int toggleGap = inputType == InputType::Password ? 4 : 0;
  const int toggleReserve = inputType == InputType::Password ? std::max(renderer.getTextWidth(UI_12_FONT_ID, "[abc]"),
                                                                        renderer.getTextWidth(UI_12_FONT_ID, "[***]")) +
                                                                   toggleGap
                                                             : 0;
  const int textAreaWidth = content.width - 2 * effectiveMargin - toggleReserve;
  const int maxLineWidth = textAreaWidth;
  const bool centerText = metrics.keyboardCenteredText;
  std::string displayText = displayTextForCurrentState();

  int lineStartIdx = 0;
  int lineY = inputStartY;

  while (true) {
    const int lineEndIdx = lineBreakEnd(displayText, lineStartIdx, maxLineWidth);
    const int textWidth = measureRange(displayText, lineStartIdx, lineEndIdx);
    const int lineStartX = centerText ? textLeft + (maxLineWidth - textWidth) / 2 : textLeft;
    const bool isRtl = rangeIsRtl(displayText, lineStartIdx, lineEndIdx);

    if (y >= lineY - metrics.verticalSpacing && y < lineY + lineHeight + metrics.verticalSpacing) {
      if (x <= lineStartX) {
        position = static_cast<size_t>(isRtl ? lineEndIdx : lineStartIdx);
        return true;
      }
      if (x >= lineStartX + textWidth) {
        position = static_cast<size_t>(isRtl ? lineStartIdx : lineEndIdx);
        return true;
      }

      int previousWidth = 0;
      for (int i = lineStartIdx; i < lineEndIdx;) {
        const int next = static_cast<int>(utf8Next(displayText, static_cast<size_t>(i)));
        const int nextWidth = measureRange(displayText, lineStartIdx, next);
        const int halfAdvance = (nextWidth - previousWidth) / 2;
        const int midpoint =
            isRtl ? lineStartX + textWidth - previousWidth - halfAdvance : lineStartX + previousWidth + halfAdvance;
        if ((isRtl && x >= midpoint) || (!isRtl && x < midpoint)) {
          position = static_cast<size_t>(i);
          return true;
        }
        previousWidth = nextWidth;
        i = next;
      }
      position = static_cast<size_t>(lineEndIdx);
      return true;
    }

    if (lineEndIdx == static_cast<int>(displayText.length())) {
      const int underlineBottom = lineY + lineHeight + metrics.verticalSpacing + 8;
      if (y >= inputStartY - metrics.verticalSpacing && y < underlineBottom && x >= textLeft &&
          x < textLeft + maxLineWidth + toggleReserve) {
        const bool insideText = x < lineStartX + textWidth;
        position = static_cast<size_t>(insideText == isRtl ? lineEndIdx : lineStartIdx);
        return true;
      }
      return false;
    }

    lineY += lineHeight;
    lineStartIdx = lineEndIdx;
  }
}

fui::Rect KeyboardEntryActivity::keyboardRect() const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect content = UITheme::getContentArea(renderer);  // clear the bezel on rounded panels
  const int pageHeight = renderer.getScreenHeight();
  const int rows = currentLayout().rowCount;
  const bool hasTouch = mappedInput.hasTouch();
  const int height = keyboardKeysHeight(metrics, rows, hasTouch);
  const int hintGap = hasTouch ? metrics.verticalSpacing - metrics.keyboardVerticalOffset : BUTTON_KEYBOARD_HINT_GAP;
  const int y = pageHeight - metrics.buttonHintsHeight - height - hintGap;
  return fui::Rect{static_cast<int16_t>(content.x), static_cast<int16_t>(y), static_cast<int16_t>(content.width),
                   static_cast<int16_t>(hasTouch ? pageHeight - y : height)};
}

void KeyboardEntryActivity::loop() {
  if (activeKeyboardStyle == CrossPointSettings::KEYBOARD_HUFFMAN) {
    loopHuffman();
    return;
  }
  if (activeKeyboardStyle == CrossPointSettings::KEYBOARD_DPAD_QWERTY) {
    loopDpadQwerty();
    return;
  }

  int tx = 0;
  int ty = 0;

  size_t touchedCursorPos = 0;
  if (mappedInput.wasScreenTapped(tx, ty) && cursorPositionFromPoint(tx, ty, touchedCursorPos)) {
    haptic_feedback::touchAction();
    {
      RenderLock lock(*this);
      cursorPos = std::min(touchedCursorPos, text.length());
      // The masked text field maps taps per byte; snap back to a boundary so
      // the cursor never lands inside a multi-byte character.
      while (cursorPos > 0 && cursorPos < text.length() && (static_cast<uint8_t>(text[cursorPos]) & 0xC0) == 0x80) {
        cursorPos--;
      }
      cursorMode = false;
      togglePos = false;
      hintVisible = false;
    }
    touchRouter.reset();
    requestUpdate();
    return;
  }

  if (!cursorMode && interactionsReady) {
    const bool pressedDown = mappedInput.wasScreenTouchDown(tx, ty);
    int tapX = 0;
    int tapY = 0;
    const bool tapped = mappedInput.wasScreenTapped(tapX, tapY);
    int hx = 0;
    int hy = 0;
    const bool inContact = mappedInput.isScreenTouchHeld(hx, hy);

    const fui::TouchHoldRouter::Result result =
        touchRouter.update(interactions, pressedDown, static_cast<int16_t>(tx), static_cast<int16_t>(ty), tapped,
                           static_cast<int16_t>(tapX), static_cast<int16_t>(tapY), inContact, millis());
    if (result.event) {
      syncSelectionToValue(result.event.value);
      if (activateValue(result.event.value, result.event.longPress)) {
        haptic_feedback::touchAction(result.event.longPress);
        requestUpdate();
      }
      return;
    }
    if (result.activeChanged) {
      requestUpdate();
    }
    if (pressedDown || tapped) {
      return;
    }
  }

  const bool hasHorizontalKeys = BoardConfig::hasHorizontalKeys();
  const auto navUp = hasHorizontalKeys ? mappedInput.menuButton(MappedInputManager::Button::Up)
                                       : MappedInputManager::Button::Up;
  const auto navDown = hasHorizontalKeys ? mappedInput.menuButton(MappedInputManager::Button::Down)
                                         : MappedInputManager::Button::Down;
  const auto navLeft = hasHorizontalKeys ? mappedInput.menuButton(MappedInputManager::Button::Left)
                                         : MappedInputManager::Button::Left;
  const auto navRight = hasHorizontalKeys ? mappedInput.menuButton(MappedInputManager::Button::Right)
                                          : MappedInputManager::Button::Right;

  if (!cursorMode && mappedInput.wasPressed(navUp)) {
    upHeld = true;
    upLongHandled = false;
  }

  if (upHeld && !upLongHandled && mappedInput.isPressed(navUp) && mappedInput.getHeldTime() > LONG_PRESS_MS) {
    cursorMode = true;
    upLongHandled = true;
    hintVisible = true;
    hintShowTime = millis();
    requestUpdate();
  }

  if (mappedInput.wasReleased(navUp)) {
    if (upHeld && !upLongHandled && !cursorMode) {
      hasHorizontalKeys ? moveSelectionRow(-1) : moveSelectionLinear(-1);
      requestUpdate();
    }
    upHeld = false;
    upLongHandled = false;
  }

  if (mappedInput.wasPressed(navDown)) {
    downHeld = true;
    if (cursorMode) {
      togglePos = false;
      passwordVisible = false;
      cursorMode = false;
      hintVisible = false;
      downLongHandled = true;
      requestUpdate();
    } else {
      downLongHandled = false;
    }
  }

  if (mappedInput.wasReleased(navDown)) {
    if (downHeld && !downLongHandled && !cursorMode) {
      hasHorizontalKeys ? moveSelectionRow(1) : moveSelectionLinear(1);
      requestUpdate();
    }
    downHeld = false;
    downLongHandled = false;
  }

  buttonNavigator.onPressAndContinuous({navLeft}, [this] {
    if (cursorMode) return;
    moveSelectionCol(-1);
    requestUpdate();
  });

  if (mappedInput.wasReleased(navLeft)) {
    if (cursorMode) {
      if (togglePos) {
        {
          RenderLock lock(*this);
          cursorPos = savedCursorPos;
          togglePos = false;
        }
        requestUpdate();
      } else if (cursorPos > 0) {
        {
          RenderLock lock(*this);
          cursorPos = utf8Prev(text, cursorPos);
        }
        requestUpdate();
      }
    }
  }

  if (mappedInput.wasPressed(navRight)) {
    if (cursorMode && inputType == InputType::Password && !togglePos) {
      rightHeld = true;
      rightLongHandled = false;
      rightStartCursorPos = cursorPos;
    }
  }

  buttonNavigator.onPressAndContinuous({navRight}, [this] {
    if (cursorMode) return;
    moveSelectionCol(1);
    requestUpdate();
  });

  if (rightHeld && !rightLongHandled && mappedInput.isPressed(navRight) && mappedInput.getHeldTime() > LONG_PRESS_MS) {
    if (cursorMode && inputType == InputType::Password && !togglePos) {
      savedCursorPos = rightStartCursorPos;
      togglePos = true;
      rightLongHandled = true;
      requestUpdate();
    }
  }

  if (mappedInput.wasReleased(navRight)) {
    if (cursorMode && inputType == InputType::Password) {
      rightHeld = false;
      rightLongHandled = false;
    }
    if (cursorMode && !togglePos && cursorPos < text.length()) {
      {
        RenderLock lock(*this);
        cursorPos = utf8Next(text, cursorPos);
      }
      requestUpdate();
    }
    if (cursorMode) return;
    rightHeld = false;
    rightLongHandled = false;
  }

  if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
    confirmHeld = true;
    confirmLongHandled = false;
  }

  const fui::KeyboardKey* selKey = selectedKey();
  const bool selectedDel = selKey && selKey->value == fui::QWERTY_KEY_BACKSPACE;

  if (confirmHeld && !confirmLongHandled && mappedInput.isPressed(MappedInputManager::Button::Confirm) &&
      mappedInput.getHeldTime() > DEL_LONG_PRESS_MS && selectedDel) {
    clearAllOrAltOnSelected();
    confirmLongHandled = true;
    requestUpdate();
  }

  if (confirmHeld && !confirmLongHandled && mappedInput.isPressed(MappedInputManager::Button::Confirm) &&
      mappedInput.getHeldTime() > LONG_PRESS_MS) {
    if (!selectedDel && clearAllOrAltOnSelected()) {
      requestUpdate();
      confirmLongHandled = true;
    }
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (confirmHeld && !confirmLongHandled && !cursorMode) {
      if (selKey && activateValue(selKey->value, false)) {
        requestUpdate();
      }
    } else if (confirmHeld && !confirmLongHandled && cursorMode && inputType == InputType::Password && togglePos) {
      passwordVisible = !passwordVisible;
      requestUpdate();
    }
    confirmHeld = false;
    confirmLongHandled = false;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    onCancel();
  }

  if (hintVisible && !cursorMode && millis() - hintShowTime > 4000) {
    hintVisible = false;
    requestUpdate();
  }
}

void KeyboardEntryActivity::render(RenderLock&&) {
  renderer.clearScreen();

  const auto pageWidth = renderer.getScreenWidth();
  const Rect content = UITheme::getContentArea(renderer);  // bezel-safe content bounds
  const auto& metrics = UITheme::getInstance().getMetrics();

  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, title.c_str());

  const int lineHeight = renderer.getLineHeight(UI_12_FONT_ID);
  const int inputStartY = metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing +
                          metrics.verticalSpacing * 4 + metrics.keyboardVerticalOffset;
  int inputHeight = 0;

  std::string displayText = displayTextForCurrentState();

  const bool isPassword = (inputType == InputType::Password);
  // Field text/cursor share the bezel-safe content box the underline and
  // keyboard use (matches cursorPositionFromPoint); content.x offsets them past
  // the bezel on inset panels (EEGO A4).
  int availableWidth = content.width;
  if (gpio.deviceIsX3()) {
    availableWidth -= 2 * metrics.sideButtonHintsWidth;
  }
  const int effectiveMargin = (content.width - availableWidth * metrics.keyboardTextFieldWidthPercent / 100) / 2;
  const int textLeft = content.x + effectiveMargin;
  const int toggleGap = isPassword ? 4 : 0;
  const int toggleReserve = isPassword ? std::max(renderer.getTextWidth(UI_12_FONT_ID, "[abc]"),
                                                  renderer.getTextWidth(UI_12_FONT_ID, "[***]")) +
                                             toggleGap
                                       : 0;
  const int textAreaWidth = content.width - 2 * effectiveMargin - toggleReserve;
  const int maxLineWidth = textAreaWidth;
  const bool centerText = metrics.keyboardCenteredText;

  // The cursor spans a whole code point: a lone byte of it renders as a replacement glyph.
  // Masking is per byte, so displayText keeps text's length and the same span applies to both.
  const size_t cursorCharBytes = (cursorPos < text.length()) ? utf8Next(text, cursorPos) - cursorPos : 0;
  char cursorChar[8] = {};         // the character under the cursor
  char displayCursorChar[8] = {};  // same span of displayText, masked for passwords
  if (cursorCharBytes > 0) {
    const size_t n = std::min(cursorCharBytes, sizeof(cursorChar) - 1);
    memcpy(cursorChar, text.data() + cursorPos, n);
    memcpy(displayCursorChar, displayText.data() + cursorPos, n);
  }

  int cursorCharWidth = 6;
  if (cursorCharBytes > 0) {
    int w = renderer.getTextWidth(UI_12_FONT_ID, cursorChar);
    if (w > cursorCharWidth) cursorCharWidth = w;
  }

  int lineStartIdx = 0;
  int textWidth = 0;
  int cursorPixelX = textLeft;
  int cursorLineY = inputStartY;
  bool cursorDrawn = false;

  while (true) {
    const int lineEndIdx = lineBreakEnd(displayText, lineStartIdx, maxLineWidth);
    const std::string lineText = displayText.substr(lineStartIdx, lineEndIdx - lineStartIdx);
    textWidth = renderer.getTextAdvanceX(UI_12_FONT_ID, lineText.c_str(), EpdFontFamily::REGULAR);
    {
      const bool isRtl = rangeIsRtl(displayText, lineStartIdx, lineEndIdx);
      const int lineStartX = centerText ? textLeft + (maxLineWidth - textWidth) / 2 : textLeft;
      const bool isLastLine = (lineEndIdx == static_cast<int>(displayText.length()));
      bool isCursorLine = false;
      if (!cursorDrawn && cursorPos >= lineStartIdx &&
          (isLastLine ? cursorPos <= lineEndIdx : cursorPos < lineEndIdx)) {
        std::string beforeCursor;
        if (isPassword && !passwordVisible && cursorMode) {
          beforeCursor = std::string(cursorPos - lineStartIdx, '*');
        } else {
          beforeCursor = displayText.substr(lineStartIdx, cursorPos - lineStartIdx);
        }
        int beforeWidth = renderer.getTextAdvanceX(UI_12_FONT_ID, beforeCursor.c_str(), EpdFontFamily::REGULAR);
        int throughCursorWidth = beforeWidth;
        int kernOffset = 0;
        if (cursorCharBytes > 0) {
          std::string beforeAndCursor = beforeCursor + displayCursorChar;
          throughCursorWidth = renderer.getTextAdvanceX(UI_12_FONT_ID, beforeAndCursor.c_str(), EpdFontFamily::REGULAR);
          int charAdvance = renderer.getTextAdvanceX(UI_12_FONT_ID, displayCursorChar, EpdFontFamily::REGULAR);
          kernOffset = throughCursorWidth - beforeWidth - charAdvance;
        }
        if (isRtl) {
          const int logicalWidth = cursorMode && cursorCharBytes > 0 ? throughCursorWidth : beforeWidth;
          cursorPixelX = lineStartX + textWidth - logicalWidth;
        } else {
          cursorPixelX = lineStartX + beforeWidth + kernOffset;
        }
        cursorLineY = inputStartY + inputHeight;
        cursorDrawn = true;
        isCursorLine = true;
      }

      if (isCursorLine && cursorMode && isPassword && !passwordVisible && !togglePos) {
        // Draw text in 3 parts to avoid block cursor overflowing onto next char.
        // displayText uses '*' for all chars; actual char may be wider than '*'.
        // Part 1: chars before cursor position
        const std::string part1 = displayText.substr(lineStartIdx, cursorPos - lineStartIdx);
        renderer.drawText(UI_12_FONT_ID, lineStartX, inputStartY + inputHeight, part1.c_str());
        // Part 2: skip cursor slot (block + actual char drawn later)
        // Part 3: chars after cursor position (skip char under cursor), starting at cursorPixelX + cursorCharWidth
        const int afterStart = static_cast<int>(cursorPos + cursorCharBytes);
        const int afterEnd = lineEndIdx;
        if (afterStart < afterEnd) {
          const std::string part3 = displayText.substr(afterStart, afterEnd - afterStart);
          renderer.drawText(UI_12_FONT_ID, cursorPixelX + cursorCharWidth, inputStartY + inputHeight, part3.c_str());
        }
      } else {
        renderer.drawText(UI_12_FONT_ID, lineStartX, inputStartY + inputHeight, lineText.c_str());
      }
      if (lineEndIdx == static_cast<int>(displayText.length())) {
        break;
      }

      inputHeight += lineHeight;
      lineStartIdx = lineEndIdx;
    }
  }

  const int fieldWidth = (inputHeight > 0) ? maxLineWidth : textWidth;
  const int lineMargin = effectiveMargin;
  GUI.drawTextField(renderer, Rect{content.x, inputStartY, content.width, inputHeight}, fieldWidth, cursorMode,
                    lineMargin, content.width - 2 * lineMargin);

  if (cursorMode && !togglePos && cursorPos <= displayText.length()) {
    static constexpr int blockPadding = 1;
    renderer.fillRect(cursorPixelX - blockPadding, cursorLineY, cursorCharWidth + blockPadding * 2, lineHeight, true);
    if (cursorCharBytes > 0) {
      renderer.drawText(UI_12_FONT_ID, cursorPixelX, cursorLineY, cursorChar, false);
    }
  } else if (cursorPos <= displayText.length()) {
    static constexpr int serifW = 3;
    const int cX = cursorPixelX;
    const int cY = cursorLineY;
    const int cBottom = cursorLineY + lineHeight - 1;
    renderer.fillRect(cX, cY, 2, lineHeight, true);
    renderer.drawLine(cX - serifW, cY, cX - 1, cY, 2, true);
    renderer.drawLine(cX + 1, cY, cX + serifW, cY, 2, true);
    renderer.drawLine(cX - serifW, cBottom, cX - 1, cBottom, 2, true);
    renderer.drawLine(cX + 1, cBottom, cX + serifW, cBottom, 2, true);
  }

  if (isPassword) {
    const char* toggleLabel = passwordVisible ? "[***]" : "[abc]";
    const int toggleWidth = renderer.getTextWidth(UI_12_FONT_ID, toggleLabel);
    const int toggleX = content.x + content.width - effectiveMargin - toggleWidth;
    const int toggleY = inputStartY + inputHeight;
    const bool toggleSelected = cursorMode && togglePos;

    if (toggleSelected) {
      renderer.fillRect(toggleX - 2, toggleY, toggleWidth + 5, lineHeight + 3, true);
      renderer.drawText(UI_12_FONT_ID, toggleX, toggleY, toggleLabel, false);
    } else {
      renderer.drawText(UI_12_FONT_ID, toggleX, toggleY, toggleLabel, true);
    }
  }

  if (hintVisible && cursorMode && !text.empty()) {
    const int hintLh = renderer.getLineHeight(SMALL_FONT_ID);
    const int underlineY = inputStartY + inputHeight + lineHeight + metrics.verticalSpacing;
    const int hintY = underlineY + 4;
    int hintLineY = hintY;
    if (inputType == InputType::Password && togglePos) {
      renderer.drawCenteredText(
          SMALL_FONT_ID, hintLineY,
          passwordVisible ? tr(STR_KB_HINT_TOGGLE_HIDE_PASSWORD) : tr(STR_KB_HINT_TOGGLE_SHOW_PASSWORD), true);
      hintLineY += hintLh;
      renderer.drawCenteredText(SMALL_FONT_ID, hintLineY, tr(STR_KB_HINT_RETURN_CURSOR), true);
    } else {
      renderer.drawCenteredText(SMALL_FONT_ID, hintLineY, tr(STR_KB_HINT_MOVE_CURSOR), true);
      hintLineY += hintLh;
      if (inputType == InputType::Password) {
        const char* passTip = passwordVisible ? tr(STR_KB_HINT_HIDE_PASSWORD) : tr(STR_KB_HINT_SHOW_PASSWORD);
        renderer.drawCenteredText(SMALL_FONT_ID, hintLineY, passTip, true);
      }
    }
  }

  const int tipsLh = renderer.getLineHeight(SMALL_FONT_ID);
  const int underlineBottom = inputStartY + inputHeight + lineHeight + metrics.verticalSpacing + 4;

  if (activeKeyboardStyle == CrossPointSettings::KEYBOARD_HUFFMAN) {
    renderHuffman(underlineBottom);
    return;
  }

  const fui::Rect kbRect = keyboardRect();
  const int keysHeight = keyboardKeysHeight(metrics, currentLayout().rowCount, mappedInput.hasTouch());
  const fui::Rect keysRect{kbRect.x, static_cast<int16_t>(kbRect.y + (kbRect.height - keysHeight) / 2), kbRect.width,
                           static_cast<int16_t>(keysHeight)};

  auto drawTip = [&](const char* tip, int y) { renderer.drawCenteredText(SMALL_FONT_ID, y, tip, true); };

  if (activeKeyboardStyle == CrossPointSettings::KEYBOARD_DPAD_QWERTY) {
    // Bottom-anchored above the keyboard so wrapping text never shifts the tips.
    const int ty = kbRect.y - tipsLh * 2 - 10;
    if (ty >= underlineBottom + 4) {
      const bool edgeSides = gpio.hasEdgeSideButtons();
      drawTip(edgeSides ? "L/R: Row   |   F3/F4: Col   |   F2: OK (hold Alt)"
                        : "Up/Dn: Row   |   F3/F4: Col   |   F2: OK (hold Alt)",
              ty);
      drawTip(isPassword ? (edgeSides ? "F1: Del (hold Cancel)   |   L+F2: Show/Hide"
                                      : "F1: Del (hold Cancel)   |   Up+F2: Show/Hide")
                         : "F1: Del (hold Cancel)   |   Hold F2 on Del: Clear",
              ty + tipsLh);
    }
  } else {
    // Reserve the Clear Text row even when the entry is empty.
    const int tipCount = cursorMode ? 1 : urlPanel ? 3 : symbols ? 2 : 3 + (inputType == InputType::Url ? 1 : 0);
    const int tipsHeight = (tipCount + 1) * tipsLh;
    // Reserve cursor instructions even for an empty field; passwords need a second row.
    const int tipsTop = underlineBottom + (cursorMode ? (isPassword ? 2 : 1) * tipsLh : 0);

    if (kbRect.y - tipsTop >= tipsHeight) {
      int y = tipsTop + (kbRect.y - tipsTop - tipsHeight) / 2;
      drawTip(tr(STR_KB_TIPS), y);
      y += tipsLh;
      if (!cursorMode) {
        drawTip(tr(STR_KB_HINT_EDIT_ENTRY), y);
        y += tipsLh;
      }
      if (cursorMode) {
        drawTip(tr(STR_KB_HINT_RETURN_KEYBOARD), y);
      } else if (urlPanel) {
        drawTip(tr(STR_KB_HINT_EXIT_URL_MODE), y);
        y += tipsLh;
        if (!text.empty()) {
          drawTip(tr(STR_KB_HINT_CLEAR_TEXT), y);
        }
      } else if (symbols) {
        if (!text.empty()) {
          drawTip(tr(STR_KB_HINT_CLEAR_TEXT), y);
        }
      } else {
        const char* altCharTip;
        if (inputType == InputType::Url) {
          altCharTip = tr(STR_KB_HINT_SECONDARY_CHAR);
        } else if (shifted) {
          altCharTip = tr(STR_KB_HINT_LOWER_SECONDARY);
        } else {
          altCharTip = tr(STR_KB_HINT_UPPER_SECONDARY);
        }
        drawTip(altCharTip, y);
        y += tipsLh;
        if (inputType == InputType::Url) {
          drawTip(tr(STR_KB_HINT_URL_SNIPPETS), y);
          y += tipsLh;
        }
        if (!text.empty()) {
          drawTip(tr(STR_KB_HINT_CLEAR_TEXT), y);
        }
      }
    }
  }

  // The FreeInkUI keyboard draws the keys and registers their hit rects into
  // `interactions`; loop() (the main task) routes touch snapshots against
  // that table via TouchHoldRouter, which reads the published generation
  // (routePublished()/publishedData()) — beginPublishCycle() here makes this
  // render build into the OTHER generation, so loop() never sees a
  // half-rebuilt table no matter when it runs relative to this.
  interactions.beginPublishCycle();
  fui::GfxRendererTarget target(renderer);
  target.setFont(fui::GfxRendererTarget::FONT_SMALL, SMALL_FONT_ID);
  target.setFont(fui::GfxRendererTarget::FONT_BODY, UI_12_FONT_ID);
  const fui::DeviceContext device = target.deviceContext();
  const fui::InputSnapshot noInput{};
  fui::Frame<56> frame(target, device, noInput, interactions);

  fui::KeyboardProps props;
  const fui::KeyboardLayout& layout = currentLayout();
  props.layout = &layout;
  props.keyAction = ACTION_KEY;  // one action id; loop() dispatches on key value
  props.okLabel = tr(STR_OK_BUTTON);
  // Match the label to the layer the mode key leads back from: the symbols
  // layer and the URL snippet panel both label it "abc" in the static tables.
  props.modeLabel =
      (symbols || (inputType == InputType::Url && urlPanel)) ? tr(STR_KEY_MODE_ABC) : tr(STR_KEY_MODE_SYMBOLS);
  props.inputMask = static_cast<uint16_t>(fui::InputTouch | fui::InputLongPress);
  props.selectedIndex = (cursorMode || mappedInput.hasTouch()) ? -1 : static_cast<int16_t>(selectedLogicalIndex());
  // The 12-column Arabic rows need the smaller font for wide isolated letters.
  props.labelText.font = layoutId == fui::KeyboardLayoutId::ArabicAr && !symbols ? fui::GfxRendererTarget::FONT_SMALL
                                                                                 : fui::GfxRendererTarget::FONT_BODY;
  props.altText.font = fui::GfxRendererTarget::FONT_SMALL;
  props.gap = props.rowGap = static_cast<int16_t>(keyboardGap(metrics));
  if (urlPanel) props.uniformKeyWidth = false;  // Shortcut rows stretch independently.
  if (efficientui::enabled()) {
    // Efficient Mode: hollow 3px outline on every keyboard style, square corners, no fills.
    fui::StyleSet effKeyStyles = fui::defaultKeyStyles();
    effKeyStyles.normal.background = fui::Paint::none();
    effKeyStyles.selected.background = fui::Paint::none();
    effKeyStyles.selected.foreground = fui::Paint::solid(fui::Color::Black);
    effKeyStyles.selected.border = fui::Paint::solid(fui::Color::Black);
    effKeyStyles.selected.borderWidth = 3;
    effKeyStyles.focused = effKeyStyles.selected;
    effKeyStyles.active = effKeyStyles.selected;
    props.keyStyles = effKeyStyles;
    props.keyRadius = 0;
    props.background = fui::Paint::none();
  } else {
    if (!mappedInput.hasTouch()) props.background = fui::Paint::none();
    if (activeKeyboardStyle == CrossPointSettings::KEYBOARD_DPAD_QWERTY) {
      // E-ink low-ghost selection: keep the key interior white and glyphs untouched, highlighting
      // only a crisp 3px hollow border instead of inverting an entire ~44x42 black block per step.
      fui::StyleSet dpadStyles = fui::defaultKeyStyles();
      dpadStyles.selected.background = fui::Paint::solid(fui::Color::White);
      dpadStyles.selected.foreground = fui::Paint::solid(fui::Color::Black);
      dpadStyles.selected.border = fui::Paint::solid(fui::Color::Black);
      dpadStyles.selected.borderWidth = 3;
      dpadStyles.active = dpadStyles.selected;
      props.keyRadius = 4;  // GfxRenderer::drawRoundedRect clamps stroke to min(lineWidth, radius).
      props.keyStyles = dpadStyles;
    }
  }
  frame.target().fill(kbRect, props.background);
  const int bottomEdge =
      mappedInput.hasTouch() ? renderer.getScreenHeight() : renderer.getScreenHeight() - metrics.buttonHintsHeight;
  props.bottomHitOverflow = static_cast<int16_t>(std::max(0, bottomEdge - keysRect.bottom()));
  fui::keyboard(frame, keysRect, props);
  interactions.publish();
  interactionsReady = true;

  if (activeKeyboardStyle == CrossPointSettings::KEYBOARD_DPAD_QWERTY) {
    GUI.drawButtonHints(renderer, tr(STR_KB_DEL_SHORT), tr(STR_OK_BUTTON), "<", ">");
    GUI.drawSideButtonHints(renderer, "^", "v");
    const bool doClean = cleanRefreshPending.exchange(false, std::memory_order_acq_rel);
    renderer.displayBuffer(efficientui::uiRefreshMode(doClean));
    return;
  }

  const auto hints = mappedInput.mapDirectionalMenuHints(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_UP), tr(STR_DIR_DOWN),
                                                         tr(STR_DIR_LEFT), tr(STR_DIR_RIGHT));
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);

  if (BoardConfig::hasHorizontalKeys()) {
    GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  } else {
    GUI.drawSideButtonHints(renderer, "^", "v");
  }

  renderer.displayBuffer();
}

bool KeyboardEntryActivity::checkIdleSettleCleanup(const unsigned long now, const bool anyKeyDown) {
  // On X3 with the Turbo UI LUT (Fast UI Refresh only), Uc8253X3Driver::runMaintenance()
  // already runs a non-flashing _half settle pass automatically after idle: skip flashing HALF_REFRESH here.
  if (efficientui::fastUiLutEnabled()) {
    fastRefreshStreak = 0;
    return false;
  }
  const uint8_t streakThreshold =
      efficientui::enabled() ? static_cast<uint8_t>(ANTI_GHOST_STREAK * 2) : ANTI_GHOST_STREAK;
  if (anyKeyDown || fastRefreshStreak < streakThreshold) return false;
  if (activeKeyboardStyle == CrossPointSettings::KEYBOARD_HUFFMAN && huffDepth > 0) return false;
  if (now - lastKeyActivityMs < ANTI_GHOST_IDLE_MS) return false;
  fastRefreshStreak = 0;
  cleanRefreshPending.store(true, std::memory_order_release);
  requestUpdate();
  return true;
}

void KeyboardEntryActivity::handleHuffmanFrontPress(const int fIdx) {
  const hl::AlphaLayout& alpha = hl::alphaLayoutFor(layoutId);
  uint8_t refreshWeight = 1;

  auto commitUtf8 = [&](const char* tok) {
    if (!tok || !*tok) return;
    if (huffLayer == 0 && alpha.hasCase && huffShiftMode > 0) {
      char upperBuf[8];
      insertUtf8(hl::uppercaseUtf8(tok, upperBuf));
      if (huffShiftMode == 1) {
        huffShiftMode = 0;
        refreshWeight = 3;
      }
      return;
    }
    insertUtf8(tok);
  };

  auto applyLeaf = [&](const char* rawTok) -> bool {
    const char* tok = (huffLayer == 0) ? hl::resolveLeafToken(alpha, rawTok, showLangKey) : rawTok;
    if (!tok) return false;
    if (hl::isActionToken(tok)) {
      switch (tok[0]) {
        case hl::ACT_SHIFT:
          if (alpha.hasCase) {
            huffShiftMode = static_cast<uint8_t>((huffShiftMode + 1) % 3);
            refreshWeight = 3;
          }
          return false;
        case hl::ACT_NUM:
          huffLayer = 1;
          refreshWeight = 6;
          return false;
        case hl::ACT_SYM:
          huffLayer = 2;
          refreshWeight = 6;
          return false;
        case hl::ACT_ABC:
          huffLayer = 0;
          refreshWeight = 6;
          return false;
        case hl::ACT_LANG: {
          const fui::KeyboardLayoutId nextId = keyboard_layouts::next(layoutId);
          if (nextId != layoutId) {
            layoutId = nextId;
            huffShiftMode = 0;
            refreshWeight = 6;
          }
          return false;
        }
        case hl::ACT_OK:
          onComplete(text);
          return true;
        case hl::ACT_URL0:
          insertUtf8("https://");
          return false;
        case hl::ACT_URL1:
          insertUtf8("http://");
          return false;
        case hl::ACT_URL2:
          insertUtf8(".com");
          return false;
        case hl::ACT_URL3:
          insertUtf8(".org");
          return false;
        default:
          return false;
      }
    }
    commitUtf8(tok);
    return false;
  };

  bool finished = false;
  if (huffLayer == 1) {
    // Pure 2-tap 123 layer
    if (huffDepth == 0) {
      huffPath[0] = static_cast<uint8_t>(fIdx);
      huffDepth = 1;
    } else {
      const char* tok = hl::NUM_GRID[huffPath[0]][fIdx];
      huffDepth = 0;
      finished = applyLeaf(tok);
    }
  } else {
    // 2-to-3 tap tree (multilanguage alpha or #+=)
    const hl::Column* cols = (huffLayer == 0) ? alpha.cols : hl::SYM_COLS;
    const hl::SubBranch* subs = (huffLayer == 0) ? alpha.subs : hl::SYM_SUBS;
    if (huffDepth == 0) {
      huffPath[0] = static_cast<uint8_t>(fIdx);
      huffDepth = 1;
    } else if (huffDepth == 1) {
      const hl::Column& br = cols[huffPath[0]];
      if (br.leaf[fIdx] != nullptr) {
        huffDepth = 0;
        finished = applyLeaf(br.leaf[fIdx]);
      } else {
        huffPath[1] = static_cast<uint8_t>(fIdx);
        huffDepth = 2;
      }
    } else {
      int8_t sub = cols[huffPath[0]].subIdx[huffPath[1]];
      if (huffLayer == 2 && sub == 2 && inputType == InputType::Url) sub = 3;
      huffDepth = 0;
      if (sub >= 0) {
        finished = applyLeaf(subs[sub].leaves[fIdx]);
      }
    }
  }

  if (!finished) {
    lastKeyActivityMs = millis();
    if (!cleanRefreshPending.load(std::memory_order_relaxed)) {
      fastRefreshStreak = saturatingAddU8(fastRefreshStreak, refreshWeight);
    }
    requestUpdate();
  }
}

void KeyboardEntryActivity::loopHuffman() {
  const unsigned long now = millis();
  const auto frontBtns = MappedInputManager::frontButtonsInPhysicalOrder();
  const bool sideUp = gpio.isPressed(HalGPIO::BTN_UP);
  const bool sideDown = gpio.isPressed(HalGPIO::BTN_DOWN);

  // Left Edge (L): press = Undo step / Backspace; hold = Clear All
  if (gpio.wasPressed(HalGPIO::BTN_UP)) {
    huffLHeld = true;
    huffLLongHandled = false;
    huffLDownMs = now;
    if (huffDepth > 0) {
      --huffDepth;
    } else {
      backspaceUtf8();
    }
    lastKeyActivityMs = now;
    fastRefreshStreak = saturatingAddU8(fastRefreshStreak, 1);
    requestUpdate();
  }
  if (huffLHeld && !huffLLongHandled) {
    if (!sideUp) {
      huffLHeld = false;
    } else if (now - huffLDownMs >= ALT_MODE_HOLD_MS) {
      huffLLongHandled = true;
      huffLHeld = false;
      {
        RenderLock lock(*this);
        text.clear();
        cursorPos = 0;
        huffDepth = 0;
      }
      fastRefreshStreak = 0;
      cleanRefreshPending.store(true, std::memory_order_release);
      requestUpdate();
      return;
    }
  }

  // Right Edge (R): press = Space (or '.' for URLs); hold = Submit (OK), cleanly removing the press char
  if (gpio.wasPressed(HalGPIO::BTN_DOWN)) {
    huffRHeld = true;
    huffRLongHandled = false;
    huffRDownMs = now;
    huffDepth = 0;
    const size_t beforeLen = text.length();
    insertUtf8(inputType == InputType::Url ? "." : " ");
    huffRInsertedChar = (text.length() > beforeLen);
    lastKeyActivityMs = now;
    fastRefreshStreak = saturatingAddU8(fastRefreshStreak, 1);
    requestUpdate();
  }
  if (huffRHeld && !huffRLongHandled) {
    if (!sideDown) {
      huffRHeld = false;
      huffRInsertedChar = false;
    } else if (now - huffRDownMs >= ALT_MODE_SUBMIT_HOLD_MS) {
      huffRLongHandled = true;
      huffRHeld = false;
      if (huffRInsertedChar) {
        backspaceUtf8();
        huffRInsertedChar = false;
      }
      onComplete(text);
      return;
    }
  }

  // Front buttons F1..F4: navigate the 4-ary prefix tree immediately on press
  for (int i = 0; i < 4; ++i) {
    if (gpio.wasPressed(frontBtns[i])) {
      if (i == 0) {
        huffF1Held = true;
        huffF1LongHandled = false;
        huffF1DownMs = now;
      } else if (i == 3 && inputType == InputType::Password) {
        huffF4Held = true;
        huffF4LongHandled = false;
        huffF4InsertedChar = false;
        huffF4PrevDepth = huffDepth;
        huffF4PrevLayer = huffLayer;
        huffF4DownMs = now;
      }
      const size_t beforeLen = text.length();
      handleHuffmanFrontPress(i);
      if (i == 3 && huffF4Held) {
        huffF4InsertedChar = (text.length() > beforeLen);
      }
      return;
    }
  }

  // Hold F1 (alone) -> Cancel cleanly
  if (huffF1Held && !huffF1LongHandled) {
    if (!gpio.isPressed(frontBtns[0]) || sideUp || sideDown) {
      huffF1Held = false;
    } else if (now - huffF1DownMs >= ALT_MODE_HOLD_MS) {
      huffF1LongHandled = true;
      huffF1Held = false;
      mappedInput.suppressNextBackRelease();
      onCancel();
      return;
    }
  }

  // Hold F4 (alone, Password mode) -> Toggle password visibility, undoing the press step cleanly
  if (huffF4Held && !huffF4LongHandled) {
    if (!gpio.isPressed(frontBtns[3]) || sideUp || sideDown) {
      huffF4Held = false;
      huffF4InsertedChar = false;
    } else if (now - huffF4DownMs >= ALT_MODE_HOLD_MS) {
      huffF4LongHandled = true;
      huffF4Held = false;
      if (huffF4InsertedChar) {
        backspaceUtf8();
        huffF4InsertedChar = false;
      }
      huffDepth = huffF4PrevDepth;
      huffLayer = huffF4PrevLayer;
      passwordVisible = !passwordVisible;
      fastRefreshStreak = 0;
      cleanRefreshPending.store(true, std::memory_order_release);
      requestUpdate();
      return;
    }
  }

  const bool anyDown = sideUp || sideDown || gpio.isPressed(frontBtns[0]) || gpio.isPressed(frontBtns[1]) ||
                       gpio.isPressed(frontBtns[2]) || gpio.isPressed(frontBtns[3]);
  checkIdleSettleCleanup(now, anyDown);
}

void KeyboardEntryActivity::renderHuffman(const int underlineBottom) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect content = UITheme::getContentArea(renderer);
  const int screenH = renderer.getScreenHeight();
  const bool edgeSides = gpio.hasEdgeSideButtons();
  const int bodyBottom = screenH - metrics.buttonHintsHeight - 10;

  int colX[4];
  int colW = 98;
  computeHuffCols(content, colX, colW);

  // E-ink optimized multilanguage horizontal Huffman layout:
  // 1) Compact static 4-group reference map on top — all characters are written horizontally
  //    left-to-right and NEVER move or redraw while typing (only a thin 5px bottom bar marks the
  //    selected group).
  // 2) Single 74px live 4-key action row directly above physical buttons 1..4 — ONLY this compact
  //    row updates its 4 horizontal choices on each tap (~0.2-0.35% of screen pixels!), so all 3
  //    taps stay 100% left-to-right with zero mental rotation and zero full-screen flashes.
  // Total height (148 + 14 + 74 = 236px) sits cleanly below X4's stacked side-button rail (y=505).
  constexpr int kBarH = 74;
  constexpr int kGap = 14;
  constexpr int kMapH = 148;
  const int barY = bodyBottom - kBarH;
  const int mapY = barY - kGap - kMapH;
  const int statusLh = renderer.getLineHeight(UI_10_FONT_ID);
  const int statusY = mapY - statusLh - 8;
  const int tipsLh = renderer.getLineHeight(SMALL_FONT_ID);
  const int tipY = statusY - tipsLh - 4;

  const hl::AlphaLayout& alpha = hl::alphaLayoutFor(layoutId);
  const hl::AlphaLayout& nextAlpha = hl::alphaLayoutFor(keyboard_layouts::next(layoutId));
  const char* langSwitchTag = nextAlpha.isoTag;
  const char* abcReturnTag = alpha.isLatin ? "ABC" : alpha.isoTag;
  const uint8_t shiftForDisplay = (huffLayer == 0 && alpha.hasCase) ? huffShiftMode : 0;

  // Static shortcut tip line (shifted clear of X4's right side-button rail when needed).
  if (underlineBottom + 4 <= tipY) {
    const char* tip = nullptr;
    if (inputType == InputType::Password) {
      tip = edgeSides ? "Hold R: OK | 1: Cancel | L: Clear | 4: Show"
                      : "Hold Dn: OK | 1: Cancel | Up: Clear | 4: Show";
    } else {
      tip = edgeSides ? "Hold R: OK  |  Hold 1: Cancel  |  Hold L: Clear"
                      : "Hold Dn: OK  |  Hold 1: Cancel  |  Hold Up: Clear";
    }
    const int availW = edgeSides ? renderer.getScreenWidth()
                                 : (renderer.getScreenWidth() - metrics.sideButtonHintsWidth - 8);
    const int tipW = renderer.getTextWidth(SMALL_FONT_ID, tip);
    renderer.drawText(SMALL_FONT_ID, std::max(4, (availW - tipW) / 2), tipY, tip, true);
  }

  // Static layer status line (only changes on layer, language, or shift toggle).
  if (underlineBottom + 2 <= statusY) {
    char layerTag[20];
    if (huffLayer == 0) {
      if (alpha.hasCase && huffShiftMode == 2) {
        std::snprintf(layerTag, sizeof(layerTag), "%s CAPS", alpha.isoTag);
      } else if (alpha.hasCase && huffShiftMode == 1) {
        std::snprintf(layerTag, sizeof(layerTag), "%s SHIFT", alpha.isoTag);
      } else {
        std::snprintf(layerTag, sizeof(layerTag), "%s", alpha.isoTag);
      }
    } else {
      std::snprintf(layerTag, sizeof(layerTag), "%s", huffLayer == 1 ? "123" : "#+=");
    }
    char statusBuf[48];
    std::snprintf(statusBuf, sizeof(statusBuf), "%s  [%s]", tr(STR_KB_STYLE_HUFFMAN), layerTag);
    renderer.drawText(UI_10_FONT_ID, colX[0], statusY, statusBuf, true, EpdFontFamily::BOLD);
  }

  const hl::Column* cols = (huffLayer == 0) ? alpha.cols : hl::SYM_COLS;
  const hl::SubBranch* subs = (huffLayer == 0) ? alpha.subs : hl::SYM_SUBS;

  // Helper to check if a sub-branch contains multi-codepoint labels (cmd / url).
  auto subHasMultiChar = [&](const hl::SubBranch& sb) -> bool {
    char sc[10];
    for (int k = 0; k < 4; ++k) {
      const char* tok = (huffLayer == 0) ? hl::resolveLeafToken(alpha, sb.leaves[k], showLangKey) : sb.leaves[k];
      const char* lbl = hl::leafDisplayLabel(tok, shiftForDisplay, langSwitchTag, sc);
      if (utf8CodePointCount(lbl) > 1) return true;
    }
    return false;
  };

  // 1) Static 4-group Reference Map (text stays pixel-identical across Depth 0, 1, and 2).
  for (int c = 0; c < 4; ++c) {
    const int x = colX[c];
    const bool groupActive = (huffDepth >= 1 && huffPath[0] == c);
    efficientui::drawStaticCard(renderer, x, mapY, colW, kMapH, 8, 1);

    char lineBuf[48];
    char s0[10], s1[10], s2[10];

    if (huffLayer == 1) {
      if (c < 3) {
        formatHuffQuadRow(lineBuf, sizeof(lineBuf), alpha, hl::NUM_GRID[c], 0, false, abcReturnTag);
        drawFittedCenteredText(renderer, UI_12_FONT_ID, UI_10_FONT_ID, x, mapY + 26, colW, 96, lineBuf);
      } else {
        formatHuffPairRow(lineBuf, sizeof(lineBuf), alpha, hl::NUM_GRID[c][0], hl::NUM_GRID[c][1], 0, false,
                          abcReturnTag);
        drawFittedCenteredText(renderer, UI_12_FONT_ID, UI_10_FONT_ID, x, mapY + 18, colW, 40, lineBuf);
        renderer.drawLine(x + 12, mapY + 66, x + colW - 12, mapY + 66, 1, true);
        formatHuffPairRow(lineBuf, sizeof(lineBuf), alpha, hl::NUM_GRID[c][2], hl::NUM_GRID[c][3], 0, false,
                          abcReturnTag);
        drawFittedCenteredText(renderer, UI_10_FONT_ID, SMALL_FONT_ID, x, mapY + 80, colW, 44, lineBuf);
      }
    } else {
      const hl::Column& br = cols[c];
      int leafCount = 0;
      while (leafCount < 4 && br.leaf[leafCount] != nullptr) ++leafCount;
      const char* tagForLeaf = (huffLayer == 0) ? langSwitchTag : abcReturnTag;

      if (leafCount == 4) {
        // 4 direct leaves (e.g. #+= Col 4: ~ \ / 123 ABC).
        formatHuffPairRow(lineBuf, sizeof(lineBuf), alpha, br.leaf[0], br.leaf[1], 0, false, tagForLeaf);
        drawFittedCenteredText(renderer, UI_12_FONT_ID, UI_10_FONT_ID, x, mapY + 18, colW, 40, lineBuf);
        renderer.drawLine(x + 12, mapY + 66, x + colW - 12, mapY + 66, 1, true);
        formatHuffPairRow(lineBuf, sizeof(lineBuf), alpha, br.leaf[2], br.leaf[3], 0, false, tagForLeaf);
        drawFittedCenteredText(renderer, UI_10_FONT_ID, SMALL_FONT_ID, x, mapY + 80, colW, 44, lineBuf);
      } else if (leafCount == 3) {
        // 3 two-tap leaves on top, 1 four-item sub-branch below (EN Cols 0-2, DE Col 0, HE Cols 0-1, #+= Cols 0-2).
        std::snprintf(lineBuf, sizeof(lineBuf), "%s  %s  %s",
                      hl::leafDisplayLabel(br.leaf[0], shiftForDisplay, tagForLeaf, s0),
                      hl::leafDisplayLabel(br.leaf[1], shiftForDisplay, tagForLeaf, s1),
                      hl::leafDisplayLabel(br.leaf[2], shiftForDisplay, tagForLeaf, s2));
        drawFittedCenteredText(renderer, UI_12_FONT_ID, UI_10_FONT_ID, x, mapY + 16, colW, 38, lineBuf);
        renderer.drawLine(x + 12, mapY + 62, x + colW - 12, mapY + 62, 1, true);

        int8_t sub = br.subIdx[3];
        if (huffLayer == 2 && sub == 2 && inputType == InputType::Url) sub = 3;
        if (sub >= 0) {
          if (huffLayer == 2 && sub == 3) {
            formatHuffPairRow(lineBuf, sizeof(lineBuf), alpha, subs[sub].leaves[0], subs[sub].leaves[1], 0, false,
                              tagForLeaf);
            drawFittedCenteredText(renderer, SMALL_FONT_ID, SMALL_FONT_ID, x, mapY + 74, colW, 28, lineBuf,
                                   EpdFontFamily::REGULAR);
            formatHuffPairRow(lineBuf, sizeof(lineBuf), alpha, subs[sub].leaves[2], subs[sub].leaves[3], 0, false,
                              tagForLeaf);
            drawFittedCenteredText(renderer, SMALL_FONT_ID, SMALL_FONT_ID, x, mapY + 104, colW, 28, lineBuf,
                                   EpdFontFamily::REGULAR);
          } else {
            formatHuffQuadRow(lineBuf, sizeof(lineBuf), alpha, subs[sub].leaves, shiftForDisplay,
                              huffLayer == 0 && showLangKey, tagForLeaf);
            drawFittedCenteredText(renderer, UI_10_FONT_ID, SMALL_FONT_ID, x, mapY + 76, colW, 48, lineBuf);
          }
        }
      } else if (leafCount == 2) {
        // 2 two-tap leaves on top + 2 four-item sub-branches below (EN Col 3, FR/DE/ES/RU/UK/BE/HE/AR/KK).
        formatHuffPairRow(lineBuf, sizeof(lineBuf), alpha, br.leaf[0], br.leaf[1], shiftForDisplay,
                          huffLayer == 0 && showLangKey, tagForLeaf);
        drawFittedCenteredText(renderer, UI_12_FONT_ID, UI_10_FONT_ID, x, mapY + 8, colW, 34, lineBuf);
        renderer.drawLine(x + 12, mapY + 46, x + colW - 12, mapY + 46, 1, true);

        const int8_t subA = br.subIdx[2];
        const int8_t subB = br.subIdx[3];
        if (subA >= 0) {
          formatHuffQuadRow(lineBuf, sizeof(lineBuf), alpha, subs[subA].leaves, shiftForDisplay,
                            huffLayer == 0 && showLangKey, tagForLeaf);
          drawFittedCenteredText(renderer, UI_10_FONT_ID, SMALL_FONT_ID, x, mapY + 52, colW, 32, lineBuf);
        }
        if (subB >= 0) {
          if (subHasMultiChar(subs[subB])) {
            const char* const* cmdLeaves = subs[subB].leaves;
            formatHuffPairRow(lineBuf, sizeof(lineBuf), alpha, cmdLeaves[0], cmdLeaves[1], shiftForDisplay,
                              huffLayer == 0 && showLangKey, tagForLeaf);
            drawFittedCenteredText(renderer, SMALL_FONT_ID, SMALL_FONT_ID, x, mapY + 88, colW, 22, lineBuf,
                                   EpdFontFamily::REGULAR);
            formatHuffPairRow(lineBuf, sizeof(lineBuf), alpha, cmdLeaves[2], cmdLeaves[3], shiftForDisplay,
                              huffLayer == 0 && showLangKey, tagForLeaf);
            drawFittedCenteredText(renderer, SMALL_FONT_ID, SMALL_FONT_ID, x, mapY + 112, colW, 22, lineBuf,
                                   EpdFontFamily::REGULAR);
          } else {
            formatHuffQuadRow(lineBuf, sizeof(lineBuf), alpha, subs[subB].leaves, shiftForDisplay,
                              huffLayer == 0 && showLangKey, tagForLeaf);
            drawFittedCenteredText(renderer, UI_10_FONT_ID, SMALL_FONT_ID, x, mapY + 92, colW, 34, lineBuf);
          }
        }
      } else if (leafCount == 1) {
        // 1 two-tap leaf on top + 3 four-item sub-branches below (Kazakh 42-letter cols 0-1).
        const char* topLbl = hl::leafDisplayLabel(br.leaf[0], shiftForDisplay, tagForLeaf, s0);
        drawFittedCenteredText(renderer, UI_12_FONT_ID, UI_10_FONT_ID, x, mapY + 6, colW, 30, topLbl);
        renderer.drawLine(x + 12, mapY + 40, x + colW - 12, mapY + 40, 1, true);
        for (int row = 0; row < 3; ++row) {
          const int8_t sub = br.subIdx[row + 1];
          if (sub >= 0) {
            formatHuffQuadRow(lineBuf, sizeof(lineBuf), alpha, subs[sub].leaves, shiftForDisplay,
                              huffLayer == 0 && showLangKey, tagForLeaf);
            drawFittedCenteredText(renderer, UI_10_FONT_ID, SMALL_FONT_ID, x, mapY + 46 + row * 30, colW, 28, lineBuf);
          }
        }
      }
    }

    // Minimal active-group marker: 5px solid accent bar along the bottom edge facing the live row.
    if (groupActive) {
      renderer.fillRect(x + 6, mapY + kMapH - 6, colW - 12, 5, true);
    }
  }

  // 2) Live 4-Key Horizontal Action Row directly above physical buttons 1..4.
  //    Borders remain fixed; only the 4 centered labels inside change across taps.
  const int barBorderW = (huffDepth > 0) ? 2 : 1;
  char scratch[24];
  for (int i = 0; i < 4; ++i) {
    const int x = colX[i];
    efficientui::drawStaticCard(renderer, x, barY, colW, kBarH, 8, barBorderW);

    if (huffDepth == 0) {
      drawUpChevron(renderer, x + colW / 2, barY + kBarH / 2);
      continue;
    }

    const char* lbl = nullptr;
    if (huffLayer == 1) {
      lbl = hl::leafDisplayLabel(hl::NUM_GRID[huffPath[0]][i], 0, abcReturnTag, scratch);
    } else if (huffDepth == 1) {
      const hl::Column& br = cols[huffPath[0]];
      const char* tagForLeaf = (huffLayer == 0) ? langSwitchTag : abcReturnTag;
      if (br.leaf[i] != nullptr) {
        const char* tok = (huffLayer == 0) ? hl::resolveLeafToken(alpha, br.leaf[i], showLangKey) : br.leaf[i];
        lbl = hl::leafDisplayLabel(tok, shiftForDisplay, tagForLeaf, scratch);
      } else {
        int8_t sub = br.subIdx[i];
        if (huffLayer == 2 && sub == 2 && inputType == InputType::Url) sub = 3;
        if (sub >= 0) {
          if (huffLayer == 0 && shiftForDisplay > 0 && !subHasMultiChar(subs[sub])) {
            // Show shifted sub-branch preview in uppercase when Shift/CAPS is active.
            char u0[8], u1[8], u2[8], u3[8];
            std::snprintf(scratch, sizeof(scratch), "%s%s%s%s", hl::uppercaseUtf8(subs[sub].leaves[0], u0),
                          hl::uppercaseUtf8(subs[sub].leaves[1], u1), hl::uppercaseUtf8(subs[sub].leaves[2], u2),
                          hl::uppercaseUtf8(subs[sub].leaves[3], u3));
            lbl = scratch;
          } else {
            lbl = subs[sub].shortLabel;
          }
        }
      }
    } else {
      int8_t sub = cols[huffPath[0]].subIdx[huffPath[1]];
      if (huffLayer == 2 && sub == 2 && inputType == InputType::Url) sub = 3;
      if (sub >= 0) {
        const char* rawTok = subs[sub].leaves[i];
        const char* tok = (huffLayer == 0) ? hl::resolveLeafToken(alpha, rawTok, showLangKey) : rawTok;
        const char* tagForLeaf = (huffLayer == 0) ? langSwitchTag : abcReturnTag;
        lbl = hl::leafDisplayLabel(tok, shiftForDisplay, tagForLeaf, scratch);
      }
    }

    if (lbl) {
      const size_t cpCount = utf8CodePointCount(lbl);
      const bool useBigFont = (cpCount <= 1) && !(huffLayer == 0 && alpha.needsUiFont);
      const int prefFont = useBigFont ? NOTOSANS_18_FONT_ID : (cpCount <= 4 ? UI_12_FONT_ID : UI_10_FONT_ID);
      const int fallFont = useBigFont ? UI_12_FONT_ID : (prefFont == UI_12_FONT_ID ? UI_10_FONT_ID : SMALL_FONT_ID);
      drawFittedCenteredText(renderer, prefFont, fallFont, x, barY, colW, kBarH, lbl);
    }
  }

  // Bottom hints stay 100% static (0 pixels flipped!) directly under the live 4-key action row.
  GUI.drawButtonHints(renderer, "1", "2", "3", "4");
  GUI.drawSideButtonHints(renderer, huffDepth > 0 ? tr(STR_KB_BACK_SHORT) : tr(STR_KB_DEL_SHORT),
                          inputType == InputType::Url ? "." : tr(STR_KB_SPACE_SHORT));

  const bool doClean = cleanRefreshPending.exchange(false, std::memory_order_acq_rel);
  renderer.displayBuffer(efficientui::uiRefreshMode(doClean));
}

void KeyboardEntryActivity::loopDpadQwerty() {
  const unsigned long now = millis();
  const auto frontBtns = MappedInputManager::frontButtonsInPhysicalOrder();
  const bool sideUp = gpio.isPressed(HalGPIO::BTN_UP);
  const bool sideDown = gpio.isPressed(HalGPIO::BTN_DOWN);

  auto stepNav = [&](const uint8_t btn) {
    if (btn == HalGPIO::BTN_UP) {
      moveSelectionRow(-1);
    } else if (btn == HalGPIO::BTN_DOWN) {
      moveSelectionRow(1);
    } else if (btn == frontBtns[2]) {
      moveSelectionCol(-1);
    } else if (btn == frontBtns[3]) {
      moveSelectionCol(1);
    }
    lastKeyActivityMs = now;
    fastRefreshStreak = saturatingAddU8(fastRefreshStreak, 1);
    requestUpdate();
  };

  // Directional keys fire immediately on press + smooth hold-repeat (L=Row Up, R=Row Down, F3=Left, F4=Right)
  const uint8_t navBtns[4] = {HalGPIO::BTN_UP, HalGPIO::BTN_DOWN, frontBtns[2], frontBtns[3]};
  for (const uint8_t btn : navBtns) {
    if (gpio.wasPressed(btn)) {
      dpadRepeatBtn = btn;
      dpadRepeatStartMs = now;
      dpadRepeatLastMs = now;
      stepNav(btn);
      return;
    }
  }
  if (dpadRepeatBtn != 0xFF) {
    if (!gpio.isPressed(dpadRepeatBtn)) {
      dpadRepeatBtn = 0xFF;
    } else if (now - dpadRepeatStartMs >= DPAD_REPEAT_START_MS &&
               now - dpadRepeatLastMs >= DPAD_REPEAT_INTERVAL_MS) {
      dpadRepeatLastMs = now;
      stepNav(dpadRepeatBtn);
      return;
    }
  }

  // F1: instant press = Backspace; hold (~750ms) = Cancel cleanly
  if (gpio.wasPressed(frontBtns[0])) {
    dpadF1Held = true;
    dpadF1LongHandled = false;
    dpadF1DownMs = now;
    if (backspaceUtf8()) {
      lastKeyActivityMs = now;
      fastRefreshStreak = saturatingAddU8(fastRefreshStreak, 1);
      requestUpdate();
    }
  }
  if (dpadF1Held && !dpadF1LongHandled) {
    if (!gpio.isPressed(frontBtns[0])) {
      dpadF1Held = false;
    } else if (now - dpadF1DownMs >= ALT_MODE_HOLD_MS) {
      dpadF1LongHandled = true;
      dpadF1Held = false;
      mappedInput.suppressNextBackRelease();
      onCancel();
      return;
    }
  }

  // F2: instant press = OK / activate selected key (cross-pin L+F2 toggles password visibility!)
  if (gpio.wasPressed(frontBtns[1])) {
    if (sideUp && inputType == InputType::Password) {
      passwordVisible = !passwordVisible;
      dpadRepeatBtn = 0xFF;
      fastRefreshStreak = 0;
      cleanRefreshPending.store(true, std::memory_order_release);
      requestUpdate();
      return;
    }
    dpadF2Held = true;
    dpadF2LongHandled = false;
    dpadF2InsertedNormal = false;
    dpadF2DownMs = now;
    const fui::KeyboardKey* key = selectedKey();
    if (key) {
      const bool isLayerKey = (key->value == fui::QWERTY_KEY_SHIFT || key->value == fui::QWERTY_KEY_MODE ||
                               key->value == fui::QWERTY_KEY_LANG || key->value == URL_PANEL_KEY);
      const size_t beforeLen = text.length();
      if (activateValue(key->value, false)) {
        dpadF2InsertedNormal = (text.length() > beforeLen);
        lastKeyActivityMs = now;
        fastRefreshStreak = saturatingAddU8(fastRefreshStreak, isLayerKey ? 4 : 1);
        requestUpdate();
      }
      return;
    }
  }

  // Hold F2: on Del -> Clear All; on letter/digit -> swap just-typed normal char for Alt/Uppercase!
  if (dpadF2Held && !dpadF2LongHandled) {
    if (!gpio.isPressed(frontBtns[1])) {
      dpadF2Held = false;
      dpadF2InsertedNormal = false;
    } else if (now - dpadF2DownMs >= LONG_PRESS_MS) {
      dpadF2LongHandled = true;
      dpadF2Held = false;
      const fui::KeyboardKey* key = selectedKey();
      if (key && key->value == fui::QWERTY_KEY_BACKSPACE) {
        {
          RenderLock lock(*this);
          text.clear();
          cursorPos = 0;
        }
        fastRefreshStreak = 0;
        cleanRefreshPending.store(true, std::memory_order_release);
        requestUpdate();
        return;
      }
      if (key) {
        const char* alt = fui::keyboardAltOutputFor(currentLayout(), key->value);
        if (alt) {
          if (dpadF2InsertedNormal) backspaceUtf8();
          insertUtf8(alt);
          dpadF2InsertedNormal = false;
          lastKeyActivityMs = now;
          fastRefreshStreak = saturatingAddU8(fastRefreshStreak, 1);
          requestUpdate();
          return;
        }
      }
    }
  }

  const bool anyDown = sideUp || sideDown || gpio.isPressed(frontBtns[0]) || gpio.isPressed(frontBtns[1]) ||
                       gpio.isPressed(frontBtns[2]) || gpio.isPressed(frontBtns[3]);
  checkIdleSettleCleanup(now, anyDown);
}

void KeyboardEntryActivity::onComplete(std::string text) {
  setResult(KeyboardResult{std::move(text)});
  finish();
}

void KeyboardEntryActivity::onCancel() {
  ActivityResult result;
  result.isCancelled = true;
  setResult(std::move(result));
  finish();
}
