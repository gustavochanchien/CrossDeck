#include "AppStore.h"

#include "util/CompactSort.h"

#include <ArduinoJson.h>
#include <HalStorage.h>
#include <Logging.h>
#include <PersistableStore.h>

#include <algorithm>
#include <cctype>

namespace apps {
namespace {

bool isSafeRelativeFile(const std::string& name) {
  if (name.empty() || name.size() > 64) return false;
  if (name[0] == '/' || name[0] == '.') return false;
  for (const char c : name) {
    if (c == '/' || c == '\\' || c == ':' || static_cast<unsigned char>(c) < 0x20) return false;
  }
  return true;
}

}  // namespace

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

std::string wasmAppDir(const std::string& cleanId) { return std::string(APPS_DIR) + "/" + cleanId; }

std::string wasmAppDataDir(const std::string& cleanId) { return wasmAppDir(cleanId) + "/data"; }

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

bool parseWasmManifestJson(const std::string& jsonText, const std::string& folderId, WasmAppManifest& out) {
  JsonDocument doc;
  if (!PersistableStoreBase::parseJson(doc, jsonText.c_str(), jsonText.size()) || !doc.is<JsonObject>()) {
    return false;
  }

  const char* rawIdStr = doc["id"] | "";
  const std::string rawId = rawIdStr[0] ? std::string(rawIdStr) : folderId;
  out.id = sanitizeAppId(rawId.empty() ? folderId : rawId);
  const char* nameStr = doc["name"] | "";
  out.name = nameStr[0] ? std::string(nameStr) : out.id;
  if (out.name.empty()) out.name = out.id;
  if (out.name.size() > 36) out.name.resize(36);

  const char* subStr = doc["subtitle"] | (doc["description"] | "WASM App");
  out.subtitle = subStr;
  if (out.subtitle.size() > 64) out.subtitle.resize(64);

  out.author = doc["author"] | "";
  if (out.author.size() > 36) out.author.resize(36);

  out.version = doc["version"] | "1.0";
  if (out.version.size() > 16) out.version.resize(16);

  out.category = parseCategory(doc["category"] | "wasm");
  const std::string entry = doc["entry"] | "app.wasm";
  if (!isSafeRelativeFile(entry)) return false;
  out.entry = entry;
  out.wasmPath = wasmAppDir(folderId.empty() ? out.id : sanitizeAppId(folderId)) + "/" + out.entry;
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
  out.activeWidgetId = doc["activeWidget"] | "";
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
  if (!cfg.activeWidgetId.empty()) doc["activeWidget"] = cfg.activeWidgetId;
  doc["compactDrawer"] = cfg.compactDrawer;

  std::string json;
  PersistableStoreBase::stringifyJson(doc, json);
  return Storage.writeFile(APPS_CONFIG_FILE, String(json.c_str()));
}

bool scanInstalledWasmApps(std::vector<WasmAppManifest>& out) {
  out.clear();
  if (!Storage.exists(APPS_DIR)) return true;

  HalFile dir = Storage.open(APPS_DIR, O_RDONLY);
  if (!dir || !dir.isDirectory()) {
    if (dir) dir.close();
    return false;
  }

  HalFile entry;
  while (out.size() < 32 && (entry = dir.openNextFile())) {
    if (!entry.isDirectory()) {
      entry.close();
      continue;
    }
    char nameBuf[64] = {0};
    entry.getName(nameBuf, sizeof(nameBuf));
    entry.close();
    if (!nameBuf[0] || nameBuf[0] == '.') continue;

    const std::string folderId = sanitizeAppId(nameBuf);
    const std::string manifestPath = std::string(APPS_DIR) + "/" + nameBuf + "/app.json";
    if (!Storage.exists(manifestPath.c_str())) continue;

    std::string rawManifest;
    if (!Storage.readFileToString("APPS", manifestPath.c_str(), 4096, rawManifest)) continue;

    WasmAppManifest manifest;
    if (!parseWasmManifestJson(rawManifest, folderId, manifest)) continue;
    // Pin manifest.id to its directory name so one app cannot spoof another
    // app's id in app.json and read/overwrite that app's sandboxed KV folder.
    manifest.id = folderId;
    const bool duplicateId = std::any_of(out.begin(), out.end(),
                                         [&](const WasmAppManifest& e) { return e.id == manifest.id; });
    if (duplicateId) continue;
    // Preserve actual directory name on disk in case of mixed case.
    manifest.wasmPath = std::string(APPS_DIR) + "/" + nameBuf + "/" + manifest.entry;
    const std::string wasmBak = manifest.wasmPath + ".bak";
    if (!Storage.exists(manifest.wasmPath.c_str()) && Storage.exists(wasmBak.c_str())) {
      Storage.rename(wasmBak.c_str(), manifest.wasmPath.c_str());
    }
    if (!Storage.exists(manifest.wasmPath.c_str())) continue;

    HalFile wf = Storage.open(manifest.wasmPath.c_str(), O_RDONLY);
    if (!wf || wf.isDirectory()) {
      if (wf) wf.close();
      continue;
    }
    manifest.wasmBytes = static_cast<uint32_t>(wf.size());
    wf.close();
    if (manifest.wasmBytes < 8 || manifest.wasmBytes > 65536) continue;  // Enforce 8 B .. 64 KB WASM cap

    out.push_back(std::move(manifest));
  }
  dir.close();

  compact::sort(out.begin(), out.end(),
                [](const WasmAppManifest& a, const WasmAppManifest& b) { return a.name < b.name; });
  return true;
}

bool installWasmApp(const std::string& rawId, const std::string& manifestJson, const uint8_t* wasmBytes,
                    const size_t wasmLen, WasmAppManifest* outManifest) {
  if (!wasmBytes || wasmLen < 8 || wasmLen > 65536 || manifestJson.size() > 4096) {
    return false;
  }
  // Check standard WebAssembly binary magic "\0asm" (0x00 0x61 0x73 0x6D).
  if (wasmBytes[0] != 0x00 || wasmBytes[1] != 0x61 || wasmBytes[2] != 0x73 || wasmBytes[3] != 0x6D) {
    LOG_ERR("APPS", "Invalid WASM magic header");
    return false;
  }

  const std::string cleanId = sanitizeAppId(rawId);
  WasmAppManifest manifest;
  if (!parseWasmManifestJson(manifestJson, cleanId, manifest)) {
    return false;
  }
  manifest.id = cleanId;
  manifest.wasmPath = wasmAppDir(cleanId) + "/" + manifest.entry;
  manifest.wasmBytes = static_cast<uint32_t>(wasmLen);

  Storage.ensureDirectoryExists("/.crossink");
  Storage.ensureDirectoryExists(APPS_DIR);
  const std::string appDir = wasmAppDir(cleanId);
  Storage.ensureDirectoryExists(appDir.c_str());

  // Stage and atomically replace the .wasm binary first so a failed update never
  // clobbers a working binary or leaves app.json pointing at a missing file.
  // Existing per-app KV data under /.crossink/apps/<id>/data/ is preserved intact.
  const std::string tmpWasmPath = manifest.wasmPath + ".tmp";
  HalFile wf = Storage.open(tmpWasmPath.c_str(), O_RDWR | O_CREAT | O_TRUNC);
  if (!wf) {
    LOG_ERR("APPS", "Failed to open %s for writing", tmpWasmPath.c_str());
    return false;
  }
  const size_t written = wf.write(wasmBytes, wasmLen);
  wf.flush();
  const bool closed = wf.close();
  if (written != wasmLen || !closed || !Storage.replaceFile(tmpWasmPath.c_str(), manifest.wasmPath.c_str())) {
    LOG_ERR("APPS", "Atomic write failed for %s (%u/%u)", manifest.wasmPath.c_str(), static_cast<unsigned>(written),
            static_cast<unsigned>(wasmLen));
    Storage.remove(tmpWasmPath.c_str());
    return false;
  }

  const std::string manifestPath = appDir + "/app.json";
  if (!Storage.writeFile(manifestPath.c_str(), String(manifestJson.c_str()))) {
    LOG_ERR("APPS", "Failed to write %s", manifestPath.c_str());
    return false;
  }

  if (outManifest) *outManifest = manifest;
  return true;
}

bool deleteWasmApp(const std::string& rawId) {
  const std::string cleanId = sanitizeAppId(rawId);
  const std::string canonicalDir = wasmAppDir(cleanId);
  if (Storage.exists(canonicalDir.c_str())) {
    return Storage.removeDir(canonicalDir.c_str());
  }
  // Fallback for manually-copied folders whose real name on disk differs in case
  // or punctuation from sanitizeAppId(name).
  HalFile dir = Storage.open(APPS_DIR, O_RDONLY);
  if (!dir || !dir.isDirectory()) {
    if (dir) dir.close();
    return false;
  }
  std::string matchedDir;
  HalFile entry;
  char nameBuf[64] = {};
  while ((entry = dir.openNextFile())) {
    if (entry.isDirectory()) {
      entry.getName(nameBuf, sizeof(nameBuf));
      if (nameBuf[0] && nameBuf[0] != '.' && sanitizeAppId(nameBuf) == cleanId) {
        matchedDir = std::string(APPS_DIR) + "/" + nameBuf;
        entry.close();
        break;
      }
    }
    entry.close();
  }
  dir.close();
  if (matchedDir.empty()) return false;
  return Storage.removeDir(matchedDir.c_str());
}

}  // namespace apps
