#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "CrossInkApp.h"

namespace apps {

constexpr const char* APPS_DIR = "/.crossink/apps";
constexpr const char* APPS_CONFIG_FILE = "/.crossink/apps.json";

struct WasmAppManifest {
  std::string id;
  std::string name;
  std::string subtitle;
  std::string author;
  std::string version;
  AppCategory category = AppCategory::Wasm;
  std::string entry = "app.wasm";
  std::string wasmPath;
  uint32_t wasmBytes = 0;
};

struct AppUserConfig {
  std::vector<std::string> disabledIds;
  std::vector<std::string> pinnedOrder;
  std::string activeWidgetId;
  bool compactDrawer = true;

  bool isDisabled(const std::string& id) const;
  bool isPinned(const std::string& id) const;
  int pinnedRank(const std::string& id) const;
  void setEnabled(const std::string& id, bool enabled);
  void setPinned(const std::string& id, bool pinned);
  bool movePinned(const std::string& id, int delta);
};

// Sanitize a raw app id to safe lowercase [a-z0-9_-], matching JS & Python tooling.
std::string sanitizeAppId(const std::string& raw);

// Parse a single app.json manifest string into `out`. Returns false if invalid.
bool parseWasmManifestJson(const std::string& jsonText, const std::string& folderId, WasmAppManifest& out);

// Load/save user App Manager preferences (/.crossink/apps.json).
bool loadAppConfig(AppUserConfig& out);
bool saveAppConfig(const AppUserConfig& cfg);

// Scan /.crossink/apps/<id>/app.json + entry .wasm on SD card.
bool scanInstalledWasmApps(std::vector<WasmAppManifest>& out);

// Install or replace a WASM app manifest + binary under /.crossink/apps/<id>/.
bool installWasmApp(const std::string& rawId, const std::string& manifestJson, const uint8_t* wasmBytes,
                    size_t wasmLen, WasmAppManifest* outManifest = nullptr);

// Remove an installed WASM app directory and its sandboxed data.
bool deleteWasmApp(const std::string& rawId);

// Paths for sandboxed per-app key/value storage under /.crossink/apps/<id>/data/.
std::string wasmAppDir(const std::string& cleanId);
std::string wasmAppDataDir(const std::string& cleanId);
std::string sanitizeKvKey(const std::string& rawKey);

}  // namespace apps
