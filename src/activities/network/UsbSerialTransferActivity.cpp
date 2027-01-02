#include "UsbSerialTransferActivity.h"

#if FREEINK_CAP_USB_SERIAL_TRANSFER

#include <Arduino.h>
#include <BoardConfig.h>
#include <HalGPIO.h>
#include <HalSerial.h>
#include <I18n.h>
#include <LibraryBuilder.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "MappedInputManager.h"
#include "PersistedStateReload.h"
#include "SdCardFontSystem.h"
#include "apps/AppRegistry.h"
#include "components/UITheme.h"
#include "util/TaskWatchdog.h"

extern HalGPIO gpio;

namespace fui = freeink::ui;

namespace {
bool startsWith(const char* str, const char* prefix) {
  return str && prefix && std::strncmp(str, prefix, std::strlen(prefix)) == 0;
}

const char* currentDeviceModel() {
#if FREEINK_DEVICE_X4 || FREEINK_DEVICE_X3
  return gpio.deviceIsX3() ? "Xteink X3" : "Xteink X4";
#else
  return BoardConfig::ACTIVE.name;
#endif
}

// Hosted CrossDeck Web Studio (flasher/, published by .github/workflows/pages.yml).
// A web address, not prose, so it is not translated.
constexpr const char* WEB_STUDIO_URL = "gustavochanchien.github.io/CrossDeck";

const char* currentFirmwareVersion() {
#ifdef CROSSPOINT_VERSION
  return CROSSPOINT_VERSION;
#else
  return "dev";
#endif
}
}  // namespace

// --- HalUsbStorage adapter ---

uint64_t UsbSerialTransferActivity::HalUsbStorage::totalBytes() { return Storage.sdTotalBytes(); }

bool UsbSerialTransferActivity::HalUsbStorage::usedBytes(uint64_t& out) {
  resetTaskWatchdogIfSubscribed();
  const bool ok = Storage.sdUsedBytes(out);
  resetTaskWatchdogIfSubscribed();
  return ok;
}

bool UsbSerialTransferActivity::HalUsbStorage::stat(const char* path, usbserial::FileStat& out) {
  out = {};
  if (!path || path[0] == '\0') return false;
  if (std::strcmp(path, "/") == 0) {
    out.kind = usbserial::EntryKind::Directory;
    return true;
  }
  if (!Storage.exists(path)) {
    out.kind = usbserial::EntryKind::NotFound;
    return true;
  }
  HalFile f = Storage.open(path, O_RDONLY);
  if (!f) {
    out.kind = usbserial::EntryKind::NotFound;
    return true;
  }
  if (f.isDirectory()) {
    out.kind = usbserial::EntryKind::Directory;
    out.size = 0;
  } else {
    out.kind = usbserial::EntryKind::File;
    out.size = f.fileSize64();
  }
  out.mtime = f.modificationTime();
  f.close();
  return true;
}

bool UsbSerialTransferActivity::HalUsbStorage::listDirPage(const char* path, const uint32_t cursor,
                                                           const uint16_t maxEntries,
                                                           bool (*emit)(const usbserial::DirEntry&, void* ctx),
                                                           void* const ctx, uint32_t& nextCursor, bool& hasMore) {
  nextCursor = cursor;
  hasMore = false;
  HalFile dir = Storage.open(path, O_RDONLY);
  if (!dir || !dir.isDirectory()) {
    if (dir) dir.close();
    return false;
  }

  dir.rewindDirectory();
  uint32_t idx = 0;
  uint16_t emitted = 0;

  while (true) {
    HalFile entry = dir.openNextFile();
    if (!entry) {
      nextCursor = idx;
      hasMore = false;
      break;
    }

    if (idx < cursor) {
      entry.close();
      ++idx;
      if ((idx & 0x1Fu) == 0u) resetTaskWatchdogIfSubscribed();
      continue;
    }

    if (maxEntries > 0 && emitted >= maxEntries) {
      entry.close();
      nextCursor = idx;
      hasMore = true;
      break;
    }

    scratchDirEntry_.kind = entry.isDirectory() ? usbserial::EntryKind::Directory : usbserial::EntryKind::File;
    scratchDirEntry_.size = entry.isDirectory() ? 0 : entry.fileSize64();
    scratchDirEntry_.mtime = entry.modificationTime();
    scratchDirEntry_.name[0] = '\0';
    entry.getName(scratchDirEntry_.name, sizeof(scratchDirEntry_.name));
    entry.close();

    if (scratchDirEntry_.name[0] == '\0') {
      ++idx;
      continue;
    }

    if (!emit(scratchDirEntry_, ctx)) {
      nextCursor = idx;
      hasMore = true;
      break;
    }
    ++emitted;
    ++idx;
    if ((emitted & 0x0Fu) == 0u) {
      resetTaskWatchdogIfSubscribed();
    }
  }

  dir.close();
  return true;
}

