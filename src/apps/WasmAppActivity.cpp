#include "WasmAppActivity.h"

#include <Arduino.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalStorage.h>
#include <HalTiltSensor.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "QrExportActivity.h"
#include "activities/RenderLock.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/QrCapacity.h"
#include "util/QrUtils.h"
#include "util/BootDiag.h"

#if defined(CROSSINK_ENABLE_WASM_APPS) && CROSSINK_ENABLE_WASM_APPS
#include <m3_env.h>
#include <wasm3.h>
#endif

namespace apps {

#if defined(CROSSINK_ENABLE_WASM_APPS) && CROSSINK_ENABLE_WASM_APPS

namespace {
constexpr uint32_t WASM_EVAL_STACK_BYTES = 2048;
constexpr size_t WASM_MAX_BINARY_BYTES = 65536;
constexpr size_t WASM_MAX_KV_BYTES = 4096;
constexpr size_t WASM_MAX_KV_KEYS = 32;
constexpr size_t WASM_MAX_KV_TOTAL_BYTES = 32768;
constexpr uint32_t WASM_MAX_KV_WRITES_PER_SEC = 16;
constexpr unsigned long WASM_TICK_INTERVAL_MS = 100;
constexpr unsigned long FORCE_EXIT_HOLD_MS = 1200;
constexpr unsigned long WASM_CALL_BUDGET_MS = 400;
constexpr unsigned long WASM_INIT_BUDGET_MS = 1000;
constexpr uint32_t WASM_MAX_YIELD_TICKS = 400000;
constexpr const char* kTrapBudgetExceeded = "Execution time limit exceeded";
constexpr const char* kTrapForceExit = "Force exit requested (Back held)";

int fontIdForSize(const int32_t sz) {
  if (sz <= 0) return SMALL_FONT_ID;
  if (sz == 1) return UI_10_FONT_ID;
  return UI_12_FONT_ID;
}

MappedInputManager::Button buttonForHostId(const MappedInputManager& input, const int32_t btnId) {
  switch (btnId) {
    case 0:
      return input.menuButton(MappedInputManager::Button::Up);
    case 1:
      return input.menuButton(MappedInputManager::Button::Down);
    case 2:
      return input.menuButton(MappedInputManager::Button::Left);
    case 3:
      return input.menuButton(MappedInputManager::Button::Right);
    case 4:
      return MappedInputManager::Button::Confirm;
    case 5:
    default:
      return MappedInputManager::Button::Back;
  }
}

bool readGuestSlice(IM3Runtime runtime, const uint32_t ptr, const uint32_t len, std::string& out,
                    const size_t maxBytes = 1024) {
  uint32_t memSize = 0;
  uint8_t* mem = m3_GetMemory(runtime, &memSize, 0);
  if (!mem || len > maxBytes || ptr > memSize || len > memSize - ptr) return false;
  out.assign(reinterpret_cast<const char*>(mem + ptr), len);
  return true;
}

}  // namespace

struct WasmAppActivity::RuntimeState {
  std::unique_ptr<uint8_t[]> wasmBytes;
  size_t wasmBytesLen = 0;
  IM3Environment env = nullptr;
  IM3Runtime runtime = nullptr;
  IM3Module module = nullptr;
  IM3Function fnInit = nullptr;
  IM3Function fnInput = nullptr;
  IM3Function fnTick = nullptr;
  IM3Function fnRender = nullptr;
  IM3Function fnExit = nullptr;
  bool inRender = false;
  // KV write-rate window
  unsigned long kvWindowStartMs = 0;
  uint32_t kvWritesInWindow = 0;
  // Per-call yield / fuel / hold-Back watchdog context
  unsigned long callStartMs = 0;
  unsigned long callBudgetMs = WASM_CALL_BUDGET_MS;
  uint32_t callYieldTicks = 0;
  WasmAppActivity* owner = nullptr;
};

struct WasmHostBridge {
  static WasmAppActivity::RuntimeState* stateOf(void* userdata) {
    return static_cast<WasmAppActivity::RuntimeState*>(userdata);
  }

