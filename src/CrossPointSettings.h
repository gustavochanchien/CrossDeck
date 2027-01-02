#pragma once

#include <ArduinoJson.h>
#include <BlePageTurner.h>
#include <BoardConfig.h>
#include <Epub/ReaderRenderSpec.h>
#include <PersistableStore.h>
#include <SdCardFontRegistry.h>
#include <VectorFontSupport.h>

#include <cstdint>

#include "util/HomeButtonInput.h"
#include "util/PowerButtonInput.h"
#include "util/ReaderDispatch.h"

class CrossPointSettings : public PersistableStore<CrossPointSettings> {
 private:
  // Private constructor for singleton
  CrossPointSettings() = default;

  friend class PersistableStore<CrossPointSettings>;

 public:
  enum SLEEP_SCREEN_MODE {
    DARK = 0,
    LIGHT = 1,
    CUSTOM = 2,
    COVER = 3,
    COVER_CUSTOM = 4,
    BLANK = 5,
    QUICK_RESUME = 6,
    TRANSPARENT_CUSTOM = 7,
    COVER_TRANSPARENT = 8,
    DASHBOARD_SLEEP = 9,
    SLEEP_SCREEN_MODE_COUNT
  };
  enum SLEEP_SCREEN_COVER_MODE { FIT = 0, CROP = 1, SLEEP_SCREEN_COVER_MODE_COUNT };
  enum SLEEP_SCREEN_COVER_FILTER {
    NO_FILTER = 0,
    BLACK_AND_WHITE = 1,
    INVERTED_BLACK_AND_WHITE = 2,
    SLEEP_SCREEN_COVER_FILTER_COUNT
  };
  enum STATUS_BAR_PROGRESS_BAR {
    BOOK_PROGRESS = 0,
    CHAPTER_PROGRESS = 1,
    HIDE_PROGRESS = 2,
    STATUS_BAR_PROGRESS_BAR_COUNT
  };
  enum STATUS_BAR_PROGRESS_BAR_THICKNESS {
    PROGRESS_BAR_THIN = 0,
    PROGRESS_BAR_NORMAL = 1,
    PROGRESS_BAR_THICK = 2,
    STATUS_BAR_PROGRESS_BAR_THICKNESS_COUNT
  };
  enum STATUS_BAR_TITLE { BOOK_TITLE = 0, CHAPTER_TITLE = 1, HIDE_TITLE = 2, STATUS_BAR_TITLE_COUNT };
  enum XTC_STATUS_BAR_MODE {
    XTC_STATUS_BAR_HIDE = 0,
    XTC_STATUS_BAR_BOTTOM = 1,
    XTC_STATUS_BAR_TOP = 2,
    XTC_STATUS_BAR_MODE_COUNT
  };

  enum STATUS_BAR_CLOCK_MODE {
    STATUS_BAR_CLOCK_HIDE = 0,
    STATUS_BAR_CLOCK_RIGHT = 1,
    STATUS_BAR_CLOCK_LEFT = 2,
    STATUS_BAR_CLOCK_MODE_COUNT
  };

  enum STATUS_BAR_BUTTON_HINTS : uint8_t {
    STATUS_BAR_HINTS_OFF = 0,
    STATUS_BAR_HINTS_INLINE = 1,   // Compact < ≡ ↩ > hints squeezed into the single-row status bar
    STATUS_BAR_HINTS_ALIGNED = 2,  // Slim bottom strip aligned directly over the 4 physical front buttons
    STATUS_BAR_BUTTON_HINTS_COUNT
  };

  enum STATUS_BAR_PRESET : uint8_t {
    STATUS_BAR_PRESET_STANDARD = 0,       // Battery + Chapter Title + Chapter Pages + Book % (guides off)
    STATUS_BAR_PRESET_BUTTON_GUIDES = 1,  // Battery + Chapter Title + Chapter Pages + Book % + Aligned Button Guides
    STATUS_BAR_PRESET_CLEAN = 2,          // Battery + Book % + Thin Book Progress Bar
    STATUS_BAR_PRESET_PROGRESS_ONLY = 3,  // Thin Book Progress Bar only
    STATUS_BAR_PRESET_HIDDEN = 4,         // Everything hidden
    STATUS_BAR_PRESET_CUSTOM = 5,         // Any custom combination of individual toggles
    STATUS_BAR_PRESET_COUNT
  };

  // Auto follows the timezone's baked DST rule; On/Off override it — the
  // escape hatch for a zone whose law changed before the firmware caught up.
  enum CLOCK_DST_MODE { CLOCK_DST_AUTO = 0, CLOCK_DST_ON = 1, CLOCK_DST_OFF = 2, CLOCK_DST_MODE_COUNT };

  enum ORIENTATION {
    PORTRAIT = 0,       // 480x800 logical coordinates (current default)
    LANDSCAPE_CW = 1,   // 800x480 logical coordinates, rotated 180° (swap top/bottom)
    INVERTED = 2,       // 480x800 logical coordinates, inverted
    LANDSCAPE_CCW = 3,  // 800x480 logical coordinates, native panel orientation
    ORIENTATION_COUNT
  };

  // Front button layout options (legacy)
  // Default: Back, Confirm, Left, Right
  // Swapped: Left, Right, Back, Confirm
  enum FRONT_BUTTON_LAYOUT {
    BACK_CONFIRM_LEFT_RIGHT = 0,
    LEFT_RIGHT_BACK_CONFIRM = 1,
    LEFT_BACK_CONFIRM_RIGHT = 2,
    BACK_CONFIRM_RIGHT_LEFT = 3,
    FRONT_BUTTON_LAYOUT_COUNT
  };

  // Front button hardware identifiers (for remapping)
  enum FRONT_BUTTON_HARDWARE {
    FRONT_HW_BACK = 0,
    FRONT_HW_CONFIRM = 1,
    FRONT_HW_LEFT = 2,
    FRONT_HW_RIGHT = 3,
    FRONT_BUTTON_HARDWARE_COUNT
  };

  // CrossDeck default bottom-4 layout (left to right): Left (0), Select (1), Back (2), Right (3).
  static constexpr uint8_t DEFAULT_FRONT_BTN_LEFT = FRONT_HW_BACK;
  static constexpr uint8_t DEFAULT_FRONT_BTN_CONFIRM = FRONT_HW_CONFIRM;
  static constexpr uint8_t DEFAULT_FRONT_BTN_BACK = FRONT_HW_LEFT;
  static constexpr uint8_t DEFAULT_FRONT_BTN_RIGHT = FRONT_HW_RIGHT;