bool UsbSerialTransferActivity::HalUsbStorage::mkdirs(const char* path) {
  if (!path || path[0] == '\0') return false;
  if (std::strcmp(path, "/") == 0) return true;
  if (Storage.exists(path)) {
    HalFile f = Storage.open(path, O_RDONLY);
    const bool isDir = f && f.isDirectory();
    if (f) f.close();
    return isDir;
  }
  return Storage.mkdir(path, true);
}

bool UsbSerialTransferActivity::HalUsbStorage::removeFile(const char* path) { return Storage.remove(path); }

bool UsbSerialTransferActivity::HalUsbStorage::removeDir(const char* path, const bool recursive) {
  if (!path || path[0] == '\0' || std::strcmp(path, "/") == 0) return false;
  if (!recursive) {
    return Storage.rmdir(path);
  }

  // Iterative post-order traversal avoids deep C3 loopTask stack recursion
  // (~400 B/level in SDCardManager::removeDir) and feeds TWDT periodically.
  struct Frame {
    std::string dirPath;
    bool expanded = false;
  };
  constexpr size_t MAX_STACK_DIRS = 128;
  std::vector<Frame> stack;
  stack.reserve(16);
  stack.push_back(Frame{std::string(path), false});

  uint32_t ops = 0;
  char nameBuf[128];

  while (!stack.empty()) {
    Frame cur = std::move(stack.back());
    stack.pop_back();

    if (cur.expanded) {
      if (!Storage.rmdir(cur.dirPath.c_str())) {
        return false;
      }
      if ((++ops & 0x07u) == 0u) {
        resetTaskWatchdogIfSubscribed();
        yield();
      }
      continue;
    }

    HalFile dir = Storage.open(cur.dirPath.c_str(), O_RDONLY);
    if (!dir || !dir.isDirectory()) {
      if (dir) dir.close();
      return false;
    }

    // Re-push this directory to be rmdir()'d after its children are removed.
    const std::string parentPath = cur.dirPath;
    stack.push_back(Frame{parentPath, true});

    // Collect immediate child directories while deleting immediate files.
    // Re-open or close entries promptly to keep open SdFat handles minimal.
    dir.rewindDirectory();
    std::vector<std::string> childFiles;
    std::vector<std::string> childDirs;
    while (true) {
      HalFile entry = dir.openNextFile();
      if (!entry) break;
      const bool isDir = entry.isDirectory();
      nameBuf[0] = '\0';
      const size_t nlen = entry.getName(nameBuf, sizeof(nameBuf));
      entry.close();
      if (nlen == 0 || nameBuf[0] == '\0') {
        dir.close();
        return false;
      }
      std::string childPath = parentPath;
      if (childPath.back() != '/') childPath.push_back('/');
      childPath.append(nameBuf);
      if (isDir) {
        if (stack.size() + childDirs.size() >= MAX_STACK_DIRS) {
          dir.close();
          return false;
        }
        childDirs.push_back(std::move(childPath));
      } else {
        childFiles.push_back(std::move(childPath));
      }
      if ((++ops & 0x0Fu) == 0u) {
        resetTaskWatchdogIfSubscribed();
      }
    }
    dir.close();

    for (const auto& filePath : childFiles) {
      if (!Storage.remove(filePath.c_str())) {
        return false;
      }
      if ((++ops & 0x07u) == 0u) {
        resetTaskWatchdogIfSubscribed();
        yield();
      }
    }
    for (auto& subDir : childDirs) {
      stack.push_back(Frame{std::move(subDir), false});
    }
  }
  return true;
}