  static M3Result yieldHook(void* userdata) {
    auto* st = stateOf(userdata);
    if (!st || !st->owner) return m3Err_none;
    const uint32_t ticks = ++st->callYieldTicks;
    if (ticks >= WASM_MAX_YIELD_TICKS) {
      return kTrapBudgetExceeded;
    }
    // Sample clock and hardware Back hold every 1024 iterations/calls to keep overhead negligible.
    if ((ticks & 0x3FFu) != 0) return m3Err_none;

    const unsigned long now = millis();
    if (!st->inRender) {
      st->owner->mappedInput.update(true);
      if (st->owner->mappedInput.isPressed(MappedInputManager::Button::Back)) {
        if (st->owner->backHeldSinceMs == 0) {
          st->owner->backHeldSinceMs = now;
        } else if (now - st->owner->backHeldSinceMs >= FORCE_EXIT_HOLD_MS) {
          st->owner->forceExitRequested = true;
          return kTrapForceExit;
        }
      } else {
        st->owner->backHeldSinceMs = 0;
      }
    }
    if (now - st->callStartMs >= st->callBudgetMs) {
      return kTrapBudgetExceeded;
    }
    return m3Err_none;
  }

  static m3ApiRawFunction(host_screen_w) {
    m3ApiReturnType(int32_t);
    auto* st = stateOf(_ctx->userdata);
    m3ApiReturn(static_cast<int32_t>(st->owner->renderer.getScreenWidth()));
  }

  static m3ApiRawFunction(host_screen_h) {
    m3ApiReturnType(int32_t);
    auto* st = stateOf(_ctx->userdata);
    m3ApiReturn(static_cast<int32_t>(st->owner->renderer.getScreenHeight()));
  }

  static m3ApiRawFunction(host_clear) {
    m3ApiGetArg(int32_t, white);
    auto* st = stateOf(_ctx->userdata);
    if (st->inRender) {
      st->owner->renderer.clearScreen(white ? 0xFF : 0x00);
    }
    m3ApiSuccess();
  }

  static m3ApiRawFunction(host_pixel) {
    m3ApiGetArg(int32_t, x);
    m3ApiGetArg(int32_t, y);
    m3ApiGetArg(int32_t, black);
    auto* st = stateOf(_ctx->userdata);
    if (st->inRender) {
      st->owner->renderer.drawPixel(x, y, black != 0);
    }
    m3ApiSuccess();
  }

  static m3ApiRawFunction(host_rect) {
    m3ApiGetArg(int32_t, x);
    m3ApiGetArg(int32_t, y);
    m3ApiGetArg(int32_t, w);
    m3ApiGetArg(int32_t, h);
    m3ApiGetArg(int32_t, fill);
    m3ApiGetArg(int32_t, black);
    auto* st = stateOf(_ctx->userdata);
    const int32_t maxW = static_cast<int32_t>(st->owner->renderer.getScreenWidth());
    const int32_t maxH = static_cast<int32_t>(st->owner->renderer.getScreenHeight());
    if (st->inRender && w > 0 && h > 0 && w <= maxW * 2 && h <= maxH * 2) {
      if (fill) {
        st->owner->renderer.fillRect(x, y, w, h, black != 0);
      } else {
        st->owner->renderer.drawRect(x, y, w, h, black != 0);
      }
    }
    m3ApiSuccess();
  }

  static m3ApiRawFunction(host_line) {
    m3ApiGetArg(int32_t, x0);
    m3ApiGetArg(int32_t, y0);
    m3ApiGetArg(int32_t, x1);
    m3ApiGetArg(int32_t, y1);
    m3ApiGetArg(int32_t, black);
    auto* st = stateOf(_ctx->userdata);
    if (st->inRender) {
      const int32_t maxW = static_cast<int32_t>(st->owner->renderer.getScreenWidth());
      const int32_t maxH = static_cast<int32_t>(st->owner->renderer.getScreenHeight());
      const auto clampX = [maxW](int32_t v) { return std::clamp(v, -maxW, maxW * 2); };
      const auto clampY = [maxH](int32_t v) { return std::clamp(v, -maxH, maxH * 2); };
      st->owner->renderer.drawLine(clampX(x0), clampY(y0), clampX(x1), clampY(y1), black != 0);
    }
    m3ApiSuccess();
  }

