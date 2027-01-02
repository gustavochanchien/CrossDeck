#include <HalStorage.h>
#include <gtest/gtest.h>

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "apps/PocketAiEngine.h"
#include "apps/XtAppHost.h"
#include "apps/XtAppStore.h"

namespace xtapp {
namespace {

class MockXtPlatform : public XtAppPlatform {
 public:
  int width = 480;
  int height = 800;
  uint32_t nowMs = 1000;
  XtClockNow clock{true, 2026, 12, 27, 0, 12, 0, 0, 1798372800, 1798372800, false};
  XtBatteryInfo bat{87, false, 4120, 26};
  std::map<std::string, std::string> scripts;
  std::map<std::string, std::string> storageFiles;
  std::map<std::string, std::string> packageFiles;
  std::string stateJson;
  std::string defaultLockscreenId;

  int clearCalls = 0;
  int rectCalls = 0;
  int lineCalls = 0;
  int polylineCalls = 0;
  int circleCalls = 0;
  int imageCalls = 0;
  int moonCalls = 0;
  int imageFileCalls = 0;
  int shadedRectCalls = 0;
  int shadedRoundRectCalls = 0;
  XtFillShade lastShade = XtFillShade::Black;
  int wifiConnectCalls = 0;
  bool wifiConnected = false;
  std::vector<std::string> savedSsids = {"Fios-CC", "CoffeeShop"};
  std::vector<std::string> photos = {"/photos/cat.bmp"};
  bool externalNotesInstalled = true;
  std::vector<XtExternalNote> externalNotes = {{"Shopping", "Coffee beans and oat milk"}};
  std::map<std::string, std::string> httpResponsesBySubstr;
  std::vector<std::string> drawnTexts;
  std::vector<std::string> logs;
  std::vector<std::string> toasts;
  std::vector<XtHttpRequest> httpRequests;
  std::vector<XtDownloadRequest> downloadRequests;
  std::vector<std::string> openedBooks;
  std::vector<std::string> removedLibPaths;
  std::vector<std::string> mkdirLibPaths;
  std::vector<std::pair<std::string, bool>> markReadCalls;
  std::vector<std::string> probedImagePaths;
  std::vector<std::pair<std::string, std::string>> convertedBmpCalls;
  std::vector<XtXtcBuildRequest> xtcBuildRequests;
  std::vector<std::string> imageFilePaths;
  uint32_t freeMbValue = 1024;
  bool nextDownloadOk = true;
  int nextDownloadStatus = 200;
  uint64_t nextDownloadBytes = 4096;
  uint64_t nextDownloadTotal = 4096;
  bool nextDownloadResumed = false;
  bool nextDownloadCancelled = false;
  std::string nextDownloadError;
  int lastTextToken = 0;
  int lastConfirmToken = 0;
  std::string lastTextTitle;
  std::string lastTextInitial;
  uint32_t lastKeepWifiMs = 0;

  void resetDrawCounters() {
    clearCalls = 0;
    rectCalls = 0;
    lineCalls = 0;
    polylineCalls = 0;
    circleCalls = 0;
    imageCalls = 0;
    drawnTexts.clear();
  }

  int totalDrawCommands() const {
    return clearCalls + rectCalls + lineCalls + polylineCalls + circleCalls + imageCalls +
           static_cast<int>(drawnTexts.size());
  }

  int screenWidth() const override { return width; }
  int screenHeight() const override { return height; }
  void clear(bool) override { ++clearCalls; }
  void drawRect(int, int, int, int, bool, int, bool) override { ++rectCalls; }
  void drawRoundRect(int, int, int, int, int, bool, int, bool) override { ++rectCalls; }
  void drawShadedRect(int, int, int, int, bool, int, XtFillShade shade) override {
    ++shadedRectCalls;
    lastShade = shade;
  }
  void drawShadedRoundRect(int, int, int, int, int, bool, int, XtFillShade shade) override {
    ++shadedRoundRectCalls;
    lastShade = shade;
  }
  void drawLine(int, int, int, int, int, bool) override { ++lineCalls; }
  void drawPolyline(const int*, const int*, int, int, bool) override { ++polylineCalls; }
  void drawPolygon(const int*, const int*, int, bool, int, bool) override { ++polylineCalls; }
  void drawCircle(int, int, int, bool, int, bool) override { ++circleCalls; }
  void drawArc(int, int, int, float, float, int, bool) override { ++circleCalls; }
  void drawPatternRect(int, int, int, int, int, bool) override { ++rectCalls; }
  void drawText(int, int, const char* text, XtFontSlot, bool, bool) override {
    drawnTexts.emplace_back(text ? text : "");
  }
  int measureTextWidth(const char* text, XtFontSlot font, bool) const override {
    if (!text) return 0;
    const int cw = (font == XtFontSlot::Large) ? 14 : (font == XtFontSlot::Small ? 8 : 11);
    return static_cast<int>(std::strlen(text)) * cw;
  }
  XtFontMetrics fontMetrics(XtFontSlot font) const override {
    if (font == XtFontSlot::Small) return {20, 15, "small"};
    if (font == XtFontSlot::Large) return {30, 23, "large"};
    return {24, 18, "medium"};
  }
  void drawMonoImage(int, int, int, int, int, int, const uint8_t*) override { ++imageCalls; }
  void drawMoon(int, int, int, float) override { ++moonCalls; }
  bool drawImageFile(const std::string& path, int, int, int, int) override {
    if (path.empty()) return false;
    ++imageFileCalls;
    imageFilePaths.push_back(path);
    return true;
  }

  XtClockNow clockNow() const override { return clock; }
  uint32_t millis() const override { return nowMs; }
  XtBatteryInfo battery() const override { return bat; }

  bool storageRead(const std::string& name, std::string& out) override {
    auto it = storageFiles.find(name);
    if (it == storageFiles.end()) return false;
    out = it->second;
    return true;
  }
  bool storageWrite(const std::string& name, const std::string& data) override {
    storageFiles[name] = data;
    return true;
  }
  bool storageExists(const std::string& name) override { return storageFiles.count(name) > 0; }
  size_t storageSize(const std::string& name) override {
    auto it = storageFiles.find(name);
    return (it == storageFiles.end()) ? 0 : it->second.size();
  }
  bool storageRemove(const std::string& name) override { return storageFiles.erase(name) > 0; }
  std::vector<std::string> storageList() override {
    std::vector<std::string> out;
    for (const auto& kv : storageFiles) out.push_back(kv.first);
    return out;
  }

  bool packageExists(const std::string& name) override { return packageFiles.count(name) > 0; }
  size_t packageSize(const std::string& name) override {
    auto it = packageFiles.find(name);
    return (it == packageFiles.end()) ? 0 : it->second.size();
  }
  bool packageRead(const std::string& name, std::string& out) override {
    auto it = packageFiles.find(name);
    if (it == packageFiles.end()) return false;
    out = it->second;
    return true;
  }
  bool packageReadChunk(const std::string& name, size_t offset, size_t maxBytes, std::string& out) override {
    auto it = packageFiles.find(name);
    if (it == packageFiles.end() || offset >= it->second.size()) return false;
    const size_t n = std::min(maxBytes, it->second.size() - offset);
    out.assign(it->second.data() + offset, n);
    return true;
  }

  bool loadAppScript(const std::string& relPath, std::string& out) override {
    auto it = scripts.find(relPath);
    if (it == scripts.end()) return false;
    out = it->second;
    return true;
  }
  bool loadStateJson(std::string& out) override {
    if (stateJson.empty()) return false;
    out = stateJson;
    return true;
  }
  bool saveStateJson(const std::string& json) override {
    stateJson = json;
    return true;
  }

  bool encodeQr(const std::string& text, XtQrBitmap& out) override {
    if (text.empty()) return false;
    out.width = 21;
    out.height = 21;
    out.modules.assign(21 * 21, 1);
    return true;
  }
  bool httpRequest(const XtHttpRequest& req, XtHttpResponse& resp) override {
    httpRequests.push_back(req);
    resp.status = 200;
    resp.body = "{\"ok\":true,\"method\":\"" + req.method + "\"}";
    for (const auto& kv : httpResponsesBySubstr) {
      if (req.url.find(kv.first) != std::string::npos) {
        resp.body = kv.second;
        break;
      }
    }
    resp.headers.emplace_back("content-type", "application/json");
    return true;
  }
  bool httpDownload(const XtDownloadRequest& req, XtDownloadResult& res) override {
    downloadRequests.push_back(req);
    res.ok = nextDownloadOk;
    res.status = nextDownloadStatus;
    res.bytes = nextDownloadBytes;
    res.totalBytes = nextDownloadTotal;
    res.path = req.dest;
    res.resumed = nextDownloadResumed;
    res.cancelled = nextDownloadCancelled;
    res.error = nextDownloadError;
    return res.ok;
  }
  bool libraryOpen(const std::string& path) override {
    openedBooks.push_back(path);
    return true;
  }
  std::vector<XtLibraryEntry> libraryList(const std::string& dir) override {
    return {
        {"SeriesA", dir + "/SeriesA", true, 0, false},
        {"ch01.xtc", dir + "/ch01.xtc", false, 12345, true},
    };
  }
  bool libraryExists(const std::string& path) override { return path == "/Books/dune.epub" || path == "/Manga"; }
  XtLibraryStat libraryStat(const std::string& path) override {
    if (path == "/Manga/SeriesA/ch01.xtc") return {true, false, 12345, true};
    if (path == "/Books") return {true, true, 0, false};
    return {};
  }
  bool libraryRemove(const std::string& path) override {
    removedLibPaths.push_back(path);
    return true;
  }
  bool libraryMkdir(const std::string& dir) override {
    mkdirLibPaths.push_back(dir);
    return true;
  }
  bool libraryMarkRead(const std::string& path, bool isRead) override {
    markReadCalls.emplace_back(path, isRead);
    return true;
  }
  uint32_t libraryFreeMb() const override { return freeMbValue; }
  XtImageProbe libraryProbeImage(const std::string& path) override {
    probedImagePaths.push_back(path);
    return {true, "jpeg", 960, 1400, true, true, false};
  }
  bool libraryConvertPageBmp(const std::string& src, const std::string& dst, int, int) override {
    convertedBmpCalls.emplace_back(src, dst);
    return true;
  }
  bool libraryBuildXtc(const XtXtcBuildRequest& req, XtXtcBuildResult& res) override {
    xtcBuildRequests.push_back(req);
    res.ok = true;
    res.pages = req.pages.size();
    res.path = req.output;
    res.cancelled = false;
    return true;
  }
  bool libraryXtcComplete(const std::string& path, uint16_t expectedPages, uint16_t minWidth) override {
    return path == "/Manga/SeriesA/ch01.xtc" && expectedPages <= 20 && minWidth <= 960;
  }
  XtWifiStatus wifiStatus() const override {
    return {wifiConnected, wifiConnected ? "Fios-CC" : "", wifiConnected ? -58 : 0, wifiConnected ? "192.168.1.42" : "",
            savedSsids};
  }
  bool connectWifi(uint32_t) override {
    ++wifiConnectCalls;
    wifiConnected = true;
    return true;
  }
  std::vector<std::string> listPhotos() const override { return photos; }
  std::vector<XtExternalNote> readExternalNotes(bool& outInstalled) const override {
    outInstalled = externalNotesInstalled;
    return externalNotes;
  }
  void keepWifi(uint32_t ms) override { lastKeepWifiMs = ms; }
  void requestTextInput(const std::string& title, const std::string& initialText, size_t, int token) override {
    lastTextTitle = title;
    lastTextInitial = initialText;
    lastTextToken = token;
  }
  void requestConfirm(const std::string&, const std::string&, int token) override { lastConfirmToken = token; }
  void showToast(const std::string& msg) override { toasts.push_back(msg); }
  XtReaderSummary readerSummary() const override {
    XtReaderSummary s;
    s.streakDays = 7;
    s.longestStreakDays = 21;
    s.totalSec = 36000;
    s.todaySec = 1800;
    s.weekSec = 7200;
    s.monthSec = 18000;
    s.yearSec = 36000;
    s.booksCount = 3;
    s.pagesRead = 420;
    s.wordsRead = 105000;
    s.avgWpm = 245;
    s.pagesPerHour = 58;
    s.activeDays = 14;
    s.goalMinutes = 30;
    s.sessions = 22;
    s.hasCurrent = true;
    s.current = {"/Books/dune.epub", "Dune", "Frank Herbert", "epub", 42, 7200, 245, 9600};
    return s;
  }
  std::vector<XtReaderBook> readerBooks() const override {
    return {{"/Books/dune.epub", "Dune", "Frank Herbert", "epub", 42, 7200, 245, 9600},
            {"/Books/piranesi.epub", "Piranesi", "Susanna Clarke", "epub", 78, 5400, 260, 1800}};
  }
  bool hasImuFlag = false;
  bool nextShake = false;