bool UsbSerialTransferActivity::HalUsbStorage::renamePath(const char* oldPath, const char* newPath) {
  return Storage.rename(oldPath, newPath);
}

bool UsbSerialTransferActivity::HalUsbStorage::openRead(const char* path, uint64_t& outSize) {
  closeRead();
  readFile_ = Storage.open(path, O_RDONLY);
  if (!readFile_ || readFile_.isDirectory()) {
    if (readFile_) readFile_.close();
    return false;
  }
  outSize = readFile_.fileSize64();
  return true;
}

int UsbSerialTransferActivity::HalUsbStorage::readAt(const uint64_t offset, uint8_t* buf, const size_t len) {
  if (!readFile_) return -1;
  if (readFile_.position() != offset) {
    if (!readFile_.seek64(offset)) return -1;
  }
  return readFile_.read(buf, len);
}

void UsbSerialTransferActivity::HalUsbStorage::closeRead() {
  if (readFile_) {
    readFile_.close();
  }
}

bool UsbSerialTransferActivity::HalUsbStorage::openWriteTemp(const char* tmpPath) {
  if (writeFile_) writeFile_.close();
  if (Storage.exists(tmpPath)) {
    Storage.remove(tmpPath);
  }
  writeFile_ = Storage.open(tmpPath, O_RDWR | O_CREAT | O_TRUNC);
  return static_cast<bool>(writeFile_);
}

size_t UsbSerialTransferActivity::HalUsbStorage::writeTemp(const uint8_t* data, const size_t len) {
  if (!writeFile_) return 0;
  return writeFile_.write(data, len);
}

bool UsbSerialTransferActivity::HalUsbStorage::flushAndCloseTemp() {
  if (!writeFile_) return false;
  writeFile_.flush();
  return writeFile_.close();
}

void UsbSerialTransferActivity::HalUsbStorage::abortTemp(const char* tmpPath) {
  if (writeFile_) {
    writeFile_.close();
  }
  if (tmpPath && tmpPath[0] != '\0' && Storage.exists(tmpPath)) {
    Storage.remove(tmpPath);
  }
}

bool UsbSerialTransferActivity::HalUsbStorage::replaceFile(const char* tmpPath, const char* dstPath) {
  return Storage.replaceFile(tmpPath, dstPath);
}

void UsbSerialTransferActivity::HalUsbStorage::onPathModified(const char* path, const bool isDirectoryOp) {
  if (!path) return;
  if (isDirectoryOp || library::isLibraryBookFile(path)) {
    libraryDirty = true;
  }
  if (startsWith(path, "/.crosspoint/") || startsWith(path, "/.crossink/")) {
    configDirty = true;
  }
  if (startsWith(path, "/fonts/") || startsWith(path, "/.crosspoint/fonts/")) {
    fontsDirty = true;
  }
}

// --- UsbSerialTransferActivity ---

bool UsbSerialTransferActivity::writeWireCallback(const uint8_t* data, const size_t len, void*) {
  return HalSerial::writeAll(data, len, SERIAL_TX_DEADLINE_MS);
}