  // Named front-button presets selectable in Settings -> Controls -> Front buttons.
  enum FRONT_BUTTON_PRESET : uint8_t {
    PRESET_LEFT_CONFIRM_BACK_RIGHT = 0,  // CrossDeck default: Left / Select / Back / Right
    PRESET_LEFT_BACK_CONFIRM_RIGHT = 1,  // Left / Back / Select / Right
    PRESET_BACK_CONFIRM_LEFT_RIGHT = 2,  // CrossPoint classic: Back / Select / Left / Right
    PRESET_LEFT_RIGHT_BACK_CONFIRM = 3,  // Left / Right / Back / Select
    PRESET_BACK_CONFIRM_RIGHT_LEFT = 4,  // Back / Select / Right / Left
    PRESET_CUSTOM = 5,                   // Any other custom permutation from Remap Front Buttons
    FRONT_BUTTON_PRESET_COUNT
  };

  // Menu navigation axis for side buttons (saved to SD card).
  // Auto uses Left/Right on opposite-edge boards (X3) and Up/Down on stacked-side boards (X4).
  enum MENU_NAV_AXIS : uint8_t {
    MENU_SIDE_AUTO = 0,
    MENU_SIDE_LEFT_RIGHT = 1,
    MENU_SIDE_UP_DOWN = 2,
    MENU_NAV_AXIS_COUNT
  };

  // Side button layout options
  // Default: Up = Previous, Down = Next. NEXT_NEXT / PREV_PREV assign both
  // buttons to the same direction for one-handed reading.
  enum SIDE_BUTTON_LAYOUT {
    PREV_NEXT = 0,
    NEXT_PREV = 1,
    SIDE_BUTTONS_DISABLED = 2,
    NEXT_NEXT = 3,
    PREV_PREV = 4,
    SIDE_BUTTON_LAYOUT_COUNT
  };

  // Font family options (built-in fonts only; SD card fonts use sdFontFamilyName)
  enum FONT_FAMILY { NOTOSANS = 0, FONT_FAMILY_COUNT };
  static constexpr uint8_t LEGACY_NOTOSERIF = 0;
  // Persisted IDs stay stable even though the built-in menu now starts at zero.
  static constexpr uint8_t STORED_NOTOSANS = 1;
  static constexpr uint8_t LEGACY_OPENDYSLEXIC = 2;
  static constexpr uint8_t BUILTIN_FONT_COUNT = FONT_FAMILY_COUNT;
  // Reader font size is a point size, not an enum slot — see fontPointSize.
  // Legacy 1.4-and-earlier files stored a 0..3 SMALL/MEDIUM/LARGE/EXTRA_LARGE
  // slot; fromJson() folds that range up (see LEGACY_FONT_SIZE_MAX).
  static constexpr uint8_t LEGACY_FONT_SIZE_MAX = 3;
  static constexpr uint8_t DEFAULT_FONT_POINT_SIZE = 14;
  // Line height as a percent of font size.
  enum LINE_COMPRESSION {
    LINE_SPACING_100 = 0,
    LINE_SPACING_110 = 1,
    LINE_SPACING_120 = 2,
    LINE_SPACING_130 = 3,
    LINE_SPACING_145 = 4,
    LINE_SPACING_160 = 5,
    LINE_SPACING_175 = 6,
    LINE_COMPRESSION_COUNT
  };
  enum PARAGRAPH_ALIGNMENT {
    JUSTIFIED = 0,
    LEFT_ALIGN = 1,
    CENTER_ALIGN = 2,
    RIGHT_ALIGN = 3,
    BOOK_STYLE = 4,
    PARAGRAPH_ALIGNMENT_COUNT
  };

  // Auto-sleep timeout options (in minutes)
  enum SLEEP_TIMEOUT {
    SLEEP_1_MIN = 0,
    SLEEP_5_MIN = 1,
    SLEEP_10_MIN = 2,
    SLEEP_15_MIN = 3,
    SLEEP_30_MIN = 4,
    SLEEP_TIMEOUT_COUNT
  };

  // E-ink refresh frequency (pages between full refreshes).
  enum REFRESH_FREQUENCY {
    REFRESH_1 = 0,
    REFRESH_5 = 1,
    REFRESH_10 = 2,
    REFRESH_15 = 3,
    REFRESH_30 = 4,
    REFRESH_NEVER = 5,
    REFRESH_FREQUENCY_COUNT
  };

  // Short power button press actions. Touch boards get PWR_CONFIRM in place of
  // CREATE_CLIPPING; touch boards without a home key also get the reader
  // shortcuts (see SettingsList.h). Persisted by index: append only.
  enum SHORT_PWRBTN {
    IGNORE = 0,
    SLEEP = 1,
    PAGE_TURN = 2,
    FORCE_REFRESH = 3,
    FOOTNOTES = 4,
    PWR_CONFIRM = 5,
    CREATE_CLIPPING = 6,
    PWR_BOOKMARK = 7,
    PWR_SYNC = 8,
    PWR_READER_MENU = 9,
    PWR_FRONTLIGHT = 10,
    PWR_BACK_HOME = 11,
    SHORT_PWRBTN_COUNT
  };

  // Long-press Confirm action while reading an EPUB. Persisted values are stable;
  // SettingsList maps them to the device-specific option list shown to the user.
  enum LONG_PRESS_MENU_FUNCTION {
    LP_MENU_KOSYNC = 0,
    LP_MENU_DISABLED = 1,
    LP_MENU_BOOKMARK = 2,
    LP_MENU_DICTIONARY = 3,
    LP_MENU_READER_MENU = 4,
    LP_MENU_CREATE_CLIPPING = 5,
    LP_MENU_FOOTNOTES = 6,
    LONG_PRESS_MENU_FUNCTION_COUNT
  };

  // Keyboard input style on button-driven boards.
  enum KEYBOARD_STYLE : uint8_t {
    KEYBOARD_STANDARD = 0,
    KEYBOARD_HUFFMAN = 1,
    KEYBOARD_DPAD_QWERTY = 2,
    KEYBOARD_STYLE_COUNT
  };

