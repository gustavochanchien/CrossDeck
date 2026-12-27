#include "UnifiedStore.h"

#include <ArduinoJson.h>
#include <HalStorage.h>
#include <Logging.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>

#include "util/FirmwareIdentity.h"

namespace apps {
namespace {

constexpr size_t MAX_FILES_PER_PACKAGE = 64;
constexpr size_t MAX_TITLE_LEN = 64;
constexpr size_t MAX_DESC_LEN = 160;
constexpr size_t MAX_VERSION_LEN = 24;

constexpr const char* kBasicGameFiles[] = {"manifest.json", "index.lua"};
constexpr const char* kSudokuFiles[] = {"manifest.json",   "index.lua",     "data/easy.txt",
                                        "data/medium.txt", "data/hard.txt", "data/diabolical.txt"};
constexpr const char* kChessFiles[] = {"manifest.json", "index.lua",       "data/mate1.txt", "data/mate2.txt",
                                       "data/easy.txt", "data/medium.txt", "data/hard.txt",  "data/expert.txt"};
constexpr const char* kLockscreenFiles[] = {"manifest.json", "index.lua", "lockscreen.lua"};
constexpr const char* kTasksFiles[] = {"manifest.json", "index.lua", "lockscreen.lua", "lib/remote.lua"};

struct CuratedLicoriceSpec {
  const char* id;
  const char* title;
  const char* description;
  const char* const* files;
  uint8_t fileCount;
  bool isLockscreen;
  bool appendLitClockHours;
};

template <size_t N>
constexpr uint8_t arrLen(const char* const (&)[N]) {
  return static_cast<uint8_t>(N);
}

constexpr CuratedLicoriceSpec kCuratedLicorice[] = {
    {"game2048", "2048", "Classic 4x4 sliding tile puzzle", kBasicGameFiles, arrLen(kBasicGameFiles), false, false},
    {"minesweeper", "Minesweeper", "Minefield logic puzzle", kBasicGameFiles, arrLen(kBasicGameFiles), false, false},
    {"lightsout", "Lights Out", "5x5 toggle grid puzzle", kBasicGameFiles, arrLen(kBasicGameFiles), false, false},
    {"slidepuzzle", "Slide Puzzle", "15-tile sliding puzzle", kBasicGameFiles, arrLen(kBasicGameFiles), false, false},
    {"sudoku", "Sudoku", "4 difficulty packs included", kSudokuFiles, arrLen(kSudokuFiles), false, false},
    {"chess", "Chess", "Mate puzzles & chess engine", kChessFiles, arrLen(kChessFiles), false, false},
    {"wordclock", "Word Clock", "Typographic word clock", kLockscreenFiles, arrLen(kLockscreenFiles), true, false},
    {"litclock", "Literary Clock", "Book quotes for every minute", kLockscreenFiles, arrLen(kLockscreenFiles), true,
     true},
    {"weather", "Weather", "Forecast & live lockscreen", kLockscreenFiles, arrLen(kLockscreenFiles), true, false},
    {"notes", "Notes", "Quick notes & lockscreen sticky", kLockscreenFiles, arrLen(kLockscreenFiles), true, false},
    {"tasks", "Tasks", "Checklist & lockscreen tasks", kTasksFiles, arrLen(kTasksFiles), true, false},
    {"xkcd", "XKCD", "Daily XKCD comic viewer", kLockscreenFiles, arrLen(kLockscreenFiles), true, false},
};

static_assert(sizeof(kCuratedLicorice) / sizeof(kCuratedLicorice[0]) == 12, "Expected 12 curated Licorice XTApps");

std::string_view trimView(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
    s.remove_prefix(1);
  }
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
    s.remove_suffix(1);
  }
  return s;
}

template <typename Fn>
bool allCsvTokens(std::string_view csv, Fn fn) {
  size_t start = 0;
  while (true) {
    size_t end = csv.find(',', start);
    if (end == std::string_view::npos) end = csv.size();
    if (!fn(trimView(csv.substr(start, end - start)))) return false;
    if (end == csv.size()) return true;
    start = end + 1;
  }
}

bool csvContainsToken(std::string_view csv, std::string_view wanted) {
  return !allCsvTokens(csv, [wanted](std::string_view tok) { return tok != wanted; });
}