  bool hasImu() const override { return hasImuFlag; }
  bool pollShake(float& ax, float& ay, float& az) override {
    ax = 0.0f;
    ay = 0.0f;
    az = nextShake ? 2.1f : -1.0f;
    const bool s = nextShake;
    nextShake = false;
    return s;
  }

  bool isDefaultLockscreen(const std::string& appId) const override { return defaultLockscreenId == appId; }
  bool setDefaultLockscreen(const std::string& appId, uint32_t) override {
    defaultLockscreenId = appId;
    return true;
  }
  bool clearDefaultLockscreen(const std::string& appId) override {
    if (defaultLockscreenId == appId) defaultLockscreenId.clear();
    return true;
  }
  void logMessage(const std::string& msg) override { logs.push_back(msg); }
  int aiYieldCalls = 0;
  bool aiYieldAndCheckCancel() override {
    ++aiYieldCalls;
    nowMs += 2;
    return false;
  }
  uint32_t freeHeapKb() const override { return 142u; }
};

bool readHostFile(const std::string& path, std::string& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  std::ostringstream ss;
  ss << f.rdbuf();
  out = ss.str();
  return true;
}

TEST(XtAppStoreTest, DiscoversAppsPrefersLuacAndPersistsLockscreenAtomically) {
  fake_storage::clear();
  Storage.ensureDirectoryExists("/xtapps");
  Storage.ensureDirectoryExists("/xtapps/game2048");
  Storage.writeFile(
      "/xtapps/game2048/manifest.json",
      R"({"app_id":"twentyfortyeight","display_name":"2048","version":"1.0.1","author":"omer","entry":"index.lua","api":"2.2","permissions":[]})");
  Storage.writeFile("/xtapps/game2048/index.lua", "function on_draw(c, g) g:clear(0) end");
  Storage.writeFile("/xtapps/game2048/index.luac", "PRECOMPILED");

  Storage.ensureDirectoryExists("/.xtapps");
  Storage.ensureDirectoryExists("/.xtapps/litclock");
  Storage.writeFile(
      "/.xtapps/litclock/manifest.json",
      R"({"app_id":"litclock","display_name":"Literary Clock","version":"1.0","api":"2.9","permissions":["net","reader"],"lockscreen":{"enabled":true,"entry":"lockscreen.lua","interval_sec":60}})");
  Storage.writeFile("/.xtapps/litclock/index.lua", "function on_draw() end");
  Storage.writeFile("/.xtapps/litclock/lockscreen.lua", "function on_draw() end");

  const auto apps = discoverApps();
  ASSERT_EQ(apps.size(), 2u);
  EXPECT_EQ(apps[0].id, "twentyfortyeight");
  EXPECT_EQ(apps[0].resolvedEntryPath, "/xtapps/game2048/index.luac");
  EXPECT_EQ(apps[0].apiMajor, 2);
  EXPECT_EQ(apps[0].apiMinor, 2);

  EXPECT_EQ(apps[1].id, "litclock");
  EXPECT_TRUE(apps[1].permNet);
  EXPECT_TRUE(apps[1].permReader);
  EXPECT_TRUE(apps[1].lockscreenEnabled);
  EXPECT_EQ(apps[1].lockscreenEntry, "lockscreen.lua");
  EXPECT_EQ(apps[1].lockscreenIntervalSec, 60u);

  // Atomic lockscreen config save/load/clear
  EXPECT_TRUE(saveLockscreenSelection({"litclock", 60}));
  XtLockscreenSelection loaded;
  EXPECT_TRUE(loadLockscreenSelection(loaded));
  EXPECT_EQ(loaded.appId, "litclock");
  EXPECT_EQ(loaded.intervalSec, 60u);

  EXPECT_TRUE(clearLockscreenSelection());
  EXPECT_FALSE(loadLockscreenSelection(loaded));

  // Strict ID sanitization & uninstallApp (including clearing active lockscreen and blocking traversal)
  EXPECT_EQ(sanitizeXtAppId("..Word_Clock-1."), "word_clock-1");
  EXPECT_FALSE(uninstallApp("../escape"));
  EXPECT_FALSE(uninstallApp("nonexistent"));

  // Re-activate litclock lockscreen, then uninstall it and verify directory + lockscreen are both cleared.
  EXPECT_TRUE(saveLockscreenSelection({"litclock", 60}));
  EXPECT_TRUE(uninstallApp("litclock"));
  EXPECT_FALSE(Storage.exists("/.xtapps/litclock/manifest.json"));
  EXPECT_FALSE(loadLockscreenSelection(loaded));

  // Folder name ("game2048") differs from manifest app_id ("twentyfortyeight"): uninstall by app_id removes actual dir.
  EXPECT_TRUE(uninstallApp("twentyfortyeight"));
  EXPECT_FALSE(Storage.exists("/xtapps/game2048/manifest.json"));
  EXPECT_TRUE(discoverApps().empty());
}

TEST(XtAppRuntimeTest, EnforcesMemoryCapWithoutCrash) {
  MockXtPlatform plat;
  XtAppManifest m;
  m.id = "oom_test";
  m.apiMajor = 2;
  m.apiMinor = 9;
  plat.scripts["index.lua"] = R"(
    function on_load()
      local t = {}
      for i = 1, 100000 do
        t[i] = string.rep("x", 256)
      end
    end
  )";

  XtHostLimits lim;
  lim.memoryLimitBytes = 48 * 1024;
  XtAppHost host(plat, m, lim);
  EXPECT_FALSE(host.start());
  EXPECT_LE(host.memoryPeak(), lim.memoryLimitBytes);
  EXPECT_NE(host.lastError().find("not enough memory"), std::string::npos);
}

TEST(XtAppRuntimeTest, CachesBytecodeOnFirstLoadAndRecoversFromCorruptCache) {
  struct CachingPlatform final : MockXtPlatform {
    std::map<std::string, std::string> cache;
    int sourceOpens = 0;
    int cacheHits = 0;
    int cacheInvalidations = 0;

    std::unique_ptr<XtScriptStream> openAppScriptStream(const std::string& relPath) override {
      ++sourceOpens;
      return MockXtPlatform::openAppScriptStream(relPath);
    }

    std::unique_ptr<XtScriptStream> openAppScriptCacheStream(const std::string& relPath, uint32_t) override {
      auto it = cache.find(relPath);
      if (it == cache.end() || it->second.empty()) return nullptr;
      struct BufStream final : XtScriptStream {
        std::string data;
        bool done = false;
        const char* read(size_t& outLen) override {
          if (done) {
            outLen = 0;
            return nullptr;
          }
          done = true;
          outLen = data.size();
          return data.data();
        }
      };
      ++cacheHits;
      auto s = makeUniqueNoThrow<BufStream>();
      s->data = it->second;
      return s;
    }

    void invalidateAppScriptCache(const std::string& relPath) override {
      ++cacheInvalidations;
      cache.erase(relPath);
    }

    std::unique_ptr<XtScriptCacheWriter> createAppScriptCacheWriter(const std::string& relPath, uint32_t) override {
      struct MapWriter final : XtScriptCacheWriter {
        std::map<std::string, std::string>& dst;
        std::string key;
        std::string buf;
        MapWriter(std::map<std::string, std::string>& d, std::string k) : dst(d), key(std::move(k)) {}
        bool write(const void* data, size_t len) override {
          buf.append(static_cast<const char*>(data), len);
          return true;
        }
        bool commit() override {
          dst[key] = buf;
          return true;
        }
      };
      return makeUniqueNoThrow<MapWriter>(cache, relPath);
    }
  };

  CachingPlatform plat;
  plat.scripts["index.lua"] = R"(
    local helper = require("lib.helper")
    function on_draw(c, g)
      g:clear(0)
      g:text(10, 10, helper.greet("X3"))
    end
  )";
  plat.scripts["lib/helper.lua"] = R"(
    local M = {}
    function M.greet(name) return "Hello " .. name end
    return M
  )";

  XtAppManifest m;
  m.id = "cache_test";
  m.apiMajor = 2;
  m.apiMinor = 9;

  // 1) Cold start compiles both index.lua and lib/helper.lua and writes stripped `.luac` bytecode caches.
  {
    XtAppHost host(plat, m);
    ASSERT_TRUE(host.start()) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_EQ(plat.sourceOpens, 2);
    EXPECT_EQ(plat.cacheHits, 0);
    ASSERT_EQ(plat.cache.count("index.lua"), 1u);
    ASSERT_EQ(plat.cache.count("lib/helper.lua"), 1u);
    EXPECT_EQ(plat.cache["index.lua"].substr(0, 4), std::string("\x1bLua", 4));
    ASSERT_EQ(plat.drawnTexts.size(), 1u);
    EXPECT_EQ(plat.drawnTexts[0], "Hello X3");
  }

  // 2) Warm start loads directly from bytecode cache without ever opening `.lua` source!
  plat.drawnTexts.clear();
  {
    XtAppHost host(plat, m);
    ASSERT_TRUE(host.start()) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_EQ(plat.sourceOpens, 2);  // unchanged!
    EXPECT_EQ(plat.cacheHits, 2);
    ASSERT_EQ(plat.drawnTexts.size(), 1u);
    EXPECT_EQ(plat.drawnTexts[0], "Hello X3");
  }

  // 3) Corrupt cache triggers automatic invalidation, fallback to `.lua`, and fresh cache rebuild.
  plat.drawnTexts.clear();
  plat.cache["index.lua"] = "\x1bLuaCORRUPT_GARBAGE";
  {
    XtAppHost host(plat, m);
    ASSERT_TRUE(host.start()) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_EQ(plat.cacheInvalidations, 1);
    EXPECT_EQ(plat.sourceOpens, 3);
    EXPECT_EQ(plat.cache["index.lua"].substr(0, 4), std::string("\x1bLua", 4));
    ASSERT_EQ(plat.drawnTexts.size(), 1u);
    EXPECT_EQ(plat.drawnTexts[0], "Hello X3");
  }
}