  static m3ApiRawFunction(host_text) {
    m3ApiReturnType(int32_t);
    m3ApiGetArg(int32_t, x);
    m3ApiGetArg(int32_t, y);
    m3ApiGetArg(uint32_t, ptr);
    m3ApiGetArg(uint32_t, len);
    m3ApiGetArg(int32_t, size);
    m3ApiGetArg(int32_t, bold);
    auto* st = stateOf(_ctx->userdata);
    std::string text;
    if (!readGuestSlice(runtime, ptr, len, text, 512)) {
      m3ApiReturn(0);
    }
    const int fid = fontIdForSize(size);
    const EpdFontFamily::Style style = bold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    if (st->inRender) {
      st->owner->renderer.drawText(fid, x, y, text.c_str(), true, style);
    }
    m3ApiReturn(static_cast<int32_t>(st->owner->renderer.getTextWidth(fid, text.c_str(), style)));
  }

  static m3ApiRawFunction(host_qr) {
    m3ApiGetArg(int32_t, x);
    m3ApiGetArg(int32_t, y);
    m3ApiGetArg(int32_t, size);
    m3ApiGetArg(uint32_t, ptr);
    m3ApiGetArg(uint32_t, len);
    auto* st = stateOf(_ctx->userdata);
    const int32_t maxQr = static_cast<int32_t>(
        std::min(st->owner->renderer.getScreenWidth(), st->owner->renderer.getScreenHeight()));
    std::string payload;
    if (st->inRender && size >= 64 && size <= maxQr && len > 0 && len <= QrUtils::MAX_WASM_QR_BYTES &&
        readGuestSlice(runtime, ptr, len, payload, QrUtils::MAX_WASM_QR_BYTES)) {
      QrUtils::drawQrCode(st->owner->renderer, Rect(x, y, size, size), payload);
    }
    m3ApiSuccess();
  }

  static m3ApiRawFunction(host_flush) {
    m3ApiGetArg(int32_t, fast);
    auto* st = stateOf(_ctx->userdata);
    if (st->inRender) {
      st->owner->renderer.displayBuffer(fast ? HalDisplay::FAST_REFRESH : HalDisplay::HALF_REFRESH);
      st->owner->frameFlushedByGuest = true;
    }
    m3ApiSuccess();
  }

  static m3ApiRawFunction(host_btn_down) {
    m3ApiReturnType(int32_t);
    m3ApiGetArg(int32_t, btnId);
    auto* st = stateOf(_ctx->userdata);
    const auto btn = buttonForHostId(st->owner->mappedInput, btnId);
    m3ApiReturn(st->owner->mappedInput.isPressed(btn) ? 1 : 0);
  }

  static m3ApiRawFunction(host_millis) {
    m3ApiReturnType(int32_t);
    m3ApiReturn(static_cast<int32_t>(millis()));
  }

  static m3ApiRawFunction(host_epoch_utc) {
    m3ApiReturnType(int64_t);
    const time_t now = std::time(nullptr);
    const int64_t epoch = (now >= 1704067200) ? static_cast<int64_t>(now) : 0;
    m3ApiReturn(epoch);
  }

  static m3ApiRawFunction(host_imu_accel) {
    m3ApiReturnType(int32_t);
    m3ApiGetArg(uint32_t, outPtr);
    auto* st = stateOf(_ctx->userdata);
    uint32_t memSize = 0;
    uint8_t* mem = m3_GetMemory(runtime, &memSize, 0);
    if (!mem || outPtr > memSize || 12 > memSize - outPtr) {
      m3ApiReturn(0);
    }
    float ax = 0.0f, ay = 0.0f, az = -1.0f;
    bool ok = false;
#ifndef SIMULATOR
    if (!st->owner->imuAcquired) {
      st->owner->imuAcquired = halTiltSensor.acquireAppSensor();
    }
    if (st->owner->imuAcquired) {
      ok = halTiltSensor.readAccel(ax, ay, az);
    }
#else
    (void)st;
    ok = true;
#endif
    int32_t mg[3] = {
        static_cast<int32_t>(ax * 1000.0f),
        static_cast<int32_t>(ay * 1000.0f),
        static_cast<int32_t>(az * 1000.0f),
    };
    std::memcpy(mem + outPtr, mg, sizeof(mg));
    m3ApiReturn(ok ? 1 : 0);
  }

  static m3ApiRawFunction(host_rand_u32) {
    m3ApiReturnType(int32_t);
#ifndef SIMULATOR
    m3ApiReturn(static_cast<int32_t>(esp_random()));
#else
    m3ApiReturn(static_cast<int32_t>(std::rand()));
#endif
  }

