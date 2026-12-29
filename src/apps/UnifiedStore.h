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
