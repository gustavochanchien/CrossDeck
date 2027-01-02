#pragma once

#include <Memory.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "XtAppStore.h"

struct lua_State;
struct lua_Debug;

namespace xtapp {

struct XtClockNow {
  bool valid = false;
  int year = 2026;
  int month = 1;
  int day = 1;
  int weekday = 0;  // 0 = Sunday .. 6 = Saturday
  int hour = 0;
  int minute = 0;
  int second = 0;
  int64_t epochSec = 0;
  int64_t localSec = 0;
  bool hour12 = false;
};

struct XtBatteryInfo {
  int percent = 100;
  bool charging = false;
  int voltageMv = 4000;
  int temperatureC = 25;
};

enum class XtFontSlot : uint8_t {
  Small = 0,
  Medium = 1,
  Large = 2,
};

enum class XtFillShade : uint8_t {
  White = 0,
  Black = 1,
  LightGray = 2,
  DarkGray = 3,
};

struct XtFontMetrics {
  int lineHeight = 24;
  int ascent = 18;
  const char* name = "medium";
};

struct XtQrBitmap {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> modules;  // width * height, 0 = white, 1 = black
};

struct XtHttpRequest {
  std::string url;
  std::string method = "GET";
  std::string body;
  std::vector<std::pair<std::string, std::string>> headers;
  int timeoutMs = 15000;
  std::string jsonFilterJson;
  int maxItems = 0;
};

struct XtHttpResponse {
  int status = 0;
  std::string body;
  std::vector<std::pair<std::string, std::string>> headers;
  std::string error;
};

struct XtDownloadRequest {
  std::string url;
  std::string dest;  // /Books/..., /Manga/..., data:<plain_name>, or tmp/<plain_name>
  std::vector<std::pair<std::string, std::string>> headers;
  int timeoutMs = 30000;
  bool resume = false;
  bool verifyZip = false;
  uint64_t minBytes = 1;
  uint64_t maxBytes = 64ULL * 1024ULL * 1024ULL;
  uint32_t reserveMb = 16;
  std::string label;
};

struct XtDownloadResult {
  bool ok = false;
  int status = 0;
  uint64_t bytes = 0;
  uint64_t totalBytes = 0;
  std::string path;
  bool resumed = false;
  bool cancelled = false;
  std::string error;
};

struct XtLibraryEntry {
  std::string name;
  std::string path;
  bool isDir = false;
  uint64_t size = 0;
  bool isRead = false;
};

struct XtLibraryStat {
  bool exists = false;
  bool isDir = false;
  uint64_t size = 0;
  bool isRead = false;
};

struct XtImageProbe {
  bool ok = false;
  std::string format;  // "jpeg", "png", "webp", "bmp", "unknown"
  int width = 0;
  int height = 0;
  bool decodable = false;
  bool fullRes = false;
  bool oversized = false;
};

struct XtXtcBuildRequest {
  std::vector<std::string> pages;
  std::string output;
  std::string title;
  std::string author;
  uint16_t width = 0;
  uint16_t height = 0;
  bool hd = false;
};

struct XtXtcBuildResult {
  bool ok = false;
  size_t pages = 0;
  std::string path;
  bool cancelled = false;
  std::string error;
};

// Path sandboxing validators shared between XtAppHost, XtAppActivity, and host tests.
// Library paths accept /Books or /Manga roots (when allowRoot == true) or safe subpaths under them.
bool isValidLibraryPath(const std::string& path, bool allowRoot, std::string& normalizedOut);
// Download/media paths accept /Books/<subpath>, /Manga/<subpath>, data:<plain_name>, or tmp/<plain_name>.
bool isValidMediaOrDownloadPath(const std::string& path, std::string& normalizedOut);
// Applies an optional ArduinoJson Filter JSON + optional maxItems truncation to rawJson.
bool filterJsonString(const std::string& rawJson, const std::string& filterJson, int maxItems,
                      std::string& outCompactJson);
// Verifies a ZIP file on HalStorage starts with PK\x03\x04 and contains PK\x05\x06 EOCD in its final 66 KB.
bool verifyZipFileOnStorage(const std::string& path);

struct XtReaderBook {
  std::string id;
  std::string title;
  std::string author;
  std::string format;
  int percent = 0;
  uint32_t readSec = 0;
  uint16_t avgWpm = 0;
  uint32_t secondsLeft = 0;
};

struct XtReaderSummary {
  uint32_t streakDays = 0;
  uint32_t longestStreakDays = 0;
  uint32_t totalSec = 0;
  uint32_t todaySec = 0;
  uint32_t weekSec = 0;
  uint32_t monthSec = 0;
  uint32_t yearSec = 0;
  uint32_t booksCount = 0;
  uint32_t pagesRead = 0;
  uint32_t wordsRead = 0;
  uint16_t avgWpm = 0;
  uint16_t pagesPerHour = 0;
  uint16_t activeDays = 0;
  uint16_t goalMinutes = 0;
  uint32_t sessions = 0;
  XtReaderBook current;
  bool hasCurrent = false;
};

struct XtWifiStatus {
  bool connected = false;
  std::string ssid;
  int rssi = 0;
  std::string ip;
  std::vector<std::string> savedSsids;
};

struct XtExternalNote {
  std::string title;
  std::string text;
};

struct XtInputEvent {
  enum class Type : uint8_t { Key, Pointer, Touch };
  Type type = Type::Pointer;
  std::string phase;    // "down", "move", "hold", "up"
  std::string gesture;  // "tap", "long", "swipe_left", "swipe_right", "swipe_up", "swipe_down"
  std::string key;      // "up", "down", "left", "right", "ok", "back"
  int x = 0;
  int y = 0;
  int downX = 0;
  int downY = 0;
  uint32_t timeMs = 0;
  uint32_t durationMs = 0;
};

struct XtScriptStream {
  virtual ~XtScriptStream() = default;
  virtual const char* read(size_t& outLen) = 0;
};

struct XtScriptCacheWriter {
  virtual ~XtScriptCacheWriter() = default;
  virtual bool write(const void* data, size_t len) = 0;
  virtual bool commit() = 0;
};

struct XtHostLimits {
  size_t memoryLimitBytes = 112 * 1024;
  uint32_t maxInstructionsPerCall = 2000000;
  uint32_t maxCallbackMs = 3000;
  uint32_t instructionHookStep = 50000;
};

// Platform abstraction implemented by ESP32 hardware (GfxRenderer + HalStorage + SecureHttpClient + QrUtils)
// and by headless host C++ test harnesses.
class XtAppPlatform {
 public:
  virtual ~XtAppPlatform() = default;

