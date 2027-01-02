#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace apps {

constexpr const char* LICORICE_BASE_URL =
    "https://raw.githubusercontent.com/omer-faruq-xteink/touch-licorice-apps/main/apps/";
constexpr const char* CROSSDECK_APPS_BASE_URL =
    "https://raw.githubusercontent.com/gustavochanchien/crossdeck-apps/main/apps/";
constexpr const char* CROSSDECK_CATALOG_URL =
    "https://raw.githubusercontent.com/gustavochanchien/crossdeck-apps/main/catalog.json";
constexpr const char* CROSSDECK_CATALOG_CACHE_FILE = "/.crosspoint/crossdeck_catalog_cache.json";
constexpr size_t MAX_CROSSDECK_CATALOG_ENTRIES = 64;
constexpr size_t MAX_CROSSDECK_CATALOG_BYTES = 64 * 1024;
constexpr const char* PLUGIN_HUB_CATALOG_URL =
    "https://raw.githubusercontent.com/crosspoint-reader/crosspoint-plugin-hub/main/catalog.json";
constexpr const char* PLUGIN_HUB_CACHE_FILE = "/.crosspoint/pluginhub_catalog_cache.json";
constexpr size_t MAX_PLUGIN_HUB_ENTRIES = 64;
constexpr size_t MAX_PLUGIN_HUB_CACHE_BYTES = 128 * 1024;

enum class StorePackageKind : uint8_t {
  LicoriceXtApp = 0,
  CrossPointPlugin = 1,
  CrossDeckXtApp = 2,
};

enum class StoreFilter : uint8_t {
  Featured = 0,
  All = 1,
  Lockscreens = 2,
  CrossDeckApps = 3,
  LicoriceApps = 4,
  CrossPointPlugins = 5,
};

struct StorePackage {
  StorePackageKind kind = StorePackageKind::LicoriceXtApp;
  std::string id;
  std::string title;
  std::string description;
  std::string version;
  std::string baseUrl;  // always ends with '/' when populated
  std::vector<std::string> files;
  bool isLockscreen = false;
  bool isFeatured = false;
  bool usesTouch = false;
  bool isX3Port = false;
  bool appendLitClockHours = false;
  bool filesDeferredInHubCache = false;
};

struct CrossDeckAppVersion {
  std::string id;
  std::string version;
};

struct CrossDeckCatalogCache {
  uint64_t updatedAt = 0;  // Unix epoch seconds (0 if unknown)
  std::vector<CrossDeckAppVersion> entries;
};

// Pure dependency-free semver comparison (<0, 0, >0).
// Handles major.minor.patch, optional leading 'v'/'V', missing minor/patch (e.g. "1.1"), and "-prerelease" tags.
int compareSemver(const char* a, const char* b);

// Returns true iff remoteVer is strictly newer than installedVer.
bool isVersionNewer(const std::string& installedVer, const std::string& remoteVer);

// Constant-RAM streaming parsers extracting {id, version} pairs from CrossDeck catalog.json
// or the compact SD version cache file.
bool parseCrossDeckCatalogVersions(const char* json, size_t len, CrossDeckCatalogCache& out,
                                   size_t maxEntries = MAX_CROSSDECK_CATALOG_ENTRIES);
bool parseCrossDeckCatalogVersionsFile(const char* path, CrossDeckCatalogCache& out, std::string* errOut = nullptr,
                                       size_t maxEntries = MAX_CROSSDECK_CATALOG_ENTRIES);

// Compact SD-card version cache helpers (/.crosspoint/crossdeck_catalog_cache.json).
bool saveCrossDeckCatalogVersions(const CrossDeckCatalogCache& cache, const char* path = CROSSDECK_CATALOG_CACHE_FILE);
bool loadCrossDeckCatalogVersions(CrossDeckCatalogCache& out, const char* path = CROSSDECK_CATALOG_CACHE_FILE);

// Fetches CrossDeck catalog.json over Wi-Fi (when already connected), parses versions in constant RAM,
// and saves the compact cache to SD. Non-blocking no-op returning false when Wi-Fi is disconnected.
bool fetchCrossDeckCatalogVersions(CrossDeckCatalogCache& out, std::string* errOut = nullptr);