TEST(XtAppRuntimeTest, EnforcesInfiniteLoopWatchdog) {
  MockXtPlatform plat;
  XtAppManifest m;
  m.id = "loop_test";
  m.apiMajor = 2;
  m.apiMinor = 9;
  plat.scripts["index.lua"] = R"(
    function on_load()
      while true do end
    end
  )";

  XtHostLimits lim;
  lim.maxInstructionsPerCall = 200000;
  lim.instructionHookStep = 10000;
  XtAppHost host(plat, m, lim);
  EXPECT_FALSE(host.start());
  EXPECT_NE(host.lastError().find("execution timeout"), std::string::npos);
}

TEST(XtAppRuntimeTest, EnforcesStorageSandboxAndBlocksUnsafeGlobals) {
  MockXtPlatform plat;
  XtAppManifest m;
  m.id = "sandbox_test";
  m.apiMajor = 2;
  m.apiMinor = 9;
  plat.scripts["index.lua"] = R"(
    function on_load(c)
      assert(io == nil, "io must be nil")
      assert(os == nil, "os must be nil")
      assert(debug == nil, "debug must be nil")
      assert(dofile == nil, "dofile must be nil")
      assert(loadfile == nil, "loadfile must be nil")
      assert(collectgarbage == nil, "collectgarbage must be nil")
      assert(ctx.net == nil, "net must be permission-gated")
      assert(ctx.reader == nil, "reader must be permission-gated")

      local ok1, err1 = ctx.storage:write("../escape.txt", "bad")
      assert(ok1 == nil and err1 == "invalid_argument")
      local ok2, err2 = ctx.storage:write("/etc/passwd", "bad")
      assert(ok2 == nil and err2 == "invalid_argument")
      local ok3, err3 = ctx.storage:write("sub/dir.txt", "bad")
      assert(ok3 == nil and err3 == "invalid_argument")
      local ok4, err4 = ctx.storage:write(".hidden", "bad")
      assert(ok4 == nil and err4 == "invalid_argument")

      assert(ctx.storage:write("notes.txt", "hello world") == true)
      assert(ctx.storage:exists("notes.txt") == true)
      assert(ctx.storage:size("notes.txt") == 11)
      assert(ctx.storage:read("notes.txt") == "hello world")
      local list = ctx.storage:list()
      assert(#list == 1 and list[1] == "notes.txt")
      assert(ctx.storage:remove("notes.txt") == true)
      assert(ctx.storage:exists("notes.txt") == false)
    end
  )";

  XtAppHost host(plat, m);
  EXPECT_TRUE(host.start()) << host.lastError();
  EXPECT_TRUE(plat.storageFiles.empty());
}

TEST(XtAppRuntimeTest, FullApiSurfaceHelpersAndRequire) {
  MockXtPlatform plat;
  XtAppManifest m;
  m.id = "api_test";
  m.apiMajor = 2;
  m.apiMinor = 9;
  m.permNet = true;
  m.permReader = true;
  m.lockscreenEnabled = true;
  plat.scripts["helper.lua"] = "return { add = function(a, b) return a + b end }";
  plat.scripts["index.lua"] = R"(
    local H = require("helper")
    local ticked = 0
    local after_fired = false
    local text_got = nil
    local confirmed = nil
    local net_status = 0

    function on_load(c)
      assert(H.add(2, 3) == 5)
      assert(ctx.api.major == 2 and ctx.api.minor >= 9)
      assert(ctx.device.firmware == "CrossDeck")

      -- JSON round-trip
      local obj = ctx.json:decode('{"a":1,"b":[true,"hi"],"c":null}')
      assert(obj.a == 1 and obj.b[1] == true and obj.b[2] == "hi" and obj.c == ctx.json.null)
      local enc = ctx.json:encode({ x = 42, arr = { 1, 2, 3 } })
      local dec = ctx.json:decode(enc)
      assert(dec.x == 42 and dec.arr[3] == 3)

      -- Base64 / Hex / URL / SHA-256 / UUID
      assert(ctx.base64:encode("hello") == "aGVsbG8=")
      assert(ctx.base64:decode("aGVsbG8=") == "hello")
      assert(ctx.hex:encode("AB") == "4142")
      assert(ctx.hex:decode("4142") == "AB")
      assert(ctx.url:encode("a b+c") == "a%20b%2Bc")
      assert(ctx.url:decode("a%20b+c") == "a b c")
      assert(ctx.hash:sha256("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")
      local u = ctx.random:uuid()
      assert(#u == 36 and u:sub(15, 15) == "4")

      -- Reader stats
      local sum = ctx.reader:summary()
      assert(sum.streak_days == 7 and sum.books == 3 and sum.avg_wpm == 245 and sum.month_sec == 18000 and sum.year_sec == 36000)
      local cur = ctx.reader:current()
      assert(cur.title == "Dune" and cur.percent == 42 and cur.avg_wpm == 245)
      assert(#ctx.reader:all_books() == 2)

      -- Lockscreen toggle
      assert(ctx.lockscreen:is_default() == false)
      assert(ctx.lockscreen:set_default() == true)
      assert(ctx.lockscreen:is_default() == true)

      -- Net PATCH + keep_wifi
      ctx.net:keep_wifi(60000)
      ctx.net:request({ url = "https://example.com/api", method = "PATCH", body = "{}" }, function(_, resp)
        net_status = resp.status
      end)
      assert(net_status == 200)

      -- Dialog / Input / Timers
      ctx.dialog:toast("hello")
      ctx.dialog:confirm({ title = "Reset?", text = "Sure?" }, function(_, ok) confirmed = ok end)
      ctx.input:text({ title = "Note", text = "init" }, function(_, s) text_got = s end)
      ctx:after(500, function() after_fired = true end)
      ctx:set_tick(1000)

      c.state.saved_val = 99
    end

    function on_tick() ticked = ticked + 1 end

    function on_draw(c, g)
      g:clear(0)
      local qr = ctx.qr:encode("https://crossdeck.app")
      assert(qr and qr.width == 21)
      g:image(qr, 10, 10, { w = 105, h = 105 })
      g:text_box(10, 130, 200, 100, "Hello CrossDeck world wrapping cleanly across lines", { align = "center" })
      g:round_rect(10, 250, 100, 40, 8, { fill = true })
      g:polyline({ 0, 0, 10, 10, 20, 0 })
      g:circle(100, 100, 20)
      g:arc(100, 100, 30, 0, 90)
      g:pattern_rect(10, 300, 60, 20, 1)
      ctx.state.check = (after_fired and ticked >= 1 and confirmed == true and text_got == "typed!")
    end
  )";

  XtAppHost host(plat, m);
  ASSERT_TRUE(host.start()) << host.lastError();
  EXPECT_EQ(plat.lastKeepWifiMs, 60000u);
  ASSERT_EQ(plat.httpRequests.size(), 1u);
  EXPECT_EQ(plat.httpRequests[0].method, "PATCH");
  EXPECT_EQ(plat.toasts.size(), 1u);

  EXPECT_TRUE(host.deliverConfirmResult(plat.lastConfirmToken, true));
  EXPECT_TRUE(host.deliverTextResult(plat.lastTextToken, true, "typed!"));

  plat.nowMs += 1100;
  EXPECT_TRUE(host.pollTimers());
  EXPECT_TRUE(host.draw()) << host.lastError();
  EXPECT_GT(plat.imageCalls, 0);
  EXPECT_GT(plat.drawnTexts.size(), 0u);

  host.stop();
  EXPECT_NE(plat.stateJson.find("\"saved_val\":99"), std::string::npos);
  EXPECT_NE(plat.stateJson.find("\"check\":true"), std::string::npos);
}

TEST(XtAppRuntimeTest, SelfContainedLitClockAnd2048Fixtures) {
  // 1) Literary Clock fixture using ctx.package:open_text
  {
    MockXtPlatform plat;
    XtAppManifest m;
    m.id = "litclock";
    m.apiMajor = 2;
    m.apiMinor = 9;
    m.lockscreenEnabled = true;
    plat.packageFiles["h12.txt"] =
        "1200\te\tAt \ttwelve o'clock\t the bell rang.\tSample Book\tA. Author\n"
        "1201\te\tAt \tone minute past twelve\t he stood.\tAnother\tB. Author\n";
    plat.scripts["lockscreen.lua"] = R"(
      local quote
      function on_load()
        local t = ctx.clock:now()
        local want = string.format("%02d%02d", t.hour, t.minute)
        local r = ctx.package:open_text(string.format("h%02d.txt", t.hour), { max_line_bytes = 2048 })
        assert(r)
        while true do
          local line = r:read_line()
          if not line then break end
          if line:sub(1, 4) == want then
            quote = line
            break
          end
        end
        r:close()
      end
      function on_draw(_, g)
        g:clear(0)
        g:text(240, 300, quote or "none", { align = "center", font = ctx.fonts:size(26) })
      end
    )";

    XtAppHost host(plat, m);
    ASSERT_TRUE(host.start("lockscreen.lua")) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
    ASSERT_EQ(plat.drawnTexts.size(), 1u);
    EXPECT_NE(plat.drawnTexts[0].find("twelve o'clock"), std::string::npos);
  }

  // 2) API 0.8 global `g` + state persistence fixture
  {
    MockXtPlatform plat;
    XtAppManifest m;
    m.id = "legacy08";
    m.apiMajor = 0;
    m.apiMinor = 8;
    plat.scripts["index.lua"] = R"(
      function on_load(c)
        c.state.moves = (c.state.moves or 0)
      end
      function on_input(c, ev)
        if ev.gesture == "swipe_left" then
          c.state.moves = c.state.moves + 1
          ctx:invalidate()
          return true
        end
        return false
      end
      function on_draw()
        g:clear(0)
        g:text(10, 10, "Moves: " .. tostring(ctx.state.moves))
      end
    )";

    XtAppHost host(plat, m);
    ASSERT_TRUE(host.start()) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
    XtInputEvent ev;
    ev.type = XtInputEvent::Type::Pointer;
    ev.phase = "up";
    ev.gesture = "swipe_left";
    EXPECT_TRUE(host.handleInput(ev));
    ASSERT_TRUE(host.draw()) << host.lastError();
    ASSERT_FALSE(plat.drawnTexts.empty());
    EXPECT_EQ(plat.drawnTexts.back(), "Moves: 1");
    host.stop();
    EXPECT_NE(plat.stateJson.find("\"moves\":1"), std::string::npos);
  }
}