  static m3ApiRawFunction(host_kv_read) {
    m3ApiReturnType(int32_t);
    m3ApiGetArg(uint32_t, keyPtr);
    m3ApiGetArg(uint32_t, keyLen);
    m3ApiGetArg(uint32_t, dstPtr);
    m3ApiGetArg(uint32_t, dstCap);
    auto* st = stateOf(_ctx->userdata);
    std::string rawKey;
    if (!readGuestSlice(runtime, keyPtr, keyLen, rawKey, 64)) m3ApiReturn(-1);
    uint32_t memSize = 0;
    uint8_t* mem = m3_GetMemory(runtime, &memSize, 0);
    if (!mem || dstPtr > memSize || dstCap > memSize - dstPtr) m3ApiReturn(-1);

    const std::string path = wasmAppDataDir(st->owner->manifest.id) + "/" + sanitizeKvKey(rawKey);
    const std::string bakPath = path + ".bak";
    if (!Storage.exists(path.c_str()) && Storage.exists(bakPath.c_str())) {
      Storage.rename(bakPath.c_str(), path.c_str());
    }
    HalFile f = Storage.open(path.c_str(), O_RDONLY);
    if (!f || f.isDirectory()) {
      if (f) f.close();
      m3ApiReturn(-1);
    }
    const size_t fileSz = f.size();
    const size_t toRead = std::min<size_t>(fileSz, std::min<size_t>(dstCap, WASM_MAX_KV_BYTES));
    int n = 0;
    if (toRead > 0) {
      n = f.read(mem + dstPtr, toRead);
    }
    f.close();
    if (n < 0) m3ApiReturn(-1);
    m3ApiReturn(static_cast<int32_t>(n));
  }

  static m3ApiRawFunction(host_kv_write) {
    m3ApiReturnType(int32_t);
    m3ApiGetArg(uint32_t, keyPtr);
    m3ApiGetArg(uint32_t, keyLen);
    m3ApiGetArg(uint32_t, srcPtr);
    m3ApiGetArg(uint32_t, srcLen);
    auto* st = stateOf(_ctx->userdata);
    if (srcLen > WASM_MAX_KV_BYTES) m3ApiReturn(-1);
    std::string rawKey;
    if (!readGuestSlice(runtime, keyPtr, keyLen, rawKey, 64)) m3ApiReturn(-1);
    uint32_t memSize = 0;
    uint8_t* mem = m3_GetMemory(runtime, &memSize, 0);
    if (!mem || srcPtr > memSize || srcLen > memSize - srcPtr) m3ApiReturn(-1);

    const unsigned long now = millis();
    if (st->kvWindowStartMs == 0 || now - st->kvWindowStartMs >= 1000) {
      st->kvWindowStartMs = now;
      st->kvWritesInWindow = 0;
    }
    if (st->kvWritesInWindow >= WASM_MAX_KV_WRITES_PER_SEC) {
      m3ApiReturn(-1);
    }

    const std::string dataDir = wasmAppDataDir(st->owner->manifest.id);
    Storage.ensureDirectoryExists(dataDir.c_str());
    const std::string cleanKey = sanitizeKvKey(rawKey);
    const std::string path = dataDir + "/" + cleanKey;

    // Enforce per-app KV key-count and total-byte quotas so a guest cannot fill the SD card.
    {
      size_t keyCount = 0;
      size_t totalBytes = 0;
      bool keyExists = false;
      HalFile dir = Storage.open(dataDir.c_str(), O_RDONLY);
      if (dir && dir.isDirectory()) {
        HalFile entry;
        char nameBuf[64] = {};
        while ((entry = dir.openNextFile())) {
          if (!entry.isDirectory()) {
            entry.getName(nameBuf, sizeof(nameBuf));
            const size_t sz = entry.size();
            if (cleanKey == nameBuf) {
              keyExists = true;
            } else {
              keyCount++;
              totalBytes += sz;
            }
          }
          entry.close();
        }
      }
      if (dir) dir.close();
      if ((!keyExists && keyCount >= WASM_MAX_KV_KEYS) || totalBytes + srcLen > WASM_MAX_KV_TOTAL_BYTES) {
        m3ApiReturn(-1);
      }
    }

    const std::string tmpPath = path + ".tmp";
    HalFile f = Storage.open(tmpPath.c_str(), O_RDWR | O_CREAT | O_TRUNC);
    if (!f) m3ApiReturn(-1);
    const size_t written = (srcLen > 0) ? f.write(mem + srcPtr, srcLen) : 0;
    f.flush();
    const bool closed = f.close();
    if (written != srcLen || !closed || !Storage.replaceFile(tmpPath.c_str(), path.c_str())) {
      Storage.remove(tmpPath.c_str());
      m3ApiReturn(-1);
    }
    st->kvWritesInWindow++;
    m3ApiReturn(static_cast<int32_t>(written));
  }

