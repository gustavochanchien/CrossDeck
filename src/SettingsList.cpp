#include "SettingsList.h"

#include <array>
#include <string>
#include <utility>

#include "network/HotspotIdentity.h"

[[gnu::noinline]] SettingInfo::SettingInfo() = default;
[[gnu::noinline]] SettingInfo::~SettingInfo() = default;
SettingInfo::SettingInfo(const SettingInfo&) = default;
SettingInfo::SettingInfo(SettingInfo&&) noexcept = default;
SettingInfo& SettingInfo::operator=(const SettingInfo&) = default;
SettingInfo& SettingInfo::operator=(SettingInfo&&) noexcept = default;

[[gnu::noinline]] SettingInfo SettingInfo::Toggle(StrId nameId, uint8_t CrossPointSettings::* ptr, const char* key,
                                                  StrId category) {
  SettingInfo s;
  s.nameId = nameId;
  s.type = SettingType::TOGGLE;
  s.valuePtr = ptr;
  s.key = key;
  s.category = category;
  return s;
}

[[gnu::noinline]] SettingInfo SettingInfo::Enum(StrId nameId, uint8_t CrossPointSettings::* ptr,
                                                std::vector<StrId> values, const char* key, StrId category) {
  SettingInfo s;
  s.nameId = nameId;
  s.type = SettingType::ENUM;
  s.valuePtr = ptr;
  s.enumValues = std::move(values);
  s.key = key;
  s.category = category;
  return s;
}

[[gnu::noinline]] SettingInfo SettingInfo::StaticEnum(StrId nameId, uint8_t CrossPointSettings::* ptr,
                                                      std::span<const StrId> values, const char* key, StrId category) {
  SettingInfo s;
  s.nameId = nameId;
  s.type = SettingType::ENUM;
  s.valuePtr = ptr;
  s.staticEnumValues = values;
  s.key = key;
  s.category = category;
  return s;
}

[[gnu::noinline]] SettingInfo SettingInfo::Action(StrId nameId, SettingAction action) {
  SettingInfo s;
  s.nameId = nameId;
  s.type = SettingType::ACTION;
  s.action = action;
  return s;
}

[[gnu::noinline]] SettingInfo SettingInfo::Value(StrId nameId, uint8_t CrossPointSettings::* ptr,
                                                 const ValueRange valueRange, const char* key, StrId category) {
  SettingInfo s;
  s.nameId = nameId;
  s.type = SettingType::VALUE;
  s.valuePtr = ptr;
  s.valueRange = valueRange;
  s.key = key;
  s.category = category;
  return s;
}

[[gnu::noinline]] SettingInfo SettingInfo::String(StrId nameId, const char* ptr, size_t maxLen, const char* key,
                                                  StrId category) {
  SettingInfo s;
  s.nameId = nameId;
  s.type = SettingType::STRING;
  s.stringOffset = (size_t)ptr - (size_t)&SETTINGS;
  s.stringMaxLen = maxLen;
  s.key = key;
  s.category = category;
  return s;
}

[[gnu::noinline]] SettingInfo SettingInfo::DynamicEnum(StrId nameId, std::vector<StrId> values,
                                                       std::function<uint8_t()> getter,
                                                       std::function<void(uint8_t)> setter, const char* key,
                                                       StrId category) {
  SettingInfo s;
  s.nameId = nameId;
  s.type = SettingType::ENUM;
  s.enumValues = std::move(values);
  s.valueGetter = std::move(getter);
  s.valueSetter = std::move(setter);
  s.key = key;
  s.category = category;
  return s;
}

[[gnu::noinline]] SettingInfo SettingInfo::StaticDynamicEnum(StrId nameId, std::span<const StrId> values,
                                                             std::function<uint8_t()> getter,
                                                             std::function<void(uint8_t)> setter, const char* key,
                                                             StrId category) {
  SettingInfo s;
  s.nameId = nameId;
  s.type = SettingType::ENUM;
  s.staticEnumValues = values;
  s.valueGetter = std::move(getter);
  s.valueSetter = std::move(setter);
  s.key = key;
  s.category = category;
  return s;
}

[[gnu::noinline]] SettingInfo SettingInfo::DynamicString(StrId nameId, std::function<std::string()> getter,
                                                         std::function<void(const std::string&)> setter,
                                                         const char* key, StrId category) {
  SettingInfo s;
  s.nameId = nameId;
  s.type = SettingType::STRING;
  s.stringGetter = std::move(getter);
  s.stringSetter = std::move(setter);
  s.key = key;
  s.category = category;
  return s;
}

SettingInfo buildFontFamilySetting(const SdCardFontRegistry* registry) {
  std::vector<std::string> allStringValues;
  if (registry && registry->getFamilyCount() > 0) {
    const auto& families = registry->getFamilies();
    allStringValues.reserve(CrossPointSettings::BUILTIN_FONT_COUNT + families.size());
    allStringValues.push_back(I18N.get(StrId::STR_NOTO_SANS));
    std::transform(families.begin(), families.end(), std::back_inserter(allStringValues),
                   [](const SdCardFontFamilyInfo& f) { return f.name; });
  }

  SettingInfo s;
  s.nameId = StrId::STR_FONT_FAMILY;
  s.type = SettingType::ENUM;
  s.enumValues = {StrId::STR_NOTO_SANS};
  s.enumStringValues = std::move(allStringValues);
  s.key = "fontFamily";
  s.category = StrId::STR_CAT_READER;
  s.inTextSettings = true;

  s.valueGetter = [registry]() -> uint8_t {
    if (registry && SETTINGS.sdFontFamilyName[0] != '\0') {
      const auto& families = registry->getFamilies();
      for (size_t i = 0; i < families.size(); i++) {
        if (families[i].name == SETTINGS.sdFontFamilyName) {
          return static_cast<uint8_t>(CrossPointSettings::BUILTIN_FONT_COUNT + i);
        }
      }
    }
    return SETTINGS.fontFamily < CrossPointSettings::BUILTIN_FONT_COUNT ? SETTINGS.fontFamily : 0;
  };

  s.valueSetter = [registry](uint8_t v) {
    if (v < CrossPointSettings::BUILTIN_FONT_COUNT) {
      SETTINGS.fontFamily = v;
      SETTINGS.sdFontFamilyName[0] = '\0';
    } else if (registry) {
      const size_t sdIdx = v - CrossPointSettings::BUILTIN_FONT_COUNT;
      const auto& families = registry->getFamilies();
      if (sdIdx < families.size()) {
        strncpy(SETTINGS.sdFontFamilyName, families[sdIdx].name.c_str(), sizeof(SETTINGS.sdFontFamilyName) - 1);
        SETTINGS.sdFontFamilyName[sizeof(SETTINGS.sdFontFamilyName) - 1] = '\0';
      }
    }
  };

  return s;
}

SettingInfo buildFontSizeSetting(const SdCardFontRegistry* registry) {
  const std::vector<uint8_t> sizes = readerFontPointSizes(registry, SETTINGS.sdFontFamilyName);

  std::vector<std::string> labels;
  labels.reserve(sizes.size());
  for (const uint8_t pt : sizes) {
    labels.push_back(std::to_string(pt) + " pt");
  }

  SettingInfo s;
  s.nameId = StrId::STR_FONT_SIZE;
  s.type = SettingType::ENUM;
  s.enumStringValues = std::move(labels);
  s.key = "fontSize";
  s.category = StrId::STR_CAT_READER;
  s.inTextSettings = true;

  s.valueGetter = [sizes]() -> uint8_t {
    const uint8_t pt = snapToNearestPointSize(sizes, SETTINGS.fontPointSize);
    for (int i = 0; i < static_cast<int>(sizes.size()); i++) {
      if (sizes[i] == pt) return static_cast<uint8_t>(i);
    }
    return 0;
  };

  s.valueSetter = [sizes](uint8_t v) {
    if (v < sizes.size()) SETTINGS.fontPointSize = sizes[v];
  };

  return s;
}

