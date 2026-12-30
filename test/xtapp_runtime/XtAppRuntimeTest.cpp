#include <HalStorage.h>
#include <gtest/gtest.h>

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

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
    plat.clock = {true, 2026, 12, 29, 2, 12, 15, 0, 1798546500, 1798546500, false};

    XtHostLimits lim;
    lim.memoryLimitBytes = 256 * 1024;
    XtAppHost host(plat, m, lim);
    ASSERT_TRUE(host.start()) << host.lastError();
    ASSERT_TRUE(host.draw()) << host.lastError();
    EXPECT_GE(plat.totalDrawCommands(), 5) << "App drew too little";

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

    // Exercise Back
    sendKey(host, "back", "up");
    ASSERT_TRUE(host.draw()) << host.lastError();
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

}  // namespace
}  // namespace xtapp