  // Canvas & fonts
  virtual int screenWidth() const = 0;
  virtual int screenHeight() const = 0;
  virtual void clear(bool black) = 0;
  virtual void drawRect(int x, int y, int w, int h, bool fill, int thickness, bool black) = 0;
  virtual void drawRoundRect(int x, int y, int w, int h, int r, bool fill, int thickness, bool black) = 0;
  virtual void drawShadedRect(int x, int y, int w, int h, bool fill, int thickness, XtFillShade shade) {
    drawRect(x, y, w, h, fill, thickness, shade != XtFillShade::White);
  }
  virtual void drawShadedRoundRect(int x, int y, int w, int h, int r, bool fill, int thickness, XtFillShade shade) {
    drawRoundRect(x, y, w, h, r, fill, thickness, shade != XtFillShade::White);
  }
  virtual void drawLine(int x1, int y1, int x2, int y2, int thickness, bool black) = 0;
  virtual void drawPolyline(const int* xs, const int* ys, int count, int thickness, bool black) = 0;
  virtual void drawPolygon(const int* xs, const int* ys, int count, bool fill, int thickness, bool black) = 0;
  virtual void drawCircle(int cx, int cy, int r, bool fill, int thickness, bool black) = 0;
  virtual void drawArc(int cx, int cy, int r, float a0Deg, float a1Deg, int thickness, bool black) = 0;
  virtual void drawPatternRect(int x, int y, int w, int h, int pattern, bool black) = 0;
  virtual void drawText(int x, int y, const char* text, XtFontSlot font, bool black, bool bold) = 0;
  virtual int measureTextWidth(const char* text, XtFontSlot font, bool bold) const = 0;
  virtual XtFontMetrics fontMetrics(XtFontSlot font) const = 0;
  virtual void drawMonoImage(int x, int y, int dstW, int dstH, int srcW, int srcH, const uint8_t* pixels) = 0;
  virtual void drawMoon(int cx, int cy, int r, float phase) {
    (void)cx;
    (void)cy;
    (void)r;
    (void)phase;
  }
  virtual bool drawImageFile(const std::string& path, int x, int y, int w, int h) {
    (void)path;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    return false;
  }