std::vector<StrId> buildLongPressMenuValues() {
  std::vector<StrId> values = {StrId::STR_KOSYNC, StrId::STR_DISABLED, StrId::STR_BOOKMARK_OPTION,
                               StrId::STR_DICTIONARY};
  values.reserve(CrossPointSettings::LONG_PRESS_MENU_FUNCTION_COUNT);
  if (BoardConfig::hasHomeKey()) values.push_back(StrId::STR_READER_MENU);
  values.push_back(StrId::STR_SAVE_CLIPPING);
  values.push_back(StrId::STR_FOOTNOTES);
  return values;
}

uint8_t longPressMenuDisplayValue() {
  const uint8_t raw = SETTINGS.longPressMenuFunction;
  if (raw <= CrossPointSettings::LP_MENU_DICTIONARY) return raw;
  if (raw == CrossPointSettings::LP_MENU_READER_MENU) {
    return BoardConfig::hasHomeKey() ? CrossPointSettings::LP_MENU_READER_MENU : CrossPointSettings::LP_MENU_DISABLED;
  }
  if (raw < CrossPointSettings::LONG_PRESS_MENU_FUNCTION_COUNT) return BoardConfig::hasHomeKey() ? raw : raw - 1;
  return CrossPointSettings::LP_MENU_DISABLED;
}

void setLongPressMenuFromDisplayValue(const uint8_t displayValue) {
  if (displayValue <= CrossPointSettings::LP_MENU_DICTIONARY) {
    SETTINGS.longPressMenuFunction = displayValue;
  } else {
    SETTINGS.longPressMenuFunction = BoardConfig::hasHomeKey() ? displayValue : displayValue + 1;
  }
}

SettingInfo buildLongPressMenuSetting() {
  return SettingInfo::DynamicEnum(StrId::STR_LONG_PRESS_MENU, buildLongPressMenuValues(), +longPressMenuDisplayValue,
                                  +setLongPressMenuFromDisplayValue, "longPressMenuFunction", StrId::STR_CAT_CONTROLS);
}

namespace {
// Non-inline helper so forEachBaseSetting does not inline SettingInfo teardown at every emit().
[[gnu::noinline]] void emitSetting(SettingVisitor visit, void* context, SettingInfo& info) { visit(context, info); }
}  // namespace

