#include "AppControls.h"

#include <ArduinoJson.h>
#include <HalStorage.h>
#include <Logging.h>
#include <PersistableStore.h>

#include <cstring>

#include "CrossPointSettings.h"

namespace {
constexpr const char* kConfigDir = "/.crossink";
constexpr size_t kMaxControlsJsonBytes = 2048;

bool isValidScope(AppControlScope scope) {
  const auto idx = static_cast<size_t>(scope);
  return idx > 0 && idx < AppControlsStore::SCOPE_COUNT;
}
}  // namespace

AppControlScope AppControlsStore::scopeForActivity(const char* name) {
  if (!name || name[0] == '\0') return AppControlScope::Global;

  if (std::strcmp(name, "KeyboardEntry") == 0) {
    return AppControlScope::Keyboard;
  }
  if (std::strcmp(name, "NekoLite") == 0) {
    return AppControlScope::NekoLite;
  }
  if (std::strcmp(name, "Anki") == 0) {
    return AppControlScope::Anki;
  }
  if (std::strcmp(name, "Home") == 0 || std::strcmp(name, "Library") == 0 || std::strcmp(name, "FileBrowser") == 0 ||
      std::strcmp(name, "AppDrawer") == 0 || std::strcmp(name, "AppManager") == 0) {
    return AppControlScope::Home;
  }
  if (std::strcmp(name, "EpubReader") == 0 || std::strcmp(name, "XtcReader") == 0 ||
      std::strcmp(name, "TxtReader") == 0 || std::strcmp(name, "EpubReaderMenu") == 0 ||
      std::strcmp(name, "EpubReaderPercentSelection") == 0 || std::strcmp(name, "EpubReaderChapterSelection") == 0 ||
      std::strcmp(name, "EpubReaderBookmarks") == 0 || std::strcmp(name, "EpubReaderClippings") == 0 ||
      std::strcmp(name, "XtcReaderChapterSelection") == 0 || std::strcmp(name, "DictionaryWordSelect") == 0 ||
      std::strcmp(name, "DictionaryDefinition") == 0 || std::strcmp(name, "ClipSelection") == 0 ||
      std::strcmp(name, "EpubReaderFootnoteSelect") == 0) {
    return AppControlScope::Reader;
  }
  if (std::strcmp(name, "Chess") == 0 || std::strcmp(name, "Minesweeper") == 0 ||
      std::strcmp(name, "Battleship") == 0 || std::strcmp(name, "TicTacToe") == 0 ||
      std::strcmp(name, "Mastermind") == 0 || std::strcmp(name, "Calculator") == 0 ||
      std::strcmp(name, "Todo") == 0 || std::strcmp(name, "Benchmark") == 0 || std::strcmp(name, "Magic8Ball") == 0 ||
      std::strcmp(name, "DailyQuotes") == 0 || std::strcmp(name, "FreeBooks") == 0 ||
      std::strcmp(name, "QrWallet") == 0 || std::strcmp(name, "QrExport") == 0 || std::strcmp(name, "ZMachine") == 0 ||
      std::strcmp(name, "WasmApp") == 0) {
    return AppControlScope::GamesAndApps;
  }

  // Settings, ButtonRemap, AppControls, Wi-Fi, OTA, USB, Sleep, etc. always stay Global.
  return AppControlScope::Global;
}

const char* AppControlsStore::scopeKey(const AppControlScope scope) {
  switch (scope) {
    case AppControlScope::Home:
      return "home";
    case AppControlScope::Keyboard:
      return "keyboard";
    case AppControlScope::Reader:
      return "reader";
    case AppControlScope::NekoLite:
      return "neko_lite";
    case AppControlScope::Anki:
      return "anki";
    case AppControlScope::GamesAndApps:
      return "apps";
    case AppControlScope::Global:
    case AppControlScope::Count:
    default:
      return nullptr;
  }
}

const AppControlOverride& AppControlsStore::get(const AppControlScope scope) const {
  const auto idx = static_cast<size_t>(scope);
  if (idx >= SCOPE_COUNT) return overrides_[0];
  return overrides_[idx];
}

uint8_t AppControlsStore::frontPresetOverride(const AppControlScope scope) const {
  return get(scope).frontPreset;
}

uint8_t AppControlsStore::menuNavAxisOverride(const AppControlScope scope) const {
  return get(scope).menuNavAxis;
}