  // Clock & device
  virtual XtClockNow clockNow() const = 0;
  virtual uint32_t millis() const = 0;
  virtual XtBatteryInfo battery() const = 0;
  virtual std::string deviceModel() const { return "CrossDeck"; }
  virtual bool hasPointer() const { return true; }

  // Sandboxed app file I/O (names are validated by XtAppHost before calling these)
  virtual bool storageRead(const std::string& name, std::string& out) = 0;
  virtual bool storageWrite(const std::string& name, const std::string& data) = 0;
  virtual bool storageExists(const std::string& name) = 0;
  virtual size_t storageSize(const std::string& name) = 0;
  virtual bool storageRemove(const std::string& name) = 0;
  virtual std::vector<std::string> storageList() = 0;

  // Read-only package data files (<app_dir>/data/<name>)
  virtual bool packageExists(const std::string& name) = 0;
  virtual size_t packageSize(const std::string& name) = 0;
  virtual bool packageRead(const std::string& name, std::string& out) = 0;
  virtual bool packageReadChunk(const std::string& name, size_t offset, size_t maxBytes, std::string& out) = 0;

  // App script & state I/O
  virtual bool loadAppScript(const std::string& relPath, std::string& out) = 0;
  // Optional streaming script reader (avoids buffering full script text in RAM during Lua compile).
  virtual std::unique_ptr<XtScriptStream> openAppScriptStream(const std::string& relPath) {
    struct StringScriptStream final : XtScriptStream {
      std::string data;
      bool done = false;
      const char* read(size_t& outLen) override {
        if (done || data.empty()) {
          outLen = 0;
          return nullptr;
        }
        done = true;
        outLen = data.size();
        return data.data();
      }
    };
    auto s = makeUniqueNoThrow<StringScriptStream>();
    if (!s || !loadAppScript(relPath, s->data) || s->data.empty()) return nullptr;
    return s;
  }
  // Optional on-device `.luac` bytecode cache hooks (keyed by relPath + Lua ABI tag).
  virtual std::unique_ptr<XtScriptStream> openAppScriptCacheStream(const std::string& relPath, uint32_t abiTag) {
    (void)relPath;
    (void)abiTag;
    return nullptr;
  }
  virtual void invalidateAppScriptCache(const std::string& relPath) { (void)relPath; }
  virtual std::unique_ptr<XtScriptCacheWriter> createAppScriptCacheWriter(const std::string& relPath, uint32_t abiTag) {
    (void)relPath;
    (void)abiTag;
    return nullptr;
  }
  virtual bool loadStateJson(std::string& out) = 0;
  virtual bool saveStateJson(const std::string& json) = 0;