void forEachBaseSetting(SettingVisitor visit, void* context) {
  // Load and save walk this list, so every condition here must be fixed before
  // settings load. Runtime probes belong in isHiddenOnDevice().

  // Enum settings are persisted as numeric values. Assign these labels by enum
  // value so a reordered menu or enum cannot silently swap their behavior.
  static constexpr auto SLEEP_SCREEN_VALUES = [] {
    std::array<StrId, CrossPointSettings::SLEEP_SCREEN_MODE_COUNT> values{};
    values[CrossPointSettings::DARK] = StrId::STR_DARK;
    values[CrossPointSettings::LIGHT] = StrId::STR_LIGHT;
    values[CrossPointSettings::CUSTOM] = StrId::STR_CUSTOM;
    values[CrossPointSettings::COVER] = StrId::STR_COVER;
    values[CrossPointSettings::COVER_CUSTOM] = StrId::STR_COVER_CUSTOM;
    values[CrossPointSettings::BLANK] = StrId::STR_NONE_OPT;
    values[CrossPointSettings::QUICK_RESUME] = StrId::STR_QUICK_RESUME;
    values[CrossPointSettings::TRANSPARENT_CUSTOM] = StrId::STR_TRANSPARENT;
    values[CrossPointSettings::COVER_TRANSPARENT] = StrId::STR_COVER_TRANSPARENT;
    values[CrossPointSettings::DASHBOARD_SLEEP] = StrId::STR_DASHBOARD_SLEEP;
    return values;
  }();
  static constexpr auto STATUS_BAR_CLOCK_VALUES = [] {
    std::array<StrId, CrossPointSettings::STATUS_BAR_CLOCK_MODE_COUNT> values{};
    values[CrossPointSettings::STATUS_BAR_CLOCK_HIDE] = StrId::STR_HIDE;
    values[CrossPointSettings::STATUS_BAR_CLOCK_RIGHT] = StrId::STR_DIR_RIGHT;
    values[CrossPointSettings::STATUS_BAR_CLOCK_LEFT] = StrId::STR_DIR_LEFT;
    return values;
  }();

  static constexpr StrId OFF_ON_VALUES[] = {StrId::STR_STATE_OFF, StrId::STR_STATE_ON};
  static constexpr StrId COVER_MODE_VALUES[] = {StrId::STR_FIT, StrId::STR_CROP};
  static constexpr StrId SLEEP_REFRESH_VALUES[] = {StrId::STR_SLEEP_REFRESH_FAST, StrId::STR_SLEEP_REFRESH_COMPLETE};
  static constexpr StrId COVER_FILTER_VALUES[] = {StrId::STR_NONE_OPT, StrId::STR_FILTER_CONTRAST, StrId::STR_INVERTED};
  static constexpr StrId HIDE_BATTERY_VALUES[] = {StrId::STR_NEVER, StrId::STR_IN_READER, StrId::STR_ALWAYS};
  static constexpr StrId REFRESH_FREQ_VALUES[] = {StrId::STR_PAGES_1,  StrId::STR_PAGES_5,  StrId::STR_PAGES_10,
                                                  StrId::STR_PAGES_15, StrId::STR_PAGES_30, StrId::STR_NEVER};
  static constexpr StrId BUILTIN_FONT_VALUES[] = {StrId::STR_NOTO_SANS};
  static constexpr StrId CHAR_SPACING_VALUES[] = {StrId::STR_SPACING_MINUS_2, StrId::STR_SPACING_MINUS_1,
                                                  StrId::STR_SPACING_ZERO, StrId::STR_SPACING_PLUS_1,
                                                  StrId::STR_SPACING_PLUS_2};
  static constexpr StrId PARA_ALIGN_VALUES[] = {StrId::STR_JUSTIFY, StrId::STR_ALIGN_LEFT, StrId::STR_CENTER,
                                                StrId::STR_ALIGN_RIGHT, StrId::STR_BOOK_S_STYLE};
#if CROSSPOINT_VECTOR_FONTS
  static constexpr StrId PUBLISHER_FONT_VALUES[] = {StrId::STR_STATE_OFF, StrId::STR_PUBLISHER_FONTS_ACCENTS,
                                                    StrId::STR_PUBLISHER_FONTS_ALL};
#endif
  static constexpr StrId ORIENTATION_VALUES[] = {StrId::STR_PORTRAIT, StrId::STR_LANDSCAPE_CW,
                                                 StrId::STR_ORIENTATION_INVERTED, StrId::STR_LANDSCAPE_CCW};
  static constexpr StrId IMAGE_RENDER_VALUES[] = {StrId::STR_IMAGES_DISPLAY, StrId::STR_IMAGES_PLACEHOLDER,
                                                  StrId::STR_IMAGES_SUPPRESS, StrId::STR_IMAGES_DISPLAY_BW};
  static constexpr StrId READER_MENU_VALUES[] = {StrId::STR_MENU_STYLE_LIST, StrId::STR_MENU_STYLE_TOOLBAR};
#if FREEINK_CAP_HAPTIC
  static constexpr StrId VIBRATION_VALUES[] = {StrId::STR_VIBRATION_TOUCH, StrId::STR_VIBRATION_TOUCH_PAGE,
                                               StrId::STR_STATE_OFF};
  static constexpr StrId HAPTIC_INTENSITY_VALUES[] = {StrId::STR_HAPTIC_LOW, StrId::STR_HAPTIC_MEDIUM,
                                                      StrId::STR_HAPTIC_HIGH};
#endif
  static constexpr StrId MENU_NAV_AXIS_VALUES[] = {StrId::STR_MENU_SIDE_AUTO, StrId::STR_MENU_SIDE_LR,
                                                   StrId::STR_MENU_SIDE_UD};
  static constexpr StrId SIDE_BTN_VALUES[] = {StrId::STR_PREV_NEXT, StrId::STR_NEXT_PREV, StrId::STR_DISABLED,
                                              StrId::STR_NEXT_NEXT, StrId::STR_PREV_PREV};
#if FREEINK_DEVICE_PICCO
  static constexpr StrId SLIDE_SWITCH_VALUES[] = {StrId::STR_FRONTLIGHT, StrId::STR_NIGHT_MODE,
                                                  StrId::STR_TOUCH_READER_CONTROLS};
#endif
  static constexpr StrId PAGE_GESTURE_VALUES[] = {StrId::STR_TAP_AND_SWIPE, StrId::STR_TAP_ONLY, StrId::STR_SWIPE_ONLY,
                                                  StrId::STR_INVERTED_TAP, StrId::STR_DISABLED};
  static constexpr StrId TOUCH_WORD_SELECTION_VALUES[] = {StrId::STR_STATE_OFF, StrId::STR_TOUCH_WORD_LONG_PRESS,
                                                          StrId::STR_TOUCH_WORD_STANDARD};
  static constexpr StrId TOUCH_PALM_MARGIN_VALUES[] = {StrId::STR_STATE_OFF, StrId::STR_PALM_MARGIN_12PX,
                                                       StrId::STR_PALM_MARGIN_24PX};
  static constexpr StrId SHOW_READER_MENU_VALUES[] = {StrId::STR_STATE_OFF, StrId::STR_STATE_TAP,
                                                      StrId::STR_STATE_SWIPE_UP};
  static constexpr StrId LONG_PRESS_VALUES[] = {StrId::STR_LONG_PRESS_BEHAVIOR_OFF, StrId::STR_LONG_PRESS_BEHAVIOR_SKIP,
                                                StrId::STR_LONG_PRESS_BEHAVIOR_ORIENTATION};
  static constexpr StrId TILT_VALUES[] = {StrId::STR_STATE_OFF, StrId::STR_NORMAL, StrId::STR_INVERTED};
  static constexpr StrId OPDS_FILENAME_VALUES[] = {StrId::STR_FMT_AUTHOR_TITLE, StrId::STR_FMT_TITLE_AUTHOR,
                                                   StrId::STR_FMT_TITLE, StrId::STR_FMT_SERVER_FILENAME};
  static constexpr StrId SERVER_TYPE_VALUES[] = {StrId::STR_CROSSPOINT, StrId::STR_KOSYNC_SERVER, StrId::STR_OTHER};
  static constexpr StrId DOC_MATCH_VALUES[] = {StrId::STR_FILENAME, StrId::STR_BINARY};
  static constexpr StrId SYNC_BEHAVIOR_VALUES[] = {StrId::STR_ASK_EVERY_TIME, StrId::STR_SMART_SYNC};
  static constexpr StrId BOOK_CHAPTER_HIDE_VALUES[] = {StrId::STR_BOOK, StrId::STR_CHAPTER, StrId::STR_HIDE};
  static constexpr StrId PROGRESS_THICKNESS_VALUES[] = {StrId::STR_PROGRESS_BAR_THIN, StrId::STR_PROGRESS_BAR_MEDIUM,
                                                        StrId::STR_PROGRESS_BAR_THICK};
  static constexpr StrId XTC_STATUS_BAR_VALUES[] = {StrId::STR_HIDE, StrId::STR_BOTTOM, StrId::STR_TOP};
  static constexpr StrId READING_GOAL_VALUES[] = {StrId::STR_STATE_OFF, StrId::STR_GOAL_10_MIN, StrId::STR_GOAL_20_MIN,
                                                  StrId::STR_GOAL_30_MIN, StrId::STR_GOAL_45_MIN,
                                                  StrId::STR_GOAL_60_MIN};
  static constexpr StrId KEYBOARD_STYLE_VALUES[] = {StrId::STR_KB_STYLE_STANDARD, StrId::STR_KB_STYLE_HUFFMAN,
                                                    StrId::STR_KB_STYLE_DPAD_QWERTY};
  static constexpr StrId STATUS_BAR_BUTTON_HINTS_VALUES[] = {
      StrId::STR_STATE_OFF, StrId::STR_STATUS_BAR_HINTS_INLINE, StrId::STR_STATUS_BAR_HINTS_ALIGNED};
  static constexpr StrId CLOCK_FORMAT_VALUES[] = {StrId::STR_CLOCK_FORMAT_24H, StrId::STR_CLOCK_FORMAT_12H};
  static constexpr StrId CLOCK_DST_VALUES[] = {StrId::STR_CLOCK_DST_AUTO, StrId::STR_STATE_ON, StrId::STR_STATE_OFF};
  static constexpr StrId HUB_TOP_BAR_VALUES[] = {StrId::STR_HUB_HEADER_FULL, StrId::STR_HUB_HEADER_VERSION,
                                                 StrId::STR_STATE_OFF};
  static constexpr StrId READER_CRISPNESS_VALUES[] = {StrId::STR_READER_CRISPNESS_SOFT,
                                                      StrId::STR_READER_CRISPNESS_BALANCED,
                                                      StrId::STR_READER_CRISPNESS_CRISP,
                                                      StrId::STR_READER_CRISPNESS_MAX};
  static constexpr StrId DEFAULT_READER_IMAGES_VALUES[] = {StrId::STR_READER_OPT_FILEREADER, StrId::STR_CROSSPOINT};
  static constexpr StrId DEFAULT_READER_CBZ_VALUES[] = {StrId::STR_READER_OPT_FILEREADER_RTL,
                                                        StrId::STR_READER_OPT_FILEREADER_LTR};
  static constexpr StrId DEFAULT_READER_PDF_VALUES[] = {StrId::STR_READER_OPT_PDF_AUTO, StrId::STR_READER_OPT_PDF_TEXT,
                                                        StrId::STR_READER_OPT_PDF_IMAGES};
  static constexpr StrId DEFAULT_READER_TEXT_CODE_VALUES[] = {StrId::STR_READER_OPT_FILEREADER, StrId::STR_CROSSPOINT};

  const auto emit = [visit, context](auto&& info) { emitSetting(visit, context, info); };
  // --- Display ---
  emit(SettingInfo::StaticEnum(StrId::STR_SLEEP_SCREEN, &CrossPointSettings::sleepScreen, SLEEP_SCREEN_VALUES,
                               "sleepScreen", StrId::STR_CAT_DISPLAY));
  emit(SettingInfo::StaticEnum(StrId::STR_SLEEP_COVER_MODE, &CrossPointSettings::sleepScreenCoverMode,
                               COVER_MODE_VALUES, "sleepScreenCoverMode", StrId::STR_CAT_DISPLAY));
  emit(SettingInfo::StaticEnum(StrId::STR_SLEEP_COVER_FILTER, &CrossPointSettings::sleepScreenCoverFilter,
                               COVER_FILTER_VALUES, "sleepScreenCoverFilter", StrId::STR_CAT_DISPLAY));
  // Persisted on every board; isHiddenOnDevice() drops it where Fast and Complete are the same clean.
  emit(SettingInfo::StaticEnum(StrId::STR_SLEEP_SCREEN_REFRESH, &CrossPointSettings::sleepScreenRefresh,
                               SLEEP_REFRESH_VALUES, "sleepScreenRefresh", StrId::STR_CAT_DISPLAY));
  emit(SettingInfo::StaticEnum(StrId::STR_QUICK_RESUME_TIMEOUT, &CrossPointSettings::quickResumeSleepScreen,
                               OFF_ON_VALUES, "quickResumeSleepScreen", StrId::STR_CAT_DISPLAY));
  emit(SettingInfo::StaticEnum(StrId::STR_HIDE_BATTERY, &CrossPointSettings::hideBatteryPercentage,
                               HIDE_BATTERY_VALUES, "hideBatteryPercentage", StrId::STR_CAT_DISPLAY));
  emit(SettingInfo::StaticEnum(StrId::STR_REFRESH_FREQ, &CrossPointSettings::refreshFrequency, REFRESH_FREQ_VALUES,
                               "refreshFrequency", StrId::STR_CAT_DISPLAY));
  emit(buildHomeThemeSetting());
  emit(SettingInfo::StaticEnum(StrId::STR_HUB_TOP_BAR, &CrossPointSettings::hubTopBar, HUB_TOP_BAR_VALUES, "hubTopBar",
                               StrId::STR_CAT_DISPLAY));
  emit(SettingInfo::Toggle(StrId::STR_EFFICIENT_MODE, &CrossPointSettings::efficientMode, "efficientMode",
                           StrId::STR_CAT_DISPLAY));
  if (!BoardConfig::hasTouch()) {
    auto fadingFix = SettingInfo::Toggle(StrId::STR_SUNLIGHT_FADING_FIX, &CrossPointSettings::fadingFix, "fadingFix",
                                         StrId::STR_CAT_DISPLAY);
    // Keep it persisted, but do not offer it where the renderer ignores it.
    if (!CrossPointSettings::fadingFixSupported()) fadingFix.withWebHidden();
    emit(std::move(fadingFix));

    auto fastUi = SettingInfo::Toggle(StrId::STR_FAST_UI_REFRESH, &CrossPointSettings::fastUiRefresh, "fastUiRefresh",
                                      StrId::STR_CAT_DISPLAY);
    if (!CrossPointSettings::fastUiRefreshSupported()) fastUi.withWebHidden();
    emit(std::move(fastUi));
  }
#if FREEINK_CAP_FRONTLIGHT
  emit(SettingInfo::Toggle(StrId::STR_RESTORE_LIGHT_ON_WAKE, &CrossPointSettings::frontlightRestoreOnWake,
                           "frontlightRestoreOnWake", StrId::STR_CAT_DISPLAY));
#endif
  // Night mode = inverted output polarity everywhere (ActivityManager
  // applies it to every activity), so it lives in the Display category.
  emit(SettingInfo::Toggle(StrId::STR_NIGHT_MODE, &CrossPointSettings::screenInverted, "screenInverted",
                           StrId::STR_CAT_DISPLAY));

  // --- Reader ---
  // Built-in font-family entry. Replaced per-call with a registry-aware
  // version when SD fonts are installed.
  emit(SettingInfo::StaticEnum(StrId::STR_FONT_FAMILY, &CrossPointSettings::fontFamily, BUILTIN_FONT_VALUES,
                               "fontFamily", StrId::STR_CAT_READER)
           .withTextSettings());
  // Placeholder: the selectable sizes depend on the active font family, so
  // UI callers replace this entry with buildFontSizeSetting(). It only
  // fixes the setting's position in the Reader category.
  emit(SettingInfo::StaticEnum(StrId::STR_FONT_SIZE, nullptr, {}, "fontSize", StrId::STR_CAT_READER)
           .withTextSettings());
  // "lineHeight": fromJson() moves older "lineSpacing" saves up one slot for the added 1.0.
  emit(SettingInfo::StaticEnum(StrId::STR_LINE_SPACING, &CrossPointSettings::lineSpacing, LINE_SPACING_IDS,
                               "lineHeight", StrId::STR_CAT_READER)
           .withTextSettings());
  emit(SettingInfo::Value(StrId::STR_WORD_SPACING, &CrossPointSettings::wordSpacing,
                          {CrossPointSettings::WORD_SPACING_MIN, CrossPointSettings::WORD_SPACING_MAX,
                           CrossPointSettings::WORD_SPACING_STEP},
                          "wordSpacing", StrId::STR_CAT_READER)
           .withTextSettings());
  emit(SettingInfo::StaticEnum(StrId::STR_CHARACTER_SPACING, &CrossPointSettings::characterSpacing,
                               CHAR_SPACING_VALUES, "characterSpacing", StrId::STR_CAT_READER)
           .withTextSettings());
  emit(SettingInfo::Value(StrId::STR_HORIZONTAL_MARGIN, &CrossPointSettings::screenMarginHorizontal,
                          {CrossPointSettings::SCREEN_MARGIN_MIN, CrossPointSettings::SCREEN_MARGIN_MAX,
                           CrossPointSettings::SCREEN_MARGIN_STEP},
                          "screenMarginHorizontal", StrId::STR_CAT_READER)
           .withTextSettings());
  emit(SettingInfo::Value(StrId::STR_VERTICAL_MARGIN, &CrossPointSettings::screenMarginVertical,
                          {CrossPointSettings::SCREEN_MARGIN_MIN, CrossPointSettings::SCREEN_MARGIN_MAX,
                           CrossPointSettings::SCREEN_MARGIN_STEP},
                          "screenMarginVertical", StrId::STR_CAT_READER)
           .withTextSettings());
  emit(SettingInfo::StaticEnum(StrId::STR_PARA_ALIGNMENT, &CrossPointSettings::paragraphAlignment, PARA_ALIGN_VALUES,
                               "paragraphAlignment", StrId::STR_CAT_READER)
           .withTextSettings());
  emit(SettingInfo::Toggle(StrId::STR_EMBEDDED_STYLE, &CrossPointSettings::embeddedStyle, "embeddedStyle",
                           StrId::STR_CAT_READER)
           .withTextSettings());
#if CROSSPOINT_VECTOR_FONTS
  emit(SettingInfo::StaticEnum(StrId::STR_PUBLISHER_FONTS, &CrossPointSettings::publisherFonts, PUBLISHER_FONT_VALUES,
                               "publisherFonts", StrId::STR_CAT_READER)
           .withTextSettings());
#endif
  emit(SettingInfo::Toggle(StrId::STR_FOCUS_READING, &CrossPointSettings::focusReadingEnabled, "focusReadingEnabled",
                           StrId::STR_CAT_READER)
           .withTextSettings());
  emit(SettingInfo::Toggle(StrId::STR_HYPHENATION, &CrossPointSettings::hyphenationEnabled, "hyphenationEnabled",
                           StrId::STR_CAT_READER)
           .withTextSettings());
  emit(SettingInfo::StaticEnum(StrId::STR_ORIENTATION, &CrossPointSettings::orientation, ORIENTATION_VALUES,
                               "orientation", StrId::STR_CAT_READER));
  emit(SettingInfo::Toggle(StrId::STR_EXTRA_SPACING, &CrossPointSettings::extraParagraphSpacing,
                           "extraParagraphSpacing", StrId::STR_CAT_READER)
           .withTextSettings());
  emit(SettingInfo::Value(StrId::STR_PARAGRAPH_INDENTATION, &CrossPointSettings::paragraphIndentSpaces, {0, 5, 1},
                          "paragraphIndentSpaces", StrId::STR_CAT_READER)
           .withTextSettings());
  emit(SettingInfo::Toggle(StrId::STR_TEXT_AA, &CrossPointSettings::textAntiAliasing, "textAntiAliasing",
                           StrId::STR_CAT_READER)
           .withTextSettings());
  emit(SettingInfo::StaticEnum(StrId::STR_READER_CRISPNESS, &CrossPointSettings::readerCrispness,
                               READER_CRISPNESS_VALUES, "readerCrispness", StrId::STR_CAT_READER));
  emit(SettingInfo::StaticEnum(StrId::STR_IMAGES, &CrossPointSettings::imageRendering, IMAGE_RENDER_VALUES,
                               "imageRendering", StrId::STR_CAT_READER));
  emit(SettingInfo::StaticEnum(StrId::STR_READER_MENU_STYLE, &CrossPointSettings::readerMenuStyle, READER_MENU_VALUES,
                               "readerMenuStyle", StrId::STR_CAT_READER));
  emit(SettingInfo::Toggle(StrId::STR_SAVE_VOCABULARY_LOOKUPS, &CrossPointSettings::vocabularyHistoryEnabled,
                           "vocabularyHistoryEnabled", StrId::STR_CAT_READER));
  // Labels follow readingstats::GOAL_MINUTES.
  emit(SettingInfo::StaticEnum(StrId::STR_READING_GOAL, &CrossPointSettings::readingGoal, READING_GOAL_VALUES,
                               "readingGoal", StrId::STR_CAT_READER));
  // Default readers per filetype group (formats unsupported by CrossPoint default to FileReader).
  emit(SettingInfo::StaticEnum(StrId::STR_DEFAULT_READER_IMAGES, &CrossPointSettings::defaultReaderImages,
                               DEFAULT_READER_IMAGES_VALUES, "defaultReaderImages", StrId::STR_CAT_READER));
  emit(SettingInfo::StaticEnum(StrId::STR_DEFAULT_READER_CBZ, &CrossPointSettings::defaultReaderCbz,
                               DEFAULT_READER_CBZ_VALUES, "defaultReaderCbz", StrId::STR_CAT_READER));
  emit(SettingInfo::StaticEnum(StrId::STR_DEFAULT_READER_PDF, &CrossPointSettings::defaultReaderPdf,
                               DEFAULT_READER_PDF_VALUES, "defaultReaderPdf", StrId::STR_CAT_READER));
  emit(SettingInfo::StaticEnum(StrId::STR_DEFAULT_READER_TEXT_CODE, &CrossPointSettings::defaultReaderTextCode,
                               DEFAULT_READER_TEXT_CODE_VALUES, "defaultReaderTextCode", StrId::STR_CAT_READER));
  // --- Controls ---
#if FREEINK_CAP_HAPTIC
  emit(SettingInfo::StaticEnum(StrId::STR_VIBRATION, &CrossPointSettings::vibration, VIBRATION_VALUES, "vibration",
                               StrId::STR_CAT_CONTROLS));
  emit(SettingInfo::StaticEnum(StrId::STR_HAPTIC_INTENSITY, &CrossPointSettings::hapticIntensity,
                               HAPTIC_INTENSITY_VALUES, "hapticIntensity", StrId::STR_CAT_CONTROLS));
#endif
  emit(SettingInfo::StaticEnum(StrId::STR_MENU_SIDE_KEYS, &CrossPointSettings::menuNavAxis, MENU_NAV_AXIS_VALUES,
                               "menuNavAxis", StrId::STR_CAT_CONTROLS));
  emit(SettingInfo::StaticEnum(StrId::STR_SIDE_BTN_LAYOUT, &CrossPointSettings::sideButtonLayout, SIDE_BTN_VALUES,
                               "sideButtonLayout", StrId::STR_CAT_CONTROLS));
#if FREEINK_DEVICE_PICCO
  emit(SettingInfo::StaticEnum(StrId::STR_SLIDE_SWITCH, &CrossPointSettings::slideSwitchAction, SLIDE_SWITCH_VALUES,
                               "slideSwitchAction", StrId::STR_CAT_CONTROLS));
#endif
  // The reader menu style stays available on button boards (the toolbar
  // chrome is button-navigable); only the touch controls are hidden.
  if (BoardConfig::hasTouch()) {
    emit(SettingInfo::Toggle(StrId::STR_TOUCH_READER_CONTROLS, &CrossPointSettings::touchReaderControls,
                             "touchReaderControls", StrId::STR_CAT_CONTROLS));
    emit(SettingInfo::StaticEnum(StrId::STR_TOUCH_WORD_SELECTION, &CrossPointSettings::touchWordSelection,
                                 TOUCH_WORD_SELECTION_VALUES, "touchWordSelection", StrId::STR_CAT_CONTROLS));
    emit(SettingInfo::StaticEnum(StrId::STR_TOUCH_PALM_MARGIN, &CrossPointSettings::touchPalmMargin,
                                 TOUCH_PALM_MARGIN_VALUES, "touchPalmMargin", StrId::STR_CAT_CONTROLS));
    emit(SettingInfo::StaticEnum(StrId::STR_NEXT_PAGE_GESTURE, &CrossPointSettings::pageTurnGesture,
                                 PAGE_GESTURE_VALUES, "pageTurnGesture", StrId::STR_CAT_CONTROLS));
    emit(SettingInfo::StaticEnum(StrId::STR_PREV_PAGE_GESTURE, &CrossPointSettings::previousPageGesture,
                                 PAGE_GESTURE_VALUES, "previousPageGesture", StrId::STR_CAT_CONTROLS));
#if FREEINK_CAP_FRONTLIGHT
    emit(SettingInfo::Toggle(StrId::STR_EDGE_LIGHT_SWIPE, &CrossPointSettings::frontlightEdgeSwipe,
                             "frontlightEdgeSwipe", StrId::STR_CAT_CONTROLS));
#endif
  }
  // The reader-menu gesture choice only makes sense where the menu stays
  // reachable without the tap and the bottom edge is free (the capacitive
  // Home key); everywhere else the bottom-edge up-swipe is Home and the
  // center tap is the primary path, so the setting stays at its Tap default.
  // Persisted under the legacy "tapForReaderMenu" key: old saves map
  // 0 = Off, 1 = Tap.
  if (BoardConfig::hasHomeKey())
    emit(SettingInfo::StaticEnum(StrId::STR_SHOW_READER_MENU, &CrossPointSettings::showReaderMenu,
                                 SHOW_READER_MENU_VALUES, "tapForReaderMenu", StrId::STR_CAT_CONTROLS));
  if (!BoardConfig::hasTouch()) {
    if (BoardConfig::hasHorizontalKeys()) emit(buildFrontButtonPresetSetting());
    emit(SettingInfo::Toggle(StrId::STR_FRONT_BTN_FOLLOW_ORIENTATION, &CrossPointSettings::frontButtonFollowOrientation,
                             "frontButtonFollowOrientation", StrId::STR_CAT_CONTROLS));
  }
  emit(SettingInfo::Toggle(StrId::STR_SIDE_BTN_FOLLOW_ORIENTATION, &CrossPointSettings::sideButtonFollowOrientation,
                           "sideButtonFollowOrientation", StrId::STR_CAT_CONTROLS));
  emit(SettingInfo::StaticEnum(StrId::STR_LONG_PRESS_BEHAVIOR, &CrossPointSettings::longPressButtonBehavior,
                               LONG_PRESS_VALUES, "longPressButtonBehavior", StrId::STR_CAT_CONTROLS));
  emit(buildLongPressMenuSetting());
  if (CrossPointSettings::hasPowerDoubleClick()) emit(buildDoublePowerButtonSetting());
  emit(buildShortPowerButtonSetting());
  // Always persisted; isHiddenOnDevice() hides it when the IMU probe fails.
  emit(SettingInfo::StaticEnum(StrId::STR_TILT_PAGE_TURN, &CrossPointSettings::tiltPageTurn, TILT_VALUES,
                               "tiltPageTurn", StrId::STR_CAT_CONTROLS));
  if (!BoardConfig::hasTouch())
    emit(SettingInfo::Toggle(StrId::STR_BACK_SHORT_TO_FILE_BROWSER, &CrossPointSettings::backShortToFileBrowser,
                             "backShortToFileBrowser", StrId::STR_CAT_CONTROLS));

  // Persisted here; set from the Connectivity -> Plugins popup.
  emit(SettingInfo::Toggle(StrId::STR_PLUGINS, &CrossPointSettings::pluginsEnabled, "pluginsEnabled").withWebHidden());
  emit(SettingInfo::Toggle(StrId::STR_PLUGIN_HUB, &CrossPointSettings::pluginHubPromptHidden, "pluginHubPromptHidden")
           .withWebHidden());

  // --- System ---
  if (!BoardConfig::hasTouch()) {
    emit(SettingInfo::StaticEnum(StrId::STR_KEYBOARD_STYLE, &CrossPointSettings::keyboardStyle, KEYBOARD_STYLE_VALUES,
                                 "keyboardStyle", StrId::STR_CAT_SYSTEM));
  }
  emit(SettingInfo::Value(
      StrId::STR_TIME_TO_SLEEP, &CrossPointSettings::sleepTimeoutMinutes,
      {CrossPointSettings::MIN_SLEEP_TIMEOUT_MINUTES, CrossPointSettings::MAX_SLEEP_TIMEOUT_MINUTES, 1},
      "sleepTimeoutMinutes", StrId::STR_CAT_SYSTEM));
  emit(SettingInfo::Toggle(StrId::STR_SHOW_HIDDEN_FILES, &CrossPointSettings::showHiddenFiles, "showHiddenFiles",
                           StrId::STR_CAT_SYSTEM));
  emit(SettingInfo::Toggle(StrId::STR_SHOW_FILE_EXTENSIONS, &CrossPointSettings::showFileExtensions,
                           "showFileExtensions", StrId::STR_CAT_SYSTEM));
  emit(SettingInfo::Toggle(StrId::STR_LIBRARY_USE_METADATA, &CrossPointSettings::libraryUseMetadata,
                           "libraryUseMetadata", StrId::STR_CAT_SYSTEM));
  emit(SettingInfo::Toggle(StrId::STR_LIBRARY_RECENT_OPENED_ONLY, &CrossPointSettings::libraryRecentOpenedOnly,
                           "libraryRecentOpenedOnly", StrId::STR_CAT_SYSTEM));
  emit(SettingInfo::Toggle(StrId::STR_REMOVE_READ_FROM_RECENTS, &CrossPointSettings::removeReadBooksFromRecents,
                           "removeReadBooksFromRecents", StrId::STR_CAT_SYSTEM));
  emit(SettingInfo::Toggle(StrId::STR_MOVE_FINISHED_TO_READ, &CrossPointSettings::moveFinishedToReadFolder,
                           "moveFinishedToReadFolder", StrId::STR_CAT_SYSTEM));

  // Hotspot name suffix ("CrossDeck-<id>"). The offset persists it with the
  // other settings; the getter/setter create a random id on first use and keep
  // edits to characters a Wi-Fi name and its QR code can carry.
  {
    auto hotspot = SettingInfo::String(StrId::STR_HOTSPOT_NAME, &SETTINGS.hotspotId[0], sizeof(SETTINGS.hotspotId),
                                       "hotspotId", StrId::STR_SETTINGS_NETWORK);
    hotspot.stringGetter = +[]() -> std::string { return std::string(hotspot_identity::id()); };
    hotspot.stringSetter = +[](const std::string& v) { hotspot_identity::setId(v); };
    emit(std::move(hotspot));
  }

  // OPDS download options: category-less, so neither the device Settings
  // screen nor the web settings cards list them; both OPDS server screens do.
  emit(SettingInfo::String(StrId::STR_OPDS_DOWNLOAD_FOLDER, &SETTINGS.opdsDownloadFolder[0],
                           sizeof(SETTINGS.opdsDownloadFolder), "opdsDownloadFolder"));
  emit(SettingInfo::StaticEnum(StrId::STR_OPDS_FILENAME_FORMAT, &CrossPointSettings::opdsFilenameFormat,
                               OPDS_FILENAME_VALUES, "opdsFilenameFormat"));

  // Frontlight quick-panel state: the swipe panel owns it on the device, and
  // its category is a web group only, so the device Settings screen leaves it out.
  emit(SettingInfo::Value(StrId::STR_BRIGHTNESS, &CrossPointSettings::frontlightBrightness, {0, 100, 5},
                          "frontlightBrightness", StrId::STR_FRONTLIGHT));
#if FREEINK_CAP_WARMLIGHT
  emit(SettingInfo::Value(StrId::STR_WARMTH, &CrossPointSettings::frontlightWarmth, {0, 100, 5}, "frontlightWarmth",
                          StrId::STR_FRONTLIGHT));
#endif
  emit(SettingInfo::Toggle(StrId::STR_FRONTLIGHT, &CrossPointSettings::frontlightOn, "frontlightOn",
                           StrId::STR_FRONTLIGHT));

  // --- KOReader Sync (web-only, uses KOReaderCredentialStore) ---
  // Decay non-capturing lambdas to function pointers (+) so all entries share
  // one std::function _Function_handler instantiation per signature.
  emit(SettingInfo::DynamicString(
      StrId::STR_KOREADER_USERNAME, +[]() -> std::string { return KOREADER_STORE.getUsername(); },
      +[](const std::string& v) {
        KOREADER_STORE.setCredentials(v, KOREADER_STORE.getPassword());
        KOREADER_STORE.saveToFile();
      },
      "koUsername", StrId::STR_KOREADER_SYNC));
  emit(SettingInfo::DynamicString(
           StrId::STR_KOREADER_PASSWORD, +[]() -> std::string { return KOREADER_STORE.getPassword(); },
           +[](const std::string& v) {
             KOREADER_STORE.setCredentials(KOREADER_STORE.getUsername(), v);
             KOREADER_STORE.saveToFile();
           },
           "koPassword", StrId::STR_KOREADER_SYNC)
           .withObfuscated());
  emit(SettingInfo::DynamicString(
      StrId::STR_SYNC_SERVER_URL, +[]() -> std::string { return KOREADER_STORE.getServerUrl(); },
      +[](const std::string& v) {
        KOREADER_STORE.setServerUrl(v);
        KOREADER_STORE.saveToFile();
      },
      "koServerUrl", StrId::STR_KOREADER_SYNC));
  emit(SettingInfo::DynamicString(
      StrId::STR_KOREADER_CUSTOM_HEADER_1_NAME,
      +[]() -> std::string { return KOREADER_STORE.getCustomHeaders()[0].name; },
      +[](const std::string& v) {
        KOREADER_STORE.setCustomHeader(0, v, KOREADER_STORE.getCustomHeaders()[0].value);
        KOREADER_STORE.saveToFile();
      },
      "koHeader1Name", StrId::STR_KOREADER_SYNC));
  emit(SettingInfo::DynamicString(
           StrId::STR_KOREADER_CUSTOM_HEADER_1_VALUE,
           +[]() -> std::string { return KOREADER_STORE.getCustomHeaders()[0].value; },
           +[](const std::string& v) {
             KOREADER_STORE.setCustomHeader(0, KOREADER_STORE.getCustomHeaders()[0].name, v);
             KOREADER_STORE.saveToFile();
           },
           "koHeader1Value", StrId::STR_KOREADER_SYNC)
           .withObfuscated());
  emit(SettingInfo::DynamicString(
      StrId::STR_KOREADER_CUSTOM_HEADER_2_NAME,
      +[]() -> std::string { return KOREADER_STORE.getCustomHeaders()[1].name; },
      +[](const std::string& v) {
        KOREADER_STORE.setCustomHeader(1, v, KOREADER_STORE.getCustomHeaders()[1].value);
        KOREADER_STORE.saveToFile();
      },
      "koHeader2Name", StrId::STR_KOREADER_SYNC));
  emit(SettingInfo::DynamicString(
           StrId::STR_KOREADER_CUSTOM_HEADER_2_VALUE,
           +[]() -> std::string { return KOREADER_STORE.getCustomHeaders()[1].value; },
           +[](const std::string& v) {
             KOREADER_STORE.setCustomHeader(1, KOREADER_STORE.getCustomHeaders()[1].name, v);
             KOREADER_STORE.saveToFile();
           },
           "koHeader2Value", StrId::STR_KOREADER_SYNC)
           .withObfuscated());
  emit(SettingInfo::StaticDynamicEnum(
      StrId::STR_SERVER_TYPE, SERVER_TYPE_VALUES,
      +[]() -> uint8_t { return static_cast<uint8_t>(KOREADER_STORE.getServerType()); },
      +[](uint8_t v) {
        KOREADER_STORE.setServerType(static_cast<KOReaderServerType>(v));
        KOREADER_STORE.saveToFile();
      },
      "koServerType", StrId::STR_KOREADER_SYNC));
  emit(SettingInfo::StaticDynamicEnum(
      StrId::STR_DOCUMENT_MATCHING, DOC_MATCH_VALUES,
      +[]() -> uint8_t { return static_cast<uint8_t>(KOREADER_STORE.getMatchMethod()); },
      +[](uint8_t v) {
        KOREADER_STORE.setMatchMethod(static_cast<DocumentMatchMethod>(v));
        KOREADER_STORE.saveToFile();
      },
      "koMatchMethod", StrId::STR_KOREADER_SYNC));
  emit(SettingInfo::StaticDynamicEnum(
      StrId::STR_SEND_METADATA, OFF_ON_VALUES,
      +[]() -> uint8_t { return static_cast<uint8_t>(KOREADER_STORE.getSendMetadata()); },
      +[](uint8_t v) {
        KOREADER_STORE.setSendMetadata(v != 0);
        KOREADER_STORE.saveToFile();
      },
      "koSendMetadata", StrId::STR_KOREADER_SYNC));
  emit(SettingInfo::StaticDynamicEnum(
      StrId::STR_SYNC_BEHAVIOR, SYNC_BEHAVIOR_VALUES,
      +[]() -> uint8_t { return static_cast<uint8_t>(KOREADER_STORE.getSyncBehavior()); },
      +[](uint8_t v) {
        KOREADER_STORE.setSyncBehavior(static_cast<KOReaderSyncBehavior>(v));
        KOREADER_STORE.saveToFile();
      },
      "koSyncBehavior", StrId::STR_KOREADER_SYNC));
  emit(SettingInfo::StaticDynamicEnum(
      StrId::STR_SYNC_CLIPPINGS, OFF_ON_VALUES,
      +[]() -> uint8_t { return static_cast<uint8_t>(KOREADER_STORE.getSyncClippings()); },
      +[](uint8_t v) {
        if (KOREADER_STORE.getSyncClippings() == (v != 0)) return;
        KOREADER_STORE.setSyncClippings(v != 0);
        KOREADER_STORE.saveToFile();
      },
      "koSyncClippings", StrId::STR_KOREADER_SYNC));
  emit(SettingInfo::StaticDynamicEnum(
      StrId::STR_SYNC_ON_SLEEP, OFF_ON_VALUES,
      +[]() -> uint8_t { return static_cast<uint8_t>(KOREADER_STORE.getSyncOnSleep()); },
      +[](uint8_t v) {
        if (KOREADER_STORE.getSyncOnSleep() == (v != 0)) return;
        KOREADER_STORE.setSyncOnSleep(v != 0);
        KOREADER_STORE.saveToFile();
      },
      "koSyncOnSleep", StrId::STR_KOREADER_SYNC));
  // --- Status Bar Settings (web-only, uses StatusBarSettingsActivity) ---
  emit(SettingInfo::StaticEnum(StrId::STR_STATUS_BAR_BUTTON_HINTS, &CrossPointSettings::statusBarButtonHints,
                               STATUS_BAR_BUTTON_HINTS_VALUES, "statusBarButtonHints",
                               StrId::STR_CUSTOMISE_STATUS_BAR));
  emit(SettingInfo::Toggle(StrId::STR_CHAPTER_PAGE_COUNT, &CrossPointSettings::statusBarChapterPageCount,
                           "statusBarChapterPageCount", StrId::STR_CUSTOMISE_STATUS_BAR));
  emit(SettingInfo::Toggle(StrId::STR_BOOK_PROGRESS_PERCENTAGE, &CrossPointSettings::statusBarBookProgressPercentage,
                           "statusBarBookProgressPercentage", StrId::STR_CUSTOMISE_STATUS_BAR));
  emit(SettingInfo::StaticEnum(StrId::STR_PROGRESS_BAR, &CrossPointSettings::statusBarProgressBar,
                               BOOK_CHAPTER_HIDE_VALUES, "statusBarProgressBar", StrId::STR_CUSTOMISE_STATUS_BAR));
  emit(SettingInfo::StaticEnum(StrId::STR_PROGRESS_BAR_THICKNESS, &CrossPointSettings::statusBarProgressBarThickness,
                               PROGRESS_THICKNESS_VALUES, "statusBarProgressBarThickness",
                               StrId::STR_CUSTOMISE_STATUS_BAR));
  emit(SettingInfo::StaticEnum(StrId::STR_TITLE, &CrossPointSettings::statusBarTitle, BOOK_CHAPTER_HIDE_VALUES,
                               "statusBarTitle", StrId::STR_CUSTOMISE_STATUS_BAR));
  emit(SettingInfo::Toggle(StrId::STR_BATTERY, &CrossPointSettings::statusBarBattery, "statusBarBattery",
                           StrId::STR_CUSTOMISE_STATUS_BAR));
  emit(SettingInfo::StaticEnum(StrId::STR_XTC_STATUS_BAR, &CrossPointSettings::xtcStatusBarMode, XTC_STATUS_BAR_VALUES,
                               "xtcStatusBarMode", StrId::STR_CUSTOMISE_STATUS_BAR));
  // Clock entries (persistence + web settings; the device UI is
  // ClockSettingsActivity under System settings).
  emit(SettingInfo::StaticEnum(StrId::STR_CLOCK, &CrossPointSettings::statusBarClock, STATUS_BAR_CLOCK_VALUES,
                               "statusBarClock", StrId::STR_CUSTOMISE_STATUS_BAR));
  // LEGACY: retired quarter-hour UTC offset (biased by 48). Persisted so
  // timezones::activeIndex() can migrate it into clockTimezone.
  emit(SettingInfo::Value(StrId::STR_CLOCK, &CrossPointSettings::clockUtcOffsetQ, {0, 104, 1}, "clockUtcOffsetQ",
                          StrId::STR_CUSTOMISE_STATUS_BAR)
           .withWebHidden());
  emit(SettingInfo::StaticEnum(StrId::STR_CLOCK_FORMAT, &CrossPointSettings::clockFormat, CLOCK_FORMAT_VALUES,
                               "clockFormat", StrId::STR_CUSTOMISE_STATUS_BAR));
  // Index into the append-only table in src/util/Timezones.cpp; 255 = unset.
  // Web-hidden: a raw index is unusable there; the device has a picker.
  emit(SettingInfo::Value(StrId::STR_TIMEZONE, &CrossPointSettings::clockTimezone, {0, 255, 1}, "clockTimezone",
                          StrId::STR_CUSTOMISE_STATUS_BAR)
           .withWebHidden());
  emit(SettingInfo::StaticEnum(StrId::STR_CLOCK_DST, &CrossPointSettings::clockDst, CLOCK_DST_VALUES, "clockDst",
                               StrId::STR_CUSTOMISE_STATUS_BAR));
  emit(SettingInfo::Toggle(StrId::STR_CLOCK_IN_HEADER, &CrossPointSettings::clockShowInHeader, "clockShowHeader",
                           StrId::STR_CUSTOMISE_STATUS_BAR));
  // Persistence flag for NTP debounce. Resetting from the web UI forces a re-sync
  // on next WiFi connect, which is useful when crossing time zones.
  emit(SettingInfo::Toggle(StrId::STR_CLOCK_SYNCED, &CrossPointSettings::clockHasBeenSynced, "clockHasBeenSynced",
                           StrId::STR_CUSTOMISE_STATUS_BAR));
  if (BoardConfig::hasHomeKey()) {
    for (unsigned i = 0; i < 3; ++i) {
      emit(SettingInfo::StaticEnum(home_button::GESTURE_LABELS[i], home_button::FIELDS[i], home_button::ACTION_LABELS,
                                   home_button::KEYS[i], StrId::STR_CAT_CONTROLS));
    }
  }
}