  static m3ApiRawFunction(host_qr_export) {
    m3ApiGetArg(uint32_t, titlePtr);
    m3ApiGetArg(uint32_t, titleLen);
    m3ApiGetArg(uint32_t, payloadPtr);
    m3ApiGetArg(uint32_t, payloadLen);
    auto* st = stateOf(_ctx->userdata);
    std::string title, payload;
    if (readGuestSlice(runtime, titlePtr, titleLen, title, 64) &&
        readGuestSlice(runtime, payloadPtr, payloadLen, payload, 2048)) {
      st->owner->handleHostQrExport(std::move(title), std::move(payload));
    }
    m3ApiSuccess();
  }

  static m3ApiRawFunction(host_app_exit) {
    auto* st = stateOf(_ctx->userdata);
    st->owner->exitPending = true;
    m3ApiSuccess();
  }
};

static bool linkOptional(IM3Module mod, const char* name, const char* sig, M3RawCall fn, void* ud, std::string& errOut) {
  const M3Result r = m3_LinkRawFunctionEx(mod, "crossink", name, sig, fn, ud);
  if (r == m3Err_none || r == m3Err_functionLookupFailed) return true;
  errOut = std::string("Link failed (") + name + "): " + r;
  return false;
}

class ScopedWasmBudget {
 public:
  ScopedWasmBudget(WasmAppActivity::RuntimeState* st, unsigned long budgetMs) : st_(st) {
    if (st_) {
      st_->callStartMs = millis();
      st_->callBudgetMs = budgetMs;
      st_->callYieldTicks = 0;
      m3_SetYieldCallback(&WasmHostBridge::yieldHook, st_);
    }
  }
  ~ScopedWasmBudget() { m3_SetYieldCallback(nullptr, nullptr); }

 private:
  WasmAppActivity::RuntimeState* st_;
};

#else

struct WasmAppActivity::RuntimeState {};

#endif

WasmAppActivity::WasmAppActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, WasmAppManifest manifest)
    : Activity("WasmApp", renderer, mappedInput), manifest(std::move(manifest)) {}

WasmAppActivity::~WasmAppActivity() { teardownRuntime(); }

void WasmAppActivity::handleHostQrExport(std::string title, std::string payload) {
  qrExportTitle = std::move(title);
  qrExportPayload = std::move(payload);
  qrExportPending = true;
}

