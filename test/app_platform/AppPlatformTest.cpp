#include <gtest/gtest.h>
#include <wasm3.h>

#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "apps/AppStore.h"
#include "apps/QrExportChunker.h"
#include "util/QrCapacity.h"
#include <HalStorage.h>

namespace {

std::vector<uint8_t> readFileBytes(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return {};
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

struct MockHostState {
  int clearCalls = 0;
  int rectCalls = 0;
  std::vector<std::string> renderedTexts;
  std::map<std::string, std::vector<uint8_t>> kv;
  std::string qrTitle;
  std::string qrPayload;
};

static std::string readGuestStr(IM3Runtime runtime, uint32_t ptr, uint32_t len) {
  uint32_t memSz = 0;
  uint8_t* mem = m3_GetMemory(runtime, &memSz, 0);
  if (!mem || ptr > memSz || len > memSz - ptr) return {};
  return std::string(reinterpret_cast<const char*>(mem + ptr), len);
}

m3ApiRawFunction(mock_clear) {
  (void)runtime;
  (void)_mem;
  m3ApiGetArg(int32_t, white);
  (void)white;
  static_cast<MockHostState*>(_ctx->userdata)->clearCalls++;
  m3ApiSuccess();
}

m3ApiRawFunction(mock_rect) {
  (void)runtime;
  (void)_mem;
  m3ApiGetArg(int32_t, x);
  m3ApiGetArg(int32_t, y);
  m3ApiGetArg(int32_t, w);
  m3ApiGetArg(int32_t, h);
  m3ApiGetArg(int32_t, fill);
  m3ApiGetArg(int32_t, black);
  (void)x;
  (void)y;
  (void)w;
  (void)h;
  (void)fill;
  (void)black;
  static_cast<MockHostState*>(_ctx->userdata)->rectCalls++;
  m3ApiSuccess();
}

m3ApiRawFunction(mock_text) {
  (void)_mem;
  m3ApiReturnType(int32_t);
  m3ApiGetArg(int32_t, x);
  m3ApiGetArg(int32_t, y);
  m3ApiGetArg(uint32_t, ptr);
  m3ApiGetArg(uint32_t, len);
  m3ApiGetArg(int32_t, size);
  m3ApiGetArg(int32_t, bold);
  (void)x;
  (void)y;
  (void)size;
  (void)bold;
  auto* st = static_cast<MockHostState*>(_ctx->userdata);
  std::string s = readGuestStr(runtime, ptr, len);
  st->renderedTexts.push_back(s);
  m3ApiReturn(static_cast<int32_t>(s.size() * 8));
}

m3ApiRawFunction(mock_kv_read) {
  (void)_mem;
  m3ApiReturnType(int32_t);
  m3ApiGetArg(uint32_t, kp);
  m3ApiGetArg(uint32_t, kl);
  m3ApiGetArg(uint32_t, dp);
  m3ApiGetArg(uint32_t, dc);
  auto* st = static_cast<MockHostState*>(_ctx->userdata);
  const std::string key = readGuestStr(runtime, kp, kl);
  auto it = st->kv.find(key);
  if (it == st->kv.end()) m3ApiReturn(-1);
  uint32_t memSz = 0;
  uint8_t* mem = m3_GetMemory(runtime, &memSz, 0);
  const size_t n = std::min<size_t>(it->second.size(), dc);
  if (!mem || dp > memSz || n > memSz - dp) m3ApiReturn(-1);
  if (n > 0) std::memcpy(mem + dp, it->second.data(), n);
  m3ApiReturn(static_cast<int32_t>(n));
}

m3ApiRawFunction(mock_kv_write) {
  (void)_mem;
  m3ApiReturnType(int32_t);
  m3ApiGetArg(uint32_t, kp);
  m3ApiGetArg(uint32_t, kl);
  m3ApiGetArg(uint32_t, sp);
  m3ApiGetArg(uint32_t, sl);
  auto* st = static_cast<MockHostState*>(_ctx->userdata);
  const std::string key = readGuestStr(runtime, kp, kl);
  uint32_t memSz = 0;
  uint8_t* mem = m3_GetMemory(runtime, &memSz, 0);
  if (!mem || sp > memSz || sl > memSz - sp) m3ApiReturn(-1);
  st->kv[key].assign(mem + sp, mem + sp + sl);
  m3ApiReturn(static_cast<int32_t>(sl));
}

m3ApiRawFunction(mock_qr_export) {
  (void)_mem;
  m3ApiGetArg(uint32_t, tp);
  m3ApiGetArg(uint32_t, tl);
  m3ApiGetArg(uint32_t, pp);
  m3ApiGetArg(uint32_t, pl);
  auto* st = static_cast<MockHostState*>(_ctx->userdata);
  st->qrTitle = readGuestStr(runtime, tp, tl);
  st->qrPayload = readGuestStr(runtime, pp, pl);
  m3ApiSuccess();
}

m3ApiRawFunction(mock_screen_w) {
  (void)runtime;
  (void)_mem;
  (void)_ctx;
  m3ApiReturnType(int32_t);
  m3ApiReturn(528);
}

m3ApiRawFunction(mock_screen_h) {
  (void)runtime;
  (void)_mem;
  (void)_ctx;
  m3ApiReturnType(int32_t);
  m3ApiReturn(792);
}

}  // namespace

TEST(QrExportChunkerTest, ShortPayloadIsRawVerbatim) {
  const std::string msg = "https://crossink.example/hello";
  const auto pages = apps::chunkQrPayload(msg);
  ASSERT_EQ(pages.size(), 1u);
  EXPECT_EQ(pages[0], msg);
}

TEST(QrExportChunkerTest, DefaultChunkSizeFitsVersion10ByteCapacity) {
  EXPECT_LE(QrUtils::DEFAULT_QR_EXPORT_CHUNK_BYTES, QrUtils::maxBytesForVersion(10));
  EXPECT_EQ(QrUtils::selectVersionForBytes(QrUtils::DEFAULT_QR_EXPORT_CHUNK_BYTES), 10u);

  std::string payload(1200, 'a');
  const auto pages = apps::chunkQrPayload(payload);
  ASSERT_GT(pages.size(), 1u);
  for (const auto& page : pages) {
    EXPECT_LE(page.size(), QrUtils::maxBytesForVersion(10));
    EXPECT_LE(QrUtils::selectVersionForBytes(page.size()), 10u);
  }
}

TEST(QrCapacityTest, ByteModeVersionSelectionAndBounds) {
  EXPECT_EQ(QrUtils::selectVersionForBytes(0), 0u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(1), 1u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(17), 1u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(18), 2u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(78), 4u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(79), 5u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(105), 5u);  // L-26: previously picked v4 and overflowed
  EXPECT_EQ(QrUtils::selectVersionForBytes(114), 6u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(271), 10u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(272), 11u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(395), 13u);  // APP-04: previously picked v10 and overflowed
  EXPECT_EQ(QrUtils::selectVersionForBytes(QrUtils::MAX_WASM_QR_BYTES), 15u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(858), 20u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(1732), 30u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(2953), 40u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(2954), 0u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(3000), 0u);
}

TEST(QrExportChunkerTest, LongUtf8PayloadChunksCleanlyWithoutSplittingCodepoints) {
  // Build a ~750-byte string made of 3-byte UTF-8 CJK characters.
  std::string payload;
  for (int i = 0; i < 250; ++i) payload += "\xE6\x97\xA5";  // "日" (3 bytes)
  const auto pages = apps::chunkQrPayload(payload);
  ASSERT_EQ(pages.size(), 4u);

  std::string reassembled;
  for (size_t i = 0; i < pages.size(); ++i) {
    const std::string expectedPrefix =
        "CIQR:" + std::to_string(i + 1) + "/" + std::to_string(pages.size()) + "\n";
    ASSERT_EQ(pages[i].rfind(expectedPrefix, 0), 0u);
    EXPECT_LE(pages[i].size(), QrUtils::maxBytesForVersion(10));
    const std::string body = pages[i].substr(expectedPrefix.size());
    EXPECT_EQ(body.size() % 3u, 0u) << "Page " << i << " split a 3-byte UTF-8 sequence!";
    reassembled += body;
  }
  EXPECT_EQ(reassembled, payload);
}

TEST(AppStoreTest, SanitizeAndManifestValidation) {
  EXPECT_EQ(apps::sanitizeAppId("Hello Counter!! v2"), "hello_counter_v2");
  EXPECT_EQ(apps::sanitizeAppId("   !!!   "), "app");
  EXPECT_EQ(apps::sanitizeKvKey("../Score.DAT"), "score.dat");

  apps::WasmAppManifest m;
  ASSERT_TRUE(apps::parseWasmManifestJson(
      R"({"id":"My App!","name":"My App","subtitle":"Demo","author":"Ada","version":"1.2","category":"games","entry":"main.wasm"})",
      "fallback", m));
  EXPECT_EQ(m.id, "my_app");
  EXPECT_EQ(m.name, "My App");
  EXPECT_EQ(m.category, apps::AppCategory::Games);
  EXPECT_EQ(m.entry, "main.wasm");

  // Path traversal in entry must be rejected
  EXPECT_FALSE(apps::parseWasmManifestJson(R"({"id":"evil","entry":"../escape.wasm"})", "evil", m));
}

TEST(AppStoreTest, ConfigPersistenceAndInstallScanDelete) {
  fake_storage::clear();

  apps::AppUserConfig cfg;
  cfg.setEnabled("anki", false);
  cfg.setPinned("hello_counter", true);
  cfg.setPinned("anki", true);
  ASSERT_TRUE(cfg.movePinned("anki", -1));
  cfg.activeWidgetId = "anki";
  ASSERT_TRUE(apps::saveAppConfig(cfg));

  apps::AppUserConfig loaded;
  ASSERT_TRUE(apps::loadAppConfig(loaded));
  EXPECT_TRUE(loaded.isDisabled("anki"));
  EXPECT_EQ(loaded.pinnedRank("anki"), 0);
  EXPECT_EQ(loaded.pinnedRank("hello_counter"), 1);
  EXPECT_EQ(loaded.activeWidgetId, "anki");

  // Reject invalid WASM magic
  const uint8_t badBytes[12] = {'B', 'A', 'D', '!', 1, 0, 0, 0, 0, 0, 0, 0};
  EXPECT_FALSE(apps::installWasmApp("bad", R"({"id":"bad","name":"Bad"})", badBytes, sizeof(badBytes)));

  // Install real starter WASM app
  const std::vector<uint8_t> wasm =
      readFileBytes(std::string(CROSSINK_REPO_ROOT) + "/examples/wasm-hello-counter/app.wasm");
  ASSERT_GT(wasm.size(), 64u);

  apps::WasmAppManifest installed;
  ASSERT_TRUE(apps::installWasmApp(
      "Hello Counter!",
      R"({"id":"hello_counter","name":"Hello Counter","subtitle":"Counter","category":"tools","entry":"app.wasm"})",
      wasm.data(), wasm.size(), &installed));
  EXPECT_EQ(installed.id, "hello_counter");
  EXPECT_EQ(installed.wasmBytes, wasm.size());

  std::vector<apps::WasmAppManifest> scanned;
  ASSERT_TRUE(apps::scanInstalledWasmApps(scanned));
  ASSERT_EQ(scanned.size(), 1u);
  EXPECT_EQ(scanned[0].id, "hello_counter");
  EXPECT_EQ(scanned[0].wasmBytes, wasm.size());

  ASSERT_TRUE(apps::deleteWasmApp("hello_counter"));
  ASSERT_TRUE(apps::scanInstalledWasmApps(scanned));
  EXPECT_TRUE(scanned.empty());
}

TEST(Wasm3RuntimeTest, ExecutesStarterHelloCounterEndToEnd) {
  const std::vector<uint8_t> wasm =
      readFileBytes(std::string(CROSSINK_REPO_ROOT) + "/examples/wasm-hello-counter/app.wasm");
  ASSERT_GT(wasm.size(), 64u);

  IM3Environment env = m3_NewEnvironment();
  ASSERT_NE(env, nullptr);
  IM3Runtime runtime = m3_NewRuntime(env, 4096, nullptr);
  ASSERT_NE(runtime, nullptr);

  IM3Module mod = nullptr;
  ASSERT_EQ(m3_ParseModule(env, &mod, wasm.data(), static_cast<uint32_t>(wasm.size())), m3Err_none);
  ASSERT_EQ(m3_LoadModule(runtime, mod), m3Err_none);

  MockHostState host;
  ASSERT_EQ(m3_LinkRawFunctionEx(mod, "crossink", "clear", "v(i)", &mock_clear, &host), m3Err_none);
  ASSERT_EQ(m3_LinkRawFunctionEx(mod, "crossink", "rect", "v(iiiiii)", &mock_rect, &host), m3Err_none);
  ASSERT_EQ(m3_LinkRawFunctionEx(mod, "crossink", "text", "i(iiiiii)", &mock_text, &host), m3Err_none);
  ASSERT_EQ(m3_LinkRawFunctionEx(mod, "crossink", "kv_read", "i(iiii)", &mock_kv_read, &host), m3Err_none);
  ASSERT_EQ(m3_LinkRawFunctionEx(mod, "crossink", "kv_write", "i(iiii)", &mock_kv_write, &host), m3Err_none);
  ASSERT_EQ(m3_LinkRawFunctionEx(mod, "crossink", "qr_export", "v(iiii)", &mock_qr_export, &host), m3Err_none);
  const M3Result swErr = m3_LinkRawFunctionEx(mod, "crossink", "screen_w", "i()", &mock_screen_w, &host);
  ASSERT_TRUE(swErr == m3Err_none || swErr == m3Err_functionLookupFailed);
  const M3Result shErr = m3_LinkRawFunctionEx(mod, "crossink", "screen_h", "i()", &mock_screen_h, &host);
  ASSERT_TRUE(shErr == m3Err_none || shErr == m3Err_functionLookupFailed);

  IM3Function fnInit = nullptr;
  IM3Function fnInput = nullptr;
  IM3Function fnRender = nullptr;
  ASSERT_EQ(m3_FindFunction(&fnInit, runtime, "on_init"), m3Err_none);
  ASSERT_EQ(m3_FindFunction(&fnInput, runtime, "on_input"), m3Err_none);
  ASSERT_EQ(m3_FindFunction(&fnRender, runtime, "on_render"), m3Err_none);

  ASSERT_EQ(m3_CallV(fnInit), m3Err_none);
  ASSERT_EQ(m3_CallV(fnRender), m3Err_none);
  ASSERT_GE(host.renderedTexts.size(), 2u);
  EXPECT_EQ(host.renderedTexts[0], "Hello Counter");
  EXPECT_EQ(host.renderedTexts[1], "Count: 0");

  // Confirm (+1) twice, Down (-1) once -> count == 1
  int32_t action = 0;
  ASSERT_EQ(m3_CallV(fnInput, int32_t{4}, int32_t{1}), m3Err_none);
  ASSERT_EQ(m3_GetResultsV(fnInput, &action), m3Err_none);
  EXPECT_EQ(action, 1);

  ASSERT_EQ(m3_CallV(fnInput, int32_t{0}, int32_t{1}), m3Err_none);
  ASSERT_EQ(m3_CallV(fnInput, int32_t{1}, int32_t{1}), m3Err_none);

  host.renderedTexts.clear();
  ASSERT_EQ(m3_CallV(fnRender), m3Err_none);
  ASSERT_GE(host.renderedTexts.size(), 2u);
  EXPECT_EQ(host.renderedTexts[1], "Count: 1");

  // Verify persisted 4-byte little-endian count == 1 in KV
  ASSERT_EQ(host.kv["count"].size(), 4u);
  int32_t persisted = 0;
  std::memcpy(&persisted, host.kv["count"].data(), 4);
  EXPECT_EQ(persisted, 1);

  // Right (3) triggers Zero-Wi-Fi QR export
  ASSERT_EQ(m3_CallV(fnInput, int32_t{3}, int32_t{1}), m3Err_none);
  EXPECT_EQ(host.qrTitle, "Hello Counter");
  EXPECT_EQ(host.qrPayload, "Count: 1");

  // Back (5) returns exit code 2
  ASSERT_EQ(m3_CallV(fnInput, int32_t{5}, int32_t{1}), m3Err_none);
  ASSERT_EQ(m3_GetResultsV(fnInput, &action), m3Err_none);
  EXPECT_EQ(action, 2);

  m3_FreeRuntime(runtime);
  m3_FreeEnvironment(env);
}

TEST(Wasm3RuntimeTest, TrapsCleanlyOnUnreachableOpcode) {
  // Minimal valid WASM module exporting `boom() -> ()` containing only `unreachable` (0x00, 0x0b).
  const uint8_t trapWasm[] = {
      0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,  // magic + version
      0x01, 0x04, 0x01, 0x60, 0x00, 0x00,              // type section: () -> ()
      0x03, 0x02, 0x01, 0x00,                          // func section: func 0 = type 0
      0x07, 0x08, 0x01, 0x04, 'b',  'o',  'o',  'm',  0x00, 0x00,  // export "boom"
      0x0a, 0x05, 0x01, 0x03, 0x00, 0x00, 0x0b         // code: 0 locals, unreachable, end
  };

  IM3Environment env = m3_NewEnvironment();
  IM3Runtime runtime = m3_NewRuntime(env, 2048, nullptr);
  IM3Module mod = nullptr;
  ASSERT_EQ(m3_ParseModule(env, &mod, trapWasm, sizeof(trapWasm)), m3Err_none);
  ASSERT_EQ(m3_LoadModule(runtime, mod), m3Err_none);

  IM3Function fn = nullptr;
  ASSERT_EQ(m3_FindFunction(&fn, runtime, "boom"), m3Err_none);
  const M3Result res = m3_CallV(fn);
  EXPECT_NE(res, m3Err_none);  // Trapped cleanly instead of crashing host

  m3_FreeRuntime(runtime);
  m3_FreeEnvironment(env);
}

TEST(Wasm3RuntimeTest, InfiniteLoopTrapsViaYieldHook) {
  // spin() -> (): (loop (br 0))
  const uint8_t spinWasm[] = {
      0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,              // magic + version
      0x01, 0x04, 0x01, 0x60, 0x00, 0x00,                          // type 0: () -> ()
      0x03, 0x02, 0x01, 0x00,                                      // func 0 = type 0
      0x07, 0x08, 0x01, 0x04, 's',  'p',  'i',  'n',  0x00, 0x00,  // export "spin"
      0x0a, 0x09, 0x01, 0x07, 0x00, 0x03, 0x40, 0x0c, 0x00, 0x0b, 0x0b,  // loop void; br 0; end; end
  };

  struct Budget {
    uint32_t ticks = 0;
  } budget;
  m3_SetYieldCallback(
      [](void* ud) -> M3Result {
        auto* b = static_cast<Budget*>(ud);
        return (++b->ticks >= 5000) ? "Execution budget exceeded" : m3Err_none;
      },
      &budget);

  IM3Environment env = m3_NewEnvironment();
  IM3Runtime runtime = m3_NewRuntime(env, 2048, nullptr);
  IM3Module mod = nullptr;
  ASSERT_EQ(m3_ParseModule(env, &mod, spinWasm, sizeof(spinWasm)), m3Err_none);
  ASSERT_EQ(m3_LoadModule(runtime, mod), m3Err_none);

  IM3Function fn = nullptr;
  ASSERT_EQ(m3_FindFunction(&fn, runtime, "spin"), m3Err_none);
  const M3Result res = m3_CallV(fn);
  m3_SetYieldCallback(nullptr, nullptr);

  EXPECT_NE(res, m3Err_none);
  EXPECT_EQ(budget.ticks, 5000u);

  m3_FreeRuntime(runtime);
  m3_FreeEnvironment(env);
}

TEST(Wasm3RuntimeTest, InfiniteRecursionTrapsBeforeNativeStackOverflow) {
  // rec() -> (): (call 0)
  const uint8_t recurseWasm[] = {
      0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,          // magic + version
      0x01, 0x04, 0x01, 0x60, 0x00, 0x00,                      // type 0: () -> ()
      0x03, 0x02, 0x01, 0x00,                                  // func 0 = type 0
      0x07, 0x07, 0x01, 0x03, 'r',  'e',  'c',  0x00, 0x00,    // export "rec"
      0x0a, 0x06, 0x01, 0x04, 0x00, 0x10, 0x00, 0x0b,          // call 0; end
  };

  IM3Environment env = m3_NewEnvironment();
  IM3Runtime runtime = m3_NewRuntime(env, 2048, nullptr);
  IM3Module mod = nullptr;
  ASSERT_EQ(m3_ParseModule(env, &mod, recurseWasm, sizeof(recurseWasm)), m3Err_none);
  ASSERT_EQ(m3_LoadModule(runtime, mod), m3Err_none);

  IM3Function fn = nullptr;
  ASSERT_EQ(m3_FindFunction(&fn, runtime, "rec"), m3Err_none);
  const M3Result res = m3_CallV(fn);
  EXPECT_EQ(res, m3Err_trapStackOverflow);

  m3_FreeRuntime(runtime);
  m3_FreeEnvironment(env);
}

TEST(Wasm3RuntimeTest, DeeplyNestedBlocksRejectedAtCompileTime) {
  // Build nested20000.wasm: 20,000 nested `block void ... end` inside exported `deep()`.
  constexpr uint32_t DEPTH = 20000;
  std::vector<uint8_t> body;
  body.reserve(1 + DEPTH * 3 + 1);
  body.push_back(0x00);  // 0 locals
  for (uint32_t i = 0; i < DEPTH; ++i) {
    body.push_back(0x02);  // block
    body.push_back(0x40);  // void
  }
  for (uint32_t i = 0; i < DEPTH; ++i) {
    body.push_back(0x0b);  // end block
  }
  body.push_back(0x0b);  // end func

  auto appendLeb = [](std::vector<uint8_t>& dst, uint32_t v) {
    do {
      uint8_t b = static_cast<uint8_t>(v & 0x7Fu);
      v >>= 7;
      if (v) b |= 0x80u;
      dst.push_back(b);
    } while (v);
  };

  std::vector<uint8_t> codeSection;
  codeSection.push_back(0x01);  // 1 function body
  appendLeb(codeSection, static_cast<uint32_t>(body.size()));
  codeSection.insert(codeSection.end(), body.begin(), body.end());

  std::vector<uint8_t> wasm = {
      0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,              // magic + version
      0x01, 0x04, 0x01, 0x60, 0x00, 0x00,                          // type 0: () -> ()
      0x03, 0x02, 0x01, 0x00,                                      // func 0 = type 0
      0x07, 0x08, 0x01, 0x04, 'd',  'e',  'e',  'p',  0x00, 0x00,  // export "deep"
      0x0a,                                                        // code section id
  };
  appendLeb(wasm, static_cast<uint32_t>(codeSection.size()));
  wasm.insert(wasm.end(), codeSection.begin(), codeSection.end());

  IM3Environment env = m3_NewEnvironment();
  IM3Runtime runtime = m3_NewRuntime(env, 2048, nullptr);
  IM3Module mod = nullptr;
  ASSERT_EQ(m3_ParseModule(env, &mod, wasm.data(), static_cast<uint32_t>(wasm.size())), m3Err_none);
  ASSERT_EQ(m3_LoadModule(runtime, mod), m3Err_none);

  IM3Function fn = nullptr;
  const M3Result res = m3_FindFunction(&fn, runtime, "deep");
  // Compile happens either on FindFunction or CallV; whichever runs must reject with stack overflow error.
  M3Result finalRes = res;
  if (finalRes == m3Err_none) {
    finalRes = m3_CallV(fn);
  }
  EXPECT_NE(finalRes, m3Err_none);

  m3_FreeRuntime(runtime);
  m3_FreeEnvironment(env);
}