  // Hide battery percentage
  enum HIDE_BATTERY_PERCENTAGE { HIDE_NEVER = 0, HIDE_READER = 1, HIDE_ALWAYS = 2, HIDE_BATTERY_PERCENTAGE_COUNT };

  // Page turn button long press behavior
  enum LONG_PRESS_BUTTON_BEHAVIOR {
    OFF = 0,
    CHAPTER_SKIP = 1,
    ORIENTATION_CHANGE = 2,
    LONG_PRESS_BUTTON_BEHAVIOR_COUNT
  };

  // UI Theme (append-only for persisted enum compatibility)
  enum UI_THEME { CLASSIC = 0, LYRA = 1, LYRA_3_COVERS = 2, ROUNDEDRAFF = 3, COVER_GRID = 4, HUB = 5, UI_THEME_COUNT };

  // Personal Hub top-left header branding (across from battery %)
  enum HUB_TOP_BAR {
    HUB_TOP_BAR_FULL = 0,     // "CrossDeck v1.2"
    HUB_TOP_BAR_VERSION = 1,  // Small "v1.2" only
    HUB_TOP_BAR_OFF = 2,      // Nothing (battery % only)
    HUB_TOP_BAR_COUNT
  };

  // Image rendering in EPUB reader. IMAGES_DISPLAY_BW lays images out like
  // IMAGES_DISPLAY but draws them as a B/W dither, so image pages skip the
  // extra grayscale refresh.
  enum IMAGE_RENDERING {
    IMAGES_DISPLAY = 0,
    IMAGES_PLACEHOLDER = 1,
    IMAGES_SUPPRESS = 2,
    IMAGES_DISPLAY_BW = 3,
    IMAGE_RENDERING_COUNT
  };

  // How Select opens the reader menu: the classic full-screen list, or a toolbar
  // overlay (top/bottom bars with Contents / Text / More bottom-sheet panels)
  // painted over the page.
  enum READER_MENU_STYLE { READER_MENU_LIST = 0, READER_MENU_TOOLBAR = 1, READER_MENU_STYLE_COUNT };

  enum TILT_PAGE_TURN { TILT_OFF = 0, TILT_NORMAL = 1, TILT_NVERTED = 2, TILT_PAGE_TURN_COUNT };
  enum VIBRATION { VIBRATION_TOUCH = 0, VIBRATION_TOUCH_PAGE = 1, VIBRATION_OFF = 2 };
  uint8_t vibration = VIBRATION_OFF;
  enum HAPTIC_INTENSITY { HAPTIC_LOW = 0, HAPTIC_MEDIUM = 1, HAPTIC_HIGH = 2 };
  uint8_t hapticIntensity = HAPTIC_HIGH;

  enum TOUCH_READER_CONTROLS { TOUCH_READER_OFF = 0, TOUCH_READER_ON = 1, TOUCH_READER_CONTROLS_COUNT };

  enum TOUCH_WORD_SELECTION {
    TOUCH_WORD_OFF = 0,
    TOUCH_WORD_LONG_PRESS = 1,
    TOUCH_WORD_STANDARD = 2,
    TOUCH_WORD_SELECTION_COUNT
  };

  enum TOUCH_PALM_MARGIN {
    PALM_MARGIN_OFF = 0,
    PALM_MARGIN_NARROW = 1,  // 12 px
    PALM_MARGIN_WIDE = 2,    // 24 px
    TOUCH_PALM_MARGIN_COUNT
  };

  // Per-direction reader page-turn gestures. INVERTED_TAP is tap-only; either
  // direction set to it swaps both directions' shared tap zones (see
  // ReaderUtils::detectTouchPageTurn).
  enum PAGE_TURN_GESTURE {
    TAP_AND_SWIPE = 0,
    TAP_ONLY = 1,
    SWIPE_ONLY = 2,
    INVERTED_TAP = 3,
    PAGE_TURN_GESTURE_DISABLED = 4,
    PAGE_TURN_GESTURE_COUNT
  };

  // How the reader menu opens on touch boards. Persisted under the legacy
  // "tapForReaderMenu" key: 0/1 keep their old Off/Tap meaning.
  enum SHOW_READER_MENU { READER_MENU_OFF = 0, READER_MENU_TAP = 1, READER_MENU_SWIPE_UP = 2, SHOW_READER_MENU_COUNT };

  enum QUICK_RESUME_SLEEP_SCREEN {
    QUICK_RESUME_NEVER = 0,
    QUICK_RESUME_AFTER_TIMEOUT = 1,
    QUICK_RESUME_SLEEP_SCREEN_COUNT
  };

  // Sleep screen settings
  uint8_t sleepScreen = DARK;
  // Night mode: inverted output polarity, applied to every activity per
  // render by ActivityManager. The sleep screen opts out itself.
  uint8_t screenInverted = 0;
  // Sleep screen cover mode settings
  uint8_t sleepScreenCoverMode = FIT;
  // Sleep screen cover filter
  uint8_t sleepScreenCoverFilter = NO_FILTER;
  // Status bar settings
  uint8_t statusBarChapterPageCount = 1;
  uint8_t statusBarBookProgressPercentage = 1;
  uint8_t statusBarProgressBar = HIDE_PROGRESS;
  uint8_t statusBarProgressBarThickness = PROGRESS_BAR_NORMAL;
  uint8_t statusBarTitle = CHAPTER_TITLE;
  uint8_t statusBarBattery = 1;
  uint8_t statusBarButtonHints = STATUS_BAR_HINTS_ALIGNED;
  uint8_t xtcStatusBarMode = XTC_STATUS_BAR_HIDE;
  // Show physical button labels while reading manga / XTC pages (toggled in Neko-Lite or by holding Select).
  uint8_t mangaReadingLabels = 1;
  // Clock display in status bar (any board whose RTC probe succeeds)
  uint8_t statusBarClock = STATUS_BAR_CLOCK_HIDE;

