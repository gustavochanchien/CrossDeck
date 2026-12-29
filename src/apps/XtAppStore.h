#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace xtapp {

constexpr const char* XTAPPS_DIR = "/xtapps";
constexpr const char* XTAPPS_HIDDEN_DIR = "/.xtapps";
constexpr const char* LOCKSCREEN_CONFIG_FILE = "/.crosspoint/xtapp_lockscreen.json";

struct XtAppManifest {
  std::string id;
  std::string displayName;
  std::string version;
  std::string author;
  std::string description;
  std::string entry = "index.lua";
  int apiMajor = 0;
  int apiMinor = 8;
  bool permNet = false;
  bool permReader = false;
  bool permFolders = false;
  bool lockscreenEnabled = false;
  bool lockscreenNet = false;
  std::string lockscreenEntry = "lockscreen.lua";
  uint32_t lockscreenIntervalSec = 60;
  std::string rootDir;
  std::string resolvedEntryPath;
};

struct XtLockscreenSelection {
  std::string appId;
  uint32_t intervalSec = 60;
};

// Sanitizes an XTApp identifier to safe lowercase [a-z0-9._-] (max 48 chars, no leading/trailing '.').
std::string sanitizeXtAppId(const std::string& raw);

// Validates a sandboxed relative filename or path (rejects empty, leading '/', '..', '\\', control chars).
bool isSafeRelativeName(const std::string& name, bool allowSlash = false);

// Parses manifest.json content into `out`. Does not require SD access.
bool parseManifestJson(const char* json, size_t len, const std::string& fallbackId, const std::string& rootDir,
                       XtAppManifest& out);

// Resolves a relative script entry (e.g. "index.lua") under `rootDir`, preferring a sibling `.luac`
// bytecode file if present beside `.lua`, or returning whichever exists. Returns empty on failure.
std::string resolveScriptPath(const std::string& rootDir, const std::string& entryRel);

// Scans `/xtapps/` and `/.xtapps/` for valid XTApp directories containing manifest.json + entry script.
std::vector<XtAppManifest> discoverApps();

// Finds an installed XTApp by `app_id`.
bool findAppById(const std::string& appId, XtAppManifest& out);

// Recursively removes an installed XTApp directory under `/xtapps/` or `/.xtapps/` and clears
// the active lockscreen selection if it pointed to this app.
bool uninstallApp(const std::string& appId);

// Loads / saves / clears the active XTApp lockscreen selection atomically at /.crosspoint/xtapp_lockscreen.json.
bool loadLockscreenSelection(XtLockscreenSelection& out);
bool saveLockscreenSelection(const XtLockscreenSelection& sel);
bool clearLockscreenSelection();

}  // namespace xtapp