void UsbSerialTransferActivity::onEnter() {
  Activity::onEnter();

  enteredAtMs_ = millis();
  lastPacketMs_ = 0;
  uiDirty_ = false;
  exitRequested_ = false;
  fontsReleased_ = false;
  storage_.libraryDirty = false;
  storage_.configDirty = false;
  storage_.fontsDirty = false;

  {
    RenderLock lock;
    // Release any open SD font handles/caches before allowing external SD mutations
    // and before allocating the ~9.7 KB UsbSerialSession on ESP32-C3 internal RAM.
    sdFontSystem.releaseForStorage(renderer);
    fontsReleased_ = true;
    resetUi();
    app.setScreen(&UsbSerialTransferActivity::transferScreen, this);
    ui_ = {};
    ui_.state = UiState::Waiting;
    lastPublishedState_ = UiState::Waiting;
    lastPublishedFiles_ = 0;
    lastPublishedKb_ = 0;
  }

  LOG_INF("USB", "Entering USB-Serial SD transfer mode");
  // Paint the initial Waiting screen BEFORE claiming serial so EpdBus wait logs
  // finish cleanly before binary framing starts.
  requestUpdateAndWait();

  uint16_t negotiatedMaxChunk = usbserial::MAX_CHUNK_BYTES;
  HalSerial::claimForBinaryTransfer(negotiatedMaxChunk);

  usbserial::DeviceInfo info{};
  info.model = currentDeviceModel();
  info.firmware = currentFirmwareVersion();

  session_ = makeUniqueNoThrow<usbserial::UsbSerialSession>(storage_, info, &writeWireCallback, this,
                                                            negotiatedMaxChunk);
  if (!session_) {
    HalSerial::releaseFromBinaryTransfer();
    LOG_ERR("USB", "OOM allocating UsbSerialSession (%u bytes)",
            static_cast<unsigned>(sizeof(usbserial::UsbSerialSession)));
    {
      RenderLock lock;
      ui_.state = UiState::Error;
      lastPublishedState_ = UiState::Error;
    }
    requestUpdate();
    return;
  }
}

void UsbSerialTransferActivity::onExit() {
  if (session_) {
    session_->reset();
    session_.reset();
  }
  HalSerial::releaseFromBinaryTransfer();

  if (storage_.libraryDirty) {
    library::markLibraryIndexDirty();
  }
  if (storage_.configDirty) {
    // ActivityManager::exitActivity() holds RenderLock during onExit().
    reloadPersistedStores(/*reloadAppState=*/true);
    apps::AppRegistry::instance().reloadAll();
  }
  if (fontsReleased_) {
    if (storage_.fontsDirty || storage_.configDirty) {
      sdFontSystem.markRegistryDirty();
    }
    sdFontSystem.ensureLoaded(renderer);
    fontsReleased_ = false;
  }

  LOG_INF("USB", "Exited USB-Serial SD transfer mode");
  Activity::onExit();
}

bool UsbSerialTransferActivity::preventAutoSleep() {
  if (!session_) return false;
  if (session_->isWriteActive()) return true;
  const unsigned long now = millis();
  if (lastPacketMs_ != 0) {
    return (now - lastPacketMs_) < HOST_WAIT_TIMEOUT_MS;
  }
  return (now - enteredAtMs_) < HOST_WAIT_TIMEOUT_MS;
}

bool UsbSerialTransferActivity::skipLoopDelay() {
  if (!session_) return false;
  if (session_->isWriteActive()) return true;
  return lastPacketMs_ != 0 && (millis() - lastPacketMs_) < ACTIVE_BOOST_WINDOW_MS;
}

void UsbSerialTransferActivity::exitToHome() {
  if (exitRequested_) return;
  exitRequested_ = true;
  activityManager.goHome(HomeMenuItem::FILE_TRANSFER);
}

void UsbSerialTransferActivity::publishUiSnapshotAndWait() {
  if (!session_) return;
  const auto& st = session_->stats();
  const UiState nextState = st.writeInProgress ? UiState::Transferring
                            : st.hostConnected ? UiState::Connected
                                               : UiState::Waiting;
  const uint32_t kb = static_cast<uint32_t>((st.totalBytesWritten + 512ull) / 1024ull);

  {
    RenderLock lock;
    ui_.state = nextState;
    ui_.filesWritten = st.filesWritten;
    ui_.totalKbWritten = kb;
    std::memcpy(ui_.currentFileName, st.currentFileName, sizeof(ui_.currentFileName));
  }

  lastPublishedState_ = nextState;
  lastPublishedFiles_ = st.filesWritten;
  lastPublishedKb_ = kb;
  uiDirty_ = false;

  // Synchronous repaint while the bus is settled guarantees EpdBus::waitBusy()
  // never runs concurrently with writeWireCallback() and splices ASCII into a
  // binary reply; any request arriving during repaint buffers in the 4.6 KB RX queue.
  requestUpdateAndWait();
}