  uint8_t statusBarPresetIndex(
      const bool hasButtonHints = !BoardConfig::hasTouch() && BoardConfig::hasHorizontalKeys()) const {
    const uint8_t effectiveHints =
        hasButtonHints ? statusBarButtonHints : static_cast<uint8_t>(STATUS_BAR_HINTS_OFF);
    if (statusBarChapterPageCount == 1 && statusBarBookProgressPercentage == 1 &&
        statusBarProgressBar == HIDE_PROGRESS && statusBarTitle == CHAPTER_TITLE && statusBarBattery == 1 &&
        effectiveHints == STATUS_BAR_HINTS_OFF) {
      return STATUS_BAR_PRESET_STANDARD;
    }
    if (hasButtonHints && statusBarChapterPageCount == 1 && statusBarBookProgressPercentage == 1 &&
        statusBarProgressBar == HIDE_PROGRESS && statusBarTitle == CHAPTER_TITLE && statusBarBattery == 1 &&
        effectiveHints == STATUS_BAR_HINTS_ALIGNED) {
      return STATUS_BAR_PRESET_BUTTON_GUIDES;
    }
    if (statusBarChapterPageCount == 0 && statusBarBookProgressPercentage == 1 &&
        statusBarProgressBar == BOOK_PROGRESS && statusBarProgressBarThickness == PROGRESS_BAR_THIN &&
        statusBarTitle == HIDE_TITLE && statusBarBattery == 1 && effectiveHints == STATUS_BAR_HINTS_OFF) {
      return STATUS_BAR_PRESET_CLEAN;
    }
    if (statusBarChapterPageCount == 0 && statusBarBookProgressPercentage == 0 &&
        statusBarProgressBar == BOOK_PROGRESS && statusBarProgressBarThickness == PROGRESS_BAR_THIN &&
        statusBarTitle == HIDE_TITLE && statusBarBattery == 0 && effectiveHints == STATUS_BAR_HINTS_OFF &&
        statusBarClock == STATUS_BAR_CLOCK_HIDE) {
      return STATUS_BAR_PRESET_PROGRESS_ONLY;
    }
    if (statusBarChapterPageCount == 0 && statusBarBookProgressPercentage == 0 &&
        statusBarProgressBar == HIDE_PROGRESS && statusBarTitle == HIDE_TITLE && statusBarBattery == 0 &&
        effectiveHints == STATUS_BAR_HINTS_OFF && statusBarClock == STATUS_BAR_CLOCK_HIDE) {
      return STATUS_BAR_PRESET_HIDDEN;
    }
    return STATUS_BAR_PRESET_CUSTOM;
  }

  void applyStatusBarPreset(const uint8_t preset) {
    switch (preset) {
      case STATUS_BAR_PRESET_STANDARD:
        statusBarChapterPageCount = 1;
        statusBarBookProgressPercentage = 1;
        statusBarProgressBar = HIDE_PROGRESS;
        statusBarTitle = CHAPTER_TITLE;
        statusBarBattery = 1;
        statusBarButtonHints = STATUS_BAR_HINTS_OFF;
        break;
      case STATUS_BAR_PRESET_BUTTON_GUIDES:
        statusBarChapterPageCount = 1;
        statusBarBookProgressPercentage = 1;
        statusBarProgressBar = HIDE_PROGRESS;
        statusBarTitle = CHAPTER_TITLE;
        statusBarBattery = 1;
        statusBarButtonHints = STATUS_BAR_HINTS_ALIGNED;
        break;
      case STATUS_BAR_PRESET_CLEAN:
        statusBarChapterPageCount = 0;
        statusBarBookProgressPercentage = 1;
        statusBarProgressBar = BOOK_PROGRESS;
        statusBarProgressBarThickness = PROGRESS_BAR_THIN;
        statusBarTitle = HIDE_TITLE;
        statusBarBattery = 1;
        statusBarButtonHints = STATUS_BAR_HINTS_OFF;
        break;
      case STATUS_BAR_PRESET_PROGRESS_ONLY:
        statusBarChapterPageCount = 0;
        statusBarBookProgressPercentage = 0;
        statusBarProgressBar = BOOK_PROGRESS;
        statusBarProgressBarThickness = PROGRESS_BAR_THIN;
        statusBarTitle = HIDE_TITLE;
        statusBarBattery = 0;
        statusBarButtonHints = STATUS_BAR_HINTS_OFF;
        statusBarClock = STATUS_BAR_CLOCK_HIDE;
        break;
      case STATUS_BAR_PRESET_HIDDEN:
        statusBarChapterPageCount = 0;
        statusBarBookProgressPercentage = 0;
        statusBarProgressBar = HIDE_PROGRESS;
        statusBarTitle = HIDE_TITLE;
        statusBarBattery = 0;
        statusBarButtonHints = STATUS_BAR_HINTS_OFF;
        statusBarClock = STATUS_BAR_CLOCK_HIDE;
        break;
      default:
        break;
    }
  }
  // LEGACY, kept for migration only: quarter-hour UTC offset biased by 48
  // (48 = UTC+0). Superseded by clockTimezone; read once by
  // timezones::activeIndex() when clockTimezone is unset.
  uint8_t clockUtcOffsetQ = 48;
  // Clock display format: 0 = 24-hour, 1 = 12-hour
  uint8_t clockFormat = 0;
  // Index into the timezone table (src/util/Timezones.cpp, append-only).
  // 255 = never chosen; falls back to the legacy UTC offset, then UTC.
  uint8_t clockTimezone = 255;
  // CLOCK_DST_MODE: follow the zone's DST rule, or force it on/off.
  uint8_t clockDst = CLOCK_DST_AUTO;
  // Show the clock opposite the battery in every header band that draws one.
  uint8_t clockShowInHeader = 0;
  // Set once an NTP sync succeeds. Used to skip re-syncing on every WiFi connect.
  // Resetting to 0 (e.g. via the web UI) forces a re-sync on next WiFi connect.
  uint8_t clockHasBeenSynced = 0;
  // Text rendering settings
  uint8_t extraParagraphSpacing = 1;
  uint8_t paragraphIndentSpaces = 2;
  static constexpr uint8_t WORD_SPACING_MIN = 50;
  static constexpr uint8_t WORD_SPACING_MAX = 200;
  static constexpr uint8_t WORD_SPACING_STEP = 25;
  uint8_t wordSpacing = 100;                              // percent of the font's space advance
  static constexpr uint8_t CHARACTER_SPACING_OFFSET = 2;  // stored 0..4 maps to -2..+2 px
  uint8_t characterSpacing = CHARACTER_SPACING_OFFSET;
  int8_t getCharacterSpacing() const { return static_cast<int8_t>(characterSpacing - CHARACTER_SPACING_OFFSET); }
  enum TEXT_AA_MODE : uint8_t {
    TEXT_AA_OFF = 0,       // Crisp 1-bit text (fastest)
    TEXT_AA_STANDARD = 1,  // Standard 4-level grayscale anti-aliasing
    TEXT_AA_SMOOTH = 2,    // Smooth View: optical diagonal edge smoothing + full-tone grayscale
    TEXT_AA_COUNT = 3
  };
  uint8_t textAntiAliasing = TEXT_AA_STANDARD;
  enum READER_CRISPNESS : uint8_t {
    CRISPNESS_SOFT = 0,      // Fast / Soft: standard FAST_REFRESH, softest coverage
    CRISPNESS_BALANCED = 1,  // Balanced: default contrast and refresh cadence
    CRISPNESS_CRISP = 2,     // Crisp: white-floor clamp + non-flashing half scrub + tighter full refresh
    CRISPNESS_MAX = 3,       // Max Crisp: pure B/W clamp + non-flashing half scrub + tightest full refresh
    CRISPNESS_COUNT = 4
  };
  uint8_t readerCrispness = CRISPNESS_BALANCED;
  // Default short power-button click: Back / Home on button-driven X3/X4 boards.
  static uint8_t defaultShortPwrBtn() { return BoardConfig::hasTouch() ? IGNORE : PWR_BACK_HOME; }
  // Short power button click behaviour
  uint8_t shortPwrBtn = defaultShortPwrBtn();
  // Power double click (see hasPowerDoubleClick()); Ignore disables the
  // single-click delay.
  uint8_t doublePwrBtn = defaultDoublePwrBtn();
  uint8_t homeButtonTapAction = static_cast<uint8_t>(HomeButtonAction::Home);
  uint8_t homeButtonDoubleTapAction = static_cast<uint8_t>(HomeButtonAction::ToggleFrontlight);
  uint8_t homeButtonLongPressAction = static_cast<uint8_t>(HomeButtonAction::ReaderMenu);
  // EPUB reading orientation settings
  // 0 = portrait (default), 1 = landscape clockwise, 2 = inverted, 3 = landscape counter-clockwise
  uint8_t orientation = PORTRAIT;
  // Button layouts (front layout retained for migration only)
  uint8_t frontButtonLayout = LEFT_BACK_CONFIRM_RIGHT;
  uint8_t sideButtonLayout = PREV_NEXT;
  uint8_t menuNavAxis = MENU_SIDE_AUTO;
  uint8_t crossdeckNavVersion = 2;
  uint8_t frontButtonFollowOrientation = 0;
  uint8_t sideButtonFollowOrientation = 0;
  // Front button remap (logical -> hardware)
  // Used by MappedInputManager to translate logical buttons into physical front buttons.
  uint8_t frontButtonBack = DEFAULT_FRONT_BTN_BACK;
  uint8_t frontButtonConfirm = DEFAULT_FRONT_BTN_CONFIRM;
  uint8_t frontButtonLeft = DEFAULT_FRONT_BTN_LEFT;
  uint8_t frontButtonRight = DEFAULT_FRONT_BTN_RIGHT;