size_t countBaseSettings() {
  size_t count = 0;
  forEachBaseSetting([](void* context, SettingInfo&) { ++*static_cast<size_t*>(context); }, &count);
  return count;
}

std::vector<ShortPowerButtonOption> shortPowerButtonOptions() {
  std::vector<ShortPowerButtonOption> options = {{StrId::STR_IGNORE, CrossPointSettings::IGNORE},
                                                 {StrId::STR_SLEEP, CrossPointSettings::SLEEP},
                                                 {StrId::STR_PAGE_TURN, CrossPointSettings::PAGE_TURN},
                                                 {StrId::STR_FORCE_REFRESH, CrossPointSettings::FORCE_REFRESH},
                                                 {StrId::STR_FOOTNOTES, CrossPointSettings::FOOTNOTES}};
  options.reserve(CrossPointSettings::SHORT_PWRBTN_COUNT);
  if (BoardConfig::hasTouch()) {
    options.push_back({StrId::STR_CONFIRM, CrossPointSettings::PWR_CONFIRM});
  } else {
    options.push_back({StrId::STR_BACK_HOME, CrossPointSettings::PWR_BACK_HOME});
    options.push_back({StrId::STR_SAVE_CLIPPING, CrossPointSettings::CREATE_CLIPPING});
  }
  if (BoardConfig::hasTouch() && (!BoardConfig::hasHomeKey() || BoardConfig::isEegoA4())) {
    options.push_back({StrId::STR_BOOKMARK_OPTION, CrossPointSettings::PWR_BOOKMARK});
    options.push_back({StrId::STR_KOSYNC, CrossPointSettings::PWR_SYNC});
    options.push_back({StrId::STR_READER_MENU, CrossPointSettings::PWR_READER_MENU});
  }
  return options;
}