bool WasmAppActivity::initRuntime() {
#if !(defined(CROSSINK_ENABLE_WASM_APPS) && CROSSINK_ENABLE_WASM_APPS)
  errorMessage = "WASM runtime is disabled in this firmware build (use [env:x3]).";
  return false;
#else
  teardownRuntime(/*callGuestExit=*/false);
  errorMessage.clear();
  exitPending = false;
  forceExitRequested = false;
  renderTrapPending = false;
  qrExportPending = false;

  HalFile f = Storage.open(manifest.wasmPath.c_str(), O_RDONLY);
  if (!f || f.isDirectory()) {
    if (f) f.close();
    errorMessage = "Could not open " + manifest.wasmPath;
    return false;
  }
  const size_t sz = f.size();
  if (sz < 8 || sz > WASM_MAX_BINARY_BYTES) {
    f.close();
    errorMessage = "WASM binary size invalid (" + std::to_string(sz) + " bytes; max 64 KB).";
    return false;
  }

  rt = new (std::nothrow) RuntimeState();
  if (!rt) {
    f.close();
    errorMessage = "Out of memory allocating WASM runtime.";
    return false;
  }
  rt->owner = this;
  rt->wasmBytes = makeUniqueNoThrow<uint8_t[]>(sz);
  if (!rt->wasmBytes) {
    f.close();
    errorMessage = "Out of memory loading WASM module.";
    teardownRuntime(/*callGuestExit=*/false);
    return false;
  }
  rt->wasmBytesLen = sz;
  const int nRead = f.read(rt->wasmBytes.get(), sz);
  f.close();
  if (nRead != static_cast<int>(sz)) {
    errorMessage = "Failed to read WASM file from SD.";
    teardownRuntime(/*callGuestExit=*/false);
    return false;
  }

  rt->env = m3_NewEnvironment();
  if (!rt->env) {
    errorMessage = "m3_NewEnvironment failed (OOM).";
    teardownRuntime(/*callGuestExit=*/false);
    return false;
  }
  rt->runtime = m3_NewRuntime(rt->env, WASM_EVAL_STACK_BYTES, rt);
  if (!rt->runtime) {
    errorMessage = "m3_NewRuntime failed (OOM).";
    teardownRuntime(/*callGuestExit=*/false);
    return false;
  }

  M3Result res =
      m3_ParseModule(rt->env, &rt->module, rt->wasmBytes.get(), static_cast<uint32_t>(rt->wasmBytesLen));
  if (res) {
    errorMessage = std::string("Parse error: ") + res;
    teardownRuntime();
    return false;
  }

  // Enforce the 1-page (64 KB) linear memory cap across all targets (ESP32 and
  // simulator) before loading, and clamp maxPages so memory.grow cannot OOM.
  if (rt->module->memoryInfo.initPages > 1) {
    m3_FreeModule(rt->module);
    rt->module = nullptr;
    errorMessage = "App exceeds 64 KB linear memory limit.";
    teardownRuntime();
    return false;
  }
  if (rt->module->memoryInfo.maxPages == 0 || rt->module->memoryInfo.maxPages > 1) {
    rt->module->memoryInfo.maxPages = 1;
  }

  res = m3_LoadModule(rt->runtime, rt->module);
  if (res) {
    m3_FreeModule(rt->module);
    rt->module = nullptr;
    errorMessage = std::string("Load error: ") + res;
    teardownRuntime();
    return false;
  }

  // Link CrossInk Host ABI v1 ("crossink" module)
  const bool linked =
      linkOptional(rt->module, "screen_w", "i()", &WasmHostBridge::host_screen_w, rt, errorMessage) &&
      linkOptional(rt->module, "screen_h", "i()", &WasmHostBridge::host_screen_h, rt, errorMessage) &&
      linkOptional(rt->module, "clear", "v(i)", &WasmHostBridge::host_clear, rt, errorMessage) &&
      linkOptional(rt->module, "pixel", "v(iii)", &WasmHostBridge::host_pixel, rt, errorMessage) &&
      linkOptional(rt->module, "rect", "v(iiiiii)", &WasmHostBridge::host_rect, rt, errorMessage) &&
      linkOptional(rt->module, "line", "v(iiiii)", &WasmHostBridge::host_line, rt, errorMessage) &&
      linkOptional(rt->module, "text", "i(iiiiii)", &WasmHostBridge::host_text, rt, errorMessage) &&
      linkOptional(rt->module, "qr", "v(iiiii)", &WasmHostBridge::host_qr, rt, errorMessage) &&
      linkOptional(rt->module, "flush", "v(i)", &WasmHostBridge::host_flush, rt, errorMessage) &&
      linkOptional(rt->module, "btn_down", "i(i)", &WasmHostBridge::host_btn_down, rt, errorMessage) &&
      linkOptional(rt->module, "millis", "i()", &WasmHostBridge::host_millis, rt, errorMessage) &&
      linkOptional(rt->module, "epoch_utc", "I()", &WasmHostBridge::host_epoch_utc, rt, errorMessage) &&
      linkOptional(rt->module, "imu_accel", "i(i)", &WasmHostBridge::host_imu_accel, rt, errorMessage) &&
      linkOptional(rt->module, "rand_u32", "i()", &WasmHostBridge::host_rand_u32, rt, errorMessage) &&
      linkOptional(rt->module, "kv_read", "i(iiii)", &WasmHostBridge::host_kv_read, rt, errorMessage) &&
      linkOptional(rt->module, "kv_write", "i(iiii)", &WasmHostBridge::host_kv_write, rt, errorMessage) &&
      linkOptional(rt->module, "qr_export", "v(iiii)", &WasmHostBridge::host_qr_export, rt, errorMessage) &&
      linkOptional(rt->module, "app_exit", "v()", &WasmHostBridge::host_app_exit, rt, errorMessage);
  if (!linked) {
    teardownRuntime();
    return false;
  }

  m3_FindFunction(&rt->fnInit, rt->runtime, "on_init");
  m3_FindFunction(&rt->fnInput, rt->runtime, "on_input");
  m3_FindFunction(&rt->fnTick, rt->runtime, "on_tick");
  m3_FindFunction(&rt->fnRender, rt->runtime, "on_render");
  m3_FindFunction(&rt->fnExit, rt->runtime, "on_exit");

  if (!rt->fnRender) {
    errorMessage = "WASM app must export on_render().";
    teardownRuntime();
    return false;
  }

  if (rt->fnInit) {
    ScopedWasmBudget budget(rt, WASM_INIT_BUDGET_MS);
    res = m3_CallV(rt->fnInit);
    if (res) {
      errorMessage = std::string("on_init trap: ") + res;
      teardownRuntime(/*callGuestExit=*/false);
      return false;
    }
  }

  LOG_INF("WASM", "Loaded app '%s' (%u bytes)", manifest.id.c_str(), static_cast<unsigned>(sz));
  return true;
#endif
}

