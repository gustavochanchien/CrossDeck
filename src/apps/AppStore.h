#pragma once

#include <string>
#include <vector>

#include "CrossInkApp.h"

namespace apps {

constexpr const char* APPS_DIR = "/.crossink/apps";
constexpr const char* APPS_CONFIG_FILE = "/.crossink/apps.json";

struct AppUserConfig {
  std::vector<std::string> disabledIds;
  std::vector<std::string> pinnedOrder;
  bool compactDrawer = true;

  bool isDisabled(const std::string& id) const;
  bool isPinned(const std::string& id) const;
  int pinnedRank(const std::string& id) const;
  void setEnabled(const std::string& id, bool enabled);
  void setPinned(const std::string& id, bool pinned);
  bool movePinned(const std::string& id, int delta);
};

// Sanitize a raw app id to safe lowercase [a-z0-9_-].
std::string sanitizeAppId(const std::string& raw);

// Sanitize a per-app KV storage key (never ends with .bak or .tmp).
std::string sanitizeKvKey(const std::string& rawKey);

// Load/save user App Manager preferences (/.crossink/apps.json).
bool loadAppConfig(AppUserConfig& out);
bool saveAppConfig(const AppUserConfig& cfg);

}  // namespace apps