  // Optional services
  virtual bool encodeQr(const std::string&, XtQrBitmap&) { return false; }
  virtual bool httpRequest(const XtHttpRequest&, XtHttpResponse& resp) {
    resp.error = "no_network";
    return false;
  }
  virtual bool httpDownload(const XtDownloadRequest&, XtDownloadResult& res) {
    res.error = "no_network";
    return false;
  }
  virtual bool libraryOpen(const std::string&) { return false; }
  virtual std::vector<XtLibraryEntry> libraryList(const std::string&) { return {}; }
  virtual bool libraryExists(const std::string&) { return false; }
  virtual XtLibraryStat libraryStat(const std::string&) { return {}; }
  virtual bool libraryRemove(const std::string&) { return false; }
  virtual bool libraryMkdir(const std::string&) { return false; }
  virtual bool libraryMarkRead(const std::string&, bool) { return false; }
  virtual uint32_t libraryFreeMb() const { return 0; }
  virtual XtImageProbe libraryProbeImage(const std::string&) { return {}; }
  virtual bool libraryConvertPageBmp(const std::string&, const std::string&, int, int) { return false; }
  virtual bool libraryBuildXtc(const XtXtcBuildRequest&, XtXtcBuildResult& res) {
    res.error = "unsupported";
    return false;
  }
  virtual bool libraryXtcComplete(const std::string&, uint16_t, uint16_t) { return false; }
  virtual XtWifiStatus wifiStatus() const { return {}; }
  virtual bool connectWifi(uint32_t timeoutMs) {
    (void)timeoutMs;
    return false;
  }
  virtual void keepWifi(uint32_t) {}
  virtual std::vector<std::string> listPhotos() const { return {}; }
  virtual std::vector<XtExternalNote> readExternalNotes(bool& outInstalled) const {
    outInstalled = false;
    return {};
  }
  virtual void requestTextInput(const std::string&, const std::string&, size_t, int) {}
  virtual void requestConfirm(const std::string&, const std::string&, int) {}
  virtual void showToast(const std::string&) {}
  virtual XtReaderSummary readerSummary() const { return {}; }
  virtual std::vector<XtReaderBook> readerBooks() const { return {}; }
  virtual bool isDefaultLockscreen(const std::string&) const { return false; }
  virtual bool setDefaultLockscreen(const std::string&, uint32_t) { return false; }
  virtual bool clearDefaultLockscreen(const std::string&) { return false; }
  virtual bool hasImu() const { return false; }
  virtual bool pollShake(float& ax, float& ay, float& az) {
    ax = ay = az = 0.0f;
    return false;
  }
  virtual void setOrientation(const std::string&) {}
  virtual void logMessage(const std::string&) {}
  virtual bool aiYieldAndCheckCancel() { return false; }
  virtual uint32_t freeHeapKb() const { return 0; }
};

class XtAppHost final {
 public:
  XtAppHost(XtAppPlatform& platform, XtAppManifest manifest, XtHostLimits limits = {});
  ~XtAppHost();

  XtAppHost(const XtAppHost&) = delete;
  XtAppHost& operator=(const XtAppHost&) = delete;

  // Initializes Lua VM, loads script (entryRel defaults to manifest.entry), runs chunk and on_load(ctx).
  bool start(const std::string& entryOverride = "");
  // Runs on_draw(ctx, g) against platform canvas.
  bool draw();
  // Dispatches an input event to on_input(ctx, ev). Returns true if handled by app.
  bool handleInput(const XtInputEvent& ev);
  // Fires expired ctx:after timers and periodic on_tick(ctx). Returns true if any ran.
  bool pollTimers();
  // Calls on_resume(ctx).
  bool resume();
  // Calls on_leave(ctx) and persists ctx.state to state.json.
  void stop();

  // Delivers async UI results back into registered Lua callbacks.
  bool deliverTextResult(int callbackToken, bool accepted, const std::string& text);
  bool deliverConfirmResult(int callbackToken, bool confirmed);

  // Persists ctx.state immediately.
  bool saveStateNow();

  // Configures Licorice 2.26+ ctx.lock context before start(manifest.lockscreenEntry).
  void setLockscreenContext(const std::string& reason, bool netAvailable) {
    isLockscreenSession_ = true;
    lockscreenReason_ = reason.empty() ? "sleep" : reason;
    lockscreenNetAvailable_ = netAvailable;
    requestedLockIntervalSec_ = 0;
    lockDone_ = false;
  }
  uint32_t requestedLockIntervalSec() const { return requestedLockIntervalSec_; }
  bool lockDone() const { return lockDone_; }

  bool isRunning() const { return L_ != nullptr; }
  bool isDirty() const { return dirty_; }
  void clearDirty() { dirty_ = false; }
  bool consumeFullRefreshRequest() {
    const bool r = fullRefreshRequested_;
    fullRefreshRequested_ = false;
    return r;
  }
  bool quitRequested() const { return quitRequested_; }
  uint32_t tickIntervalMs() const { return tickIntervalMs_; }
  const std::string& lastError() const { return lastError_; }
  size_t memoryUsed() const { return alloc_.used; }
  size_t memoryPeak() const { return alloc_.peak; }
  size_t memoryLimit() const { return alloc_.limit; }