  static bool useHorizontalSideButtonsForAxis(const uint8_t axis, const bool hasEdgeSideButtons) {
    if (axis == MENU_SIDE_LEFT_RIGHT) return true;
    if (axis == MENU_SIDE_UP_DOWN) return false;
    return hasEdgeSideButtons;
  }

  bool useHorizontalSideButtonsInMenus(const bool hasEdgeSideButtons) const {
    return useHorizontalSideButtonsForAxis(menuNavAxis, hasEdgeSideButtons);
  }

  static bool frontButtonsForPreset(const uint8_t preset, uint8_t& outBack, uint8_t& outConfirm, uint8_t& outLeft,
                                    uint8_t& outRight) {
    switch (preset) {
      case PRESET_LEFT_CONFIRM_BACK_RIGHT:
        outLeft = 0;
        outConfirm = 1;
        outBack = 2;
        outRight = 3;
        return true;
      case PRESET_LEFT_BACK_CONFIRM_RIGHT:
        outLeft = 0;
        outBack = 1;
        outConfirm = 2;
        outRight = 3;
        return true;
      case PRESET_BACK_CONFIRM_LEFT_RIGHT:
        outBack = 0;
        outConfirm = 1;
        outLeft = 2;
        outRight = 3;
        return true;
      case PRESET_LEFT_RIGHT_BACK_CONFIRM:
        outLeft = 0;
        outRight = 1;
        outBack = 2;
        outConfirm = 3;
        return true;
      case PRESET_BACK_CONFIRM_RIGHT_LEFT:
        outBack = 0;
        outConfirm = 1;
        outRight = 2;
        outLeft = 3;
        return true;
      default:
        return false;
    }
  }

  uint8_t frontButtonPresetIndex() const {
    if (frontButtonLeft == 0 && frontButtonConfirm == 1 && frontButtonBack == 2 && frontButtonRight == 3) {
      return PRESET_LEFT_CONFIRM_BACK_RIGHT;
    }
    if (frontButtonLeft == 0 && frontButtonBack == 1 && frontButtonConfirm == 2 && frontButtonRight == 3) {
      return PRESET_LEFT_BACK_CONFIRM_RIGHT;
    }
    if (frontButtonBack == 0 && frontButtonConfirm == 1 && frontButtonLeft == 2 && frontButtonRight == 3) {
      return PRESET_BACK_CONFIRM_LEFT_RIGHT;
    }
    if (frontButtonLeft == 0 && frontButtonRight == 1 && frontButtonBack == 2 && frontButtonConfirm == 3) {
      return PRESET_LEFT_RIGHT_BACK_CONFIRM;
    }
    if (frontButtonBack == 0 && frontButtonConfirm == 1 && frontButtonRight == 2 && frontButtonLeft == 3) {
      return PRESET_BACK_CONFIRM_RIGHT_LEFT;
    }
    return PRESET_CUSTOM;
  }