void UsbSerialTransferActivity::loop() {
  if (exitRequested_) return;

  if (mappedInput.wasReleased(MappedInputManager::Button::Back) || mappedInput.wasHomeGesture()) {
    exitToHome();
    return;
  }

  if (!session_) return;

  // Pump incoming USB-CDC/UART bytes in a bounded burst so physical Back stays
  // responsive while keeping sustained USB-to-SD throughput unthrottled.
  constexpr int MAX_BYTES_PER_TICK = 8192;
  constexpr int MAX_FRAMES_PER_TICK = 4;
  int bytesRead = 0;
  int framesHandled = 0;

  while (bytesRead < MAX_BYTES_PER_TICK && framesHandled < MAX_FRAMES_PER_TICK) {
    uint8_t chunk[128];
    const size_t got = HalSerial::readAvailable(chunk, sizeof(chunk));
    if (got == 0) break;
    bytesRead += static_cast<int>(got);

    for (size_t i = 0; i < got; ++i) {
      if (session_->feedByte(chunk[i])) {
        lastPacketMs_ = millis();
        ++framesHandled;
        uiDirty_ = true;
        resetTaskWatchdogIfSubscribed();
      }
    }
  }

  const unsigned long now = millis();

  // If the cable was pulled or the host stalled mid-write, discard the partial .tmp cleanly.
  if (session_->isWriteActive() && lastPacketMs_ != 0 && (now - lastPacketMs_) >= STALE_WRITE_TIMEOUT_MS) {
    session_->abortWrite();
    uiDirty_ = true;
  }

  // If the host unplugged without sending BYE, return the screen to Waiting after idle timeout.
  if (!session_->isWriteActive() && session_->stats().hostConnected && lastPacketMs_ != 0 &&
      (now - lastPacketMs_) >= IDLE_DISCONNECT_UI_MS) {
    session_->markDisconnected();
    uiDirty_ = true;
  }

  // Only repaint once no write is active and the bus has settled so e-ink SPI/EpdBus
  // never races active USB streaming or TX frames.
  if (uiDirty_ && !session_->isWriteActive() && (lastPacketMs_ == 0 || (now - lastPacketMs_) >= UI_IDLE_SETTLE_MS)) {
    const auto& st = session_->stats();
    const UiState nextState = st.hostConnected ? UiState::Connected : UiState::Waiting;
    const uint32_t kb = static_cast<uint32_t>((st.totalBytesWritten + 512ull) / 1024ull);
    if (nextState != lastPublishedState_ || st.filesWritten != lastPublishedFiles_ || kb != lastPublishedKb_) {
      publishUiSnapshotAndWait();
    } else {
      uiDirty_ = false;
    }
  }
}

void UsbSerialTransferActivity::render(RenderLock&&) {
  renderer.clearScreen();

  const auto& metrics = UITheme::getInstance().getMetrics();
  const int pageWidth = renderer.getScreenWidth();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, tr(STR_USB_TRANSFER));

  renderUi();

  const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer();
}

void UsbSerialTransferActivity::transferScreen(UiScreen& screen, void* user) {
  static_cast<UsbSerialTransferActivity*>(user)->buildTransferScreen(screen);
}