TEST(XtAppRuntimeTest, RealUntouchedLicoriceAppsWhenConfigured) {
  const char* realDirEnv = std::getenv("XTAPP_REAL_APPS_DIR");
  if (!realDirEnv || !realDirEnv[0]) {
    GTEST_SKIP() << "Set XTAPP_REAL_APPS_DIR to run verification against real Licorice apps";
  }
  const std::string base(realDirEnv);

  // 1) game2048/index.lua
  {
    MockXtPlatform plat;
    std::string manifestRaw, scriptRaw;
    ASSERT_TRUE(readHostFile(base + "/game2048/manifest.json", manifestRaw));
    ASSERT_TRUE(readHostFile(base + "/game2048/index.lua", scriptRaw));
    XtAppManifest m;
    ASSERT_TRUE(parseManifestJson(manifestRaw.c_str(), manifestRaw.size(), "game2048", "/xtapps/game2048", m));
    plat.scripts[m.entry] = scriptRaw;

    XtAppHost host(plat, m);
    ASSERT_TRUE(host.start()) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_GT(plat.rectCalls, 10);
    EXPECT_GT(plat.drawnTexts.size(), 5u);

    // Swipe in all 4 directions to advance board & score
    for (const char* dir : {"swipe_left", "swipe_down", "swipe_right", "swipe_up"}) {
      XtInputEvent ev;
      ev.type = XtInputEvent::Type::Pointer;
      ev.phase = "up";
      ev.gesture = dir;
      ev.x = 240;
      ev.y = 400;
      EXPECT_TRUE(host.handleInput(ev)) << host.lastError();
    }
    plat.resetDrawCounters();
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_GT(plat.totalDrawCommands(), 20);
    host.stop();
    EXPECT_NE(plat.stateJson.find("\"board\""), std::string::npos);
    EXPECT_NE(plat.stateJson.find("\"score\""), std::string::npos);
  }

  // 2) litclock/lockscreen.lua + data/h12.txt
  {
    MockXtPlatform plat;
    std::string manifestRaw, scriptRaw, h12Raw;
    ASSERT_TRUE(readHostFile(base + "/litclock/manifest.json", manifestRaw));
    ASSERT_TRUE(readHostFile(base + "/litclock/lockscreen.lua", scriptRaw));
    ASSERT_TRUE(readHostFile(base + "/litclock/data/h12.txt", h12Raw));
    XtAppManifest m;
    ASSERT_TRUE(parseManifestJson(manifestRaw.c_str(), manifestRaw.size(), "litclock", "/xtapps/litclock", m));
    plat.scripts[m.lockscreenEntry] = scriptRaw;
    plat.packageFiles["h12.txt"] = h12Raw;
    plat.clock = {true, 2026, 12, 27, 0, 12, 0, 0, 1798372800, 1798372800, false};

    XtAppHost host(plat, m);
    ASSERT_TRUE(host.start(m.lockscreenEntry)) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_GT(plat.drawnTexts.size(), 5u);
    std::string joined;
    for (const auto& t : plat.drawnTexts) joined += t + " ";
    EXPECT_NE(joined.find("twelve"), std::string::npos) << "Rendered quote: " << joined;
    EXPECT_EQ(joined.find("lock error"), std::string::npos) << "Unexpected lock error: " << joined;
  }

  // 3) sudoku/index.lua
  {
    MockXtPlatform plat;
    std::string manifestRaw, scriptRaw;
    ASSERT_TRUE(readHostFile(base + "/sudoku/manifest.json", manifestRaw));
    ASSERT_TRUE(readHostFile(base + "/sudoku/index.lua", scriptRaw));
    XtAppManifest m;
    ASSERT_TRUE(parseManifestJson(manifestRaw.c_str(), manifestRaw.size(), "sudoku", "/xtapps/sudoku", m));
    plat.scripts[m.entry] = scriptRaw;

    XtAppHost host(plat, m);
    ASSERT_TRUE(host.start()) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_GT(plat.rectCalls, 25);
    EXPECT_GT(plat.drawnTexts.size(), 25u);

    // Tap a cell on the grid
    XtInputEvent tap;
    tap.type = XtInputEvent::Type::Pointer;
    tap.phase = "up";
    tap.gesture = "tap";
    tap.x = 40;
    tap.y = 120;
    EXPECT_TRUE(host.handleInput(tap)) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
  }

  // 4) minesweeper/index.lua
  {
    MockXtPlatform plat;
    std::string manifestRaw, scriptRaw;
    ASSERT_TRUE(readHostFile(base + "/minesweeper/manifest.json", manifestRaw));
    ASSERT_TRUE(readHostFile(base + "/minesweeper/index.lua", scriptRaw));
    XtAppManifest m;
    ASSERT_TRUE(parseManifestJson(manifestRaw.c_str(), manifestRaw.size(), "minesweeper", "/xtapps/minesweeper", m));
    plat.scripts[m.entry] = scriptRaw;

    XtHostLimits lim;
    lim.memoryLimitBytes = 256 * 1024;
    XtAppHost host(plat, m, lim);
    ASSERT_TRUE(host.start()) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_GT(plat.rectCalls, 50);
    EXPECT_GT(plat.drawnTexts.size(), 5u);

    // First tap on board lays mines and opens an area
    XtInputEvent tap;
    tap.type = XtInputEvent::Type::Pointer;
    tap.phase = "up";
    tap.gesture = "tap";
    tap.x = 240;
    tap.y = 300;
    EXPECT_TRUE(host.handleInput(tap)) << host.lastError();
    plat.resetDrawCounters();
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_GT(plat.totalDrawCommands(), 50);
    EXPECT_TRUE(plat.storageFiles.count("game.txt") > 0);
  }

  // 5) calculator/index.lua
  {
    MockXtPlatform plat;
    std::string manifestRaw, scriptRaw;
    ASSERT_TRUE(readHostFile(base + "/calculator/manifest.json", manifestRaw));
    ASSERT_TRUE(readHostFile(base + "/calculator/index.lua", scriptRaw));
    XtAppManifest m;
    ASSERT_TRUE(parseManifestJson(manifestRaw.c_str(), manifestRaw.size(), "calculator", "/xtapps/calculator", m));
    plat.scripts[m.entry] = scriptRaw;

    XtHostLimits lim;
    lim.memoryLimitBytes = 256 * 1024;
    XtAppHost host(plat, m, lim);
    ASSERT_TRUE(host.start()) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_GT(plat.rectCalls, 15);
    EXPECT_GT(plat.drawnTexts.size(), 15u);
  }
}

TEST(XtAppRuntimeTest, LicoriceLockContextAndShakeImuApi) {
  MockXtPlatform plat;
  plat.hasImuFlag = true;
  plat.nextShake = true;

  XtAppManifest m;
  m.id = "locktest";
  m.displayName = "Lock Test";
  m.lockscreenEnabled = true;
  m.lockscreenIntervalSec = 900;
  plat.scripts["lockscreen.lua"] = R"(
    function on_load(ctx)
      assert(ctx.lock.reason == "timer")
      assert(ctx.lock.net == false)
      assert(ctx.lock:set_interval(300) == true)
      assert(ctx.device.has_imu == true)
      assert(ctx.device:shake() == true)
      assert(ctx.device:shake() == false)
      local a = ctx.device:accel()
      assert(type(a.z) == "number")
    end
    function on_draw(ctx, g)
      g:clear(0)
      g:text(20, 40, "LOCK OK")
      ctx.lock:done()
    end
  )";

  XtAppHost host(plat, m);
  host.setLockscreenContext("timer", false);
  ASSERT_TRUE(host.start("lockscreen.lua")) << host.lastError();
  ASSERT_TRUE(host.draw()) << host.lastError();
  EXPECT_EQ(host.requestedLockIntervalSec(), 300u);
  EXPECT_TRUE(host.lockDone());
}

TEST(XtAppRuntimeTest, RealMagic8BallAppWhenConfigured) {
  const char* dirEnv = std::getenv("XTAPP_MAGIC8BALL_DIR");
  if (!dirEnv || !dirEnv[0]) GTEST_SKIP() << "Set XTAPP_MAGIC8BALL_DIR to test Magic 8-Ball";

  const std::string base(dirEnv);
  std::string manifestRaw, scriptRaw;
  ASSERT_TRUE(readHostFile(base + "/manifest.json", manifestRaw));
  ASSERT_TRUE(readHostFile(base + "/index.lua", scriptRaw));

  MockXtPlatform plat;
  plat.hasImuFlag = true;
  XtAppManifest m;
  ASSERT_TRUE(parseManifestJson(manifestRaw.c_str(), manifestRaw.size(), "magic8ball", "/xtapps/magic8ball", m));
  plat.scripts[m.entry] = scriptRaw;

  XtAppHost host(plat, m);
  ASSERT_TRUE(host.start()) << host.lastError();
  ASSERT_TRUE(host.draw()) << host.lastError();
  EXPECT_GE(plat.circleCalls, 2);

  // Trigger physical shake via on_tick
  plat.nextShake = true;
  plat.nowMs += 100;
  ASSERT_TRUE(host.pollTimers()) << host.lastError();
  plat.resetDrawCounters();
  ASSERT_TRUE(host.draw()) << host.lastError();
  EXPECT_GE(plat.circleCalls, 2);
  EXPECT_NE(plat.stateJson.find("\"shakes\":1"), std::string::npos);

  // Trigger key shake and reset
  XtInputEvent okEv;
  okEv.type = XtInputEvent::Type::Key;
  okEv.phase = "up";
  okEv.key = "ok";
  EXPECT_TRUE(host.handleInput(okEv)) << host.lastError();
  ASSERT_TRUE(host.draw()) << host.lastError();
  EXPECT_NE(plat.stateJson.find("\"shakes\":2"), std::string::npos);
}