  void applyFrontButtonPreset(const uint8_t preset) {
    frontButtonsForPreset(preset, frontButtonBack, frontButtonConfirm, frontButtonLeft, frontButtonRight);
  }
  // Reader font settings
  uint8_t fontFamily = NOTOSANS;
  // Point size of the reader font. Only sizes the active family actually ships
  // are selectable; SdCardFontSystem::ensureLoaded() snaps this to the nearest
  // available size (and persists the snap) whenever the family changes.
  uint8_t fontPointSize = DEFAULT_FONT_POINT_SIZE;
  uint8_t lineSpacing = LINE_SPACING_120;
  uint8_t paragraphAlignment = JUSTIFIED;
  // Auto-sleep timeout setting (default 10 minutes). Legacy sleepTimeout enum values are migration-only.
  uint8_t sleepTimeoutMinutes = 10;
  // E-ink refresh frequency (default 15 pages)
  uint8_t refreshFrequency = REFRESH_15;
  uint8_t hyphenationEnabled = 0;

  // Reader screen margin settings
  static constexpr uint8_t SCREEN_MARGIN_MIN = 5;
  static constexpr uint8_t SCREEN_MARGIN_MAX = 40;
  static constexpr uint8_t SCREEN_MARGIN_STEP = 5;
  uint8_t screenMargin = SCREEN_MARGIN_MIN;  // Legacy fallback synced with screenMarginHorizontal on save
  uint8_t screenMarginHorizontal = SCREEN_MARGIN_MIN;
  uint8_t screenMarginVertical = SCREEN_MARGIN_MIN;
  // OPDS download destination folder ("" = SD root). Global; edited from the
  // OPDS server list. Persisted via a category-less SettingInfo::String in
  // SettingsList.h, so it stays out of the on-device Settings screen.
  char opdsDownloadFolder[64] = "";
  // Hotspot network name suffix: the hotspot is "CrossDeck-<hotspotId>". Empty
  // until first use, when hotspot_identity generates a random one. Edited in
  // Settings > Connectivity (Hotspot Name).
  char hotspotId[16] = "";
  // On-disk filename format for OPDS downloads (0=Author-Title default, 1=Title-Author,
  // 2=Title, 3=server file name). See OpdsFilenameFormat. Persisted via a category-less SettingInfo::Enum,
  // edited from the OPDS server list; hidden from the on-device Settings screen.
  uint8_t opdsFilenameFormat = 0;
  // Hide battery percentage
  uint8_t hideBatteryPercentage = HIDE_NEVER;
  // Long-press page turn button behavior
  uint8_t longPressButtonBehavior = OFF;
  // Long-press Confirm function in EPUB reader (cycles through LONG_PRESS_MENU_FUNCTION values).
  // Defaults to Disabled so shortcut-based bookmark toggling remains opt-in.
  uint8_t longPressMenuFunction = LP_MENU_DISABLED;
  // UI Theme
  uint8_t uiTheme = HUB;
  // Personal Hub top-left header style (0 = Logo + CrossDeck v1.2 by default)
  uint8_t hubTopBar = HUB_TOP_BAR_FULL;
  // Sunlight fading compensation
  uint8_t fadingFix = 0;
  // The fading fix compensates the X4/X3 grayscale waveforms; other boards never get it.
  static bool fadingFixSupported() {
    const auto board = BoardConfig::ACTIVE.board;
    return board == BoardConfig::Board::XteinkX4 || board == BoardConfig::Board::XteinkX3 ||
           board == BoardConfig::Board::XteinkX3Uc8279;
  }
  // Opt-in Fast UI Refresh (shortened single-phase Turbo UI LUT + idle settle on X3).
  uint8_t fastUiRefresh = 0;
  static bool fastUiRefreshSupported() { return BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX3; }
  // Opt-in Efficient Mode: low-ink outline/triangle UI indicators, cached Hub/app metadata,
  // and zero-dither chrome. It does not engage the X3 Turbo UI waveform; only fastUiRefresh does
  // (efficientui::fastUiLutEnabled()).
  uint8_t efficientMode = 0;
  // Keyboard input style (Standard / 4-Key Huffman / D-Pad QWERTY) on non-touch boards.
  uint8_t keyboardStyle = KEYBOARD_STANDARD;
  // First-boot on-device Setup Wizard completion flag (0 = run on first boot, 1 = completed).
  // Persisted in /.crosspoint/settings.json on the SD card. Existing settings files without
  // this key default to 1 on load so OTA updates do not interrupt existing setups.
  uint8_t setupCompleted = 0;
  // Use book's embedded CSS styles for EPUB rendering (1 = enabled, 0 = disabled)
  uint8_t embeddedStyle = 1;
  // Book-embedded @font-face fonts (PublisherFonts); PSRAM boards only.
  uint8_t publisherFonts = 1;
  // Focus Reading - emphasizes the first part of words with bold
  uint8_t focusReadingEnabled = 0;
  uint8_t readerMenuStyle = READER_MENU_LIST;
  // SD card font family name (empty = use built-in fontFamily)
  char sdFontFamilyName[32] = "";
  // SD card font family to use for the whole UI (menus, home);
  // empty = the built-in UI font. Bound to the UI font slots at boot and on
  // change. Independent of the reader font above.
  char uiFontFamilyName[SdCardFontRegistry::FAMILY_NAME_CAPACITY] = "";
  // Dictionary folder name under /dictionaries (empty = no dictionary).
  // Sized to DictionaryRegistry::MAX_NAME_BYTES (checked in SettingsList.h):
  // a UTF-8 folder name can take 2 or 3 bytes per character.
  char dictionaryName[128] = "";
  // Save successful dictionary lookups to vocabulary history (default off).
  uint8_t vocabularyHistoryEnabled = 0;
  // Daily reading goal on the Reading Stats screen: index into
  // readingstats::GOAL_MINUTES (Off, 10, 20, 30, 45, 60 minutes).
  uint8_t readingGoal = 0;
  // Master switch for all SD-card plugin discovery/execution. New installs keep
  // this disabled; settings migration enables it when pre-existing plugin files
  // are found so a firmware update never silently disables an existing setup.
  uint8_t pluginsEnabled = 0;
  // User hid the Plugin Hub install row; cleared when plugins are turned back on.
  uint8_t pluginHubPromptHidden = 0;
  // Opt-in 14-day weather sync and display on Hub Home & Daily Dashboard sleep
  // screen (0 = off, 1 = on). Clean installs start off; settings migration
  // enables it when /.crossink/weather.json already exists on the SD card.
  uint8_t weatherEnabled = 0;
  // Show hidden files/directories (starting with '.') in the file browser (0 = hidden, 1 = show)
  uint8_t showHiddenFiles = 0;
  // Show each file's extension at the end of its row in the file browser (0 = hide, 1 = show)
  uint8_t showFileExtensions = 1;
  // Show the title and author read from inside each book rather than its
  // filename. Users can disable this to make index rebuilds skip EPUB parsing.
  uint8_t libraryUseMetadata = 1;
  // Library Recent tab lists only opened books, without the by-arrival list below them (0 = off, 1 = on)
  uint8_t libraryRecentOpenedOnly = 0;
  // Remove a book from the Recent Books list when its End-of-Book screen is reached (0 = off, 1 = on)
  uint8_t removeReadBooksFromRecents = 0;
  // Move epub to /Read/ folder on SD card when finished (0 = disabled, 1 = enabled)
  uint8_t moveFinishedToReadFolder = 0;
  // Short press Back goes to file browser instead of home (0 = disabled, 1 = enabled)
  uint8_t backShortToFileBrowser = 0;
  // Image rendering mode in EPUB reader
  uint8_t imageRendering = IMAGES_DISPLAY;
  // Default reader per filetype group (0 = FileReader for formats CrossPoint does not natively support).
  enum DEFAULT_READER_IMAGES : uint8_t {
    DEFAULT_IMAGES_FILEREADER = 0,
    DEFAULT_IMAGES_CROSSPOINT = 1,
    DEFAULT_READER_IMAGES_COUNT
  };
  enum DEFAULT_READER_CBZ : uint8_t {
    DEFAULT_CBZ_FILEREADER_RTL = 0,
    DEFAULT_CBZ_FILEREADER_LTR = 1,
    DEFAULT_READER_CBZ_COUNT
  };
  enum DEFAULT_READER_PDF : uint8_t {
    DEFAULT_PDF_AUTO = 0,
    DEFAULT_PDF_TEXT = 1,
    DEFAULT_PDF_IMAGES = 2,
    DEFAULT_READER_PDF_COUNT
  };
  enum DEFAULT_READER_TEXT_CODE : uint8_t {
    DEFAULT_TEXT_CODE_FILEREADER = 0,
    DEFAULT_TEXT_CODE_CROSSPOINT = 1,
    DEFAULT_READER_TEXT_CODE_COUNT
  };
  uint8_t defaultReaderImages = DEFAULT_IMAGES_FILEREADER;
  uint8_t defaultReaderCbz = DEFAULT_CBZ_FILEREADER_RTL;
  uint8_t defaultReaderPdf = DEFAULT_PDF_AUTO;
  uint8_t defaultReaderTextCode = DEFAULT_TEXT_CODE_FILEREADER;