std::vector<StrId> buildShortPowerButtonValues() {
  std::vector<StrId> values;
  for (const auto& option : shortPowerButtonOptions()) values.push_back(option.label);
  return values;
}

uint8_t shortPowerButtonDisplayValue() {
  const auto options = shortPowerButtonOptions();
  for (size_t i = 0; i < options.size(); i++) {
    if (options[i].value == SETTINGS.shortPwrBtn) return static_cast<uint8_t>(i);
  }
  return CrossPointSettings::IGNORE;
}

void setShortPowerButtonFromDisplayValue(const uint8_t displayValue) {
  const auto options = shortPowerButtonOptions();
  SETTINGS.shortPwrBtn = displayValue < options.size() ? options[displayValue].value : CrossPointSettings::IGNORE;
}

SettingInfo buildShortPowerButtonSetting() {
  return SettingInfo::DynamicEnum(StrId::STR_SHORT_PWR_BTN, buildShortPowerButtonValues(),
                                  +shortPowerButtonDisplayValue, +setShortPowerButtonFromDisplayValue, "shortPwrBtn",
                                  StrId::STR_CAT_CONTROLS);
}

std::vector<ShortPowerButtonOption> doublePowerButtonOptions() {
  auto options = shortPowerButtonOptions();
  if (Frontlight.present()) options.push_back({StrId::STR_FRONTLIGHT, CrossPointSettings::PWR_FRONTLIGHT});
  return options;
}

