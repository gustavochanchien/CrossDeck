#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "AppStore.h"
#include "activities/Activity.h"

namespace apps {

// Executes a sandboxed WebAssembly (.wasm) app from /.crossink/apps/<id>/
// using the CrossInk WASM Host ABI v1 ("crossink" import module).
class WasmAppActivity final : public Activity {
 public:
  WasmAppActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, WasmAppManifest manifest);
  ~WasmAppActivity() override;

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  struct RuntimeState;
  WasmAppManifest manifest;
  RuntimeState* rt = nullptr;  // Owned opaque runtime state (avoids exposing wasm3.h in header)
  std::string errorMessage;
  bool exitPending = false;
  bool forceExitRequested = false;
  bool renderTrapPending = false;
  bool frameFlushedByGuest = false;
  bool imuAcquired = false;
  unsigned long lastTickMs = 0;
  unsigned long backHeldSinceMs = 0;

  // Deferred QR export request triggered from inside WASM host call
  bool qrExportPending = false;
  std::string qrExportTitle;
  std::string qrExportPayload;

  bool initRuntime();
  void teardownRuntime(bool callGuestExit = true);
  void renderErrorScreen();
  void handleHostQrExport(std::string title, std::string payload);

  friend struct WasmHostBridge;
  friend class ScopedWasmBudget;
};

}  // namespace apps