  reader_dispatch::ReaderPreferences readerPreferences() const {
    return {defaultReaderImages, defaultReaderCbz, defaultReaderPdf, defaultReaderTextCode};
  }
  // Tilt-based page turning (X3 only — requires QMI8658 IMU)
  uint8_t tiltPageTurn = TILT_OFF;
  // Master reader-touch toggle on boards with a touch controller.
  uint8_t touchReaderControls = TOUCH_READER_ON;
  // Direct touch word-selection / clippings guard (TOUCH_WORD_SELECTION).
  uint8_t touchWordSelection = TOUCH_WORD_STANDARD;
  // Outer bezel palm-rejection margin for touch word selection (TOUCH_PALM_MARGIN).
  uint8_t touchPalmMargin = PALM_MARGIN_OFF;
  // Which gestures turn the page in each direction (PAGE_TURN_GESTURE).
  uint8_t pageTurnGesture = SWIPE_ONLY;
  uint8_t previousPageGesture = SWIPE_ONLY;
  // Reader menu open gesture (SHOW_READER_MENU: off / center tap / bottom-edge
  // up-swipe). Only surfaced on home-key boards, where Home is the capacitive
  // key and the bottom edge is free; elsewhere it stays at the Tap default.
  uint8_t showReaderMenu = READER_MENU_TAP;
  // Frontlight quick-panel state. Category-less SettingsList entries persist
  // these without adding them to the regular Settings screen.
  uint8_t frontlightBrightness = 60;
  uint8_t frontlightWarmth = 50;  // 0 = cool .. 100 = warm
  uint8_t frontlightOn = 0;
  // Restore the saved on/off state after a normal boot or wake. Brightness and
  // warmth are always remembered even when this is disabled.
  uint8_t frontlightRestoreOnWake = 1;
#if FREEINK_CAP_FRONTLIGHT
  // Vertical left/right edge-swipes in the reader for brightness & warmth.
  uint8_t frontlightEdgeSwipe = 1;
#endif
  // What the slide switch controls (boards with one): frontlight on/off or
  // night mode. The switch's position is applied at boot and on each change.
  enum SLIDE_SWITCH_ACTION : uint8_t {
    SLIDE_SWITCH_FRONTLIGHT = 0,
    SLIDE_SWITCH_NIGHT_MODE = 1,
    SLIDE_SWITCH_TOUCH_CONTROLS = 2,
  };
  uint8_t slideSwitchAction = SLIDE_SWITCH_FRONTLIGHT;
  // Language setting (Language enum index, default 0 = EN)
  uint8_t language = 0;
  // Keyboard layouts the user can reach, using keyboard_layouts::ALL table bits.
  // 0 means "not configured", resolved to the UI language's layout plus English.
  // Any other value is an explicit choice and is used as-is: the language of the
  // books someone reads is not necessarily the language of their UI.
  // See keyboard_layouts:: for the bit assignment and the defaulting rules.
  uint16_t keyboardLayouts = 0;
  // Bluetooth page turner, saved under the keys lib/BlePageTurner reads and writes (BlePageTurnerJson.h).
  bleturner::Config ble;
  // Quick Resume: keep current content visible with moon icon instead of showing a static sleep screen.
  uint8_t quickResumeSleepScreen = QUICK_RESUME_NEVER;
  // Sleep screen clean pass: FAST keeps the single-pass HALF clean; COMPLETE runs the panel's full
  // waveform, which lands on clean white instead of leaving faint residue of the previous screen.
  enum SLEEP_SCREEN_REFRESH { SLEEP_REFRESH_FAST = 0, SLEEP_REFRESH_COMPLETE = 1, SLEEP_SCREEN_REFRESH_COUNT };
  uint8_t sleepScreenRefresh = SLEEP_REFRESH_FAST;
  // Nothing to choose where HALF is already a full clean (the X3 HAL resyncs it into the full-bank
  // waveform plus a settle pass) or where the sleep screen always runs FULL (Metalio).
  static bool sleepScreenRefreshSupported() {
    const auto board = BoardConfig::ACTIVE.board;
    return board != BoardConfig::Board::XteinkX3 && board != BoardConfig::Board::XteinkX3Uc8279 &&
           board != BoardConfig::Board::MetalioEInk4;
  }