bool asciiEqualsIgnoreCase(const std::string& a, const char* b) {
  size_t i = 0;
  for (; i < a.size() && b[i] != '\0'; ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return i == a.size() && b[i] == '\0';
}

bool containsIgnoreCase(const std::string& haystack, const std::string& needleLower) {
  if (needleLower.empty()) return true;
  if (haystack.size() < needleLower.size()) return false;
  const size_t limit = haystack.size() - needleLower.size();
  for (size_t i = 0; i <= limit; ++i) {
    size_t j = 0;
    for (; j < needleLower.size(); ++j) {
      const char hc = static_cast<char>(std::tolower(static_cast<unsigned char>(haystack[i + j])));
      if (hc != needleLower[j]) break;
    }
    if (j == needleLower.size()) return true;
  }
  return false;
}

std::string truncateUtf8Safe(const char* raw, size_t maxBytes) {
  if (!raw || !raw[0]) return {};
  size_t len = strnlen(raw, maxBytes + 1);
  if (len > maxBytes) {
    len = maxBytes;
    while (len > 0 && (static_cast<unsigned char>(raw[len]) & 0xC0) == 0x80) --len;
  }
  return std::string(raw, len);
}

std::string variantToCsv(JsonVariantConst v) {
  if (v.is<const char*>()) {
    const char* s = v.as<const char*>();
    return s ? std::string(s) : std::string{};
  }
  if (v.is<JsonArrayConst>()) {
    std::string csv;
    for (JsonVariantConst elem : v.as<JsonArrayConst>()) {
      const char* s = elem.as<const char*>();
      if (!s || !s[0]) continue;
      if (!csv.empty()) csv.push_back(',');
      csv += s;
    }
    return csv;
  }
  return {};
}

std::string variantToApiMin(JsonVariantConst v) {
  if (v.is<const char*>()) {
    const char* s = v.as<const char*>();
    return s ? std::string(s) : std::string{};
  }
  if (v.is<int>()) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%d", v.as<int>());
    return buf;
  }
  return {};
}

void populateEntryFilter(JsonObject entryFilter) {
  entryFilter["name"] = true;
  entryFilter["id"] = true;
  entryFilter["title"] = true;
  entryFilter["description"] = true;
  entryFilter["version"] = true;
  entryFilter["base"] = true;
  entryFilter["files"] = true;
  entryFilter["compatibility"]["firmware_family"] = true;
  entryFilter["compatibility"]["plugin_api_min"] = true;
  entryFilter["compatibility"]["requires"] = true;
}