TEST(XtAppRuntimeTest, RealLockscreenStudioAllEightWidgetsAndMidnightBatteryGate) {
  const char* dirEnv = std::getenv("XTAPP_LOCKSTUDIO_DIR");
  if (!dirEnv || !dirEnv[0]) GTEST_SKIP() << "Set XTAPP_LOCKSTUDIO_DIR to test Lockscreen Studio";

  const std::string base(dirEnv);
  std::string manifestRaw, indexRaw, lockRaw, cfgRaw, weatherRaw, wReadRaw, wSysRaw, widgetsRaw;
  ASSERT_TRUE(readHostFile(base + "/manifest.json", manifestRaw));
  ASSERT_TRUE(readHostFile(base + "/index.lua", indexRaw));
  ASSERT_TRUE(readHostFile(base + "/lockscreen.lua", lockRaw));
  ASSERT_TRUE(readHostFile(base + "/lib/cfg.lua", cfgRaw));
  ASSERT_TRUE(readHostFile(base + "/lib/weather.lua", weatherRaw));
  ASSERT_TRUE(readHostFile(base + "/lib/w_reading.lua", wReadRaw));
  ASSERT_TRUE(readHostFile(base + "/lib/w_sys.lua", wSysRaw));
  ASSERT_TRUE(readHostFile(base + "/lib/widgets.lua", widgetsRaw));

  XtAppManifest m;
  ASSERT_TRUE(parseManifestJson(manifestRaw.c_str(), manifestRaw.size(), "lockstudio", "/apps/lockstudio", m));
  EXPECT_TRUE(m.lockscreenEnabled);
  EXPECT_TRUE(m.permNet);
  EXPECT_TRUE(m.permReader);

  MockXtPlatform plat;
  plat.scripts["index.lua"] = indexRaw;
  plat.scripts["lockscreen.lua"] = lockRaw;
  plat.scripts["lib/cfg.lua"] = cfgRaw;
  plat.scripts["lib/weather.lua"] = weatherRaw;
  plat.scripts["lib/w_reading.lua"] = wReadRaw;
  plat.scripts["lib/w_sys.lua"] = wSysRaw;
  plat.scripts["lib/widgets.lua"] = widgetsRaw;
  plat.httpResponsesBySubstr["api.open-meteo.com"] =
      R"({"current":{"temperature_2m":68.4,"weather_code":1,"relative_humidity_2m":45},)"
      R"("daily":{"time":["2026-12-28","2026-12-29","2026-12-30"],"weather_code":[1,2,61],)"
      R"("temperature_2m_max":[71,66,58],"temperature_2m_min":[52,49,44],"precipitation_probability_max":[10,25,80]}})";

  // 1) Interactive Studio loads, draws cleanly, and Back navigates back from submenus before exiting
  {
    XtHostLimits lim;
    lim.memoryLimitBytes = 256 * 1024;
    XtAppHost host(plat, m, lim);
    ASSERT_TRUE(host.start()) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_GT(plat.drawnTexts.size(), 4u);
    EXPECT_GT(plat.storageFiles.count("charge_log.json"), 0u);

    XtInputEvent okEv;
    okEv.type = XtInputEvent::Type::Key;
    okEv.phase = "down";
    okEv.key = "ok";
    EXPECT_TRUE(host.handleInput(okEv)) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();

    XtInputEvent backEv;
    backEv.type = XtInputEvent::Type::Key;
    backEv.phase = "up";
    backEv.key = "back";
    // First Back from submenu returns to home without exiting
    EXPECT_TRUE(host.handleInput(backEv)) << host.lastError();
    EXPECT_FALSE(host.quitRequested());
    // Second Back from home returns false so XtAppActivity exits to App List
    EXPECT_FALSE(host.handleInput(backEv)) << host.lastError();
    host.stop();
    plat.moonCalls = 0;
  }

  // 2) Midnight wake with battery 25% (<= 30% gate) must NOT turn on Wi-Fi or fetch weather
  plat.storageFiles["studio_cfg.json"] =
      R"({"rows":[{"mode":"single","left":"weather","right":"none"},{"mode":"single","left":"reading","right":"none"},)"
      R"({"mode":"split","left":"moon","right":"charge"}],)"
      R"("weather_lat":40.71,"weather_lon":-74.0,"weather_city":"New York, NY","weather_unit":"F",)"
      R"("weather_days":7,"weather_refresh":"midnight","weather_min_batt":30,"wake_interval_sec":86400})";
  plat.clock = {true, 2026, 12, 28, 1, 0, 1, 0, 1798416060, 1798416060, false};
  plat.bat = {25, false, 3800, 25};
  plat.wifiConnected = false;
  plat.wifiConnectCalls = 0;
  plat.httpRequests.clear();
  {
    XtAppHost host(plat, m);
    host.setLockscreenContext("timer", true);
    ASSERT_TRUE(host.start("lockscreen.lua")) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_EQ(plat.wifiConnectCalls, 0);
    EXPECT_TRUE(plat.httpRequests.empty());
    EXPECT_EQ(plat.moonCalls, 1);
    EXPECT_EQ(host.requestedLockIntervalSec(), 86400u);
    host.stop();
  }

  // 3) Midnight wake with battery 72% (> 30% gate) DOES connect Wi-Fi and pull forecast!
  plat.bat = {72, false, 4050, 25};
  {
    XtAppHost host(plat, m);
    host.setLockscreenContext("timer", true);
    ASSERT_TRUE(host.start("lockscreen.lua")) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_EQ(plat.wifiConnectCalls, 1);
    EXPECT_EQ(plat.httpRequests.size(), 1u);
    EXPECT_GT(plat.storageFiles.count("weather_cache.json"), 0u);
    host.stop();
  }

  // 4) Render remaining 4 widgets (wifi, qr, photo, notes) in one layout cleanly!
  plat.storageFiles["studio_cfg.json"] =
      R"({"rows":[{"mode":"single","left":"photo","right":"none"},)"
      R"({"mode":"split","left":"qr","right":"wifi"},)"
      R"({"mode":"single","left":"notes","right":"none"}],)"
      R"("qr_text":"https://crossdeck.app","qr_label":"My Link","photo_path":"/photos/cat.bmp",)"
      R"("photo_caption":"Kitty","notes_source":"auto","reading_style":"multi_books"})";
  plat.imageCalls = 0;
  plat.imageFileCalls = 0;
  {
    XtAppHost host(plat, m);
    host.setLockscreenContext("sleep", true);
    ASSERT_TRUE(host.start("lockscreen.lua")) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_EQ(plat.imageCalls, 1);      // QR code rendered
    EXPECT_EQ(plat.imageFileCalls, 1);  // Photo rendered
    host.stop();
  }
}

TEST(XtAppRuntimeTest, RealCrossDeckKeypressPortsWhenConfigured) {
  const char* dirEnv = std::getenv("XTAPP_CROSSDECK_APPS_DIR");
  if (!dirEnv || !dirEnv[0]) GTEST_SKIP() << "Set XTAPP_CROSSDECK_APPS_DIR to test CrossDeck keypress ports";

  const std::string base(dirEnv);
  const std::vector<std::string> appIds = {
      "game2048", "lightsout", "sudoku", "minesweeper", "chess", "slidepuzzle",
      "wordclock", "litclock", "weather", "notes", "tasks", "xkcd",
  };

  auto sendKey = [](XtAppHost& host, const char* key, const char* phase = "down") -> bool {
    XtInputEvent ev;
    ev.type = XtInputEvent::Type::Key;
    ev.phase = phase;
    ev.key = key;
    return host.handleInput(ev);
  };

  for (const auto& id : appIds) {
    SCOPED_TRACE("App: " + id);
    std::string manifestRaw, indexRaw;
    ASSERT_TRUE(readHostFile(base + "/" + id + "/manifest.json", manifestRaw));
    ASSERT_TRUE(readHostFile(base + "/" + id + "/index.lua", indexRaw));

    XtAppManifest m;
    ASSERT_TRUE(parseManifestJson(manifestRaw.c_str(), manifestRaw.size(), id, "/xtapps/" + id, m));
    EXPECT_EQ(m.id, id);
    EXPECT_EQ(m.author, "CrossDeck X3 PORT");

    MockXtPlatform plat;
    plat.scripts[m.entry] = indexRaw;
    plat.clock = {true, 2026, 12, 29, 2, 12, 15, 0, 1798546500, 1798546500, false};

    // Load optional package data/libs used by specific apps
    if (id == "litclock") {
      std::string h12;
      ASSERT_TRUE(readHostFile(base + "/litclock/data/h12.txt", h12));
      plat.packageFiles["h12.txt"] = h12;
    } else if (id == "sudoku") {
      std::string easy;
      ASSERT_TRUE(readHostFile(base + "/sudoku/data/easy.txt", easy));
      plat.packageFiles["easy.txt"] = easy;
    } else if (id == "chess") {
      std::string mate1;
      ASSERT_TRUE(readHostFile(base + "/chess/data/mate1.txt", mate1));
      plat.packageFiles["mate1.txt"] = mate1;
    } else if (id == "tasks") {
      std::string rem;
      ASSERT_TRUE(readHostFile(base + "/tasks/lib/remote.lua", rem));
      plat.scripts["lib/remote.lua"] = rem;
    } else if (id == "xkcd") {
      plat.httpResponsesBySubstr["xkcd.com/info.0.json"] =
          R"({"num":3000,"title":"Test Comic","alt":"A funny alt text","img":"https://imgs.xkcd.com/comics/test.png","year":"2026","month":"12","day":"29"})";
    }

    XtHostLimits lim;
    lim.memoryLimitBytes = 256 * 1024;
    XtAppHost host(plat, m, lim);
    ASSERT_TRUE(host.start()) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_GE(plat.totalDrawCommands(), 5) << "App drew too little";

    // Exercise real keypress navigation (arrows + OK) without errors!
    EXPECT_TRUE(sendKey(host, "right")) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_TRUE(sendKey(host, "down")) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_TRUE(sendKey(host, "left")) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_TRUE(sendKey(host, "up")) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_TRUE(sendKey(host, "ok")) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();

    // Check no draw/runtime error banner was printed by the Lua app
    for (const auto& t : plat.drawnTexts) {
      EXPECT_EQ(t.find("draw ERR"), std::string::npos) << "Draw error in " << id << ": " << t;
      EXPECT_EQ(t.find("ERR "), std::string::npos) << "Runtime error in " << id << ": " << t;
      EXPECT_EQ(t.find("draw error"), std::string::npos) << "Draw error in " << id << ": " << t;
    }

    // Exercise Back (might close a sub-zone/modal or request exit)
    sendKey(host, "back", "up");
    ASSERT_TRUE(host.draw()) << host.lastError();

    // Verify lockscreen script too if enabled
    host.stop();
    if (m.lockscreenEnabled) {
      std::string lockRaw;
      ASSERT_TRUE(readHostFile(base + "/" + id + "/" + m.lockscreenEntry, lockRaw));
      plat.scripts[m.lockscreenEntry] = lockRaw;
      plat.resetDrawCounters();
      XtAppHost lockHost(plat, m, lim);
      lockHost.setLockscreenContext("sleep", false);
      ASSERT_TRUE(lockHost.start(m.lockscreenEntry)) << lockHost.lastError();
      ASSERT_TRUE(lockHost.draw()) << lockHost.lastError();
      EXPECT_GT(plat.totalDrawCommands(), 1);
      lockHost.stop();
    }
  }
}