 private:
  struct AllocTracker {
    size_t used = 0;
    size_t peak = 0;
    size_t limit = 112 * 1024;
  };

  struct ScheduledTimer {
    int id = 0;
    uint32_t fireAtMs = 0;
    int funcRef = -2;  // LUA_NOREF
    bool cancelled = false;
  };

  struct PendingCallback {
    int token = 0;
    int funcRef = -2;
  };

  XtAppPlatform& platform_;
  XtAppManifest manifest_;
  XtHostLimits limits_;
  AllocTracker alloc_;
  lua_State* L_ = nullptr;

  int ctxRef_ = -2;
  int canvasRef_ = -2;
  int fontRefs_[3] = {-2, -2, -2};
  int packageLoadedRef_ = -2;

  uint32_t hookInstructions_ = 0;
  uint32_t callStartMs_ = 0;

  bool dirty_ = true;
  bool fullRefreshRequested_ = false;
  bool quitRequested_ = false;
  bool isLockscreenSession_ = false;
  bool lockscreenNetAvailable_ = false;
  bool lockDone_ = false;
  std::string lockscreenReason_ = "sleep";
  uint32_t requestedLockIntervalSec_ = 0;
  int deferFullRefresh_ = 0;
  uint32_t tickIntervalMs_ = 0;
  uint32_t lastTickMs_ = 0;
  int nextTimerId_ = 1;
  int nextCallbackToken_ = 1;
  uint32_t rngState_ = 0x9E3779B9u;
  std::vector<ScheduledTimer> timers_;
  std::vector<PendingCallback> pendingCallbacks_;
  std::vector<std::string> ctxClearedKeys_;
  std::string lastError_;

  static void* luaAlloc(void* ud, void* ptr, size_t osize, size_t nsize);
  static void watchdogHook(lua_State* L, lua_Debug* ar);
  static XtAppHost* fromState(lua_State* L);

  void armWatchdog();
  void disarmWatchdog();
  int loadScriptChunk(lua_State* L, const std::string& relPath, const std::string& chunkName);
  bool protectedCall(int nargs, int nresults, const char* stage);
  bool invokeGlobalCallback(const char* name, bool passCanvas);

  void registerGlobals();
  void registerMetatables();
  void buildContextTable();
  void loadStateIntoContext();
  void releasePendingCallback(int token);
  int registerPendingCallback(int funcIndex);