bool extractPluginHubPackages(const JsonDocument& doc, std::vector<StorePackage>& out, const size_t maxEntries,
                              std::string* errOut) {
  JsonArrayConst arr;
  if (doc.is<JsonArrayConst>()) {
    arr = doc.as<JsonArrayConst>();
  } else if (doc["plugins"].is<JsonArrayConst>()) {
    arr = doc["plugins"].as<JsonArrayConst>();
  } else if (doc["items"].is<JsonArrayConst>()) {
    arr = doc["items"].as<JsonArrayConst>();
  } else {
    if (errOut) *errOut = "Missing plugins array";
    return false;
  }

  out.reserve(std::min<size_t>(arr.size(), maxEntries));
  for (JsonVariantConst item : arr) {
    if (out.size() >= maxEntries) break;
    if (!item.is<JsonObjectConst>()) continue;

    const char* rawName = item["name"].as<const char*>();
    if (!rawName || !rawName[0]) rawName = item["id"].as<const char*>();
    if (!rawName || !rawName[0]) continue;

    const std::string id(rawName);
    if (asciiEqualsIgnoreCase(id, "pluginhub")) continue;
    if (!isSafeCatalogId(id)) continue;

    // Compatibility check: malformed or unsupported requirements exclude the entry.
    JsonVariantConst compat = item["compatibility"];
    if (!compat.isUnbound() && !compat.isNull()) {
      if (!compat.is<JsonObjectConst>()) continue;
      const std::string family = variantToCsv(compat["firmware_family"]);
      const std::string apiMin = variantToApiMin(compat["plugin_api_min"]);
      const std::string reqs = variantToCsv(compat["requires"]);
      if (!isPluginHubEntryCompatible(family, apiMin, reqs)) continue;
    }

    const char* rawBase = item["base"].as<const char*>();
    if (!rawBase || !rawBase[0]) continue;
    std::string baseUrl(rawBase);
    if (!isSafeCatalogBaseUrl(baseUrl)) continue;
    if (baseUrl.back() != '/') baseUrl.push_back('/');

    JsonArrayConst filesArr = item["files"].as<JsonArrayConst>();
    if (filesArr.isNull() || filesArr.size() == 0 || filesArr.size() > MAX_FILES_PER_PACKAGE) continue;

    std::vector<std::string> files;
    files.reserve(filesArr.size());
    bool allFilesSafe = true;
    for (JsonVariantConst fv : filesArr) {
      const char* f = fv.as<const char*>();
      if (!f || !isSafeCatalogRelPath(f)) {
        allFilesSafe = false;
        break;
      }
      files.emplace_back(f);
    }
    if (!allFilesSafe || files.empty()) continue;

    StorePackage pkg;
    pkg.kind = StorePackageKind::CrossPointPlugin;
    pkg.id = id;
    const char* rawTitle = item["title"].as<const char*>();
    pkg.title = (rawTitle && rawTitle[0]) ? truncateUtf8Safe(rawTitle, MAX_TITLE_LEN) : id;
    pkg.description = truncateUtf8Safe(item["description"].as<const char*>(), MAX_DESC_LEN);
    pkg.version = truncateUtf8Safe(item["version"].as<const char*>(), MAX_VERSION_LEN);
    pkg.baseUrl = std::move(baseUrl);
    pkg.files = std::move(files);
    out.push_back(std::move(pkg));
  }

  return true;
}

struct HalFileJsonReader {
  HalFile& file;
  uint8_t buf[256] = {};
  size_t pos = 0;
  size_t len = 0;

  int read() {
    if (pos >= len) {
      const int n = file.read(buf, sizeof(buf));
      if (n <= 0) return -1;
      pos = 0;
      len = static_cast<size_t>(n);
    }
    return buf[pos++];
  }

  size_t readBytes(char* dst, size_t count) {
    size_t copied = 0;
    while (copied < count) {
      if (pos >= len) {
        const int n = file.read(buf, sizeof(buf));
        if (n <= 0) break;
        pos = 0;
        len = static_cast<size_t>(n);
      }
      const size_t avail = len - pos;
      const size_t take = std::min(avail, count - copied);
      std::memcpy(dst + copied, buf + pos, take);
      pos += take;
      copied += take;
    }
    return copied;
  }

  char peekFirstNonSpace() {
    while (true) {
      const int c = read();
      if (c < 0) return '\0';
      if (!std::isspace(static_cast<unsigned char>(c))) {
        --pos;
        return static_cast<char>(c);
      }
    }
  }
};

}  // namespace

bool isSafeCatalogId(const std::string& id) {
  if (id.empty() || id.size() > 64) return false;
  if (id[0] == '.' || id == "." || id == "..") return false;
  for (const unsigned char ch : id) {
    if (!(std::isalnum(ch) || ch == '-' || ch == '_' || ch == '.')) return false;
  }
  if (id.find("..") != std::string::npos) return false;
  return true;
}

bool isSafeCatalogRelPath(const std::string& rel) {
  if (rel.empty() || rel.size() > 160) return false;
  if (rel[0] == '/' || rel[0] == '\\') return false;

  size_t segStart = 0;
  for (size_t i = 0; i <= rel.size(); ++i) {
    const bool atEnd = (i == rel.size());
    const unsigned char ch = atEnd ? '/' : static_cast<unsigned char>(rel[i]);
    if (!atEnd) {
      if (ch < 0x20 || ch == 0x7F || ch == '\\' || ch == ':') return false;
    }
    if (ch == '/') {
      const size_t segLen = i - segStart;
      if (segLen == 0) return false;
      if (segLen == 1 && rel[segStart] == '.') return false;
      if (segLen == 2 && rel[segStart] == '.' && rel[segStart + 1] == '.') return false;
      segStart = i + 1;
    }
  }
  return true;
}