TEST(XtAppRuntimeTest, RealCrossDeckOriginalAppsWhenConfigured) {
  const char* dirEnv = std::getenv("XTAPP_CROSSDECK_APPS_DIR");
  if (!dirEnv || !dirEnv[0]) GTEST_SKIP() << "Set XTAPP_CROSSDECK_APPS_DIR to test CrossDeck original apps";

  const std::string base(dirEnv);
  const std::vector<std::string> appIds = {
      "battleship", "tictactoe", "mastermind", "chessplay", "calculator", "dailyquotes", "qrwallet",
      "cd_tasks",   "cd_notes",  "cd_weather", "cd_clocks", "cd_sudoku",  "cd_2048",     "cd_mines",
      "cd_comics",  "cd_chess",  "cd_puzzles", "freebooks", "neko_lite",
  };

  auto sendKey = [](XtAppHost& host, const char* key, const char* phase = "down") -> bool {
    XtInputEvent ev;
    ev.type = XtInputEvent::Type::Key;
    ev.phase = phase;
    ev.key = key;
    return host.handleInput(ev);
  };

  for (const auto& id : appIds) {
    SCOPED_TRACE("Original App: " + id);
    std::string manifestRaw, indexRaw;
    ASSERT_TRUE(readHostFile(base + "/" + id + "/manifest.json", manifestRaw));
    ASSERT_TRUE(readHostFile(base + "/" + id + "/index.lua", indexRaw));

    XtAppManifest m;
    ASSERT_TRUE(parseManifestJson(manifestRaw.c_str(), manifestRaw.size(), id, "/xtapps/" + id, m));
    EXPECT_EQ(m.id, id);
    EXPECT_EQ(m.author, "CrossDeck");

    MockXtPlatform plat;
    plat.scripts[m.entry] = indexRaw;
    const std::filesystem::path appDir = std::filesystem::path(base) / id;
    if (std::filesystem::is_directory(appDir / "lib")) {
      for (const auto& entry : std::filesystem::directory_iterator(appDir / "lib")) {
        if (!entry.is_regular_file()) continue;
        std::string content;
        if (readHostFile(entry.path().string(), content)) {
          plat.scripts["lib/" + entry.path().filename().string()] = std::move(content);
        }
      }
    }
    if (std::filesystem::is_directory(appDir / "data")) {
      for (const auto& entry : std::filesystem::directory_iterator(appDir / "data")) {
        if (!entry.is_regular_file()) continue;
        std::string content;
        if (readHostFile(entry.path().string(), content)) {
          plat.packageFiles[entry.path().filename().string()] = std::move(content);
        }
      }
    }
    plat.clock = {true, 2026, 12, 29, 2, 12, 15, 0, 1798546500, 1798546500, false};

    XtHostLimits lim;
    lim.memoryLimitBytes = 256 * 1024;
    XtAppHost host(plat, m, lim);
    ASSERT_TRUE(host.start()) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_GE(plat.totalDrawCommands(), 5) << "App drew too little";

    auto pressKey = [&](const char* key) -> bool {
      const bool d = sendKey(host, key, "down");
      const bool u = sendKey(host, key, "up");
      return d || u;
    };

    EXPECT_TRUE(pressKey("right")) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_TRUE(pressKey("down")) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_TRUE(pressKey("left")) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_TRUE(pressKey("up")) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_TRUE(pressKey("ok")) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();

    // Exercise Back
    sendKey(host, "back", "up");
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_LE(host.memoryPeak(), 112u * 1024u) << "64-bit peak exceeded 112 KB for " << id;
    host.stop();

    if (m.lockscreenEnabled) {
      std::string lockRaw;
      ASSERT_TRUE(readHostFile(base + "/" + id + "/" + m.lockscreenEntry, lockRaw));
      plat.scripts[m.lockscreenEntry] = lockRaw;
      plat.resetDrawCounters();
      XtAppHost lockHost(plat, m, lim);
      lockHost.setLockscreenContext("sleep", false);
      ASSERT_TRUE(lockHost.start(m.lockscreenEntry)) << lockHost.lastError();
      ASSERT_TRUE(lockHost.draw()) << lockHost.lastError();
      EXPECT_GT(plat.totalDrawCommands(), 1);
      lockHost.stop();
    }
  }
}

std::string buildTinyValidTtb2() {
  pocketai::TT2Header h{};
  h.magic = pocketai::kTt2Magic;
  h.version = pocketai::kTt2Version;
  h.vocab_size = 256;
  h.d_model = 64;
  h.n_heads = 2;
  h.n_kv_heads = 2;
  h.d_ff = 128;
  h.n_prelude = 0;
  h.n_core = 1;
  h.n_coda = 0;
  h.default_k_loops = 1;
  h.max_k_loops = 2;
  h.n_loop_params = 1;
  h.rope_theta = 10000.0f;
  h.rms_eps = 1e-6f;
  h.num_mtp_heads = 0;
  h.mtp_d_ff = 0;
  h.eos_id = 255;
  h.end_id = 254;
  h.reserved0 = 0;

  const size_t totalBytes = pocketai::PocketAiEngine::expectedModelBytes(h);
  std::string blob(totalBytes, '\0');
  auto writeU32 = [&](size_t off, uint32_t v) {
    blob[off + 0] = static_cast<char>(v & 0xFFu);
    blob[off + 1] = static_cast<char>((v >> 8) & 0xFFu);
    blob[off + 2] = static_cast<char>((v >> 16) & 0xFFu);
    blob[off + 3] = static_cast<char>((v >> 24) & 0xFFu);
  };
  auto writeF32 = [&](size_t off, float f) {
    uint32_t u = 0;
    std::memcpy(&u, &f, sizeof(u));
    writeU32(off, u);
  };
  writeU32(0, h.magic);
  writeU32(4, h.version);
  writeU32(8, h.vocab_size);
  writeU32(12, h.d_model);
  writeU32(16, h.n_heads);
  writeU32(20, h.n_kv_heads);
  writeU32(24, h.d_ff);
  writeU32(28, h.n_prelude);
  writeU32(32, h.n_core);
  writeU32(36, h.n_coda);
  writeU32(40, h.default_k_loops);
  writeU32(44, h.max_k_loops);
  writeU32(48, h.n_loop_params);
  writeF32(52, h.rope_theta);
  writeF32(56, h.rms_eps);
  writeU32(60, h.num_mtp_heads);
  writeU32(64, h.mtp_d_ff);
  writeU32(68, h.eos_id);
  writeU32(72, h.end_id);
  writeU32(76, h.reserved0);

  // Fill non-zero Q4_0 scales & nibbles in wte (offset 80) so logits prefer printable ASCII tokens.
  const uint16_t scaleF16 = pocketai::PocketAiEngine::fp32ToFp16(0.08f);
  for (uint32_t row = 0; row < h.vocab_size; ++row) {
    const size_t rowOff = 80u + static_cast<size_t>(row) * pocketai::kTt2Q4BlockBytes;
    blob[rowOff + 0] = static_cast<char>(scaleF16 & 0xFFu);
    blob[rowOff + 1] = static_cast<char>((scaleF16 >> 8) & 0xFFu);
    const uint8_t nib = static_cast<uint8_t>((row % 7u) + 9u);
    const uint8_t packed = static_cast<uint8_t>((nib & 0x0Fu) | ((nib & 0x0Fu) << 4));
    for (size_t b = 2; b < pocketai::kTt2Q4BlockBytes; ++b) {
      blob[rowOff + b] = static_cast<char>(packed);
    }
  }
  return blob;
}