SettingInfo buildDoublePowerButtonSetting() {
  std::vector<StrId> labels;
  labels.reserve(CrossPointSettings::SHORT_PWRBTN_COUNT);
  for (const auto& option : doublePowerButtonOptions()) labels.push_back(option.label);
  return SettingInfo::DynamicEnum(
      StrId::STR_POWER_DOUBLE_CLICK, std::move(labels),
      +[]() -> uint8_t {
        const auto options = doublePowerButtonOptions();
        for (size_t i = 0; i < options.size(); ++i) {
          if (options[i].value == SETTINGS.doublePwrBtn) return static_cast<uint8_t>(i);
        }
        return 0;
      },
      +[](uint8_t value) {
        const auto options = doublePowerButtonOptions();
        SETTINGS.doublePwrBtn = value < options.size() ? options[value].value : CrossPointSettings::IGNORE;
      },
      "doublePwrBtn", StrId::STR_CAT_CONTROLS);
}

std::vector<HomeThemeOption> homeThemeOptions() {
  std::vector<HomeThemeOption> options = {
      {StrId::STR_HUB_THEME, CrossPointSettings::HUB},
      {StrId::STR_THEME_CLASSIC, CrossPointSettings::CLASSIC},
      {StrId::STR_THEME_LYRA, CrossPointSettings::LYRA},
      {StrId::STR_THEME_LYRA_EXTENDED, CrossPointSettings::LYRA_3_COVERS},
      {StrId::STR_THEME_ROUNDEDRAFF, CrossPointSettings::ROUNDEDRAFF},
  };
  if (UITheme::supportsCoverGrid()) {
    options.push_back({StrId::STR_THEME_COVER_GRID, CrossPointSettings::COVER_GRID});
  }
  return options;
}

