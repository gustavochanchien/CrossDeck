#include "UnifiedStore.h"

#include <ArduinoJson.h>
#include <HalStorage.h>
#include <Logging.h>

#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string_view>

#if defined(ESP_PLATFORM)
#include <Arduino.h>
#include <WiFi.h>

#include "network/HttpDownloader.h"
#endif

#include "util/FirmwareIdentity.h"

namespace apps {
namespace {

constexpr size_t MAX_FILES_PER_PACKAGE = 64;
constexpr size_t MAX_TITLE_LEN = 64;
constexpr size_t MAX_DESC_LEN = 160;
constexpr size_t MAX_VERSION_LEN = 24;
constexpr size_t MAX_SINGLE_ENTRY_BYTES = 8192;

constexpr const char* kBasicGameFiles[] = {"manifest.json", "favicon.ico", "index.lua"};
constexpr const char* kMagic8BallFiles[] = {"manifest.json", "favicon.ico", "index.lua"};
constexpr const char* kSudokuFiles[] = {"manifest.json", "favicon.ico", "index.lua",     "data/easy.txt",
                                        "data/medium.txt", "data/hard.txt", "data/diabolical.txt"};
constexpr const char* kChessFiles[] = {"manifest.json", "favicon.ico", "index.lua",       "data/mate1.txt",
                                       "data/mate2.txt", "data/easy.txt", "data/medium.txt", "data/hard.txt",
                                       "data/expert.txt"};
constexpr const char* kLockscreenFiles[] = {"manifest.json", "favicon.ico", "index.lua", "lockscreen.lua"};
constexpr const char* kLockStudioFiles[] = {"manifest.json", "favicon.ico", "index.lua",       "lockscreen.lua", "lib/cfg.lua",
                                            "lib/weather.lua", "lib/w_reading.lua", "lib/w_sys.lua", "lib/widgets.lua"};
constexpr const char* kTasksFiles[] = {"manifest.json", "favicon.ico", "index.lua", "lockscreen.lua", "lib/remote.lua"};
constexpr const char* kFreeBooksFiles[] = {"manifest.json", "favicon.ico",   "index.lua",
                                           "lib/sources.lua", "lib/downloads.lua", "lib/views.lua"};
constexpr const char* kNekoLiteFiles[] = {"manifest.json",   "favicon.ico",    "index.lua",     "lib/mangadex.lua",
                                          "lib/browse.lua", "lib/download.lua", "lib/stream.lua", "lib/downloads.lua"};
constexpr const char* kCdChessFiles[] = {"manifest.json", "favicon.ico", "index.lua",
                                         "data/mate1.txt", "data/mate2.txt", "data/tactics.txt"};

// Curated CrossPoint Plugin file lists (used when Plugin Hub hasn't been synced yet).
constexpr const char* kFiresideFiles[] = {"manifest.json", "device.json", "README.md", "DETAILS.md"};
constexpr const char* kDictionariesFiles[] = {"manifest.json",       "device.json",         "plugin.js",
                                              "README.md",           "DETAILS.md",          "catalog/index.json",
                                              "catalog/all-1.json",  "catalog/all-2.json",  "catalog/all-3.json"};
constexpr const char* kFontsFiles[] = {"manifest.json", "plugin.js", "README.md", "DETAILS.md"};
constexpr const char* kHackerNewsFiles[] = {"manifest.json", "device.json", "README.md", "DETAILS.md"};
constexpr const char* kBookFusionFiles[] = {"manifest.json", "device.json", "plugin.js", "README.md", "DETAILS.md"};
constexpr const char* kWebNovelFiles[] = {"manifest.json", "plugin.js", "README.md"};
constexpr const char* kWallpapersFiles[] = {"manifest.json", "device.json", "README.md", "DETAILS.md"};
constexpr const char* kEinktoolsWallpapersFiles[] = {"manifest.json", "device.json", "README.md"};
constexpr const char* kSend2EreaderFiles[] = {"manifest.json", "device.json", "settings.json",
                                              "plugin.js",     "README.md",   "DETAILS.md"};
constexpr const char* kCrossbagFiles[] = {"manifest.json", "device.json", "plugin.js", "README.md", "DETAILS.md"};

struct CuratedXtAppSpec {
  const char* id;
  const char* title;
  const char* description;
  const char* const* files;
  uint8_t fileCount;
  bool isLockscreen;
  bool isFeatured;
  bool isX3Port;
  bool appendLitClockHours;
};

struct CuratedPluginSpec {
  const char* id;
  const char* title;
  const char* description;
  const char* version;
  const char* baseUrl;
  const char* const* files;
  uint8_t fileCount;
};

template <size_t N>
constexpr uint8_t arrLen(const char* const (&)[N]) {
  return static_cast<uint8_t>(N);
}

constexpr CuratedXtAppSpec kCuratedCrossDeck[] = {
    {"lockstudio", "Lockscreen Studio",
     "Custom lockscreen builder: Weather, Reading Stats, Charge Graph, Wi-Fi, QR, HD Moon, Photo & Notes",
     kLockStudioFiles, arrLen(kLockStudioFiles), true, true, false, false},
    {"magic8ball", "Magic 8-Ball", "Shake or tap to ask fate (CrossDeck)", kMagic8BallFiles, arrLen(kMagic8BallFiles),
     false, true, false, false},
    {"battleship", "Battleship", "8x8 naval battle vs Hunt & Target AI", kBasicGameFiles, arrLen(kBasicGameFiles),
     false, true, false, false},
    {"tictactoe", "Tic-Tac-Toe", "3x3 vs Unbeatable Minimax AI or 2-Player", kBasicGameFiles, arrLen(kBasicGameFiles),
     false, true, false, false},
    {"mastermind", "Mastermind", "4-slot codebreaker with 6 symbols & peg hints", kBasicGameFiles,
     arrLen(kBasicGameFiles), false, true, false, false},
    {"chessplay", "Chess vs AI", "Full Chess game vs AI or 2-Player pass-and-play", kBasicGameFiles,
     arrLen(kBasicGameFiles), false, true, false, false},
    {"calculator", "Calculator", "Scientific expression calculator with history", kBasicGameFiles,
     arrLen(kBasicGameFiles), false, true, false, false},
    {"dailyquotes", "Daily Quotes", "Literary quotes, custom entries & live lockscreen", kLockscreenFiles,
     arrLen(kLockscreenFiles), true, true, false, false},
    {"qrwallet", "QR Wallet", "Save, pin & display scannable QR codes + lockscreen", kLockscreenFiles,
     arrLen(kLockscreenFiles), true, true, false, false},
    {"cd_tasks", "Checklists", "Fast CrossDeck-native checklists, repeat rules & lockscreen", kLockscreenFiles,
     arrLen(kLockscreenFiles), true, true, false, false},
    {"cd_notes", "Quick Notes", "Crisp CrossDeck-native notes, offline QR share & lockscreen", kLockscreenFiles,
     arrLen(kLockscreenFiles), true, true, false, false},
    {"cd_weather", "SkyCast Weather", "Offline-first weather dashboard, Dark Mode & lockscreen", kLockscreenFiles,
     arrLen(kLockscreenFiles), true, true, false, false},
    {"cd_clocks", "TypoClock", "Word Clock, Swiss Minimal & Analog Bauhaus + Dark Mode", kLockscreenFiles,
     arrLen(kLockscreenFiles), true, true, false, false},
    {"cd_sudoku", "Sudoku Zen", "Modern 9x9 Sudoku with pencil marks, hints & instant generator", kBasicGameFiles,
     arrLen(kBasicGameFiles), false, true, false, false},
    {"cd_2048", "2048 Crisp", "High-contrast e-ink 2048 with tiered tiles & 1-level undo", kBasicGameFiles,
     arrLen(kBasicGameFiles), false, true, false, false},
    {"cd_mines", "Minesweeper Pro", "Crisp Minesweeper with safe first click, auto-chord & flag mode",
     kBasicGameFiles, arrLen(kBasicGameFiles), false, true, false, false},
    {"freebooks", "FreeBooks", "Public-domain EPUBs: Gutenberg, Internet Archive, Wikisource & Standard Ebooks",
     kFreeBooksFiles, arrLen(kFreeBooksFiles), false, true, false, false},
    {"neko_lite", "Neko-Lite", "MangaDex browser, live reader & HD .xtc offline downloader",
     kNekoLiteFiles, arrLen(kNekoLiteFiles), false, true, false, false},
    {"cd_comics", "StripDeck Comics", "Clean xkcd comic reader with offline cache, alt-text & lockscreen",
     kLockscreenFiles, arrLen(kLockscreenFiles), true, true, false, false},
    {"cd_chess", "Tactics Chess", "Crisp e-ink chess tactics trainer with 90 mate & tactic puzzles",
     kCdChessFiles, arrLen(kCdChessFiles), false, true, false, false},
    {"cd_puzzles", "GridBox Puzzles", "Modern Lights Out (GF(2) solver hint) & Slide Puzzle (3x3-5x5)",
     kBasicGameFiles, arrLen(kBasicGameFiles), false, true, false, false},
    {"wordclock", "Word Clock", "Typographic word clock & live lockscreen", kLockscreenFiles, arrLen(kLockscreenFiles),
     true, true, true, false},
    {"litclock", "Literary Clock", "Book quotes for every minute & live lockscreen", kLockscreenFiles,
     arrLen(kLockscreenFiles), true, true, true, true},
    {"weather", "Weather", "Open-Meteo forecast & live lockscreen", kLockscreenFiles, arrLen(kLockscreenFiles), true,
     true, true, false},
    {"notes", "Notes", "Quick notes, QR codes & lockscreen sticky", kLockscreenFiles, arrLen(kLockscreenFiles), true,
     true, true, false},
    {"tasks", "Tasks", "Checklist, repeating items & lockscreen tasks", kTasksFiles, arrLen(kTasksFiles), true, true,
     true, false},
    {"xkcd", "xkcd", "Daily xkcd comic viewer & sleep screen", kLockscreenFiles, arrLen(kLockscreenFiles), true, true,
     true, false},
    {"sudoku", "Sudoku", "9x9 Sudoku with 4 difficulty packs", kSudokuFiles, arrLen(kSudokuFiles), false, true, true,
     false},
    {"chess", "Chess Puzzles", "2400 Lichess tactics & mate puzzles", kChessFiles, arrLen(kChessFiles), false, true,
     true, false},
    {"game2048", "2048", "Classic 4x4 sliding tile puzzle", kBasicGameFiles, arrLen(kBasicGameFiles), false, true, true,
     false},
    {"minesweeper", "Minesweeper", "Logic-solvable minefield puzzle", kBasicGameFiles, arrLen(kBasicGameFiles), false,
     false, true, false},
    {"lightsout", "Lights Out", "5x5 toggle grid puzzle with solver hint", kBasicGameFiles, arrLen(kBasicGameFiles),
     false, false, true, false},
    {"slidepuzzle", "Slide Puzzle", "3x3 to 7x7 sliding-tile puzzle", kBasicGameFiles, arrLen(kBasicGameFiles), false,
     false, true, false},
};

static_assert(sizeof(kCuratedCrossDeck) / sizeof(kCuratedCrossDeck[0]) == 33, "Expected 33 curated CrossDeck XTApps");

constexpr CuratedPluginSpec kSuggestedPlugins[] = {
    {"fireside-folio", "Fireside Folio", "Free public-domain books, comics & magazines", "1.0.0",
     "https://raw.githubusercontent.com/hashfunction/fireside-folio.crosspoint-plugin/v1.0.0/"
     "fireside-folio.crosspoint-plugin/",
     kFiresideFiles, arrLen(kFiresideFiles)},
    {"dictionaries", "Dictionaries", "Offline dictionaries for built-in word lookup", "1.0.0",
     "https://raw.githubusercontent.com/itsthisjustin/dictionaries.crosspoint-plugin/v1.0.0/"
     "dictionaries.crosspoint-plugin/",
     kDictionariesFiles, arrLen(kDictionariesFiles)},
    {"fonts", "Fonts", "Browse & install precompiled reading fonts", "0.7.0",
     "https://raw.githubusercontent.com/josmerod/fonts.crosspoint-plugin/v0.7.0/fonts.crosspoint-plugin/", kFontsFiles,
     arrLen(kFontsFiles)},
    {"hackernews", "Hacker News", "Browse & save HN articles for offline reading", "0.1.0",
     "https://raw.githubusercontent.com/lukesthl/hackernews.crosspoint-plugin/v0.1.0/hackernews.crosspoint-plugin/",
     kHackerNewsFiles, arrLen(kHackerNewsFiles)},
    {"bookfusion", "BookFusion", "Browse and download your BookFusion library", "1.3.0",
     "https://raw.githubusercontent.com/itsthisjustin/bookfusion.crosspoint-plugin/v1.3.0/"
     "bookfusion.crosspoint-plugin/",
     kBookFusionFiles, arrLen(kBookFusionFiles)},
    {"webnovel", "Web Novels", "Royal Road, Scribble Hub & AO3 as EPUB", "0.6.4",
     "https://raw.githubusercontent.com/PrithirajN/crosspoint-webnovel-plugin/v0.6.4/webnovel.crosspoint-plugin/",
     kWebNovelFiles, arrLen(kWebNovelFiles)},
    {"wallpapers", "Wallpaper Downloader", "Curated ReadMe.club sleep-screen wallpapers", "0.1.5",
     "https://raw.githubusercontent.com/jadehawk/wallpapers.crosspoint-plugin/v0.1.5/wallpapers.crosspoint-plugin/",
     kWallpapersFiles, arrLen(kWallpapersFiles)},
    {"einktools-wallpapers", "einktools Wallpapers", "Public-domain dithered art for Xteink", "0.1.1",
     "https://raw.githubusercontent.com/einktools/einktools-wallpapers.crosspoint-plugin/v0.1.1/"
     "einktools-wallpapers.crosspoint-plugin/",
     kEinktoolsWallpapersFiles, arrLen(kEinktoolsWallpapersFiles)},
    {"send2ereader", "Send2Ereader", "Receive books wirelessly via Send2Ereader", "0.1.11",
     "https://raw.githubusercontent.com/jadehawk/send2ereader.crosspoint-plugin/v0.1.11/"
     "send2ereader.crosspoint-plugin/",
     kSend2EreaderFiles, arrLen(kSend2EreaderFiles)},
    {"crossbag", "Crossbag", "Pull Wallabag articles onto device as EPUBs", "0.1.0",
     "https://raw.githubusercontent.com/willthong/crossbag/v0.1.0/crossbag.crosspoint-plugin/", kCrossbagFiles,
     arrLen(kCrossbagFiles)},
};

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

struct SemverParts {
  uint32_t major = 0;
  uint32_t minor = 0;
  uint32_t patch = 0;
  std::string_view prerelease;
  bool valid = false;
};

bool parseUint32Component(const char*& p, uint32_t& out) {
  if (!p || !std::isdigit(static_cast<unsigned char>(*p))) return false;
  uint32_t val = 0;
  while (std::isdigit(static_cast<unsigned char>(*p))) {
    const uint32_t digit = static_cast<uint32_t>(*p - '0');
    if (val <= (UINT32_MAX - digit) / 10u) {
      val = val * 10u + digit;
    } else {
      val = UINT32_MAX;
    }
    ++p;
  }
  out = val;
  return true;
}

SemverParts parseSemver(const char* raw) {
  SemverParts parts;
  if (!raw) return parts;
  const char* p = raw;
  while (*p && std::isspace(static_cast<unsigned char>(*p))) ++p;
  if (*p == 'v' || *p == 'V') ++p;
  if (!parseUint32Component(p, parts.major)) return parts;
  parts.valid = true;
  if (*p == '.') {
    ++p;
    if (!parseUint32Component(p, parts.minor)) return parts;
    if (*p == '.') {
      ++p;
      if (!parseUint32Component(p, parts.patch)) return parts;
    }
  }
  if (*p == '-') {
    ++p;
    const char* preStart = p;
    while (*p && *p != '+' && !std::isspace(static_cast<unsigned char>(*p))) ++p;
    parts.prerelease = std::string_view(preStart, static_cast<size_t>(p - preStart));
  }
  return parts;
}

bool isSafeVersionString(const std::string& ver) {
  if (ver.empty() || ver.size() > MAX_VERSION_LEN) return false;
  for (const unsigned char ch : ver) {
    if (!(std::isalnum(ch) || ch == '.' || ch == '-' || ch == '_' || ch == '+')) return false;
  }
  return true;
}

bool endsWithSuffix(const std::string& s, const char* suffix) {
  const size_t suffixLen = std::strlen(suffix);
  return s.size() >= suffixLen && s.compare(s.size() - suffixLen, suffixLen, suffix) == 0;
}

size_t purgeLuacInSingleDir(const std::string& dirPath) {
  if (dirPath.empty() || !Storage.exists(dirPath.c_str())) return 0;
  HalFile dir = Storage.open(dirPath.c_str(), O_RDONLY);
  if (!dir || !dir.isDirectory()) {
    if (dir) dir.close();
    return 0;
  }
  std::vector<std::string> toRemove;
  for (int guard = 0; guard < 128; ++guard) {
    HalFile entry = dir.openNextFile();
    if (!entry) break;
    const bool isDir = entry.isDirectory();
    char nameBuf[96] = {};
    entry.getName(nameBuf, sizeof(nameBuf));
    entry.close();
    if (isDir || nameBuf[0] == '\0') continue;
    const std::string name(nameBuf);
    if (endsWithSuffix(name, ".luac")) {
      toRemove.push_back(dirPath + "/" + name);
    }
  }
  dir.close();

  size_t removed = 0;
  for (const auto& fullPath : toRemove) {
    if (Storage.remove(fullPath.c_str())) {
      ++removed;
    }
  }
  return removed;
}

bool parseSingleCrossDeckVersionObject(const std::string& objJson, const JsonDocument& versionFilter, std::string& idOut,
                                       std::string& versionOut) {
  JsonDocument doc;
  const auto err =
      deserializeJson(doc, objJson.c_str(), objJson.size(), DeserializationOption::Filter(versionFilter));
  if (err != DeserializationError::Ok || !doc.is<JsonObjectConst>()) {
    return false;
  }
  JsonObjectConst item = doc.as<JsonObjectConst>();
  const char* rawId = item["id"].as<const char*>();
  const char* rawVer = item["version"].as<const char*>();
  if (!rawId || !rawId[0] || !rawVer || !rawVer[0]) return false;

  std::string id(rawId);
  std::string ver = truncateUtf8Safe(rawVer, MAX_VERSION_LEN);
  if (!isSafeCatalogId(id) || !isSafeVersionString(ver)) return false;

  idOut = std::move(id);
  versionOut = std::move(ver);
  return true;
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

bool parseSinglePluginObject(const std::string& objJson, const JsonDocument& entryFilter, StorePackage& pkg,
                             const bool summaryOnly) {
  JsonDocument doc;
  const auto err = deserializeJson(doc, objJson.c_str(), objJson.size(), DeserializationOption::Filter(entryFilter));
  if (err != DeserializationError::Ok || !doc.is<JsonObjectConst>()) {
    return false;
  }
  JsonObjectConst item = doc.as<JsonObjectConst>();

  const char* rawName = item["name"].as<const char*>();
  if (!rawName || !rawName[0]) rawName = item["id"].as<const char*>();
  if (!rawName || !rawName[0]) return false;

  const std::string id(rawName);
  if (asciiEqualsIgnoreCase(id, "pluginhub")) return false;
  if (!isSafeCatalogId(id)) return false;

  JsonVariantConst compat = item["compatibility"];
  if (!compat.isUnbound() && !compat.isNull()) {
    if (!compat.is<JsonObjectConst>()) return false;
    const std::string family = variantToCsv(compat["firmware_family"]);
    const std::string apiMin = variantToApiMin(compat["plugin_api_min"]);
    const std::string reqs = variantToCsv(compat["requires"]);
    if (!isPluginHubEntryCompatible(family, apiMin, reqs)) return false;
  }

  const char* rawBase = item["base"].as<const char*>();
  if (!rawBase || !rawBase[0]) return false;
  std::string baseUrl(rawBase);
  if (!isSafeCatalogBaseUrl(baseUrl)) return false;
  if (baseUrl.back() != '/') baseUrl.push_back('/');

  JsonArrayConst filesArr = item["files"].as<JsonArrayConst>();
  if (filesArr.isNull() || filesArr.size() == 0 || filesArr.size() > MAX_FILES_PER_PACKAGE) return false;

  std::vector<std::string> files;
  if (!summaryOnly) files.reserve(filesArr.size());
  size_t safeCount = 0;
  for (JsonVariantConst fv : filesArr) {
    const char* f = fv.as<const char*>();
    if (!f || !isSafeCatalogRelPath(f)) {
      return false;
    }
    ++safeCount;
    if (!summaryOnly) files.emplace_back(f);
  }
  if (safeCount == 0) return false;

  pkg = StorePackage{};
  pkg.kind = StorePackageKind::CrossPointPlugin;
  pkg.id = id;
  const char* rawTitle = item["title"].as<const char*>();
  pkg.title = (rawTitle && rawTitle[0]) ? truncateUtf8Safe(rawTitle, MAX_TITLE_LEN) : id;
  pkg.description = truncateUtf8Safe(item["description"].as<const char*>(), MAX_DESC_LEN);
  pkg.version = truncateUtf8Safe(item["version"].as<const char*>(), MAX_VERSION_LEN);
  pkg.isFeatured = isSuggestedPluginId(id);
  if (summaryOnly) {
    pkg.filesDeferredInHubCache = true;
  } else {
    pkg.baseUrl = std::move(baseUrl);
    pkg.files = std::move(files);
  }
  return true;
}

// Byte-streaming readers for constant-RAM JSON array iteration.
struct MemByteSource {
  const char* data = nullptr;
  size_t len = 0;
  size_t pos = 0;

  int get() { return (pos < len) ? static_cast<unsigned char>(data[pos++]) : -1; }
};

struct HalFileByteSource {
  HalFile& file;
  uint8_t buf[256] = {};
  size_t pos = 0;
  size_t len = 0;

  int get() {
    if (pos >= len) {
      const int n = file.read(buf, sizeof(buf));
      if (n <= 0) return -1;
      pos = 0;
      len = static_cast<size_t>(n);
    }
    return buf[pos++];
  }
};

template <typename Source>
class JsonArrayStreamer {
 public:
  explicit JsonArrayStreamer(Source& src) : src_(src) {}

  int peek() {
    if (!hasPeek_) {
      peekChar_ = src_.get();
      hasPeek_ = true;
    }
    return peekChar_;
  }

  int next() {
    if (hasPeek_) {
      hasPeek_ = false;
      return peekChar_;
    }
    return src_.get();
  }

  void skipWs() {
    while (true) {
      const int c = peek();
      if (c < 0 || !std::isspace(static_cast<unsigned char>(c))) return;
      next();
    }
  }

  bool readString(std::string& out, const size_t maxLen) {
    out.clear();
    if (next() != '"') return false;
    while (true) {
      const int c = next();
      if (c < 0) return false;
      if (c == '"') return true;
      if (c == '\\') {
        const int esc = next();
        if (esc < 0) return false;
        if (out.size() < maxLen) out.push_back(static_cast<char>(esc));
      } else {
        if (out.size() < maxLen) out.push_back(static_cast<char>(c));
      }
    }
  }

  bool skipString() {
    if (next() != '"') return false;
    while (true) {
      const int c = next();
      if (c < 0) return false;
      if (c == '"') return true;
      if (c == '\\') {
        if (next() < 0) return false;
      }
    }
  }

  bool skipValue() {
    skipWs();
    const int c = peek();
    if (c < 0) return false;
    if (c == '"') return skipString();
    if (c == '{' || c == '[') {
      const int open = next();
      const int close = (open == '{') ? '}' : ']';
      int depth = 1;
      while (depth > 0) {
        const int ch = next();
        if (ch < 0) return false;
        if (ch == '"') {
          while (true) {
            const int sc = next();
            if (sc < 0) return false;
            if (sc == '"') break;
            if (sc == '\\' && next() < 0) return false;
          }
        } else if (ch == open) {
          ++depth;
        } else if (ch == close) {
          --depth;
        }
      }
      return true;
    }
    // Primitive token (number, true, false, null)
    while (true) {
      const int ch = peek();
      if (ch < 0 || ch == ',' || ch == '}' || ch == ']' || std::isspace(static_cast<unsigned char>(ch))) {
        return true;
      }
      next();
    }
  }

  bool readUint64(uint64_t& out) {
    skipWs();
    int c = peek();
    if (c < '0' || c > '9') return false;
    uint64_t val = 0;
    while (true) {
      c = peek();
      if (c < '0' || c > '9') break;
      next();
      const uint64_t digit = static_cast<uint64_t>(c - '0');
      if (val <= (UINT64_MAX - digit) / 10ULL) {
        val = val * 10ULL + digit;
      }
    }
    out = val;
    return true;
  }

  // Advances to right after the '[' of either a root array or root object's matching key array.
  // If `updatedAtOut` is provided and an "updated_at" integer field precedes the array, captures it.
  bool seekToNamedArray(const char* key1, const char* key2, std::string* errOut, uint64_t* updatedAtOut = nullptr) {
    skipWs();
    const int lead = peek();
    if (lead == '[') {
      next();
      return true;
    }
    if (lead != '{') {
      if (errOut) *errOut = "Not JSON";
      return false;
    }
    next();  // consume '{'
    std::string key;
    while (true) {
      skipWs();
      const int c = peek();
      if (c < 0 || c == '}') {
        if (errOut) *errOut = "Missing catalog array";
        return false;
      }
      if (c == ',') {
        next();
        continue;
      }
      if (c != '"') {
        if (errOut) *errOut = "Invalid JSON object";
        return false;
      }
      if (!readString(key, 32)) {
        if (errOut) *errOut = "Unterminated key";
        return false;
      }
      skipWs();
      if (next() != ':') {
        if (errOut) *errOut = "Expected ':'";
        return false;
      }
      skipWs();
      const bool matchesKey = (key1 && key == key1) || (key2 && key == key2);
      if (matchesKey && peek() == '[') {
        next();  // consume '['
        return true;
      }
      if (updatedAtOut && key == "updated_at") {
        uint64_t ts = 0;
        if (readUint64(ts)) {
          *updatedAtOut = ts;
          continue;
        }
      }
      if (!skipValue()) {
        if (errOut) *errOut = "Malformed JSON value";
        return false;
      }
    }
  }

  // Reads the next element of the current JSON array.
  // Returns true if an object was read into `objOut` (with `oversized` set if truncated/skipped).
  // Sets `done = true` on clean ']' termination, or returns false with `errOut` on syntax error.
  bool readNextElement(std::string& objOut, bool& isObject, bool& oversized, bool& done, std::string* errOut) {
    objOut.clear();
    isObject = false;
    oversized = false;
    done = false;

    skipWs();
    int c = peek();
    if (c == ',') {
      next();
      skipWs();
      c = peek();
    }
    if (c == ']') {
      next();
      done = true;
      return true;
    }
    if (c < 0) {
      if (errOut) *errOut = "Truncated JSON";
      return false;
    }
    if (c != '{') {
      return skipValue();
    }

    isObject = true;
    int depth = 0;
    bool inString = false;
    bool escaped = false;
    while (true) {
      const int ch = next();
      if (ch < 0) {
        if (errOut) *errOut = "Truncated JSON object";
        return false;
      }
      if (!oversized) {
        if (objOut.size() < MAX_SINGLE_ENTRY_BYTES) {
          objOut.push_back(static_cast<char>(ch));
        } else {
          oversized = true;
          objOut.clear();
        }
      }
      if (inString) {
        if (escaped) {
          escaped = false;
        } else if (ch == '\\') {
          escaped = true;
        } else if (ch == '"') {
          inString = false;
        }
      } else {
        if (ch == '"') {
          inString = true;
        } else if (ch == '{') {
          ++depth;
        } else if (ch == '}') {
          --depth;
          if (depth == 0) return true;
        }
      }
    }
  }

 private:
  Source& src_;
  bool hasPeek_ = false;
  int peekChar_ = -1;
};

template <typename Source, typename OnPackage>
bool streamPluginHubPackages(Source& src, const size_t maxEntries, const bool summaryOnly, std::string* errOut,
                             OnPackage onPackage) {
  JsonArrayStreamer<Source> streamer(src);
  if (!streamer.seekToNamedArray("plugins", "items", errOut)) {
    return false;
  }

  JsonDocument entryFilter;
  populateEntryFilter(entryFilter.to<JsonObject>());

  std::string objBuf;
  objBuf.reserve(1024);
  size_t emitted = 0;
  StorePackage pkg;

  while (true) {
    bool isObject = false;
    bool oversized = false;
    bool done = false;
    if (!streamer.readNextElement(objBuf, isObject, oversized, done, errOut)) {
      return false;
    }
    if (done) break;
    if (!isObject || oversized || emitted >= maxEntries) continue;

    if (parseSinglePluginObject(objBuf, entryFilter, pkg, summaryOnly)) {
      ++emitted;
      if (!onPackage(std::move(pkg))) {
        break;
      }
    }
  }
  return true;
}

template <typename Source>
bool streamCrossDeckCatalogVersions(Source& src, const size_t maxEntries, CrossDeckCatalogCache& out,
                                    std::string* errOut) {
  out.updatedAt = 0;
  out.entries.clear();

  JsonArrayStreamer<Source> streamer(src);
  if (!streamer.seekToNamedArray("apps", nullptr, errOut, &out.updatedAt)) {
    return false;
  }

  JsonDocument versionFilter;
  versionFilter["id"] = true;
  versionFilter["version"] = true;

  std::string objBuf;
  objBuf.reserve(512);
  std::string id;
  std::string ver;

  while (true) {
    bool isObject = false;
    bool oversized = false;
    bool done = false;
    if (!streamer.readNextElement(objBuf, isObject, oversized, done, errOut)) {
      out.entries.clear();
      return false;
    }
    if (done) break;
    if (!isObject || oversized) continue;

    if (!parseSingleCrossDeckVersionObject(objBuf, versionFilter, id, ver)) continue;

    bool updatedExisting = false;
    for (auto& existing : out.entries) {
      if (existing.id == id) {
        existing.version = std::move(ver);
        updatedExisting = true;
        break;
      }
    }
    if (!updatedExisting && out.entries.size() < maxEntries) {
      out.entries.push_back(CrossDeckAppVersion{std::move(id), std::move(ver)});
    }
  }
  return true;
}

}  // namespace

int compareSemver(const char* a, const char* b) {
  const SemverParts pa = parseSemver(a);
  const SemverParts pb = parseSemver(b);
  if (pa.major != pb.major) return (pa.major < pb.major) ? -1 : 1;
  if (pa.minor != pb.minor) return (pa.minor < pb.minor) ? -1 : 1;
  if (pa.patch != pb.patch) return (pa.patch < pb.patch) ? -1 : 1;
  if (pa.prerelease.empty() && pb.prerelease.empty()) return 0;
  if (!pa.prerelease.empty() && pb.prerelease.empty()) return -1;
  if (pa.prerelease.empty() && !pb.prerelease.empty()) return 1;
  const int cmp = pa.prerelease.compare(pb.prerelease);
  return (cmp < 0) ? -1 : (cmp > 0 ? 1 : 0);
}

bool isVersionNewer(const std::string& installedVer, const std::string& remoteVer) {
  if (remoteVer.empty()) return false;
  return compareSemver(remoteVer.c_str(), installedVer.c_str()) > 0;
}

bool parseCrossDeckCatalogVersions(const char* json, const size_t len, CrossDeckCatalogCache& out,
                                   const size_t maxEntries) {
  out.updatedAt = 0;
  out.entries.clear();
  if (!json || len == 0 || maxEntries == 0) return false;
  MemByteSource src{json, len, 0};
  return streamCrossDeckCatalogVersions(src, maxEntries, out, nullptr);
}

bool parseCrossDeckCatalogVersionsFile(const char* path, CrossDeckCatalogCache& out, std::string* errOut,
                                       const size_t maxEntries) {
  out.updatedAt = 0;
  out.entries.clear();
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
  if (fileSize == 0 || fileSize > MAX_CROSSDECK_CATALOG_BYTES) {
    file.close();
    if (errOut) *errOut = (fileSize == 0) ? "Empty response" : "Catalog too large";
    return false;
  }

  HalFileByteSource src{file};
  const bool ok = streamCrossDeckCatalogVersions(src, maxEntries, out, errOut);
  file.close();
  if (!ok) {
    LOG_ERR("STORE", "CrossDeck catalog version stream parse error: %s", errOut ? errOut->c_str() : "parse failed");
    out.entries.clear();
  }
  return ok;
}

bool saveCrossDeckCatalogVersions(const CrossDeckCatalogCache& cache, const char* path) {
  if (!path || !path[0]) return false;
  const std::string p(path);
  const size_t slash = p.rfind('/');
  if (slash != std::string::npos && slash > 0) {
    const std::string parent = p.substr(0, slash);
    if (!Storage.exists(parent.c_str()) && !Storage.ensureDirectoryExists(parent.c_str())) {
      LOG_ERR("STORE", "Unable to create directory for catalog cache: %s", parent.c_str());
      return false;
    }
  }

  std::string json;
  json.reserve(64 + cache.entries.size() * 48);
  char head[48];
  std::snprintf(head, sizeof(head), "{\"updated_at\":%llu,\"apps\":[",
                static_cast<unsigned long long>(cache.updatedAt));
  json += head;

  bool first = true;
  for (const auto& entry : cache.entries) {
    if (!isSafeCatalogId(entry.id) || !isSafeVersionString(entry.version)) continue;
    if (!first) json.push_back(',');
    first = false;
    json += "{\"id\":\"";
    json += entry.id;
    json += "\",\"version\":\"";
    json += entry.version;
    json += "\"}";
  }
  json += "]}";

  if (!Storage.writeFile(path, String(json.c_str()))) {
    LOG_ERR("STORE", "Failed writing CrossDeck catalog version cache: %s", path);
    return false;
  }
  return true;
}

bool loadCrossDeckCatalogVersions(CrossDeckCatalogCache& out, const char* path) {
  out.updatedAt = 0;
  out.entries.clear();
  if (!path || !path[0]) return false;
  if (Storage.exists(path) && parseCrossDeckCatalogVersionsFile(path, out)) {
    return true;
  }
  const std::string bakPath = std::string(path) + ".bak";
  if (Storage.exists(bakPath.c_str()) && parseCrossDeckCatalogVersionsFile(bakPath.c_str(), out)) {
    return true;
  }
  return false;
}

bool fetchCrossDeckCatalogVersions(CrossDeckCatalogCache& out, std::string* errOut) {
#if defined(ESP_PLATFORM)
  if (WiFi.status() != WL_CONNECTED || WiFi.localIP() == IPAddress(0, 0, 0, 0)) {
    if (errOut) *errOut = "Wi-Fi not connected";
    return false;
  }
  if (ESP.getFreeHeap() < HttpDownloader::MIN_TLS_FREE_HEAP ||
      ESP.getMaxAllocHeap() < HttpDownloader::MIN_TLS_MAX_ALLOC) {
    if (errOut) *errOut = "Low RAM";
    LOG_ERR("STORE", "Low heap for CrossDeck catalog fetch (%u free, %u max)", ESP.getFreeHeap(),
            ESP.getMaxAllocHeap());
    return false;
  }
  if (!Storage.exists("/.crosspoint") && !Storage.ensureDirectoryExists("/.crosspoint")) {
    if (errOut) *errOut = "SD mkdir failed";
    return false;
  }

  const std::string rawTmp = std::string(CROSSDECK_CATALOG_CACHE_FILE) + ".raw";
  if (Storage.exists(rawTmp.c_str())) Storage.remove(rawTmp.c_str());

  const auto dlErr = HttpDownloader::downloadToFile(CROSSDECK_CATALOG_URL, rawTmp);
  if (dlErr != HttpDownloader::OK) {
    if (Storage.exists(rawTmp.c_str())) Storage.remove(rawTmp.c_str());
    if (errOut) {
      *errOut = !HttpDownloader::lastErrorDetail().empty() ? HttpDownloader::lastErrorDetail() : "Download failed";
    }
    LOG_ERR("STORE", "CrossDeck catalog download failed: %d", static_cast<int>(dlErr));
    return false;
  }

  CrossDeckCatalogCache parsed;
  std::string parseErr;
  const bool ok = parseCrossDeckCatalogVersionsFile(rawTmp.c_str(), parsed, &parseErr);
  Storage.remove(rawTmp.c_str());
  if (!ok || parsed.entries.empty()) {
    if (errOut) *errOut = !parseErr.empty() ? parseErr : "Empty catalog";
    LOG_ERR("STORE", "CrossDeck catalog parse failed: %s", parseErr.c_str());
    return false;
  }

  const std::time_t now = std::time(nullptr);
  parsed.updatedAt = (now > 0) ? static_cast<uint64_t>(now) : 0;
  if (!saveCrossDeckCatalogVersions(parsed)) {
    if (errOut) *errOut = "SD save failed";
    return false;
  }

  out = std::move(parsed);
  LOG_INF("STORE", "Synced CrossDeck catalog versions (%u apps)", static_cast<unsigned>(out.entries.size()));
  return true;
#else
  (void)out;
  if (errOut) *errOut = "Unsupported on host";
  return false;
#endif
}

std::string remoteVersionForApp(const CrossDeckCatalogCache& cache, const std::string& id) {
  if (id.empty()) return {};
  for (const auto& entry : cache.entries) {
    if (entry.id == id) return entry.version;
  }
  return {};
}

void applyCrossDeckCatalogVersions(std::vector<StorePackage>& packages, const CrossDeckCatalogCache& cache) {
  if (cache.entries.empty()) return;
  for (auto& pkg : packages) {
    if (pkg.kind != StorePackageKind::CrossDeckXtApp) continue;
    const std::string ver = remoteVersionForApp(cache, pkg.id);
    if (!ver.empty()) {
      pkg.version = ver;
    }
  }
}

size_t invalidateXtAppBytecodeCaches(const std::string& appDir, const std::vector<std::string>& updatedFiles) {
  if (appDir.empty()) return 0;

  size_t removed = 0;
  // 1. Delete stale sibling .luac files in app root and lib/ (never touches <appDir>/files/).
  removed += purgeLuacInSingleDir(appDir);
  removed += purgeLuacInSingleDir(appDir + "/lib");

  // 2. Delete sibling .luac beside any other updated .lua scripts (guarding against files/).
  for (const auto& rel : updatedFiles) {
    if (rel == "files" || rel.rfind("files/", 0) == 0) continue;
    if (!endsWithSuffix(rel, ".lua")) continue;
    const std::string siblingLuac = appDir + "/" + rel + "c";
    if (Storage.exists(siblingLuac.c_str()) && Storage.remove(siblingLuac.c_str())) {
      ++removed;
    }
  }

  // 3. Clear on-device compiled bytecode cache directory (<appDir>/.cache/*.luac).
  const std::string cacheDir = appDir + "/.cache";
  if (Storage.exists(cacheDir.c_str())) {
    removed += purgeLuacInSingleDir(cacheDir);
    Storage.removeDir(cacheDir.c_str());
  }

  return removed;
}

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

bool isSuggestedPluginId(const std::string& id) {
  for (const auto& spec : kSuggestedPlugins) {
    if (asciiEqualsIgnoreCase(id, spec.id)) return true;
  }
  return false;
}

std::vector<StorePackage> curatedCrossDeckPackages() {
  std::vector<StorePackage> out;
  out.reserve(sizeof(kCuratedCrossDeck) / sizeof(kCuratedCrossDeck[0]));
  for (const auto& spec : kCuratedCrossDeck) {
    StorePackage pkg;
    pkg.kind = StorePackageKind::CrossDeckXtApp;
    pkg.id = spec.id;
    pkg.title = spec.title;
    pkg.description = spec.description;
    pkg.baseUrl = std::string(CROSSDECK_APPS_BASE_URL) + spec.id + "/";
    pkg.files.reserve(spec.fileCount);
    for (uint8_t i = 0; i < spec.fileCount; ++i) {
      pkg.files.emplace_back(spec.files[i]);
    }
    pkg.isLockscreen = spec.isLockscreen;
    pkg.isFeatured = spec.isFeatured;
    pkg.usesTouch = false;
    pkg.isX3Port = spec.isX3Port;
    pkg.appendLitClockHours = spec.appendLitClockHours;
    out.push_back(std::move(pkg));
  }
  return out;
}

std::vector<StorePackage> curatedLicoricePackages() {
  // All 12 original carryover Licorice apps have been promoted to native keypress+touch ports in kCuratedCrossDeck.
  return {};
}

std::vector<StorePackage> curatedSuggestedPlugins() {
  std::vector<StorePackage> out;
  out.reserve(sizeof(kSuggestedPlugins) / sizeof(kSuggestedPlugins[0]));
  for (const auto& spec : kSuggestedPlugins) {
    StorePackage pkg;
    pkg.kind = StorePackageKind::CrossPointPlugin;
    pkg.id = spec.id;
    pkg.title = spec.title;
    pkg.description = spec.description;
    pkg.version = spec.version;
    pkg.baseUrl = spec.baseUrl;
    pkg.files.reserve(spec.fileCount);
    for (uint8_t i = 0; i < spec.fileCount; ++i) {
      pkg.files.emplace_back(spec.files[i]);
    }
    pkg.isFeatured = true;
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
  MemByteSource src{json, len, 0};
  return streamPluginHubPackages(src, maxEntries, /*summaryOnly=*/false, nullptr, [&](StorePackage&& pkg) {
    out.push_back(std::move(pkg));
    return true;
  });
}

bool parsePluginHubCatalogFile(const char* path, std::vector<StorePackage>& out, std::string* errOut,
                               const size_t maxEntries, const bool summaryOnly) {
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

  HalFileByteSource src{file};
  const bool ok = streamPluginHubPackages(src, maxEntries, summaryOnly, errOut, [&](StorePackage&& pkg) {
    out.push_back(std::move(pkg));
    return true;
  });
  file.close();
  if (!ok) {
    LOG_ERR("STORE", "Plugin Hub catalog stream parse error: %s", errOut ? errOut->c_str() : "parse failed");
    out.clear();
  }
  return ok;
}

bool validatePluginHubCatalogFile(const char* path, size_t* validCountOut, std::string* errOut,
                                  const size_t maxEntries) {
  if (validCountOut) *validCountOut = 0;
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

  size_t count = 0;
  HalFileByteSource src{file};
  const bool ok = streamPluginHubPackages(src, maxEntries, /*summaryOnly=*/true, errOut, [&](StorePackage&&) {
    ++count;
    return true;
  });
  file.close();
  if (!ok) {
    LOG_ERR("STORE", "Plugin Hub catalog validation error: %s", errOut ? errOut->c_str() : "parse failed");
    return false;
  }
  if (validCountOut) *validCountOut = count;
  return true;
}

bool findCachedPluginHubPackageById(const std::string& id, StorePackage& out) {
  if (id.empty() || !hasCachedPluginHubCatalog()) return false;
  HalFile file = Storage.open(PLUGIN_HUB_CACHE_FILE, O_RDONLY);
  if (!file) return false;
  const size_t fileSize = file.size();
  if (fileSize == 0 || fileSize > MAX_PLUGIN_HUB_CACHE_BYTES) {
    file.close();
    return false;
  }

  bool found = false;
  HalFileByteSource src{file};
  streamPluginHubPackages(src, MAX_PLUGIN_HUB_ENTRIES, /*summaryOnly=*/false, nullptr, [&](StorePackage&& pkg) {
    if (pkg.id == id) {
      out = std::move(pkg);
      found = true;
      return false;  // stop streaming immediately
    }
    return true;
  });
  file.close();
  return found;
}

bool hasCachedPluginHubCatalog() { return Storage.exists(PLUGIN_HUB_CACHE_FILE); }

bool loadCachedPluginHubCatalog(std::vector<StorePackage>& out, const bool summaryOnly) {
  out.clear();
  if (!hasCachedPluginHubCatalog()) return false;
  return parsePluginHubCatalogFile(PLUGIN_HUB_CACHE_FILE, out, nullptr, MAX_PLUGIN_HUB_ENTRIES, summaryOnly);
}

const char* storeFilterLabel(const StoreFilter filter) {
  switch (filter) {
    case StoreFilter::Featured:
      return "Suggested";
    case StoreFilter::Lockscreens:
      return "Lockscreen Widgets";
    case StoreFilter::CrossDeckApps:
      return "CrossDeck Apps";
    case StoreFilter::LicoriceApps:
      return "Licorice (Touch)";
    case StoreFilter::CrossPointPlugins:
      return "CrossPoint Plugins";
    case StoreFilter::All:
    default:
      return "All";
  }
}

StoreFilter nextStoreFilter(const StoreFilter current) {
  switch (current) {
    case StoreFilter::Featured:
      return StoreFilter::All;
    case StoreFilter::All:
      return StoreFilter::Lockscreens;
    case StoreFilter::Lockscreens:
      return StoreFilter::CrossDeckApps;
    case StoreFilter::CrossDeckApps:
      return StoreFilter::LicoriceApps;
    case StoreFilter::LicoriceApps:
      return StoreFilter::CrossPointPlugins;
    case StoreFilter::CrossPointPlugins:
    default:
      return StoreFilter::Featured;
  }
}

bool matchesStoreFilter(const StorePackage& pkg, const StoreFilter filter) {
  switch (filter) {
    case StoreFilter::Featured:
      return pkg.isFeatured;
    case StoreFilter::Lockscreens:
      return pkg.isLockscreen;
    case StoreFilter::CrossDeckApps:
      return pkg.kind == StorePackageKind::CrossDeckXtApp;
    case StoreFilter::LicoriceApps:
      return pkg.kind == StorePackageKind::LicoriceXtApp;
    case StoreFilter::CrossPointPlugins:
      return pkg.kind == StorePackageKind::CrossPointPlugin;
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
  if (containsIgnoreCase(pkg.title, needleLower) || containsIgnoreCase(pkg.id, needleLower) ||
      containsIgnoreCase(pkg.description, needleLower)) {
    return true;
  }
  if (pkg.kind == StorePackageKind::LicoriceXtApp && containsIgnoreCase("licorice", needleLower)) return true;
  if (pkg.usesTouch && containsIgnoreCase("touch", needleLower)) return true;
  if (pkg.isX3Port && containsIgnoreCase("x3 port", needleLower)) return true;
  if (pkg.kind == StorePackageKind::CrossDeckXtApp && containsIgnoreCase("crossdeck", needleLower)) return true;
  if (pkg.kind == StorePackageKind::CrossPointPlugin && containsIgnoreCase("plugin", needleLower)) return true;
  return false;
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
