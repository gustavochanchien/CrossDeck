#include "AppStore.h"

#include <ArduinoJson.h>
#include <HalStorage.h>
#include <PersistableStore.h>

#include <algorithm>
#include <cctype>

namespace apps {

std::string sanitizeAppId(const std::string& raw) {
  std::string out;
  out.reserve(std::min<size_t>(raw.size(), 40));
  bool lastSep = false;
  for (const unsigned char uc : raw) {
    if (std::isalnum(uc)) {
      out.push_back(static_cast<char>(std::tolower(uc)));
      lastSep = false;
    } else if (uc == '-' || uc == '_') {
      if (!out.empty() && !lastSep) {
        out.push_back(static_cast<char>(uc));
        lastSep = true;
      }
    } else if (!out.empty() && !lastSep) {
      out.push_back('_');
      lastSep = true;
    }
    if (out.size() >= 36) break;
  }
  while (!out.empty() && (out.back() == '_' || out.back() == '-')) out.pop_back();
  return out.empty() ? "app" : out;
}

std::string sanitizeKvKey(const std::string& rawKey) {
  std::string out;
  out.reserve(std::min<size_t>(rawKey.size(), 40));
  for (const unsigned char uc : rawKey) {
    if (std::isalnum(uc) || uc == '_' || uc == '-' || uc == '.') {
      if (out.empty() && uc == '.') continue;
      out.push_back(static_cast<char>(std::tolower(uc)));
    }
    if (out.size() >= 30) break;
  }
  // Never allow KV keys to end with .bak or .tmp, which collide with SDCardManager's
  // atomic replace side-files (PER-09).
  while (out.size() >= 4 &&
         (out.compare(out.size() - 4, 4, ".bak") == 0 || out.compare(out.size() - 4, 4, ".tmp") == 0)) {
    out[out.size() - 4] = '_';
  }
  return out.empty() ? "state" : out;
}

bool AppUserConfig::isDisabled(const std::string& id) const {
  return std::find(disabledIds.begin(), disabledIds.end(), id) != disabledIds.end();
}

bool AppUserConfig::isPinned(const std::string& id) const {
  return std::find(pinnedOrder.begin(), pinnedOrder.end(), id) != pinnedOrder.end();
}

int AppUserConfig::pinnedRank(const std::string& id) const {
  const auto it = std::find(pinnedOrder.begin(), pinnedOrder.end(), id);
  if (it == pinnedOrder.end()) return -1;
  return static_cast<int>(std::distance(pinnedOrder.begin(), it));
}

void AppUserConfig::setEnabled(const std::string& id, const bool enabled) {
  auto it = std::find(disabledIds.begin(), disabledIds.end(), id);
  if (enabled) {
    if (it != disabledIds.end()) disabledIds.erase(it);
  } else {
    if (it == disabledIds.end()) disabledIds.push_back(id);
  }
}

void AppUserConfig::setPinned(const std::string& id, const bool pinned) {
  auto it = std::find(pinnedOrder.begin(), pinnedOrder.end(), id);
  if (pinned) {
    if (it == pinnedOrder.end()) pinnedOrder.push_back(id);
  } else {
    if (it != pinnedOrder.end()) pinnedOrder.erase(it);
  }
}

bool AppUserConfig::movePinned(const std::string& id, const int delta) {
  const int idx = pinnedRank(id);
  if (idx < 0) return false;
  const int target = idx + delta;
  if (target < 0 || target >= static_cast<int>(pinnedOrder.size())) return false;
  std::swap(pinnedOrder[static_cast<size_t>(idx)], pinnedOrder[static_cast<size_t>(target)]);
  return true;
}

bool loadAppConfig(AppUserConfig& out) {
  out = AppUserConfig{};
  if (!Storage.exists(APPS_CONFIG_FILE)) return false;
  std::string raw;
  if (!Storage.readFileToString("APPS", APPS_CONFIG_FILE, 8192, raw) || raw.empty()) return false;

  JsonDocument doc;
  if (!PersistableStoreBase::parseJson(doc, raw.c_str(), raw.size()) || !doc.is<JsonObject>()) return false;

  if (doc["disabled"].is<JsonArrayConst>()) {
    for (JsonVariantConst v : doc["disabled"].as<JsonArrayConst>()) {
      const char* s = v.as<const char*>();
      if (s && s[0]) out.disabledIds.emplace_back(s);
    }
  }
  if (doc["pinned"].is<JsonArrayConst>()) {
    for (JsonVariantConst v : doc["pinned"].as<JsonArrayConst>()) {
      const char* s = v.as<const char*>();
      if (s && s[0]) out.pinnedOrder.emplace_back(s);
    }
  }
  out.compactDrawer = doc["compactDrawer"] | true;
  return true;
}

bool saveAppConfig(const AppUserConfig& cfg) {
  Storage.ensureDirectoryExists("/.crossink");
  JsonDocument doc;
  JsonArray dis = doc["disabled"].to<JsonArray>();
  for (const auto& id : cfg.disabledIds) dis.add(id);
  JsonArray pin = doc["pinned"].to<JsonArray>();
  for (const auto& id : cfg.pinnedOrder) pin.add(id);
  doc["compactDrawer"] = cfg.compactDrawer;

  std::string json;
  PersistableStoreBase::stringifyJson(doc, json);
  return Storage.writeFile(APPS_CONFIG_FILE, String(json.c_str()));
}

}  // namespace apps