SettingInfo buildFrontButtonPresetSetting() {
  std::vector<StrId> labels = {
      StrId::STR_FRONT_LAYOUT_LCBR, StrId::STR_FRONT_LAYOUT_LBCR, StrId::STR_FRONT_LAYOUT_BCLR,
      StrId::STR_FRONT_LAYOUT_LRBC, StrId::STR_FRONT_LAYOUT_BCRL,
  };
  if (SETTINGS.frontButtonPresetIndex() == CrossPointSettings::PRESET_CUSTOM) {
    labels.push_back(StrId::STR_FRONT_LAYOUT_CUSTOM);
  }
  return SettingInfo::DynamicEnum(
      StrId::STR_FRONT_BTN_LAYOUT, std::move(labels), +[]() -> uint8_t { return SETTINGS.frontButtonPresetIndex(); },
      +[](uint8_t value) { SETTINGS.applyFrontButtonPreset(value); }, "frontButtonPreset", StrId::STR_CAT_CONTROLS);
}

SettingInfo buildHomeThemeSetting() {
  std::vector<StrId> labels;
  const auto options = homeThemeOptions();
  labels.reserve(options.size());
  for (const auto& opt : options) labels.push_back(opt.label);
  return SettingInfo::DynamicEnum(
      StrId::STR_UI_THEME, std::move(labels),
      +[]() -> uint8_t {
        const auto opts = homeThemeOptions();
        for (size_t i = 0; i < opts.size(); ++i) {
          if (opts[i].value == SETTINGS.uiTheme) return static_cast<uint8_t>(i);
        }
        return 0;
      },
      +[](uint8_t value) {
        const auto opts = homeThemeOptions();
        SETTINGS.uiTheme = value < opts.size() ? opts[value].value : CrossPointSettings::HUB;
      },
      "uiTheme", StrId::STR_CAT_DISPLAY);
}

void buildFontOptions(SettingInfo& s, const SdCardFontRegistry* registry) {
  if (s.nameId == StrId::STR_FONT_FAMILY && registry && registry->getFamilyCount() > 0) {
    s = buildFontFamilySetting(registry);
  } else if (s.nameId == StrId::STR_FONT_SIZE) {
    s = buildFontSizeSetting(registry);
  }
}