TEST(XtAppRuntimeTest, NativeCtxAiListSearchAndGenerate) {
  fake_storage::clear();
  Storage.ensureDirectoryExists("/.crossink");
  Storage.ensureDirectoryExists("/.crossink/ai");
  Storage.ensureDirectoryExists("/.crossink/ai/notes");
  Storage.ensureDirectoryExists("/.crosspoint");
  Storage.ensureDirectoryExists("/.crosspoint/clippings");
  Storage.ensureDirectoryExists("/.crossink/apps");
  Storage.ensureDirectoryExists("/.crossink/apps/pocketai");
  Storage.ensureDirectoryExists("/.crossink/apps/pocketai/data");
  Storage.ensureDirectoryExists("/.crossink/apps/pocketai/data/notes");

  const std::string tinyModel = buildTinyValidTtb2();
  Storage.writeFile("/.crossink/ai/TinyTools-2-1.5M-Test.ttb2", tinyModel);
  Storage.writeFile("/.crossink/ai/notes/x3.md",
                    "Xteink X3 e-reader uses an ESP32-C3 with 380 KB SRAM and streams Q4 weights from SD.");
  Storage.writeFile("/.crosspoint/clippings/focus.txt",
                    "Deep reading focus works best with Wi-Fi turned off in Efficient Mode.");
  Storage.writeFile("/.crossink/apps/pocketai/data/notes/meridian.txt",
                    "Project Meridian-7 launches from Kyoto relay on frequency 144.390 MHz checksum COBALT-7492.");

  MockXtPlatform plat;
  XtAppManifest m;
  m.id = "pocketai_test";
  m.displayName = "PocketAI Test";
  m.apiMajor = 2;
  m.apiMinor = 9;
  m.rootDir = "/xtapps/pocketai";

  plat.scripts["index.lua"] = R"(
    function on_load(ctx)
      assert(ctx.capabilities.ai == true)
      assert(type(ctx.ai) == "table")

      local models = ctx.ai:list_models()
      assert(#models == 1, "expected 1 model")
      assert(models[1].name == "TinyTools-2-1.5M-Test.ttb2")
      assert(models[1].path == "/.crossink/ai/TinyTools-2-1.5M-Test.ttb2")
      assert(models[1].size_kb >= 1)

      local hits = ctx.ai:search("Project Meridian Kyoto frequency", 2)
      assert(#hits >= 1, "expected vault hit")
      assert(hits[1].title == "meridian.txt")
      assert(hits[1].score > 0)

      local res = ctx.ai:generate({
        model = models[1].name,
        prompt = "What did my notes say about Project Meridian?",
        k_loops = 2,
        max_tokens = 6,
        use_vault = true,
        temperature = 0.0,
      })
      assert(type(res) == "table")
      assert(res.err == nil, "unexpected err: " .. tostring(res.err))
      assert(res.model == "TinyTools-2-1.5M-Test.ttb2")
      assert(res.k_loops == 2)
      assert(res.tokens >= 1 and res.tokens <= 6)
      assert(res.heap_kb >= 1)
      assert(res.free_heap_kb == 142)
      assert(type(res.vault) == "string" and res.vault:find("COBALT%-7492") ~= nil)
      assert(type(res.tok_s) == "number")
      assert(type(res.elapsed_ms) == "number")

      local missing = ctx.ai:generate({
        model = "nonexistent.ttb2",
        prompt = "Project Meridian",
        k_loops = 1,
        max_tokens = 4,
        use_vault = true,
      })
      assert(missing.err == "no_model")
      assert(type(missing.vault) == "string" and #missing.vault > 0)

      ctx.state.ok = true
      ctx.state.tokens = res.tokens
    end
    function on_draw(ctx, g)
      g:clear(0)
      g:text(10, 10, "AI OK")
    end
  )";

  XtAppHost host(plat, m);
  ASSERT_TRUE(host.start()) << host.lastError();
  ASSERT_TRUE(host.draw()) << host.lastError();
  EXPECT_GT(plat.aiYieldCalls, 0);
  host.stop();
  EXPECT_NE(plat.stateJson.find("\"ok\":true"), std::string::npos);
}

TEST(XtAppRuntimeTest, RealPocketAiXtAppEndToEndAndLuaFallback) {
  const char* envDir = std::getenv("XTAPP_POCKETAI_DIR");
  const std::string base = (envDir && envDir[0]) ? std::string(envDir)
                                                 : std::string("/home/scotty/Projects/crossdeck-apps/apps/pocketai");
  std::string manifestRaw, indexRaw, promptsRaw, note1Raw, note2Raw, note3Raw;
  if (!readHostFile(base + "/manifest.json", manifestRaw) || !readHostFile(base + "/index.lua", indexRaw)) {
    GTEST_SKIP() << "PocketAI XTApp not found at " << base;
  }
  ASSERT_TRUE(readHostFile(base + "/data/prompts.txt", promptsRaw));
  ASSERT_TRUE(readHostFile(base + "/data/notes/xteink_x3_setup.md", note1Raw));
  ASSERT_TRUE(readHostFile(base + "/data/notes/reading_workflow.md", note2Raw));
  ASSERT_TRUE(readHostFile(base + "/data/notes/project_meridian.txt", note3Raw));

  XtAppManifest m;
  ASSERT_TRUE(parseManifestJson(manifestRaw.c_str(), manifestRaw.size(), "pocketai", "/xtapps/pocketai", m));
  EXPECT_EQ(m.id, "pocketai");
  EXPECT_EQ(m.displayName, "PocketAI");
  EXPECT_EQ(m.apiMajor, 2);
  EXPECT_EQ(m.apiMinor, 9);

  fake_storage::clear();
  Storage.ensureDirectoryExists("/.crossink");
  Storage.ensureDirectoryExists("/.crossink/ai");
  Storage.ensureDirectoryExists("/.crossink/ai/notes");
  Storage.writeFile("/.crossink/ai/TinyTools-2-1.5M-Base.ttb2", buildTinyValidTtb2());
  Storage.writeFile("/.crossink/ai/notes/project_meridian.txt", note3Raw);

  MockXtPlatform plat;
  plat.scripts["index.lua"] = indexRaw;
  plat.packageFiles["prompts.txt"] = promptsRaw;
  plat.packageFiles["notes/xteink_x3_setup.md"] = note1Raw;
  plat.packageFiles["notes/reading_workflow.md"] = note2Raw;
  plat.packageFiles["notes/project_meridian.txt"] = note3Raw;

  auto sendKey = [](XtAppHost& host, const char* key, const char* phase = "down") -> bool {
    XtInputEvent ev;
    ev.type = XtInputEvent::Type::Key;
    ev.phase = phase;
    ev.key = key;
    return host.handleInput(ev);
  };

  XtHostLimits lim;
  lim.memoryLimitBytes = 256 * 1024;
  XtAppHost host(plat, m, lim);
  ASSERT_TRUE(host.start()) << host.lastError();
  ASSERT_TRUE(host.draw()) << host.lastError();
  EXPECT_GE(plat.totalDrawCommands(), 8);

  // Toggle K=1 -> K=2 via Left, cycle model via Right, navigate down to Project Meridian prompt (#3)
  EXPECT_TRUE(sendKey(host, "left")) << host.lastError();
  EXPECT_TRUE(sendKey(host, "right")) << host.lastError();
  EXPECT_TRUE(sendKey(host, "down")) << host.lastError();
  EXPECT_TRUE(sendKey(host, "down")) << host.lastError();
  ASSERT_TRUE(host.draw()) << host.lastError();

  // Press OK -> switches to Result view & schedules ctx:after generation
  EXPECT_TRUE(sendKey(host, "ok")) << host.lastError();
  ASSERT_TRUE(host.draw()) << host.lastError();

  // Fire scheduled timer -> runs real ctx.ai:generate(...)
  plat.nowMs += 30;
  ASSERT_TRUE(host.pollTimers()) << host.lastError();
  plat.resetDrawCounters();
  ASSERT_TRUE(host.draw()) << host.lastError();

  bool sawVault = false;
  bool sawDone = false;
  for (const auto& t : plat.drawnTexts) {
    if (t.find("COBALT-7492") != std::string::npos || t.find("Meridian") != std::string::npos) sawVault = true;
    if (t == "Done") sawDone = true;
  }
  EXPECT_TRUE(sawVault) << "Expected Vault Match snippet to render";
  EXPECT_TRUE(sawDone) << "Expected Done status pill after native generation";

  // Back returns from result view to prompt picker; second Back quits
  EXPECT_TRUE(sendKey(host, "back", "up")) << host.lastError();
  EXPECT_FALSE(host.quitRequested());
  EXPECT_FALSE(sendKey(host, "back", "up")) << host.lastError();
  EXPECT_TRUE(host.quitRequested());
  host.stop();

  // Verify pure-Lua BM25 fallback when ctx.ai is absent on older firmware
  plat.scripts["index.lua"] = "local _orig_on_load\n" + indexRaw +
                              "\n_orig_on_load = on_load\nfunction on_load(c) c.ai = nil; _orig_on_load(c) end\n";
  plat.resetDrawCounters();
  XtAppHost fallbackHost(plat, m, lim);
  ASSERT_TRUE(fallbackHost.start()) << fallbackHost.lastError();
  EXPECT_TRUE(sendKey(fallbackHost, "down")) << fallbackHost.lastError();
  EXPECT_TRUE(sendKey(fallbackHost, "down")) << fallbackHost.lastError();
  EXPECT_TRUE(sendKey(fallbackHost, "ok")) << fallbackHost.lastError();
  plat.nowMs += 30;
  ASSERT_TRUE(fallbackHost.pollTimers()) << fallbackHost.lastError();
  plat.resetDrawCounters();
  ASSERT_TRUE(fallbackHost.draw()) << fallbackHost.lastError();
  bool sawFallback = false;
  for (const auto& t : plat.drawnTexts) {
    if (t == "Fallback" || t.find("Lua BM25") != std::string::npos) sawFallback = true;
  }
  EXPECT_TRUE(sawFallback) << "Expected graceful pure-Lua BM25 fallback";
  fallbackHost.stop();
}

TEST(XtAppRuntimeTest, NetRequestJsonFilterAndMaxItems) {
  MockXtPlatform plat;
  plat.httpResponsesBySubstr["gutendex"] = R"json({
    "count": 100,
    "next": "https://gutendex.com/books/?page=2",
    "unused_blob": "huge ignored string",
    "results": [
      {"id": 1, "title": "Book One", "subjects": ["a","b"], "authors": [{"name": "Alice", "birth_year": 1800}]},
      {"id": 2, "title": "Book Two", "subjects": ["c"], "authors": [{"name": "Bob", "birth_year": 1850}]},
      {"id": 3, "title": "Book Three", "subjects": ["d"], "authors": [{"name": "Cara", "birth_year": 1900}]}
    ]
  })json";
  plat.httpResponsesBySubstr["toparray"] = R"json([
    {"id": 10, "extra": "drop1"},
    {"id": 20, "extra": "drop2"},
    {"id": 30, "extra": "drop3"}
  ])json";

  XtAppManifest m;
  m.id = "filter_test";
  m.apiMajor = 2;
  m.apiMinor = 33;
  m.permNet = true;
  plat.scripts["index.lua"] = R"(
    function on_load(c)
      c.net:request({
        url = "https://gutendex.com/books/?search=test",
        json_filter = {
          count = true,
          results = { { id = true, title = true, authors = { { name = true } } } }
        },
        max_items = 2,
      }, function(ctx, res)
        assert(res.ok == true)
        local data = ctx.json:decode(res.body)
        assert(data.count == 100)
        assert(data.unused_blob == nil)
        assert(#data.results == 2)
        assert(data.results[1].title == "Book One")
        assert(data.results[1].subjects == nil)
        assert(data.results[1].authors[1].name == "Alice")
        assert(data.results[1].authors[1].birth_year == nil)
        assert(data.results[2].id == 2)
        ctx:log("obj_filter_ok")
      end)

      c.net:request({
        url = "https://api.example.com/toparray",
        json_filter = { { id = true } },
        max_items = 1,
      }, function(ctx, res)
        assert(res.ok == true)
        local arr = ctx.json:decode(res.body)
        assert(#arr == 1)
        assert(arr[1].id == 10)
        assert(arr[1].extra == nil)
        ctx:log("arr_filter_ok")
      end)
    end
  )";

  XtAppHost host(plat, m);
  ASSERT_TRUE(host.start()) << host.lastError();
  ASSERT_EQ(plat.httpRequests.size(), 2u);
  EXPECT_FALSE(plat.httpRequests[0].jsonFilterJson.empty());
  EXPECT_EQ(plat.httpRequests[0].maxItems, 2);
  EXPECT_FALSE(plat.httpRequests[1].jsonFilterJson.empty());
  EXPECT_EQ(plat.httpRequests[1].maxItems, 1);
  ASSERT_EQ(plat.logs.size(), 2u);
  EXPECT_EQ(plat.logs[0], "obj_filter_ok");
  EXPECT_EQ(plat.logs[1], "arr_filter_ok");
  host.stop();
}

