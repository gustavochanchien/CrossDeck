#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

enum class AppControlScope : uint8_t {
  Global = 0,
  Home,
  Keyboard,
  Reader,
  NekoLite,
  Anki,
  GamesAndApps,
  Count,
};

struct AppControlOverride {
  static constexpr uint8_t INHERIT = 0xFF;

  // INHERIT = follow global Front Buttons (All); otherwise CrossPointSettings::FRONT_BUTTON_PRESET (< PRESET_CUSTOM)
  uint8_t frontPreset = INHERIT;
  // INHERIT = follow global Side Keys (All); otherwise CrossPointSettings::MENU_NAV_AXIS (< MENU_NAV_AXIS_COUNT)
  uint8_t menuNavAxis = INHERIT;

  bool isDefault() const { return frontPreset == INHERIT && menuNavAxis == INHERIT; }
};

class AppControlsStore {
 public:
  static constexpr size_t SCOPE_COUNT = static_cast<size_t>(AppControlScope::Count);
  static constexpr const char* kFilePath = "/.crossink/app_controls.json";
  static constexpr const char* kTmpPath = "/.crossink/app_controls.json.tmp";
  static constexpr const char* kBakPath = "/.crossink/app_controls.json.bak";

  static AppControlsStore& getInstance() {
    static AppControlsStore instance;
    return instance;
  }

  // Maps an Activity::name to its override scope. Settings / ButtonRemap / AppControls
  // always resolve to Global so users can never lock themselves out of changing controls.
  static AppControlScope scopeForActivity(const char* activityName);
  static const char* scopeKey(AppControlScope scope);

  const AppControlOverride& get(AppControlScope scope) const;
  uint8_t frontPresetOverride(AppControlScope scope) const;
  uint8_t menuNavAxisOverride(AppControlScope scope) const;

  void setFrontPreset(AppControlScope scope, uint8_t preset);
  void setMenuNavAxis(AppControlScope scope, uint8_t axis);
  void resetScope(AppControlScope scope);
  void resetAll();
  size_t customScopeCount() const;

  // SD-card-only persistence (/.crossink/app_controls.json with atomic replace + .bak recovery).
  bool loadFromFile();
  bool saveToFile() const;

 private:
  AppControlsStore() = default;
  std::array<AppControlOverride, SCOPE_COUNT> overrides_{};
};

#define APP_CONTROLS AppControlsStore::getInstance()