bool isSafeCatalogBaseUrl(const std::string& baseUrl) {
  if (baseUrl.size() <= 8 || baseUrl.size() > 384) return false;
  if (baseUrl.rfind("https://", 0) != 0) return false;
  for (const unsigned char ch : baseUrl) {
    if (ch <= 0x20 || ch == 0x7F) return false;
  }
  return true;
}

bool isPluginHubEntryCompatible(const std::string& familyCsv, const std::string& apiMin,
                                const std::string& requiresCsv) {
  if (!familyCsv.empty() && !csvContainsToken(familyCsv, firmwareidentity::FAMILY)) {
    return false;
  }
  if (!apiMin.empty()) {
    char* end = nullptr;
    const long parsed = std::strtol(apiMin.c_str(), &end, 10);
    if (end == apiMin.c_str() || *end != '\0' || parsed < 0 || parsed > firmwareidentity::PLUGIN_API_VERSION) {
      return false;
    }
  }
  if (!requiresCsv.empty()) {
    const bool ok = allCsvTokens(requiresCsv, [](std::string_view cap) {
      return !cap.empty() && csvContainsToken(firmwareidentity::PLUGIN_CAPABILITIES, cap);
    });
    if (!ok) return false;
  }
  return true;
}

std::vector<StorePackage> curatedLicoricePackages() {
  std::vector<StorePackage> out;
  out.reserve(sizeof(kCuratedLicorice) / sizeof(kCuratedLicorice[0]));
  for (const auto& spec : kCuratedLicorice) {
    StorePackage pkg;
    pkg.kind = StorePackageKind::LicoriceXtApp;
    pkg.id = spec.id;
    pkg.title = spec.title;
    pkg.description = spec.description;
    pkg.baseUrl = std::string(LICORICE_BASE_URL) + spec.id + "/";
    pkg.files.reserve(spec.fileCount);
    for (uint8_t i = 0; i < spec.fileCount; ++i) {
      pkg.files.emplace_back(spec.files[i]);
    }
    pkg.isLockscreen = spec.isLockscreen;
    pkg.appendLitClockHours = spec.appendLitClockHours;
    out.push_back(std::move(pkg));
  }
  return out;
}

std::vector<std::string> resolvePackageFiles(const StorePackage& pkg) {
  std::vector<std::string> files;
  files.reserve(pkg.files.size() + (pkg.appendLitClockHours ? 24u : 0u));
  for (const auto& f : pkg.files) {
    files.push_back(f);
  }
  if (pkg.appendLitClockHours) {
    char hourBuf[20];
    for (int h = 0; h < 24; ++h) {
      std::snprintf(hourBuf, sizeof(hourBuf), "data/h%02d.txt", h);
      files.emplace_back(hourBuf);
    }
  }
  return files;
}

bool parsePluginHubCatalogJson(const char* json, const size_t len, std::vector<StorePackage>& out,
                               const size_t maxEntries) {
  out.clear();
  if (!json || len == 0 || maxEntries == 0) return false;

  // Inspect leading non-whitespace character so our ArduinoJson filter matches
  // either a root array [...] or a wrapper object {"plugins": [...]} / {"items": [...]}.
  size_t pos = 0;
  while (pos < len && std::isspace(static_cast<unsigned char>(json[pos]))) ++pos;
  if (pos >= len || (json[pos] != '[' && json[pos] != '{')) return false;

  JsonDocument filter;
  if (json[pos] == '[') {
    populateEntryFilter(filter[0].to<JsonObject>());
  } else {
    populateEntryFilter(filter["plugins"][0].to<JsonObject>());
    populateEntryFilter(filter["items"][0].to<JsonObject>());
  }

  JsonDocument doc;
  const auto err = deserializeJson(doc, json, len, DeserializationOption::Filter(filter));
  if (err != DeserializationError::Ok) {
    LOG_ERR("STORE", "Plugin Hub catalog JSON parse error: %s", err.c_str());
    return false;
  }

  return extractPluginHubPackages(doc, out, maxEntries, nullptr);
}