// Looks up the cached remote version for an app id (empty string if not found).
std::string remoteVersionForApp(const CrossDeckCatalogCache& cache, const std::string& id);

// Populates `pkg.version` on matching CrossDeckXtApp packages from the version cache.
void applyCrossDeckCatalogVersions(std::vector<StorePackage>& packages, const CrossDeckCatalogCache& cache);

// Deletes stale compiled `.luac` bytecode caches in an XTApp directory (root, lib/, and .cache/)
// while strictly preserving user data under `<appDir>/files/`. Returns count of removed `.luac` files.
size_t invalidateXtAppBytecodeCaches(const std::string& appDir, const std::vector<std::string>& updatedFiles = {});

// Safety validators for catalog metadata and file paths.
bool isSafeCatalogId(const std::string& id);
bool isSafeCatalogRelPath(const std::string& rel);
bool isSafeCatalogBaseUrl(const std::string& baseUrl);

// Firmware compatibility check matching CrossPoint Plugin Hub's compatibility contract.
bool isPluginHubEntryCompatible(const std::string& familyCsv, const std::string& apiMin,
                                const std::string& requiresCsv);

// True if `id` is in the built-in suggested CrossPoint Plugin spotlight list.
bool isSuggestedPluginId(const std::string& id);

// Returns the curated CrossDeck Lua XTApps (hosted in gustavochanchien/crossdeck-apps).
std::vector<StorePackage> curatedCrossDeckPackages();

// Returns the 12 curated C3-tested Licorice Lua XTApps.
std::vector<StorePackage> curatedLicoricePackages();

// Returns curated suggested CrossPoint Plugins (ready before syncing the full Plugin Hub).
std::vector<StorePackage> curatedSuggestedPlugins();

// Expands all download file paths for a package (including programmatic data/h00..h23.txt for litclock).
std::vector<std::string> resolvePackageFiles(const StorePackage& pkg);

// Parses CrossPoint Plugin Hub catalog JSON one object at a time (constant ~2 KB parser RAM).
// Supports both root arrays and {"plugins": [...]} / {"items": [...]} wrappers.
bool parsePluginHubCatalogJson(const char* json, size_t len, std::vector<StorePackage>& out,
                               size_t maxEntries = MAX_PLUGIN_HUB_ENTRIES);

// Streaming parser reading directly from an SD file one object at a time (no full-file
// or full-DOM RAM allocation; safe on ESP32-C3 even while Wi-Fi is active).
// When `summaryOnly` is true, omits `baseUrl` and `files` and sets `filesDeferredInHubCache = true`.
bool parsePluginHubCatalogFile(const char* path, std::vector<StorePackage>& out, std::string* errOut = nullptr,
                               size_t maxEntries = MAX_PLUGIN_HUB_ENTRIES, bool summaryOnly = false);

// Constant-RAM (~3 KB) streaming validator for downloaded Plugin Hub catalog files.
// Does not allocate a StorePackage vector, making it safe while Wi-Fi STA is active on ESP32-C3.
bool validatePluginHubCatalogFile(const char* path, size_t* validCountOut = nullptr, std::string* errOut = nullptr,
                                  size_t maxEntries = MAX_PLUGIN_HUB_ENTRIES);

// Resolves full download metadata (`baseUrl` + `files`) for a single Plugin Hub entry from the SD cache.
bool findCachedPluginHubPackageById(const std::string& id, StorePackage& out);

// SD-card cache helpers for the CrossPoint Plugin Hub catalog.
bool hasCachedPluginHubCatalog();
bool loadCachedPluginHubCatalog(std::vector<StorePackage>& out, bool summaryOnly = false);

// Search and filter helpers for the unified Store tab.
const char* storeFilterLabel(StoreFilter filter);
StoreFilter nextStoreFilter(StoreFilter current);
bool matchesStoreFilter(const StorePackage& pkg, StoreFilter filter);
bool matchesStoreQuery(const StorePackage& pkg, const std::string& query);
std::vector<size_t> filterStorePackages(const std::vector<StorePackage>& packages, StoreFilter filter,
                                        const std::string& query);

}  // namespace apps
