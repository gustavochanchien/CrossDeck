#pragma once
#include <FreeInkUIGfxRenderer.h>
#include <GfxRenderer.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <utility>

#include "activities/Activity.h"
#include "util/ButtonNavigator.h"

enum class InputType { Text, Password, Url };

// Text entry on the FreeInkUI keyboard component: the SDK layout tables and
// keyboard() do the key rendering and hit-rect registration, InteractionBuffer
// routes taps/long-presses, and this activity owns the text field, cursor
// editing, and the URL snippet layouts.
class KeyboardEntryActivity : public Activity {
 public:
  explicit KeyboardEntryActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                 std::string title = "Enter Text", std::string initialText = "",
                                 const size_t maxLength = 0, InputType inputType = InputType::Text)
      : Activity("KeyboardEntry", renderer, mappedInput),
        title(std::move(title)),
        text(std::move(initialText)),
        maxLength(maxLength),
        inputType(inputType) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return true; }

 private:
  std::string title;
  std::string text;
  size_t maxLength;
  InputType inputType;
  bool passwordVisible = false;

  ButtonNavigator buttonNavigator;

  // Keyboard layers. The letter/symbol layers come from the SDK's builtin
  // layouts (with the always-visible number row); the URL layers are
  // app-defined tables in the .cpp.
  freeink::ui::KeyboardLayoutId layoutId = freeink::ui::KeyboardLayoutId::QwertyEn;
  // Asks the SDK for a layout variant with the language key. Only the Latin
  // layouts honour it; the Cyrillic, Hebrew and Arabic tables carry the key
  // either way.
  // Resolved once in onEnter(): the set cannot change while a keyboard is on
  // screen, and currentLayout() runs on every loop pass.
  bool showLangKey = false;
  bool shifted = false;
  bool symbols = false;
  bool urlPanel = false;  // URL snippet panel replaces the letter layer

  // Key hit rects registered by the keyboard component during render(); loop()
  // routes touch snapshots against them. The 5-row EN layout registers 41 keys,
  // Cyrillic's wider rows (12/11/11 against 10/9/9) exactly 48, so 56 restores
  // the headroom. Two generations of 16-byte entries: 256 bytes for the eight
  // extra slots, no heap.
  freeink::ui::InteractionBuffer<56> interactions;

  // GPIO selection over the current layout grid (row/col in layout terms;
  // the bottom action row is just the last row).
  int selRow = 0;
  int selCol = 0;

  bool confirmHeld = false;
  bool confirmLongHandled = false;

  bool cursorMode = false;
  bool togglePos = false;
  size_t cursorPos = 0;  // byte offset into text (always on a code point boundary)
  bool upHeld = false;
  bool upLongHandled = false;
  bool downHeld = false;
  bool downLongHandled = false;
  bool rightHeld = false;
  bool rightLongHandled = false;
  size_t savedCursorPos = 0;
  size_t rightStartCursorPos = 0;

  // Tap/hold routing (threshold long-press, release swallow, slide re-arm)
  // lives in the SDK; loop() feeds it the level-triggered touch state.
  freeink::ui::TouchHoldRouter touchRouter;

  // loop() runs on the main task while render() rebuilds the interaction
  // table on the render task; render() opts `interactions` into the SDK's
  // double-buffered publish cycle (beginPublishCycle()/publish()) so
  // TouchHoldRouter's routePublished()-based reads in loop() always see a
  // complete, previously-published table, never one mid-rebuild — no taps
  // dropped for that reason anymore. interactionsReady itself gates only
  // before the very first publish (nothing registered yet). Do not clear it
  // for later renders: the point of retaining the published generation is
  // that loop() can keep routing a release while the next frame is built.
  // atomic (not volatile) so the flag also orders the first table publication
  // on dual-core targets.
  std::atomic<bool> interactionsReady{false};

  int delPressCount = 0;
  bool hintVisible = false;
  unsigned long hintShowTime = 0;

  // 4-Key Huffman & D-Pad QWERTY mode state (non-touch boards, via SETTINGS.keyboardStyle)
  uint8_t activeKeyboardStyle = 0;
  uint8_t huffLayer = 0;  // 0 = ABC, 1 = 123, 2 = #+=
  uint8_t huffPath[2] = {};
  uint8_t huffDepth = 0;
  uint8_t huffShiftMode = 0;  // 0 = lower, 1 = 1-shot Shift, 2 = CAPS LOCK
  bool huffF1Held = false;
  bool huffF1LongHandled = false;
  unsigned long huffF1DownMs = 0;
  bool huffF4Held = false;
  bool huffF4LongHandled = false;
  bool huffF4InsertedChar = false;
  uint8_t huffF4PrevDepth = 0;
  uint8_t huffF4PrevLayer = 0;
  unsigned long huffF4DownMs = 0;
  bool huffLHeld = false;
  bool huffLLongHandled = false;
  unsigned long huffLDownMs = 0;
  bool huffRHeld = false;
  bool huffRLongHandled = false;
  bool huffRInsertedChar = false;
  unsigned long huffRDownMs = 0;

  // D-Pad QWERTY press-edge & hold-repeat state
  bool dpadF1Held = false;
  bool dpadF1LongHandled = false;
  unsigned long dpadF1DownMs = 0;
  bool dpadF2Held = false;
  bool dpadF2LongHandled = false;
  bool dpadF2InsertedNormal = false;
  unsigned long dpadF2DownMs = 0;
  uint8_t dpadRepeatBtn = 0xFF;
  unsigned long dpadRepeatStartMs = 0;
  unsigned long dpadRepeatLastMs = 0;

  // Anti-ghosting refresh scheduler for Huffman & D-Pad QWERTY
  std::atomic<bool> cleanRefreshPending{false};
  uint8_t fastRefreshStreak = 0;
  unsigned long lastKeyActivityMs = 0;

  void onComplete(std::string text);
  void onCancel();
  void loopHuffman();
  void handleHuffmanFrontPress(int fIdx);
  void renderHuffman(int underlineBottom);
  void loopDpadQwerty();
  bool checkIdleSettleCleanup(unsigned long now, bool anyKeyDown);
  bool cursorPositionFromPoint(int x, int y, size_t& position) const;
  std::string displayTextForCurrentState() const;
  // Advance of s[start, end) measured in place by temporarily null-terminating
  // at `end` — avoids a substr temporary per measurement.
  int measureRange(std::string& s, int start, int end) const;
  bool rangeIsRtl(std::string& s, int start, int end) const;
  // Largest line end in (start, s.length()] whose advance fits maxWidth.
  // Binary search over the monotonic prefix advance; always advances at least
  // one byte so an oversized glyph cannot stall the wrap loop.
  int lineBreakEnd(std::string& s, int start, int maxWidth) const;

  const freeink::ui::KeyboardLayout& currentLayout() const;
  const freeink::ui::KeyboardKey* selectedKey() const;
  int selectedLogicalIndex() const;
  void clampSelection();
  void moveSelectionRow(int delta);
  void moveSelectionCol(int delta);
  // Grid walk in reading order, for boards with no Left/Right keys.
  void moveSelectionLinear(int delta);
  bool syncSelectionToValue(int16_t value);
  // Handles one key activation (by stable key id). Returns true when the
  // screen needs a repaint; OK/cancel finish the activity instead.
  bool activateValue(int16_t value, bool longPress);
  bool clearAllOrAltOnSelected();

  void insertUtf8(const char* out);
  bool backspaceUtf8();
  static size_t utf8Prev(const std::string& s, size_t pos);
  static size_t utf8Next(const std::string& s, size_t pos);

  freeink::ui::Rect keyboardRect() const;

  static constexpr uint16_t LONG_PRESS_MS = 500;
  static constexpr uint16_t DEL_LONG_PRESS_MS = 1500;
  static constexpr uint16_t TOUCH_LONG_PRESS_MS = 350;
  static constexpr uint16_t TOUCH_DEL_LONG_PRESS_MS = 900;
  static constexpr uint16_t ALT_MODE_HOLD_MS = 750;
  static constexpr uint16_t ALT_MODE_SUBMIT_HOLD_MS = 650;
  static constexpr uint16_t DPAD_REPEAT_START_MS = 420;
  static constexpr uint16_t DPAD_REPEAT_INTERVAL_MS = 200;
  static constexpr uint8_t ANTI_GHOST_STREAK = 60;
  static constexpr uint16_t ANTI_GHOST_IDLE_MS = 3000;

  // App-specific key id: toggles the URL snippet panel (URL fields only).
  static constexpr int16_t URL_PANEL_KEY = -3;
};
