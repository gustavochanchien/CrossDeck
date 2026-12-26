#pragma once

#include <HalSerial.h>
#include <HalStorage.h>

#include <cstdint>
#include <memory>

#include "activities/Activity.h"
#include "components/UiAppHost.h"
#include "network/UsbSerialSession.h"

class UsbSerialTransferActivity final : public Activity, private UiAppHost {
 public:
  UsbSerialTransferActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("UsbSerialTransfer", renderer, mappedInput), UiAppHost(renderer) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override;
  bool skipLoopDelay() override;
  bool acceptsRemoteInput() const override { return false; }

 private:
  enum class UiState : uint8_t {
    Waiting,
    Connected,
    Transferring,
    Error,
  };

  // Snapshot read by the render task under RenderLock; updated by loop() under RenderLock.
  struct UiSnapshot {
    UiState state = UiState::Waiting;
    uint32_t filesWritten = 0;
    uint32_t totalKbWritten = 0;
    char currentFileName[64] = {};
  };

  class HalUsbStorage final : public usbserial::IUsbStorage {
   public:
    uint64_t totalBytes() override;
    bool usedBytes(uint64_t& out) override;
    bool stat(const char* path, usbserial::FileStat& out) override;
    bool listDirPage(const char* path, uint32_t cursor, uint16_t maxEntries,
                     bool (*emit)(const usbserial::DirEntry&, void* ctx), void* ctx, uint32_t& nextCursor,
                     bool& hasMore) override;
    bool mkdirs(const char* path) override;
    bool removeFile(const char* path) override;
    bool removeDir(const char* path, bool recursive) override;
    bool renamePath(const char* oldPath, const char* newPath) override;
    bool openRead(const char* path, uint64_t& outSize) override;
    int readAt(uint64_t offset, uint8_t* buf, size_t len) override;
    void closeRead() override;
    bool openWriteTemp(const char* tmpPath) override;
    size_t writeTemp(const uint8_t* data, size_t len) override;
    bool flushAndCloseTemp() override;
    void abortTemp(const char* tmpPath) override;
    bool replaceFile(const char* tmpPath, const char* dstPath) override;
    void onPathModified(const char* path, bool isDirectoryOp) override;

    bool libraryDirty = false;
    bool configDirty = false;
    bool fontsDirty = false;

   private:
    HalFile readFile_;
    HalFile writeFile_;
    // Heap-owned scratch (inside the Activity) to keep loopTask stack frames <= 256 B.
    usbserial::DirEntry scratchDirEntry_{};
  };

  static constexpr unsigned long HOST_WAIT_TIMEOUT_MS = 10UL * 60UL * 1000UL;
  static constexpr unsigned long IDLE_DISCONNECT_UI_MS = 60UL * 1000UL;
  static constexpr unsigned long ACTIVE_BOOST_WINDOW_MS = 2000UL;
  static constexpr unsigned long STALE_WRITE_TIMEOUT_MS = 15000UL;
  static constexpr unsigned long UI_IDLE_SETTLE_MS = 650UL;
  static constexpr uint32_t SERIAL_TX_DEADLINE_MS = 2000u;

  static bool writeWireCallback(const uint8_t* data, size_t len, void* ctx);
  static void transferScreen(UiScreen& screen, void* user);
  void buildTransferScreen(UiScreen& screen) const;
  void publishUiSnapshotAndWait();
  void exitToHome();

  HalUsbStorage storage_;
  std::unique_ptr<usbserial::UsbSerialSession> session_;
  UiSnapshot ui_{};

  bool fontsReleased_ = false;
  bool uiDirty_ = false;
  bool exitRequested_ = false;
  unsigned long enteredAtMs_ = 0;
  unsigned long lastPacketMs_ = 0;
  uint32_t lastPublishedFiles_ = 0;
  uint32_t lastPublishedKb_ = 0;
  UiState lastPublishedState_ = UiState::Waiting;
};