void UsbSerialTransferActivity::buildTransferScreen(UiScreen& screen) const {
  const char* message = nullptr;
  const char* detail = nullptr;
  const char* link = nullptr;
  const char* disclaimer = nullptr;
  char statsLine[96] = {};

  auto formatStats = [&]() {
    const char* fmt =
        (ui_.filesWritten == 1u) ? tr(STR_USB_TRANSFER_STATS_ONE_FORMAT) : tr(STR_USB_TRANSFER_STATS_FORMAT);
    std::snprintf(statsLine, sizeof(statsLine), fmt, static_cast<unsigned>(ui_.filesWritten),
                  static_cast<unsigned long>(ui_.totalKbWritten));
  };

  switch (ui_.state) {
    case UiState::Waiting:
      message = tr(STR_USB_TRANSFER_WAITING);
      detail = tr(STR_USB_TRANSFER_HINT);
      link = WEB_STUDIO_URL;
      disclaimer = tr(STR_USB_TRANSFER_DISCLAIMER);
      if (ui_.filesWritten > 0 || ui_.totalKbWritten > 0) {
        formatStats();
      }
      break;
    case UiState::Connected:
      message = tr(STR_USB_TRANSFER_CONNECTED);
      detail = tr(STR_USB_TRANSFER_READY_HINT);
      if (ui_.filesWritten > 0 || ui_.totalKbWritten > 0) {
        formatStats();
      }
      break;
    case UiState::Transferring:
      message = tr(STR_USB_TRANSFER_ACTIVE);
      detail = (ui_.currentFileName[0] != '\0') ? ui_.currentFileName : tr(STR_USB_TRANSFER_READY_HINT);
      formatStats();
      break;
    case UiState::Error:
      message = tr(STR_USB_TRANSFER_ERROR);
      break;
  }

  const char* secondaryDetail = (statsLine[0] != '\0') ? statsLine : nullptr;

  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{
      static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), static_cast<int16_t>(metrics.contentSidePadding),
      static_cast<int16_t>(metrics.buttonHintsHeight), static_cast<int16_t>(metrics.contentSidePadding)});

  auto messageStyle = screen.theme().smallText;
  messageStyle.align = fui::TextAlign::Center;
  messageStyle.bold = true;
  messageStyle.maxLines = 2;
  auto detailStyle = screen.theme().smallText;
  detailStyle.align = fui::TextAlign::Center;
  detailStyle.maxLines = 3;
  auto linkStyle = detailStyle;
  linkStyle.bold = true;
  linkStyle.maxLines = 2;
  auto disclaimerStyle = detailStyle;
  disclaimerStyle.maxLines = 7;

  const fui::Rect body = screen.body();
  const int16_t messageHeight = fui::measureWrappedText(screen.target(), message, messageStyle, body.width).height;
  const int16_t detailHeight =
      detail ? fui::measureWrappedText(screen.target(), detail, detailStyle, body.width).height : 0;
  const int16_t linkHeight = link ? fui::measureWrappedText(screen.target(), link, linkStyle, body.width).height : 0;
  const int16_t secondaryHeight =
      secondaryDetail ? fui::measureWrappedText(screen.target(), secondaryDetail, detailStyle, body.width).height : 0;
  const int16_t disclaimerHeight =
      disclaimer ? fui::measureWrappedText(screen.target(), disclaimer, disclaimerStyle, body.width).height : 0;
  const int16_t gap = detail ? screen.theme().spaceMd : 0;
  const int16_t linkGap = link ? screen.theme().spaceSm : 0;
  const int16_t secondaryGap = secondaryDetail ? screen.theme().spaceMd : 0;
  const int16_t disclaimerGap = disclaimer ? screen.theme().spaceLg : 0;
  const int16_t totalHeight = static_cast<int16_t>(messageHeight + gap + detailHeight + linkGap + linkHeight +
                                                   secondaryGap + secondaryHeight + disclaimerGap + disclaimerHeight);
  if (body.height > totalHeight) screen.spacer(static_cast<int16_t>((body.height - totalHeight) / 2));

  screen.target().text(screen.takeTop(messageHeight, gap), message, messageStyle);
  if (detail) {
    screen.target().text(screen.takeTop(detailHeight, link ? linkGap : secondaryGap), detail, detailStyle);
  }
  if (link) {
    screen.target().text(screen.takeTop(linkHeight, secondaryDetail ? secondaryGap : disclaimerGap), link, linkStyle);
  }
  if (secondaryDetail) {
    screen.target().text(screen.takeTop(secondaryHeight, disclaimerGap), secondaryDetail, detailStyle);
  }
  if (disclaimer) {
    screen.target().text(screen.takeTop(disclaimerHeight), disclaimer, disclaimerStyle);
  }
}

#endif  // FREEINK_CAP_USB_SERIAL_TRANSFER