  static constexpr uint8_t MIN_SLEEP_TIMEOUT_MINUTES = 1;
  static constexpr uint8_t SLEEP_TIMEOUT_NEVER_MINUTES = 31;
  static constexpr uint8_t MAX_SLEEP_TIMEOUT_MINUTES = SLEEP_TIMEOUT_NEVER_MINUTES;

  // Callback to resolve SD card font IDs. Set by SdCardFontSystem::begin().
  // Returns font ID or 0 if not found.
  using SdFontIdResolver = int (*)(void* ctx, const char* familyName, uint8_t fontSize);
  SdFontIdResolver sdFontIdResolver = nullptr;
  void* sdFontResolverCtx = nullptr;

  // Every board offers a power double-click action except those whose power
  // button is also Confirm.
  static bool hasPowerDoubleClick() {
    return BoardConfig::ACTIVE.inputStyle != BoardConfig::InputStyle::DigitalConfirmPowerHold;
  }
  // Frontlight toggle where it shipped enabled; off elsewhere, so a single
  // click has no double-click wait unless the user picks an action.
  static uint8_t defaultDoublePwrBtn() {
    return (BoardConfig::isX4Pro() || BoardConfig::isEegoA4()) ? PWR_FRONTLIGHT : IGNORE;
  }
  uint16_t getPowerButtonDuration() const {
    if (shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::SLEEP) return 10;
    // EEGO A4: the hold must last 400 ms longer.
    return PowerButtonInput::LONG_PRESS_MS + (BoardConfig::isEegoA4() ? 400 : 0);
  }
  int getReaderFontId() const;
  // The reader font nearest pointSize (an SD family has one size).
  int getReaderFontId(uint8_t pointSize) const;

  // Drop the SD font selection and fall back to the built-in family. The reader
  // point size comes back into BUILTIN_READER_POINT_SIZES with it, since that is
  // the only set a built-in family ships — otherwise the settings UI would keep
  // offering a size nothing renders at. Both fields are persisted in one write.
  void clearSdFontFamily();

  // Resolved status-bar composition. Consumers read the spec; only settings
  // editors read the raw fields.
  //
  // Deliberately NOT built under storeMutex: every field it reads is a single
  // byte, so a concurrent settings write can never produce a corrupt value —
  // only a snapshot mixing pre- and post-change fields. That costs at most one
  // e-ink frame drawn with a mixed status bar, which self-corrects on the next
  // refresh. Locking here would instead put a mutex on the render path and
  // stall it behind the SD write inside saveToFile(). Don't add one back.
  struct StatusBarSpec {
    bool showChapterPageCount = false;
    bool showBookProgressPercent = false;
    uint8_t titleMode = HIDE_TITLE;  // STATUS_BAR_TITLE
    bool showBattery = false;
    bool showBatteryPercent = false;
    uint8_t clockMode = STATUS_BAR_CLOCK_HIDE;  // STATUS_BAR_CLOCK_MODE
    bool clock12h = false;
    uint8_t progressBarMode = HIDE_PROGRESS;  // STATUS_BAR_PROGRESS_BAR
    uint8_t progressBarHeightPx = 0;          // (thickness+1)*2; 0 when the bar is hidden
    uint8_t xtcMode = XTC_STATUS_BAR_HIDE;    // XTC_STATUS_BAR_MODE
    uint8_t buttonHintsMode = STATUS_BAR_HINTS_OFF;  // STATUS_BAR_BUTTON_HINTS

    bool showsProgressBar() const { return progressBarMode != HIDE_PROGRESS; }
    bool showsTitle() const { return titleMode != HIDE_TITLE; }
    bool showsClock() const { return clockMode != STATUS_BAR_CLOCK_HIDE; }
    bool showsButtonHints() const { return buttonHintsMode != STATUS_BAR_HINTS_OFF; }
    bool showsInlineButtonHints() const { return buttonHintsMode == STATUS_BAR_HINTS_INLINE; }
    bool showsAlignedButtonHints() const { return buttonHintsMode == STATUS_BAR_HINTS_ALIGNED; }
    // Visibility of the text lane. Clock hardware presence is the caller's
    // concern: pass halClock.isAvailable(), or true for layout reservation.
    bool textLaneVisible(bool clockAvailable) const {
      return showChapterPageCount || showBookProgressPercent || showsTitle() || showBattery ||
             showsInlineButtonHints() || (showsClock() && clockAvailable);
    }
  };
  StatusBarSpec statusBarSpec() const;

  // Resolved text-rendering configuration for the Epub layout engine. The
  // viewport is renderer/orientation-derived, so the caller supplies it —
  // passing it in keeps a spec from ever existing in a half-filled state.
  // Unlocked for the same reason as statusBarSpec(); see the note above.
  ReaderRenderSpec readerRenderSpec(uint16_t viewportWidth, uint16_t viewportHeight) const;

  static constexpr bool preserveUnknownKeys = true;
  static const char* getFilePath() { return "/.crosspoint/settings.json"; }
  void toJson(JsonDocument& doc) const;
  bool fromJson(JsonVariantConst doc);

  static void validateFrontButtonMapping(CrossPointSettings& settings);
  static uint8_t sleepTimeoutEnumToMinutes(uint8_t legacyValue);

  float getReaderLineCompression() const;
  unsigned long getSleepTimeoutMs() const;
  int getRefreshFrequency() const;
  int getEffectiveRefreshFrequency() const;
};

// Helper macro to access settings
#define SETTINGS CrossPointSettings::getInstance()