  // Lua C bindings
  static int l_require(lua_State* L);
  // Canvas methods
  static int l_canvas_size(lua_State* L);
  static int l_canvas_clear(lua_State* L);
  static int l_canvas_rect(lua_State* L);
  static int l_canvas_round_rect(lua_State* L);
  static int l_canvas_line(lua_State* L);
  static int l_canvas_polyline(lua_State* L);
  static int l_canvas_polygon(lua_State* L);
  static int l_canvas_circle(lua_State* L);
  static int l_canvas_arc(lua_State* L);
  static int l_canvas_text(lua_State* L);
  static int l_canvas_text_box(lua_State* L);
  static int l_canvas_measure(lua_State* L);
  static int l_canvas_image(lua_State* L);
  static int l_canvas_image_file(lua_State* L);
  static int l_canvas_moon(lua_State* L);
  static int l_canvas_pattern_rect(lua_State* L);
  // Font userdata
  static int l_font_index(lua_State* L);
  static int l_font_measure(lua_State* L);
  static int l_fonts_size(lua_State* L);
  // Image userdata
  static int l_image_index(lua_State* L);
  static int l_image_release(lua_State* L);
  static int l_image_gc(lua_State* L);
  // Text reader userdata
  static int l_reader_read_line(lua_State* L);
  static int l_reader_seek(lua_State* L);
  static int l_reader_close(lua_State* L);
  // Timer handle
  static int l_timer_cancel(lua_State* L);
  // Layer handle
  static int l_layers_create(lua_State* L);
  static int l_layer_draw(lua_State* L);
  static int l_layer_release(lua_State* L);
  // ctx.* APIs
  static int l_clock_now(lua_State* L);
  static int l_clock_millis(lua_State* L);
  static int l_device_battery(lua_State* L);
  static int l_device_display(lua_State* L);
  static int l_device_shake(lua_State* L);
  static int l_device_accel(lua_State* L);
  static int l_storage_read(lua_State* L);
  static int l_storage_write(lua_State* L);
  static int l_storage_exists(lua_State* L);
  static int l_storage_size(lua_State* L);
  static int l_storage_remove(lua_State* L);
  static int l_storage_list(lua_State* L);
  static int l_storage_usage(lua_State* L);
  static int l_package_exists(lua_State* L);
  static int l_package_size(lua_State* L);
  static int l_package_read(lua_State* L);
  static int l_package_open_text(lua_State* L);
  static int l_json_decode(lua_State* L);
  static int l_json_encode(lua_State* L);
  static int l_qr_encode(lua_State* L);
  static int l_base64_encode(lua_State* L);
  static int l_base64_decode(lua_State* L);
  static int l_hex_encode(lua_State* L);
  static int l_hex_decode(lua_State* L);
  static int l_url_encode(lua_State* L);
  static int l_url_decode(lua_State* L);
  static int l_hash_sha256(lua_State* L);
  static int l_hash_sha1(lua_State* L);
  static int l_random_uuid(lua_State* L);
  static int l_reader_summary(lua_State* L);
  static int l_reader_current(lua_State* L);
  static int l_reader_books(lua_State* L);
  static int l_dialog_confirm(lua_State* L);
  static int l_dialog_toast(lua_State* L);
  static int l_input_text(lua_State* L);
  static int l_net_keep_wifi(lua_State* L);
  static int l_net_status(lua_State* L);
  static int l_net_connect(lua_State* L);
  static int l_net_request(lua_State* L);
  static int l_net_download(lua_State* L);
  static int l_library_open(lua_State* L);
  static int l_library_list(lua_State* L);
  static int l_library_exists(lua_State* L);
  static int l_library_stat(lua_State* L);
  static int l_library_remove(lua_State* L);
  static int l_library_mkdir(lua_State* L);
  static int l_library_mark_read(lua_State* L);
  static int l_library_free_mb(lua_State* L);
  static int l_library_probe_image(lua_State* L);
  static int l_library_convert_page_bmp(lua_State* L);
  static int l_library_build_xtc(lua_State* L);
  static int l_library_xtc_complete(lua_State* L);
  static int l_lockscreen_set_default(lua_State* L);
  static int l_lockscreen_clear_default(lua_State* L);
  static int l_lockscreen_is_default(lua_State* L);
  static int l_lock_set_interval(lua_State* L);
  static int l_lock_done(lua_State* L);
  static int l_ctx_index(lua_State* L);
  static int l_ctx_newindex(lua_State* L);
  static int l_ctx_invalidate(lua_State* L);
  static int l_ctx_after(lua_State* L);
  static int l_ctx_set_tick(lua_State* L);
  static int l_ctx_defer_full_refresh(lua_State* L);
  static int l_ctx_quit(lua_State* L);
  static int l_ctx_gc(lua_State* L);
  static int l_ctx_unload(lua_State* L);
  static int l_ctx_save_state(lua_State* L);
  static int l_ctx_log(lua_State* L);
  static int l_display_full_refresh(lua_State* L);
  static int l_screen_set_orientation(lua_State* L);
  static int l_perf_info(lua_State* L);
  static int l_sys_epoch_sec(lua_State* L);
  static int l_sys_local_sec(lua_State* L);
  static int l_sys_status(lua_State* L);
  static int l_system_can_open(lua_State* L);
  static int l_system_open(lua_State* L);
  static int l_system_list_photos(lua_State* L);
  static int l_system_read_notes(lua_State* L);
  static int l_ai_list_models(lua_State* L);
  static int l_ai_search(lua_State* L);
  static int l_ai_generate(lua_State* L);
};

}  // namespace xtapp