TEST(XtAppRuntimeTest, NetDownloadPathValidationDefaultsAndCallback) {
  MockXtPlatform plat;
  XtAppManifest m;
  m.id = "dl_test";
  m.apiMajor = 2;
  m.apiMinor = 33;
  m.permNet = true;

  plat.scripts["index.lua"] = R"(
    function on_load(c)
      -- Valid /Books path + callback invoked alongside return value
      local cb_ok = false
      local r1 = c.net:download({
        url = "https://example.com/book.epub",
        dest = "/Books/Frank/dune.epub",
        resume = true,
        verify_zip = true,
        timeout_ms = 500,
        label = "Dune",
      }, function(ctx, res)
        assert(res.ok == true and res.status == 200 and res.bytes == 4096)
        assert(res.path == "/Books/Frank/dune.epub")
        cb_ok = true
      end)
      assert(cb_ok == true and r1.ok == true and r1.total_bytes == 4096)

      -- Valid data: and tmp/ paths get default reserve_mb = 2
      local r2 = c.net:download({ url = "https://example.com/cover.jpg", dest = "data:cover_1.jpg" })
      assert(r2.ok == true and r2.path == "data:cover_1.jpg")
      local r3 = c.net:download({ url = "https://example.com/p1.jpg", dest = "tmp/page_01.jpg", timeout_ms = 999999 })
      assert(r3.ok == true and r3.path == "tmp/page_01.jpg")

      -- Invalid destinations & schemes must be rejected before calling platform
      local bad_dests = {
        "/Books", "/Manga", "/Books/", "/etc/passwd", "/Books/../secret.txt",
        "data:sub/file.jpg", "data:.hidden", "tmp/a/b.jpg", "tmp/..bad",
        "/Books/bad\nname.epub", "/Manga/foo//bar.xtc"
      }
      for _, d in ipairs(bad_dests) do
        local rb = c.net:download({ url = "https://example.com/x", dest = d })
        assert(rb.ok == false and rb.error == "invalid_argument", "should reject " .. d)
      end

      local bad_scheme = c.net:download({ url = "ftp://example.com/x.epub", dest = "/Books/x.epub" })
      assert(bad_scheme.ok == false and bad_scheme.error == "invalid_argument")

      c:log("download_tests_ok")
    end
  )";

  XtAppHost host(plat, m);
  ASSERT_TRUE(host.start()) << host.lastError();
  ASSERT_EQ(plat.downloadRequests.size(), 3u);
  EXPECT_EQ(plat.downloadRequests[0].dest, "/Books/Frank/dune.epub");
  EXPECT_EQ(plat.downloadRequests[0].reserveMb, 16u);
  EXPECT_EQ(plat.downloadRequests[0].timeoutMs, 2000);  // clamped min
  EXPECT_TRUE(plat.downloadRequests[0].resume);
  EXPECT_TRUE(plat.downloadRequests[0].verifyZip);
  EXPECT_EQ(plat.downloadRequests[0].label, "Dune");

  EXPECT_EQ(plat.downloadRequests[1].dest, "data:cover_1.jpg");
  EXPECT_EQ(plat.downloadRequests[1].reserveMb, 2u);

  EXPECT_EQ(plat.downloadRequests[2].dest, "tmp/page_01.jpg");
  EXPECT_EQ(plat.downloadRequests[2].reserveMb, 2u);
  EXPECT_EQ(plat.downloadRequests[2].timeoutMs, 120000);  // clamped max

  ASSERT_EQ(plat.logs.size(), 1u);
  EXPECT_EQ(plat.logs[0], "download_tests_ok");
  host.stop();
}

TEST(XtAppRuntimeTest, VerifyZipFileOnStorageChecksMagicAndEocd) {
  fake_storage::clear();

  // Valid minimal ZIP: PK\x03\x04 local header + payload + PK\x05\x06 + 18 EOCD bytes
  std::string validZip("PK\x03\x04", 4);
  validZip.append(32, '\x01');
  validZip.append("PK\x05\x06", 4);
  validZip.append(18, '\x00');
  Storage.writeFile("/Books/good.epub.part", validZip);
  EXPECT_TRUE(verifyZipFileOnStorage("/Books/good.epub.part"));

  // Truncated ZIP missing EOCD
  std::string truncZip("PK\x03\x04", 4);
  truncZip.append(64, '\x02');
  Storage.writeFile("/Books/trunc.epub.part", truncZip);
  EXPECT_FALSE(verifyZipFileOnStorage("/Books/trunc.epub.part"));

  // Non-ZIP HTML error page
  Storage.writeFile("/Books/html.epub.part", "<html><body>404 Not Found</body></html>");
  EXPECT_FALSE(verifyZipFileOnStorage("/Books/html.epub.part"));
}

TEST(XtAppRuntimeTest, LibraryNamespaceSandboxingMethodsAndImageFile) {
  MockXtPlatform plat;
  XtAppManifest m;
  m.id = "lib_test";
  m.apiMajor = 2;
  m.apiMinor = 33;
  m.permNet = false;

  plat.scripts["index.lua"] = R"(
    function on_load(c)
      assert(c.capabilities.library == true)
      assert(c.library:free_mb() == 1024)
      assert(c.library:exists("/Books/dune.epub") == true)
      assert(c.library:exists("/Manga") == true)
      assert(c.library:exists("/etc/passwd") == false)
      assert(c.library:exists("/Books/../secret") == false)

      local st = c.library:stat("/Manga/SeriesA/ch01.xtc")
      assert(st.exists == true and st.is_dir == false and st.size == 12345 and st.is_read == true)
      local badSt = c.library:stat("/.crosspoint/wifi.bin")
      assert(badSt.exists == false)

      local items = c.library:list("/Manga")
      assert(#items == 2)
      assert(items[1].name == "SeriesA" and items[1].is_dir == true)
      assert(items[2].name == "ch01.xtc" and items[2].is_read == true and items[2].size == 12345)
      assert(#c.library:list("/etc") == 0)

      assert(c.library:mkdir("/Manga/NewSeries") == true)
      assert(c.library:mkdir("/etc/evil") == false)

      -- remove must NEVER allow /Books or /Manga roots
      assert(c.library:remove("/Books") == false)
      assert(c.library:remove("/Manga") == false)
      assert(c.library:remove("/Manga/") == false)
      assert(c.library:remove("/etc/passwd") == false)
      assert(c.library:remove("/Manga/SeriesA/ch01.xtc") == true)

      assert(c.library:mark_read("/Manga/SeriesA/ch01.xtc", true) == true)
      assert(c.library:mark_read("/Manga/SeriesA/ch01.xtc", false) == true)
      assert(c.library:mark_read("/Manga", true) == false)

      local p1 = c.library:probe_image("tmp/page1.jpg")
      assert(p1.ok == true and p1.format == "jpeg" and p1.width == 960 and p1.height == 1400 and p1.decodable == true and p1.full_res == true and p1.oversized == false)
      local p2 = c.library:probe_image("data:cover.jpg")
      assert(p2.ok == true)
      local pBad = c.library:probe_image("/etc/passwd")
      assert(pBad.ok == false)

      assert(c.library:convert_page_bmp("tmp/page1.jpg", "tmp/page1.bmp", 480, 800) == true)
      assert(c.library:convert_page_bmp("/etc/a", "tmp/b.bmp", 480, 800) == false)

      local bOk = c.library:build_xtc({
        pages = { "tmp/page1.jpg", "data:page2.jpg" },
        output = "/Manga/SeriesA/ch02.xtc",
        title = "Ch. 2",
        author = "Author",
        hd = true,
      })
      assert(bOk.ok == true and bOk.pages == 2 and bOk.path == "/Manga/SeriesA/ch02.xtc" and bOk.cancelled == false)

      local bBadOut = c.library:build_xtc({ pages = { "tmp/page1.jpg" }, output = "/etc/evil.xtc" })
      assert(bBadOut.ok == false and bBadOut.error == "invalid_output")
      local bBadPage = c.library:build_xtc({ pages = { "/etc/passwd" }, output = "/Manga/SeriesA/x.xtc" })
      assert(bBadPage.ok == false and bBadPage.error == "invalid_page_path")

      assert(c.library:xtc_complete("/Manga/SeriesA/ch01.xtc", 20, 480) == true)
      assert(c.library:xtc_complete("/Manga/SeriesA/ch01.xtc", 99, 480) == false)
      assert(c.library:xtc_complete("/etc/passwd", 1) == false)

      -- open rejects root and invalid paths, sets quitRequested on valid book
      assert(c.library:open("/Books") == false)
      assert(c.library:open("/etc/passwd") == false)
      assert(c.library:open("/Books/dune.epub") == true)
      c:log("library_tests_ok")
    end
    function on_draw(c, g)
      assert(g:image_file("data:cover.jpg", 0, 0, 120, 160) == true)
      assert(g:image_file("tmp/page1.bmp", 0, 0, 480, 800) == true)
    end
  )";

  XtAppHost host(plat, m);
  ASSERT_TRUE(host.start()) << host.lastError();
  EXPECT_TRUE(host.quitRequested());
  ASSERT_TRUE(host.draw()) << host.lastError();

  ASSERT_EQ(plat.openedBooks.size(), 1u);
  EXPECT_EQ(plat.openedBooks[0], "/Books/dune.epub");
  ASSERT_EQ(plat.removedLibPaths.size(), 1u);
  EXPECT_EQ(plat.removedLibPaths[0], "/Manga/SeriesA/ch01.xtc");
  ASSERT_EQ(plat.mkdirLibPaths.size(), 1u);
  EXPECT_EQ(plat.mkdirLibPaths[0], "/Manga/NewSeries");
  ASSERT_EQ(plat.markReadCalls.size(), 2u);
  EXPECT_TRUE(plat.markReadCalls[0].second);
  EXPECT_FALSE(plat.markReadCalls[1].second);
  ASSERT_EQ(plat.probedImagePaths.size(), 2u);
  ASSERT_EQ(plat.convertedBmpCalls.size(), 1u);
  ASSERT_EQ(plat.xtcBuildRequests.size(), 1u);
  EXPECT_TRUE(plat.xtcBuildRequests[0].hd);
  EXPECT_EQ(plat.xtcBuildRequests[0].pages.size(), 2u);
  ASSERT_EQ(plat.imageFilePaths.size(), 2u);
  EXPECT_EQ(plat.imageFilePaths[0], "data:cover.jpg");
  EXPECT_EQ(plat.imageFilePaths[1], "tmp/page1.bmp");
  ASSERT_EQ(plat.logs.size(), 1u);
  EXPECT_EQ(plat.logs[0], "library_tests_ok");
  host.stop();
}

TEST(XtAppRuntimeTest, ShadedSelectionPillColorsWorkOnRectAndRoundRect) {
  MockXtPlatform plat;
  XtAppManifest m;
  m.id = "shade_test";
  m.displayName = "Shade Test";
  m.entry = "index.lua";

  plat.scripts["index.lua"] = R"(
    function on_draw(ctx, g)
      g:round_rect(10, 20, 200, 48, 8, { fill = true, color = "light_gray" })
      g:rect(10, 80, 200, 48, { fill = true, color = "dark_gray" })
      g:round_rect(10, 140, 200, 48, 8, { fill = true, color = "black" })
      g:round_rect(10, 200, 200, 48, 8, { thickness = 2, color = "light_gray" })
    end
  )";

  XtAppHost host(plat, m);
  ASSERT_TRUE(host.start()) << host.lastError();
  ASSERT_TRUE(host.draw()) << host.lastError();
  EXPECT_EQ(plat.shadedRoundRectCalls, 1);
  EXPECT_EQ(plat.shadedRectCalls, 1);
  EXPECT_EQ(plat.lastShade, XtFillShade::DarkGray);
  EXPECT_EQ(plat.rectCalls, 2);
  host.stop();
}

}  // namespace
}  // namespace xtapp
