#include "XtAppStore.h"

#include <ArduinoJson.h>
#include <HalStorage.h>
#include <Logging.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <set>

namespace xtapp {
namespace {

constexpr size_t MAX_MANIFEST_BYTES = 16 * 1024;
constexpr size_t MAX_LOCKSCREEN_CFG_BYTES = 2048;

bool isValidXtAppDirPath(const std::string& dirPath) {
  static const std::string kPrefix1 = std::string(XTAPPS_DIR) + "/";
  static const std::string kPrefix2 = std::string(XTAPPS_HIDDEN_DIR) + "/";
  std::string leaf;
  if (dirPath.rfind(kPrefix1, 0) == 0) {
    leaf = dirPath.substr(kPrefix1.size());
  } else if (dirPath.rfind(kPrefix2, 0) == 0) {
    leaf = dirPath.substr(kPrefix2.size());
  } else {
    return false;
  }
  return isSafeRelativeName(leaf, false);
}

void parseApiVersion(const char* raw, int& major, int& minor) {
  major = 0;
  minor = 8;
  if (!raw || !raw[0]) return;
  int maj = 0;
  int min = 0;
  if (std::sscanf(raw, "%d.%d", &maj, &min) == 2 && maj >= 0 && min >= 0) {
    major = maj;
    minor = min;
  } else if (std::sscanf(raw, "%d", &maj) == 1 && maj >= 0) {
    major = maj;
    minor = 0;
  }
}

void scanRootDir(const char* baseDir, std::set<std::string>& seenIds, std::vector<XtAppManifest>& out) {
  if (!Storage.exists(baseDir)) return;
  HalFile dir = Storage.open(baseDir, O_RDONLY);
  if (!dir || !dir.isDirectory()) return;

  for (int guard = 0; guard < 256; ++guard) {
    HalFile entry = dir.openNextFile();
    if (!entry) break;
    const bool isDir = entry.isDirectory();
    char nameBuf[96] = {};
    entry.getName(nameBuf, sizeof(nameBuf));
    entry.close();

    if (!isDir || nameBuf[0] == '\0' || nameBuf[0] == '.') continue;
    const std::string folderName(nameBuf);
    if (!isSafeRelativeName(folderName, false)) continue;

    const std::string appDir = std::string(baseDir) + "/" + folderName;
    const std::string manifestPath = appDir + "/manifest.json";
    if (!Storage.exists(manifestPath.c_str())) continue;

    std::string raw;
    if (!Storage.readFileToString("XTAPP", manifestPath, MAX_MANIFEST_BYTES, raw) || raw.empty()) {
      LOG_ERR("XTAPP", "Failed reading manifest: %s", manifestPath.c_str());
      continue;
    }

    XtAppManifest m;
    if (!parseManifestJson(raw.c_str(), raw.size(), folderName, appDir, m)) {
      LOG_ERR("XTAPP", "Invalid manifest JSON: %s", manifestPath.c_str());
      continue;
    }

    m.resolvedEntryPath = resolveScriptPath(appDir, m.entry);
    if (m.resolvedEntryPath.empty()) {
      LOG_ERR("XTAPP", "Missing entry script '%s' in %s", m.entry.c_str(), appDir.c_str());
      continue;
    }

    if (seenIds.insert(m.id).second) {
      out.push_back(std::move(m));
    }
  }
  dir.close();
}

bool writeAtomicJsonFile(const char* dstPath, const std::string& content) {
  Storage.ensureDirectoryExists("/.crosspoint");
  const std::string tmpPath = std::string(dstPath) + ".tmp";
  HalFile f;
  if (!Storage.openFileForWrite("XTAPP", tmpPath, f)) {
    LOG_ERR("XTAPP", "Failed to open temp file for write: %s", tmpPath.c_str());
    return false;
  }
  const size_t written = f.write(reinterpret_cast<const uint8_t*>(content.data()), content.size());
  f.flush();
  const bool closed = f.close();
  if (written != content.size() || !closed) {
    LOG_ERR("XTAPP", "Short write on %s (%u/%u)", tmpPath.c_str(), static_cast<unsigned>(written),
            static_cast<unsigned>(content.size()));
    Storage.remove(tmpPath.c_str());
    return false;
  }
  if (!Storage.replaceFile(tmpPath.c_str(), dstPath)) {
    LOG_ERR("XTAPP", "Atomic replaceFile failed for %s", dstPath);
    Storage.remove(tmpPath.c_str());
    return false;
  }
  return true;
}

bool parseLockscreenConfig(const std::string& raw, XtLockscreenSelection& out) {
  JsonDocument doc;
  if (deserializeJson(doc, raw.c_str(), raw.size()) != DeserializationError::Ok || !doc.is<JsonObject>()) {
    return false;
  }
  const char* id = doc["app_id"].as<const char*>();
  out.appId = (id && id[0]) ? sanitizeXtAppId(id) : "";
  const uint32_t interval = doc["interval_sec"] | 60u;
  out.intervalSec = std::max<uint32_t>(10u, std::min<uint32_t>(86400u, interval));
  return !out.appId.empty();
}

}  // namespace

std::string sanitizeXtAppId(const std::string& raw) {
  std::string out;
  out.reserve(std::min<size_t>(raw.size(), 48));
  for (const unsigned char ch : raw) {
    if (std::isalnum(ch) || ch == '-' || ch == '_' || ch == '.') {
      if (out.empty() && ch == '.') continue;
      out.push_back(static_cast<char>(std::tolower(ch)));
    }
    if (out.size() >= 48) break;
  }
  while (!out.empty() && out.back() == '.') out.pop_back();
  return out;
}

bool isSafeRelativeName(const std::string& name, const bool allowSlash) {
  if (name.empty() || name.size() > 160) return false;
  if (name[0] == '/' || name[0] == '\\') return false;

  size_t segStart = 0;
  for (size_t i = 0; i <= name.size(); ++i) {
    const bool atEnd = (i == name.size());
    const unsigned char ch = atEnd ? '/' : static_cast<unsigned char>(name[i]);
    if (!atEnd) {
      if (ch < 0x20 || ch == 0x7F || ch == '\\' || ch == ':') return false;
      if (!allowSlash && ch == '/') return false;
    }
    if (ch == '/') {
      const size_t segLen = i - segStart;
      if (segLen == 0) return false;  // empty segment or trailing slash
      if (segLen == 1 && name[segStart] == '.') return false;
      if (segLen == 2 && name[segStart] == '.' && name[segStart + 1] == '.') return false;
      segStart = i + 1;
    }
  }
  return true;
}

bool parseManifestJson(const char* json, const size_t len, const std::string& fallbackId, const std::string& rootDir,
                       XtAppManifest& out) {
  if (!json || len == 0) return false;
  JsonDocument doc;
  if (deserializeJson(doc, json, len) != DeserializationError::Ok || !doc.is<JsonObject>()) {
    return false;
  }

  out = XtAppManifest{};
  out.rootDir = rootDir;

  const char* rawId = doc["app_id"].as<const char*>();
  out.id = sanitizeXtAppId((rawId && rawId[0]) ? std::string(rawId) : fallbackId);
  if (out.id.empty()) return false;

  const char* disp = doc["display_name"].as<const char*>();
  if (!disp || !disp[0]) disp = doc["name"].as<const char*>();
  out.displayName = (disp && disp[0]) ? std::string(disp) : out.id;

  if (const char* ver = doc["version"].as<const char*>()) out.version = ver;
  if (const char* auth = doc["author"].as<const char*>()) out.author = auth;
  if (const char* desc = doc["description"].as<const char*>()) out.description = desc;

  const char* entry = doc["entry"].as<const char*>();
  out.entry = (entry && entry[0]) ? std::string(entry) : "index.lua";
  if (!isSafeRelativeName(out.entry, true)) {
    out.entry = "index.lua";
  }

  parseApiVersion(doc["api"].as<const char*>(), out.apiMajor, out.apiMinor);

  if (doc["permissions"].is<JsonArrayConst>()) {
    for (JsonVariantConst v : doc["permissions"].as<JsonArrayConst>()) {
      const char* p = v.as<const char*>();
      if (!p) continue;
      if (std::strcmp(p, "net") == 0 || std::strcmp(p, "net.http") == 0) out.permNet = true;
      if (std::strcmp(p, "reader") == 0) out.permReader = true;
      if (std::strcmp(p, "folders") == 0) out.permFolders = true;
    }
  }

  if (doc["lockscreen"].is<JsonObjectConst>()) {
    JsonObjectConst ls = doc["lockscreen"].as<JsonObjectConst>();
    out.lockscreenEnabled = ls["enabled"] | false;
    out.lockscreenNet = ls["net"] | false;
    const char* lsEntry = ls["entry"].as<const char*>();
    if (lsEntry && lsEntry[0] && isSafeRelativeName(lsEntry, true)) {
      out.lockscreenEntry = lsEntry;
    }
    const uint32_t interval = ls["interval_sec"] | 60u;
    out.lockscreenIntervalSec = std::max<uint32_t>(10u, std::min<uint32_t>(86400u, interval));
  }

  return true;
}

std::string resolveScriptPath(const std::string& rootDir, const std::string& entryRel) {
  if (rootDir.empty() || !isSafeRelativeName(entryRel, true)) return "";

  const std::string base = rootDir + "/" + entryRel;
  // Prefer precompiled `.luac` beside `.lua` if present.
  if (entryRel.size() > 4 && entryRel.compare(entryRel.size() - 4, 4, ".lua") == 0) {
    const std::string luacPath = base + "c";
    if (Storage.exists(luacPath.c_str())) return luacPath;
    if (Storage.exists(base.c_str())) return base;
    return "";
  }
  if (entryRel.size() > 5 && entryRel.compare(entryRel.size() - 5, 5, ".luac") == 0) {
    if (Storage.exists(base.c_str())) return base;
    const std::string luaPath = base.substr(0, base.size() - 1);
    if (Storage.exists(luaPath.c_str())) return luaPath;
    return "";
  }
  if (Storage.exists(base.c_str())) return base;
  return "";
}

std::vector<XtAppManifest> discoverApps() {
  std::vector<XtAppManifest> apps;
  std::set<std::string> seenIds;
  scanRootDir(XTAPPS_DIR, seenIds, apps);
  scanRootDir(XTAPPS_HIDDEN_DIR, seenIds, apps);
  std::sort(apps.begin(), apps.end(),
            [](const XtAppManifest& a, const XtAppManifest& b) { return a.displayName < b.displayName; });
  return apps;
}

bool findAppById(const std::string& appId, XtAppManifest& out) {
  const std::string clean = sanitizeXtAppId(appId);
  if (clean.empty()) return false;
  for (const auto& m : discoverApps()) {
    if (m.id == clean) {
      out = m;
      return true;
    }
  }
  return false;
}

bool uninstallApp(const std::string& appId) {
  if (!isSafeRelativeName(appId, false)) return false;
  const std::string clean = sanitizeXtAppId(appId);
  if (clean.empty() || clean != appId) return false;

  std::string targetDir;
  std::string manifestId = clean;
  XtAppManifest manifest;
  if (findAppById(clean, manifest) && isValidXtAppDirPath(manifest.rootDir)) {
    targetDir = manifest.rootDir;
    manifestId = manifest.id;
  } else {
    const std::string primary = std::string(XTAPPS_DIR) + "/" + clean;
    const std::string hidden = std::string(XTAPPS_HIDDEN_DIR) + "/" + clean;
    if (Storage.exists(primary.c_str())) {
      targetDir = primary;
    } else if (Storage.exists(hidden.c_str())) {
      targetDir = hidden;
    } else {
      return false;
    }
  }

  if (!isValidXtAppDirPath(targetDir)) return false;
  if (!Storage.removeDir(targetDir.c_str())) {
    LOG_ERR("XTAPP", "Failed to remove XTApp dir: %s", targetDir.c_str());
    return false;
  }

  XtLockscreenSelection sel;
  if (loadLockscreenSelection(sel) && (sel.appId == manifestId || sel.appId == clean)) {
    clearLockscreenSelection();
  }
  return true;
}

bool loadLockscreenSelection(XtLockscreenSelection& out) {
  out = XtLockscreenSelection{};
  std::string raw;
  if (Storage.readFileToString("XTAPP", LOCKSCREEN_CONFIG_FILE, MAX_LOCKSCREEN_CFG_BYTES, raw) &&
      parseLockscreenConfig(raw, out)) {
    return true;
  }
  const std::string bakPath = std::string(LOCKSCREEN_CONFIG_FILE) + ".bak";
  raw.clear();
  if (Storage.readFileToString("XTAPP", bakPath, MAX_LOCKSCREEN_CFG_BYTES, raw) && parseLockscreenConfig(raw, out)) {
    return true;
  }
  return false;
}

bool saveLockscreenSelection(const XtLockscreenSelection& sel) {
  JsonDocument doc;
  doc["app_id"] = sanitizeXtAppId(sel.appId);
  doc["interval_sec"] = std::max<uint32_t>(10u, std::min<uint32_t>(86400u, sel.intervalSec));
  std::string json;
  serializeJson(doc, json);
  return writeAtomicJsonFile(LOCKSCREEN_CONFIG_FILE, json);
}

bool clearLockscreenSelection() {
  JsonDocument doc;
  doc["app_id"] = "";
  doc["interval_sec"] = 60;
  std::string json;
  serializeJson(doc, json);
  return writeAtomicJsonFile(LOCKSCREEN_CONFIG_FILE, json);
}

}  // namespace xtapp