void AppControlsStore::setFrontPreset(const AppControlScope scope, const uint8_t preset) {
  if (!isValidScope(scope)) return;
  overrides_[static_cast<size_t>(scope)].frontPreset =
      (preset < CrossPointSettings::PRESET_CUSTOM) ? preset : AppControlOverride::INHERIT;
}

void AppControlsStore::setMenuNavAxis(const AppControlScope scope, const uint8_t axis) {
  if (!isValidScope(scope)) return;
  overrides_[static_cast<size_t>(scope)].menuNavAxis =
      (axis < CrossPointSettings::MENU_NAV_AXIS_COUNT) ? axis : AppControlOverride::INHERIT;
}

void AppControlsStore::resetScope(const AppControlScope scope) {
  if (!isValidScope(scope)) return;
  overrides_[static_cast<size_t>(scope)] = AppControlOverride{};
}

void AppControlsStore::resetAll() {
  for (auto& ov : overrides_) ov = AppControlOverride{};
}

size_t AppControlsStore::customScopeCount() const {
  size_t count = 0;
  for (size_t i = 1; i < SCOPE_COUNT; ++i) {
    if (!overrides_[i].isDefault()) ++count;
  }
  return count;
}

bool AppControlsStore::loadFromFile() {
  resetAll();
  std::string raw;
  if (!Storage.readFileToString("CTRL", kFilePath, kMaxControlsJsonBytes, raw)) {
    if (!Storage.readFileToString("CTRL", kBakPath, kMaxControlsJsonBytes, raw)) {
      return false;
    }
    LOG_INF("CTRL", "Recovered per-app controls from .bak");
  }

  JsonDocument doc;
  if (!PersistableStoreBase::parseJson(doc, raw.c_str(), raw.size())) {
    LOG_ERR("CTRL", "Failed parsing app_controls.json");
    return false;
  }

  JsonObjectConst scopes = doc["scopes"].as<JsonObjectConst>();
  if (scopes.isNull()) return true;

  for (size_t i = 1; i < SCOPE_COUNT; ++i) {
    const auto scope = static_cast<AppControlScope>(i);
    const char* key = scopeKey(scope);
    if (!key) continue;
    JsonObjectConst obj = scopes[key].as<JsonObjectConst>();
    if (obj.isNull()) continue;

    if (!obj["front"].isNull()) {
      const int front = obj["front"] | -1;
      if (front >= 0 && front < static_cast<int>(CrossPointSettings::PRESET_CUSTOM)) {
        overrides_[i].frontPreset = static_cast<uint8_t>(front);
      }
    }
    if (!obj["side"].isNull()) {
      const int side = obj["side"] | -1;
      if (side >= 0 && side < static_cast<int>(CrossPointSettings::MENU_NAV_AXIS_COUNT)) {
        overrides_[i].menuNavAxis = static_cast<uint8_t>(side);
      }
    }
  }
  return true;
}

bool AppControlsStore::saveToFile() const {
  if (!Storage.ensureDirectoryExists(kConfigDir)) return false;

  JsonDocument doc;
  doc["version"] = 1;
  JsonObject scopes = doc["scopes"].to<JsonObject>();
  for (size_t i = 1; i < SCOPE_COUNT; ++i) {
    const auto scope = static_cast<AppControlScope>(i);
    const auto& ov = overrides_[i];
    if (ov.isDefault()) continue;
    const char* key = scopeKey(scope);
    if (!key) continue;
    JsonObject obj = scopes[key].to<JsonObject>();
    if (ov.frontPreset < CrossPointSettings::PRESET_CUSTOM) {
      obj["front"] = ov.frontPreset;
    }
    if (ov.menuNavAxis < CrossPointSettings::MENU_NAV_AXIS_COUNT) {
      obj["side"] = ov.menuNavAxis;
    }
  }

  std::string out;
  PersistableStoreBase::stringifyJson(doc, out);

  HalFile f;
  if (!Storage.openFileForWrite("CTRL", kTmpPath, f)) {
    LOG_ERR("CTRL", "Failed opening app_controls.json.tmp");
    return false;
  }
  const size_t written = f.write(reinterpret_cast<const uint8_t*>(out.data()), out.size());
  f.flush();
  f.close();
  if (written != out.size()) {
    Storage.remove(kTmpPath);
    return false;
  }
  if (!Storage.replaceFile(kTmpPath, kFilePath)) {
    LOG_ERR("CTRL", "Failed atomic replace for app_controls.json");
    Storage.remove(kTmpPath);
    return false;
  }
  return true;
}