bool parsePluginHubCatalogFile(const char* path, std::vector<StorePackage>& out, std::string* errOut,
                               const size_t maxEntries) {
  out.clear();
  if (!path || !path[0] || maxEntries == 0) {
    if (errOut) *errOut = "Invalid path";
    return false;
  }
  HalFile file = Storage.open(path, O_RDONLY);
  if (!file) {
    if (errOut) *errOut = "Cannot open file";
    return false;
  }
  const size_t fileSize = file.size();
  if (fileSize == 0 || fileSize > MAX_PLUGIN_HUB_CACHE_BYTES) {
    file.close();
    if (errOut) *errOut = (fileSize == 0) ? "Empty response" : "Catalog too large";
    return false;
  }

  HalFileJsonReader reader{file};
  const char lead = reader.peekFirstNonSpace();
  if (lead != '[' && lead != '{') {
    file.close();
    if (errOut) *errOut = "Not JSON";
    return false;
  }

  JsonDocument filter;
  if (lead == '[') {
    populateEntryFilter(filter[0].to<JsonObject>());
  } else {
    populateEntryFilter(filter["plugins"][0].to<JsonObject>());
    populateEntryFilter(filter["items"][0].to<JsonObject>());
  }

  JsonDocument doc;
  const auto err = deserializeJson(doc, reader, DeserializationOption::Filter(filter));
  file.close();
  if (err != DeserializationError::Ok) {
    LOG_ERR("STORE", "Plugin Hub catalog stream parse error: %s", err.c_str());
    if (errOut) *errOut = err.c_str();
    return false;
  }

  return extractPluginHubPackages(doc, out, maxEntries, errOut);
}

bool hasCachedPluginHubCatalog() { return Storage.exists(PLUGIN_HUB_CACHE_FILE); }

bool loadCachedPluginHubCatalog(std::vector<StorePackage>& out) {
  out.clear();
  if (!hasCachedPluginHubCatalog()) return false;
  return parsePluginHubCatalogFile(PLUGIN_HUB_CACHE_FILE, out);
}

const char* storeFilterLabel(const StoreFilter filter) {
  switch (filter) {
    case StoreFilter::LicoriceApps:
      return "Licorice Apps";
    case StoreFilter::CrossPointPlugins:
      return "CrossPoint Plugins";
    case StoreFilter::Lockscreens:
      return "Lockscreens";
    case StoreFilter::All:
    default:
      return "All";
  }
}

StoreFilter nextStoreFilter(const StoreFilter current) {
  switch (current) {
    case StoreFilter::All:
      return StoreFilter::LicoriceApps;
    case StoreFilter::LicoriceApps:
      return StoreFilter::CrossPointPlugins;
    case StoreFilter::CrossPointPlugins:
      return StoreFilter::Lockscreens;
    case StoreFilter::Lockscreens:
    default:
      return StoreFilter::All;
  }
}

bool matchesStoreFilter(const StorePackage& pkg, const StoreFilter filter) {
  switch (filter) {
    case StoreFilter::LicoriceApps:
      return pkg.kind == StorePackageKind::LicoriceXtApp;
    case StoreFilter::CrossPointPlugins:
      return pkg.kind == StorePackageKind::CrossPointPlugin;
    case StoreFilter::Lockscreens:
      return pkg.kind == StorePackageKind::LicoriceXtApp && pkg.isLockscreen;
    case StoreFilter::All:
    default:
      return true;
  }
}

bool matchesStoreQuery(const StorePackage& pkg, const std::string& query) {
  const std::string_view trimmed = trimView(query);
  if (trimmed.empty()) return true;

  std::string needleLower;
  needleLower.reserve(trimmed.size());
  for (const char ch : trimmed) {
    needleLower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
  }
  return containsIgnoreCase(pkg.title, needleLower) || containsIgnoreCase(pkg.id, needleLower) ||
         containsIgnoreCase(pkg.description, needleLower);
}

std::vector<size_t> filterStorePackages(const std::vector<StorePackage>& packages, const StoreFilter filter,
                                        const std::string& query) {
  std::vector<size_t> indices;
  indices.reserve(packages.size());
  for (size_t i = 0; i < packages.size(); ++i) {
    if (matchesStoreFilter(packages[i], filter) && matchesStoreQuery(packages[i], query)) {
      indices.push_back(i);
    }
  }
  return indices;
}

}  // namespace apps
