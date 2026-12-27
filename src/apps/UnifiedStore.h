#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace apps {

constexpr const char* LICORICE_BASE_URL =
    "https://raw.githubusercontent.com/omer-faruq-xteink/touch-licorice-apps/main/apps/";
constexpr const char* PLUGIN_HUB_CATALOG_URL =
    "https://raw.githubusercontent.com/crosspoint-reader/crosspoint-plugin-hub/main/catalog.json";
constexpr const char* PLUGIN_HUB_CACHE_FILE = "/.crosspoint/pluginhub_catalog_cache.json";
constexpr size_t MAX_PLUGIN_HUB_ENTRIES = 64;
constexpr size_t MAX_PLUGIN_HUB_CACHE_BYTES = 128 * 1024;

enum class StorePackageKind : uint8_t {
  LicoriceXtApp = 0,
  CrossPointPlugin = 1,
};

enum class StoreFilter : uint8_t {
  All = 0,
  LicoriceApps = 1,
  CrossPointPlugins = 2,
  Lockscreens = 3,
};

struct StorePackage {
  StorePackageKind kind = StorePackageKind::LicoriceXtApp;
  std::string id;
  std::string title;
  std::string description;
  std::string version;
  std::string baseUrl;  // always ends with '/'
  std::vector<std::string> files;
  bool isLockscreen = false;
  bool appendLitClockHours = false;
};

// Safety validators for catalog metadata and file paths.
bool isSafeCatalogId(const std::string& id);
bool isSafeCatalogRelPath(const std::string& rel);
bool isSafeCatalogBaseUrl(const std::string& baseUrl);

// Firmware compatibility check matching CrossPoint Plugin Hub's compatibility contract.
bool isPluginHubEntryCompatible(const std::string& familyCsv, const std::string& apiMin,
                                const std::string& requiresCsv);

// Returns the 12 curated C3-tested Licorice Lua XTApps.
std::vector<StorePackage> curatedLicoricePackages();

// Expands all download file paths for a package (including programmatic data/h00..h23.txt for litclock).
std::vector<std::string> resolvePackageFiles(const StorePackage& pkg);

// Parses CrossPoint Plugin Hub catalog JSON with a lightweight ArduinoJson filter.
// Supports both root arrays and {"plugins": [...]} / {"items": [...]} wrappers.
bool parsePluginHubCatalogJson(const char* json, size_t len, std::vector<StorePackage>& out,
                               size_t maxEntries = MAX_PLUGIN_HUB_ENTRIES);

// Streaming parser reading directly from an SD file with a 256 B buffer (no full-file
// RAM buffer, safe on ESP32-C3 even while Wi-Fi is active).
bool parsePluginHubCatalogFile(const char* path, std::vector<StorePackage>& out, std::string* errOut = nullptr,
                               size_t maxEntries = MAX_PLUGIN_HUB_ENTRIES);

// SD-card cache helpers for the CrossPoint Plugin Hub catalog.
bool hasCachedPluginHubCatalog();
bool loadCachedPluginHubCatalog(std::vector<StorePackage>& out);

// Search and filter helpers for the unified Store tab.
const char* storeFilterLabel(StoreFilter filter);
StoreFilter nextStoreFilter(StoreFilter current);
bool matchesStoreFilter(const StorePackage& pkg, StoreFilter filter);
bool matchesStoreQuery(const StorePackage& pkg, const std::string& query);
std::vector<size_t> filterStorePackages(const std::vector<StorePackage>& packages, StoreFilter filter,
                                        const std::string& query);

}  // namespace apps