void WasmAppActivity::teardownRuntime(const bool callGuestExit) {
#ifndef SIMULATOR
  if (imuAcquired) {
    halTiltSensor.releaseAppSensor();
    imuAcquired = false;
  }
#endif
#if defined(CROSSINK_ENABLE_WASM_APPS) && CROSSINK_ENABLE_WASM_APPS
  if (!rt) return;
  if (callGuestExit && !forceExitRequested && rt->fnExit && rt->runtime) {
    ScopedWasmBudget budget(rt, WASM_CALL_BUDGET_MS);
    m3_CallV(rt->fnExit);
  }
  m3_SetYieldCallback(nullptr, nullptr);
  if (rt->runtime) m3_FreeRuntime(rt->runtime);
  if (rt->env) m3_FreeEnvironment(rt->env);
  delete rt;
  rt = nullptr;
#else
  (void)callGuestExit;
#endif
}

void WasmAppActivity::onEnter() {
  Activity::onEnter();
  // Tag field diagnostics with the app, not just "WasmApp" (issue #32).
  BootDiag::noteScreen(("wasm:" + manifest.id).c_str());
  lastTickMs = millis();
  backHeldSinceMs = 0;
  {
    RenderLock lock(*this);
    initRuntime();
  }
  requestUpdate();
}

void WasmAppActivity::onExit() {
  {
    RenderLock lock(*this);
    teardownRuntime(!forceExitRequested && !renderTrapPending);
  }
  Activity::onExit();
}

void WasmAppActivity::loop() {
  {
    RenderLock lock(*this);
    if (renderTrapPending && rt) {
      teardownRuntime(/*callGuestExit=*/false);
      renderTrapPending = false;
    }
  }

  if (forceExitRequested) {
    finishAfterBackPress();
    return;
  }

  if (!errorMessage.empty() || !rt) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Back) ||
        mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      finishAfterBackPress();
    }
    return;
  }

#if defined(CROSSINK_ENABLE_WASM_APPS) && CROSSINK_ENABLE_WASM_APPS
  // Safety escape hatch: holding Back for 1.2s ALWAYS exits even if a guest intercepts Back.
  if (mappedInput.isPressed(MappedInputManager::Button::Back)) {
    if (backHeldSinceMs == 0) {
      backHeldSinceMs = millis();
    } else if (millis() - backHeldSinceMs >= FORCE_EXIT_HOLD_MS) {
      forceExitRequested = true;
      finishAfterBackPress();
      return;
    }
  } else {
    backHeldSinceMs = 0;
  }

  bool needsRedraw = false;

  // Dispatch button presses in canonical order (0=UP,1=DOWN,2=LEFT,3=RIGHT,4=CONFIRM,5=BACK).
  // Serialize all wasm3 runtime access with RenderLock so loop() and render() never race (APP-02).
  for (int32_t btnId = 0; btnId <= 5; ++btnId) {
    const auto btn = buttonForHostId(mappedInput, btnId);
    if (!mappedInput.wasPressed(btn)) continue;

    if (btnId == 5 && !rt->fnInput) {
      finishAfterBackPress();
      return;
    }
    if (rt->fnInput) {
      int32_t action = 0;
      M3Result res = m3Err_none;
      {
        RenderLock lock(*this);
        if (!rt || !rt->fnInput || renderTrapPending) return;
        ScopedWasmBudget budget(rt, WASM_CALL_BUDGET_MS);
        res = m3_CallV(rt->fnInput, btnId, int32_t{1});
        if (!res && m3_GetRetCount(rt->fnInput) > 0) {
          m3_GetResultsV(rt->fnInput, &action);
        }
        if (res) {
          errorMessage = std::string("on_input trap: ") + res;
          teardownRuntime(/*callGuestExit=*/false);
        }
      }
      if (forceExitRequested) {
        finishAfterBackPress();
        return;
      }
      if (res) {
        requestUpdate();
        return;
      }
      if (action == 2 || exitPending) {
        finishAfterBackPress();
        return;
      }
      if (action == 1) needsRedraw = true;
      // Default Back exit when guest returns 0 on Back press
      if (btnId == 5 && action == 0) {
        finishAfterBackPress();
        return;
      }
    }
  }

  if (qrExportPending) {
    qrExportPending = false;
    auto qrAct = makeUniqueNoThrow<QrExportActivity>(renderer, mappedInput, qrExportTitle, qrExportPayload);
    qrExportTitle.clear();
    qrExportPayload.clear();
    if (qrAct) {
      startActivityForResult(std::move(qrAct), [this](const ActivityResult&) { requestUpdate(); });
      return;
    }
  }

  if (exitPending) {
    finishAfterBackPress();
    return;
  }

  // Optional periodic on_tick(dt_ms)
  if (rt && rt->fnTick) {
    const unsigned long now = millis();
    if (now - lastTickMs >= WASM_TICK_INTERVAL_MS) {
      const int32_t dt = static_cast<int32_t>(now - lastTickMs);
      lastTickMs = now;
      int32_t action = 0;
      M3Result res = m3Err_none;
      {
        RenderLock lock(*this);
        if (!rt || !rt->fnTick || renderTrapPending) return;
        ScopedWasmBudget budget(rt, WASM_CALL_BUDGET_MS);
        res = m3_CallV(rt->fnTick, dt);
        if (!res && m3_GetRetCount(rt->fnTick) > 0) {
          m3_GetResultsV(rt->fnTick, &action);
        }
        if (res) {
          errorMessage = std::string("on_tick trap: ") + res;
          teardownRuntime(/*callGuestExit=*/false);
        }
      }
      if (forceExitRequested) {
        finishAfterBackPress();
        return;
      }
      if (res) {
        requestUpdate();
        return;
      }
      if (action == 2 || exitPending) {
        finishAfterBackPress();
        return;
      }
      if (action == 1) needsRedraw = true;
    }
  }

  if (needsRedraw) requestUpdate();
#endif
}

void WasmAppActivity::renderErrorScreen() {
  renderer.clearScreen();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  constexpr int PAD = 24;
  renderer.drawText(UI_12_FONT_ID, safe.x + PAD, safe.y + 18, manifest.name.c_str(), true, EpdFontFamily::BOLD);
  renderer.drawLine(safe.x + PAD, safe.y + 52, safe.x + safe.width - PAD, safe.y + 52, true);
  renderer.drawText(UI_10_FONT_ID, safe.x + PAD, safe.y + 72, "WASM App Error", true, EpdFontFamily::BOLD);
  auto lines = renderer.wrappedText(UI_10_FONT_ID, errorMessage.c_str(), safe.width - PAD * 2, 8);
  int y = safe.y + 108;
  const int lh = renderer.getLineHeight(UI_10_FONT_ID) + 4;
  for (const auto& l : lines) {
    renderer.drawText(UI_10_FONT_ID, safe.x + PAD, y, l.c_str(), true);
    y += lh;
  }
  const auto labels = mappedInput.mapLabels("Back", "Exit", "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer();
}

void WasmAppActivity::render(RenderLock&&) {
  if (!errorMessage.empty() || !rt || renderTrapPending) {
    renderErrorScreen();
    return;
  }

#if defined(CROSSINK_ENABLE_WASM_APPS) && CROSSINK_ENABLE_WASM_APPS
  frameFlushedByGuest = false;
  rt->inRender = true;
  M3Result res = m3Err_none;
  {
    ScopedWasmBudget budget(rt, WASM_CALL_BUDGET_MS);
    res = m3_CallV(rt->fnRender);
  }
  rt->inRender = false;
  if (res) {
    // Never free the runtime on the render task; mark trapped so loop() tears it down cleanly.
    errorMessage = std::string("on_render trap: ") + res;
    renderTrapPending = true;
    renderErrorScreen();
    return;
  }
  if (!frameFlushedByGuest) {
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  }
#endif
}

}  // namespace apps
