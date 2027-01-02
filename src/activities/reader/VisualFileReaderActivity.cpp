#include "VisualFileReaderActivity.h"

#include <Bitmap.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <ZipFile.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string_view>

#include "CrossPointSettings.h"
#include "ReaderUtils.h"
#include "activities/RenderLock.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/BoundedFileList.h"
#include "util/CompactSort.h"
#include "util/FileBrowserSafety.h"
#include "util/MangaXtcBuilder.h"
#include "util/TaskWatchdog.h"

namespace {

constexpr const char* kTmpDir = "/.crosspoint/tmp";
constexpr const char* kTmpImgPath = "/.crosspoint/tmp/fr_page.img";
constexpr const char* kTmpBmpPath = "/.crosspoint/tmp/fr_page.bmp";
constexpr const char* kProgressDir = "/.crosspoint/filereader";

constexpr size_t kMaxCbzPages = 1024;
constexpr size_t kMaxCbzEntryBytes = 48 * 1024;

constexpr uint32_t kProgressMagic = 0x56465231u;  // "VFR1"
constexpr uint8_t kProgressVersion = 1;
constexpr uint8_t kFlagRtl = 1u << 0;
constexpr uint8_t kFlagHudVisible = 1u << 1;
constexpr size_t kProgressBytes = 12;

uint16_t readLe16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t readLe32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

int32_t readLe32Signed(const uint8_t* p) { return static_cast<int32_t>(readLe32(p)); }

void writeLe32(uint8_t* p, const uint32_t v) {
  p[0] = static_cast<uint8_t>(v & 0xFFu);
  p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
  p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
  p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

bool isSupportedImageName(std::string_view name) {
  return FsHelpers::hasJpgExtension(name) || FsHelpers::hasPngExtension(name) || FsHelpers::hasWebpExtension(name) ||
         FsHelpers::hasBmpExtension(name);
}

bool isMacOsOrHiddenArchiveEntry(std::string_view entry) {
  if (entry.empty() || entry.back() == '/') return true;
  if (entry.size() >= 9 && entry.compare(0, 9, "__MACOSX/") == 0) return true;
  if (entry.find("/__MACOSX/") != std::string_view::npos) return true;

  const size_t slash = entry.find_last_of('/');
  const std::string_view base = (slash != std::string_view::npos) ? entry.substr(slash + 1) : entry;
  if (base.empty() || base[0] == '.') return true;
  return false;
}

bool isMangaFolderPath(std::string_view path) {
  // Case-insensitive check for "/manga/" segment anywhere in the path.
  constexpr std::string_view needle = "/manga/";
  if (path.size() < needle.size()) return false;
  for (size_t i = 0; i + needle.size() <= path.size(); ++i) {
    bool match = true;
    for (size_t j = 0; j < needle.size(); ++j) {
      if (std::tolower(static_cast<unsigned char>(path[i + j])) != needle[j]) {
        match = false;
        break;
      }
    }
    if (match) return true;
  }
  return false;
}

bool fileStartsWithBmpMagic(const std::string& path) {
  HalFile f;
  if (!Storage.openFileForRead("VFR", path, f)) return false;
  uint8_t sig[2] = {};
  const int n = f.read(sig, 2);
  f.close();
  return n == 2 && sig[0] == 'B' && sig[1] == 'M';
}

bool readFileExact(const std::string& path, uint8_t* dst, const size_t len) {
  if (!Storage.exists(path.c_str())) return false;
  HalFile f;
  if (!Storage.openFileForRead("VFR", path, f)) return false;
  const size_t sz = f.fileSize();
  const int n = (sz == len) ? f.read(dst, len) : -1;
  f.close();
  return n == static_cast<int>(len);
}

bool decodeProgressBlob(const uint8_t* buf, uint32_t& outPage, bool& outRtl, bool& outHud) {
  if (readLe32(buf) != kProgressMagic) return false;
  if (buf[9] != kProgressVersion) return false;
  outPage = readLe32(buf + 4);
  outRtl = (buf[8] & kFlagRtl) != 0;
  outHud = (buf[8] & kFlagHudVisible) != 0;
  return true;
}

}  // namespace

uint32_t VisualFileReaderActivity::getPageCount() const {
  switch (mode) {
    case Mode::Cbz:
      return static_cast<uint32_t>(cbzEntries.size());
    case Mode::ImageFolder:
      return static_cast<uint32_t>(imageEntries.size());
    case Mode::ImagePdf:
      return static_cast<uint32_t>(pdfPages.size());
  }
  return 0;
}

const char* VisualFileReaderActivity::modeShortTag() const {
  switch (mode) {
    case Mode::Cbz:
      return "CBZ";
    case Mode::ImagePdf:
      return "PDF";
    case Mode::ImageFolder:
    default:
      return "IMG";
  }
}

void VisualFileReaderActivity::invalidatePageCache() {
  cachedPageIndex = UINT32_MAX;
  cachedHighRes = false;
  cachedSourceIsDirectBmp = false;
  cachedDirectBmpPath.clear();
}

void VisualFileReaderActivity::cleanupTempFiles() {
  if (Storage.exists(kTmpImgPath)) Storage.remove(kTmpImgPath);
  if (Storage.exists(kTmpBmpPath)) Storage.remove(kTmpBmpPath);
  invalidatePageCache();
}

std::string VisualFileReaderActivity::progressFilePath() const {
  const uint64_t hash = ZipFile::fnvHash64(bookPath.data(), bookPath.size());
  char buf[64];
  snprintf(buf, sizeof(buf), "%s/%016llx.bin", kProgressDir, static_cast<unsigned long long>(hash));
  return std::string(buf);
}

void VisualFileReaderActivity::loadProgress(const bool restorePage) {
  const std::string finalPath = progressFilePath();
  const std::string tmpPath = finalPath + ".tmp";
  const std::string bakPath = finalPath + ".bak";

  uint8_t buf[kProgressBytes] = {};
  uint32_t savedPage = 0;
  bool savedRtl = rtlMode;
  bool savedHud = hudVisible;
  bool loaded = false;

  if (readFileExact(finalPath, buf, sizeof(buf)) && decodeProgressBlob(buf, savedPage, savedRtl, savedHud)) {
    if (Storage.exists(bakPath.c_str())) Storage.remove(bakPath.c_str());
    loaded = true;
  } else if (readFileExact(tmpPath, buf, sizeof(buf)) && decodeProgressBlob(buf, savedPage, savedRtl, savedHud)) {
    if (Storage.exists(finalPath.c_str())) Storage.remove(finalPath.c_str());
    if (Storage.rename(tmpPath.c_str(), finalPath.c_str()) && Storage.exists(bakPath.c_str())) {
      Storage.remove(bakPath.c_str());
    }
    loaded = true;
  } else if (readFileExact(bakPath, buf, sizeof(buf)) && decodeProgressBlob(buf, savedPage, savedRtl, savedHud)) {
    if (Storage.exists(finalPath.c_str())) Storage.remove(finalPath.c_str());
    Storage.rename(bakPath.c_str(), finalPath.c_str());
    if (Storage.exists(tmpPath.c_str())) Storage.remove(tmpPath.c_str());
    loaded = true;
  }

  if (loaded) {
    rtlMode = savedRtl;
    hudVisible = savedHud;
    const uint32_t total = getPageCount();
    if (restorePage && total > 0) {
      currentPage = (savedPage < total) ? savedPage : (total - 1);
    }
    progressDebouncer.seedSaved(0, static_cast<int>(currentPage), static_cast<int>(total), millis());
    LOG_DBG("VFR", "Restored progress: page %lu/%lu rtl=%d hud=%d", static_cast<unsigned long>(currentPage + 1),
            static_cast<unsigned long>(total), rtlMode ? 1 : 0, hudVisible ? 1 : 0);
  } else {
    progressDebouncer.reset();
  }
}

bool VisualFileReaderActivity::saveProgress() {
  const uint32_t total = getPageCount();
  if (total == 0) return false;
  const uint32_t pageToSave = (currentPage >= total) ? (total - 1) : currentPage;

  Storage.ensureDirectoryExists("/.crosspoint");
  Storage.ensureDirectoryExists(kProgressDir);

  uint8_t data[kProgressBytes] = {};
  writeLe32(data, kProgressMagic);
  writeLe32(data + 4, pageToSave);
  data[8] = static_cast<uint8_t>((rtlMode ? kFlagRtl : 0u) | (hudVisible ? kFlagHudVisible : 0u));
  data[9] = kProgressVersion;

  const std::string finalPath = progressFilePath();
  const std::string tmpPath = finalPath + ".tmp";

  {
    HalFile f;
    if (!Storage.openFileForWrite("VFR", tmpPath, f)) {
      LOG_ERR("VFR", "Failed to open progress temp file: %s", tmpPath.c_str());
      return false;
    }
    const size_t written = f.write(data, sizeof(data));
    f.flush();
    const bool closed = f.close();
    if (written != sizeof(data) || !closed) {
      LOG_ERR("VFR", "Failed to write progress temp file: %s", tmpPath.c_str());
      Storage.remove(tmpPath.c_str());
      return false;
    }
  }

  if (!Storage.replaceFile(tmpPath.c_str(), finalPath.c_str())) {
    LOG_ERR("VFR", "Failed to replace progress file: %s", finalPath.c_str());
    if (Storage.exists(tmpPath.c_str())) Storage.remove(tmpPath.c_str());
    return false;
  }

  progressDebouncer.markSaved(0, static_cast<int>(pageToSave), static_cast<int>(total), millis());
  return true;
}

void VisualFileReaderActivity::flushProgress() {
  const uint32_t total = getPageCount();
  if (total == 0) return;
  const uint32_t pageToSave = (currentPage >= total) ? (total - 1) : currentPage;
  if (progressDebouncer.isDirty() ||
      (pageRendered.load(std::memory_order_acquire) &&
       progressDebouncer.needsFlush(0, static_cast<int>(pageToSave), static_cast<int>(total)))) {
    saveProgress();
  }
}

bool VisualFileReaderActivity::loadCbz() {
  cbzEntries.clear();
  ZipFile zip(bookPath);
  bounded_list::BoundedListCollector collector{kMaxCbzPages, kMaxCbzEntryBytes};

  const bool ok = zip.enumerateFilePaths([&](const std::string_view entry) {
    if (collector.truncated) return;
    if (isMacOsOrHiddenArchiveEntry(entry)) return;
    if (!isSupportedImageName(entry)) return;
    collector.tryPush(cbzEntries, std::string(entry));
  });

  if (!ok) {
    LOG_ERR("VFR", "Failed to read CBZ archive: %s", bookPath.c_str());
    loadErrorMessage = "Could not open CBZ archive.";
    return false;
  }
  if (cbzEntries.empty()) {
    LOG_ERR("VFR", "CBZ has no supported image entries: %s", bookPath.c_str());
    loadErrorMessage = "No readable image pages found in CBZ.";
    return false;
  }

  compact::sort(cbzEntries.begin(), cbzEntries.end(), FsHelpers::naturalLess);
  title = FsHelpers::getFileNameWithoutExtension(bookPath);
  rtlMode = reader_dispatch::defaultCbzRtl(SETTINGS.readerPreferences());
  currentPage = 0;
  loadProgress(/*restorePage=*/true);
  LOG_INF("VFR", "Loaded CBZ '%s' (%zu pages, rtl=%d)", title.c_str(), cbzEntries.size(), rtlMode ? 1 : 0);
  return true;
}

bool VisualFileReaderActivity::loadImageFolder() {
  imageEntries.clear();
  folderPath = FsHelpers::extractFolderPath(bookPath);
  const size_t lastSlash = bookPath.find_last_of('/');
  const std::string clickedName = (lastSlash != std::string::npos) ? bookPath.substr(lastSlash + 1) : bookPath;

  HalFile dir = Storage.open(folderPath.c_str());
  if (!dir || !dir.isDirectory()) {
    if (dir) dir.close();
    LOG_ERR("VFR", "Failed to open image folder: %s", folderPath.c_str());
    loadErrorMessage = "Could not open image folder.";
    return false;
  }

  auto nameBuf = makeUniqueNoThrow<char[]>(file_browser_safety::MAX_FAT_UTF8_NAME_BUF);
  if (!nameBuf) {
    dir.close();
    LOG_ERR("VFR", "OOM allocating filename buffer");
    loadErrorMessage = tr(STR_MEMORY_ERROR);
    return false;
  }

  bounded_list::BoundedListCollector collector{bounded_list::MAX_SIBLING_IMAGES, bounded_list::MAX_SIBLING_BYTES};
  for (auto entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
    if (!entry.isDirectory()) {
      nameBuf[0] = '\0';
      entry.getName(nameBuf.get(), file_browser_safety::MAX_FAT_UTF8_NAME_BUF);
      if (nameBuf[0] != '\0' && nameBuf[0] != '.' && file_browser_safety::isValidDirEntryName(nameBuf.get())) {
        const std::string_view sv(nameBuf.get());
        if (isSupportedImageName(sv)) {
          collector.tryPush(imageEntries, std::string(sv));
        }
      }
    }
    entry.close();
    if (collector.truncated) break;
  }
  dir.close();

  collector.ensureRequired(imageEntries, clickedName);
  if (imageEntries.empty()) {
    LOG_ERR("VFR", "No readable images in folder: %s", folderPath.c_str());
    loadErrorMessage = "No readable images found.";
    return false;
  }

  compact::sort(imageEntries.begin(), imageEntries.end(), FsHelpers::naturalLess);
  currentPage = 0;
  for (size_t i = 0; i < imageEntries.size(); ++i) {
    if (imageEntries[i] == clickedName) {
      currentPage = static_cast<uint32_t>(i);
      break;
    }
  }

  title = FsHelpers::getFileNameWithoutExtension(clickedName);
  rtlMode = isMangaFolderPath(bookPath);
  // Restore RTL/HUD preferences, keeping the user's clicked image as starting page.
  loadProgress(/*restorePage=*/false);
  LOG_INF("VFR", "Loaded image folder '%s' (%zu images, start=%lu)", folderPath.c_str(), imageEntries.size(),
          static_cast<unsigned long>(currentPage + 1));
  return true;
}

bool VisualFileReaderActivity::loadImagePdf() {
  pdfPages.clear();
  litepdf::PdfInspection inspection = litepdf::inspectPdf(bookPath);
  const bool canShowImages =
      (inspection.kind == litepdf::PdfKind::ImagePages ||
       (inspection.kind == litepdf::PdfKind::Text && !inspection.imagePages.empty())) &&
      !inspection.imagePages.empty();
  if (!canShowImages) {
    LOG_ERR("VFR", "PDF cannot open visually (kind=%u): %s", static_cast<unsigned>(inspection.kind),
            inspection.message.c_str());
    if (inspection.kind == litepdf::PdfKind::Text) {
      loadErrorMessage = "No embedded JPEG pages found. Switch PDF Reader to Auto or Text in Settings.";
    } else {
      loadErrorMessage = !inspection.message.empty() ? inspection.message : "Unsupported or encrypted PDF.";
    }
    return false;
  }

  pdfPages = std::move(inspection.imagePages);
  title = !inspection.title.empty() ? inspection.title : FsHelpers::getFileNameWithoutExtension(bookPath);
  rtlMode = isMangaFolderPath(bookPath);
  currentPage = 0;
  loadProgress(/*restorePage=*/true);
  LOG_INF("VFR", "Loaded image PDF '%s' (%zu pages, rtl=%d)", title.c_str(), pdfPages.size(), rtlMode ? 1 : 0);
  return true;
}

bool VisualFileReaderActivity::loadBook() {
  loadErrorMessage.clear();
  invalidatePageCache();
  zoomState.exitZoom();
  endReachedRtl = false;

  if (FsHelpers::hasCbzExtension(bookPath)) {
    mode = Mode::Cbz;
    return loadCbz();
  }
  if (FsHelpers::hasPdfExtension(bookPath)) {
    mode = Mode::ImagePdf;
    return loadImagePdf();
  }
  mode = Mode::ImageFolder;
  return loadImageFolder();
}

bool VisualFileReaderActivity::handleLoadFailure() {
  if (!loadErrorMessage.empty()) {
    showLoadFailureMessage(loadErrorMessage.c_str());
    return true;
  }
  return false;
}

void VisualFileReaderActivity::applyInitialOrientation() {
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
}

void VisualFileReaderActivity::openQuickMenu() {
  const char* zoomOpt = zoomState.zoomed ? "Exit 2x Zoom" : "2x Guided Zoom";
  const char* dirOpt = rtlMode ? "Direction: RTL -> LTR" : "Direction: LTR -> RTL";
  const char* hudOpt = hudVisible ? "HUD Pill: Hide" : "HUD Pill: Show";
  const char* cleanOpt = "Clean Refresh";
  const char* options[4] = {zoomOpt, dirOpt, hudOpt, cleanOpt};

  quickMenu.show(modeShortTag(), title.c_str(), options, 4, 0, [this](const int idx) {
    switch (idx) {
      case 0: {
        RenderLock lock(*this);
        if (zoomState.zoomed) {
          zoomState.exitZoom();
        } else {
          zoomState.enterZoom();
        }
        break;
      }
      case 1: {
        {
          RenderLock lock(*this);
          rtlMode = !rtlMode;
        }
        saveProgress();
        break;
      }
      case 2: {
        {
          RenderLock lock(*this);
          hudVisible = !hudVisible;
        }
        saveProgress();
        break;
      }
      case 3:
        handleForcedRefresh();
        return;
      default:
        break;
    }
    requestUpdate();
  });
  requestUpdate();
}

bool VisualFileReaderActivity::remoteShortcut(const bool readerMenu) {
  if (!readerMenu || isAtEndOfBook()) return false;
  if (quickMenu.isActive()) {
    quickMenu.dismiss();
    requestUpdate();
    return true;
  }
  openQuickMenu();
  return true;
}

bool VisualFileReaderActivity::handleFormatInput() {
  if (getPageCount() == 0) return false;

  if (quickMenu.isActive()) {
    quickMenu.handleInput(mappedInput, [this] { requestUpdate(); });
    return true;
  }

  // When zoomed in, Back cleanly returns to 1x full page instead of exiting the reader.
  if (zoomState.zoomed && mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    {
      RenderLock lock(*this);
      zoomState.exitZoom();
    }
    requestUpdate();
    return true;
  }

  // Long-press Confirm or center-tap opens the quick menu (Zoom / RTL-LTR / HUD / Clean Refresh).
  if (mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, ReaderUtils::SKIP_HOLD_MS) ||
      ReaderUtils::isTouchMenuGesture(renderer, mappedInput)) {
    openQuickMenu();
    return true;
  }

  // Short-press Confirm toggles 1-button 2x guided zoom.
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    {
      RenderLock lock(*this);
      if (zoomState.zoomed) {
        zoomState.exitZoom();
      } else {
        zoomState.enterZoom();
      }
    }
    requestUpdate();
    return true;
  }

  return false;
}

bool VisualFileReaderActivity::pageTurn(const bool isForward) {
  const uint32_t total = getPageCount();
  if (total == 0) return false;

  RenderLock lock(*this);
  const auto step = isForward ? zoomState.stepForward() : zoomState.stepBack();
  if (step == neko::GuidedZoomState::StepResult::RedrawSamePage) {
    return true;
  }
  if (step == neko::GuidedZoomState::StepResult::NextPage) {
    if (currentPage < total) {
      currentPage++;
      if (currentPage >= total) {
        endReachedRtl = rtlMode;
        zoomState.exitZoom();
      } else if (mode == Mode::ImageFolder) {
        title = FsHelpers::getFileNameWithoutExtension(imageEntries[currentPage]);
      }
      return true;
    }
    return false;
  }
  if (currentPage > 0) {
    currentPage--;
    if (mode == Mode::ImageFolder) {
      title = FsHelpers::getFileNameWithoutExtension(imageEntries[currentPage]);
    }
    return true;
  }
  zoomState.onPrevPageBlocked();
  return false;
}

bool VisualFileReaderActivity::skipPages(const int amount) {
  const uint32_t total = getPageCount();
  if (total == 0) return false;

  RenderLock lock(*this);
  zoomState.zone = 0;
  if (zoomState.zoomed) zoomState.zoomed = false;

  int next = static_cast<int>(currentPage) + amount;
  if (next < 0) next = 0;
  if (next > static_cast<int>(total)) next = static_cast<int>(total);
  if (next == static_cast<int>(currentPage)) return false;

  currentPage = static_cast<uint32_t>(next);
  if (currentPage >= total) {
    endReachedRtl = false;
    zoomState.exitZoom();
  } else if (mode == Mode::ImageFolder) {
    title = FsHelpers::getFileNameWithoutExtension(imageEntries[currentPage]);
  }
  return true;
}

bool VisualFileReaderActivity::isAtEndOfBook() const {
  const uint32_t total = getPageCount();
  return total > 0 && currentPage >= total;
}

bool VisualFileReaderActivity::onReturnFromEndOfBook() {
  RenderLock lock(*this);
  endReachedRtl = false;
  const uint32_t total = getPageCount();
  if (total > 0) {
    currentPage = total - 1;
    if (mode == Mode::ImageFolder) {
      title = FsHelpers::getFileNameWithoutExtension(imageEntries[currentPage]);
    }
    return true;
  }
  currentPage = 0;
  return false;
}

neko::ZoomViewport VisualFileReaderActivity::viewportForZone(const uint8_t zone, const uint16_t pageW,
                                                             const uint16_t pageH) const {
  if (rtlMode) {
    return neko::ZoomViewport::forZone(zone, pageW, pageH);
  }
  // LTR reading order: Left -> Center -> Right across Top -> Mid -> Bottom rows.
  neko::ZoomViewport vp{};
  const uint8_t z = zone % neko::ZoomViewport::kZoneCount;
  vp.col = static_cast<uint8_t>(z % neko::ZoomViewport::kColCount);
  vp.row = static_cast<uint8_t>(z / neko::ZoomViewport::kColCount);
  vp.srcW = static_cast<uint16_t>((pageW + 1) / 2);
  vp.srcH = static_cast<uint16_t>((pageH + 1) / 2);
  const uint16_t maxX = pageW > vp.srcW ? static_cast<uint16_t>(pageW - vp.srcW) : 0;
  const uint16_t maxY = pageH > vp.srcH ? static_cast<uint16_t>(pageH - vp.srcH) : 0;
  vp.srcX = (vp.col == 0) ? 0 : (vp.col == 1 ? static_cast<uint16_t>(maxX / 2) : maxX);
  vp.srcY = (vp.row == 0) ? 0 : (vp.row == 1 ? static_cast<uint16_t>(maxY / 2) : maxY);
  return vp;
}

const char* VisualFileReaderActivity::zoneShortLabel(const uint8_t zone) const {
  static constexpr const char* kRtlLabels[9] = {"TR", "TC", "TL", "MR", "MC", "ML", "BR", "BC", "BL"};
  static constexpr const char* kLtrLabels[9] = {"TL", "TC", "TR", "ML", "MC", "MR", "BL", "BC", "BR"};
  const uint8_t idx = zone % neko::ZoomViewport::kZoneCount;
  return rtlMode ? kRtlLabels[idx] : kLtrLabels[idx];
}

bool VisualFileReaderActivity::preparePageBitmap(const uint32_t pageIndex, const bool wantHighRes,
                                                 const uint16_t screenW, const uint16_t screenH,
                                                 std::string& outBmpPath) {
  if (cachedPageIndex == pageIndex && (cachedSourceIsDirectBmp || cachedHighRes == wantHighRes)) {
    const std::string& candidate = cachedSourceIsDirectBmp ? cachedDirectBmpPath : std::string(kTmpBmpPath);
    if (Storage.exists(candidate.c_str())) {
      outBmpPath = candidate;
      return true;
    }
    invalidatePageCache();
  }

  Storage.ensureDirectoryExists("/.crosspoint");
  Storage.ensureDirectoryExists(kTmpDir);

  std::string srcImagePath;
  bool removeSrcAfterConvert = false;

  // Loan the 48 KB framebuffer during ZIP inflate / PDF extract / image decode so
  // InflateStream and JPEG/PNG/WebP decoders have ample contiguous scratch on ESP32-C3.
  GfxRenderer::FrameBufferLoan fbLoan(renderer);

  if (mode == Mode::Cbz) {
    if (pageIndex >= cbzEntries.size()) return false;
    Storage.remove(kTmpImgPath);
    HalFile outFile;
    if (!Storage.openFileForWrite("VFR", kTmpImgPath, outFile)) {
      LOG_ERR("VFR", "Failed to create temp CBZ image: %s", kTmpImgPath);
      return false;
    }
    ZipFile zip(bookPath);
    resetTaskWatchdogIfSubscribed();
    const bool extracted = zip.readFileToStream(cbzEntries[pageIndex].c_str(), outFile, 1024);
    outFile.flush();
    outFile.close();
    if (!extracted) {
      LOG_ERR("VFR", "Failed to extract CBZ entry: %s", cbzEntries[pageIndex].c_str());
      Storage.remove(kTmpImgPath);
      return false;
    }
    srcImagePath = kTmpImgPath;
    removeSrcAfterConvert = true;
  } else if (mode == Mode::ImagePdf) {
    if (pageIndex >= pdfPages.size()) return false;
    Storage.remove(kTmpImgPath);
    resetTaskWatchdogIfSubscribed();
    if (!litepdf::extractImagePageToFile(bookPath, pdfPages[pageIndex], kTmpImgPath)) {
      LOG_ERR("VFR", "Failed to extract PDF page %lu", static_cast<unsigned long>(pageIndex + 1));
      Storage.remove(kTmpImgPath);
      return false;
    }
    srcImagePath = kTmpImgPath;
    removeSrcAfterConvert = true;
  } else {
    if (pageIndex >= imageEntries.size()) return false;
    srcImagePath = (folderPath == "/") ? ("/" + imageEntries[pageIndex]) : (folderPath + "/" + imageEntries[pageIndex]);
  }

  // Native BMP sources (standalone .bmp or .bmp entry inside CBZ) are drawn directly
  // via Bitmap without routing through JPEG/PNG/WebP converters.
  if (FsHelpers::hasBmpExtension(srcImagePath) || fileStartsWithBmpMagic(srcImagePath)) {
    cachedPageIndex = pageIndex;
    cachedHighRes = wantHighRes;
    cachedSourceIsDirectBmp = true;
    cachedDirectBmpPath = srcImagePath;
    outBmpPath = srcImagePath;
    return true;
  }

  const int targetW = wantHighRes ? static_cast<int>(screenW) * 2 : static_cast<int>(screenW);
  const int targetH = wantHighRes ? static_cast<int>(screenH) * 2 : static_cast<int>(screenH);

  resetTaskWatchdogIfSubscribed();
  const bool converted = neko::convertImageTo1BitBmp(srcImagePath, kTmpBmpPath, targetW, targetH);
  if (removeSrcAfterConvert) {
    Storage.remove(kTmpImgPath);
  }
  if (!converted) {
    LOG_ERR("VFR", "Failed to convert page %lu to 1-bit BMP", static_cast<unsigned long>(pageIndex + 1));
    invalidatePageCache();
    return false;
  }

  cachedPageIndex = pageIndex;
  cachedHighRes = wantHighRes;
  cachedSourceIsDirectBmp = false;
  cachedDirectBmpPath.clear();
  outBmpPath = kTmpBmpPath;
  return true;
}

bool VisualFileReaderActivity::drawBmp1x(const std::string& bmpPath, const uint16_t screenW, const uint16_t screenH) {
  HalFile file;
  if (!Storage.openFileForRead("VFR", bmpPath, file)) {
    LOG_ERR("VFR", "Failed to open BMP for 1x draw: %s", bmpPath.c_str());
    return false;
  }

  Bitmap bitmap(file, true);
  if (bitmap.parseHeaders() != BmpReaderError::Ok) {
    LOG_ERR("VFR", "Invalid BMP header: %s", bmpPath.c_str());
    file.close();
    return false;
  }

  const int bmpW = bitmap.getWidth();
  const int bmpH = bitmap.getHeight();
  int fitW = bmpW;
  int fitH = bmpH;
  if (bmpW > screenW || bmpH > screenH) {
    const uint32_t scaleW = static_cast<uint32_t>(screenW) * static_cast<uint32_t>(bmpH);
    const uint32_t scaleH = static_cast<uint32_t>(screenH) * static_cast<uint32_t>(bmpW);
    if (scaleW <= scaleH) {
      fitW = screenW;
      fitH = std::max(1, static_cast<int>((static_cast<uint32_t>(bmpH) * screenW) / static_cast<uint32_t>(bmpW)));
    } else {
      fitH = screenH;
      fitW = std::max(1, static_cast<int>((static_cast<uint32_t>(bmpW) * screenH) / static_cast<uint32_t>(bmpH)));
    }
  }
  const int x = std::max(0, (static_cast<int>(screenW) - fitW) / 2);
  const int y = std::max(0, (static_cast<int>(screenH) - fitH) / 2);

  renderer.clearScreen();
  const bool ok = renderer.drawBitmap(bitmap, x, y, screenW, screenH);
  file.close();
  return ok;
}

bool VisualFileReaderActivity::drawBmpZoomed(const std::string& bmpPath, const uint8_t activeZone,
                                             const uint16_t screenW, const uint16_t screenH) {
  HalFile file;
  if (!Storage.openFileForRead("VFR", bmpPath, file)) {
    LOG_ERR("VFR", "Failed to open BMP for zoomed draw: %s", bmpPath.c_str());
    return false;
  }

  uint8_t hdr[54] = {};
  if (file.read(hdr, sizeof(hdr)) != static_cast<int>(sizeof(hdr)) || hdr[0] != 'B' || hdr[1] != 'M') {
    file.close();
    return false;
  }

  const uint32_t pixelOffset = readLe32(hdr + 10);
  const uint32_t dibSize = readLe32(hdr + 14);
  const int32_t bmpW = readLe32Signed(hdr + 18);
  const int32_t bmpHSigned = readLe32Signed(hdr + 22);
  const uint16_t bpp = readLe16(hdr + 28);
  const bool topDown = bmpHSigned < 0;
  const int32_t bmpH = topDown ? -bmpHSigned : bmpHSigned;

  if (bmpW <= 0 || bmpH <= 0 || bmpW > 4096 || bmpH > 4096) {
    file.close();
    return false;
  }

  const auto vp = viewportForZone(activeZone, static_cast<uint16_t>(bmpW), static_cast<uint16_t>(bmpH));
  if (vp.srcW == 0 || vp.srcH == 0) {
    file.close();
    return false;
  }

  // Fit the zoomed viewport into the display while preserving aspect ratio.
  int fitW = screenW;
  int fitH = screenH;
  const uint32_t scaleW = static_cast<uint32_t>(screenW) * vp.srcH;
  const uint32_t scaleH = static_cast<uint32_t>(screenH) * vp.srcW;
  if (scaleW <= scaleH) {
    fitW = screenW;
    fitH = std::max(1, static_cast<int>((static_cast<uint32_t>(vp.srcH) * screenW) / vp.srcW));
  } else {
    fitH = screenH;
    fitW = std::max(1, static_cast<int>((static_cast<uint32_t>(vp.srcW) * screenH) / vp.srcH));
  }
  const int padX = std::max(0, (static_cast<int>(screenW) - fitW) / 2);
  const int padY = std::max(0, (static_cast<int>(screenH) - fitH) / 2);

  renderer.clearScreen();

  // Fast row-streaming path for 1-bit BMPs (all CBZ / PDF / JPEG / PNG / WebP pages).
  if (bpp == 1) {
    bool zeroIsBlack = true;
    if (pixelOffset >= 14 + dibSize + 8 && file.seek(14 + dibSize)) {
      uint8_t pal[8] = {};
      if (file.read(pal, sizeof(pal)) == static_cast<int>(sizeof(pal))) {
        const int lum0 = static_cast<int>(pal[0]) + pal[1] + pal[2];
        const int lum1 = static_cast<int>(pal[4]) + pal[5] + pal[6];
        zeroIsBlack = (lum0 <= lum1);
      }
    }

    const size_t bmpRowBytes = static_cast<size_t>(((bmpW + 31) / 32) * 4);
    auto rowBuf = makeUniqueNoThrow<uint8_t[]>(bmpRowBytes);
    if (!rowBuf) {
      LOG_ERR("VFR", "OOM allocating zoomed 1-bit row buffer (%zu B)", bmpRowBytes);
      file.close();
      return false;
    }

    int lastFileRow = -1;
    for (int dy = 0; dy < fitH; ++dy) {
      if ((dy & 63) == 0) resetTaskWatchdogIfSubscribed();
      const uint16_t sy =
          static_cast<uint16_t>(vp.srcY + (static_cast<uint32_t>(dy) * vp.srcH) / static_cast<uint32_t>(fitH));
      if (sy >= static_cast<uint16_t>(bmpH)) break;

      const int fileRow = topDown ? static_cast<int>(sy) : (static_cast<int>(bmpH) - 1 - static_cast<int>(sy));
      if (fileRow != lastFileRow) {
        const size_t rowPos = static_cast<size_t>(pixelOffset) + static_cast<size_t>(fileRow) * bmpRowBytes;
        if (!file.seek(rowPos) || file.read(rowBuf.get(), bmpRowBytes) != static_cast<int>(bmpRowBytes)) {
          break;
        }
        lastFileRow = fileRow;
      }

      const int outY = padY + dy;
      for (int dx = 0; dx < fitW; ++dx) {
        const uint16_t sx =
            static_cast<uint16_t>(vp.srcX + (static_cast<uint32_t>(dx) * vp.srcW) / static_cast<uint32_t>(fitW));
        if (sx >= static_cast<uint16_t>(bmpW)) break;
        const uint8_t bit = (rowBuf[sx >> 3] >> (7 - (sx & 7))) & 1u;
        const bool isBlack = zeroIsBlack ? (bit == 0) : (bit != 0);
        if (isBlack) {
          renderer.drawPixel(padX + dx, outY, true);
        }
      }
    }

    file.close();
    return true;
  }

  // Fallback for multi-bit native .bmp files (8/24/32-bit): stream luminance via Bitmap::readRowGray.
  file.seek(0);
  Bitmap bitmap(file, false);
  if (bitmap.parseHeaders() != BmpReaderError::Ok) {
    file.close();
    return false;
  }
  auto grayRow = makeUniqueNoThrow<uint8_t[]>(static_cast<size_t>(bitmap.getWidth()));
  auto rawRow = makeUniqueNoThrow<uint8_t[]>(static_cast<size_t>(bitmap.getRowBytes()));
  if (!grayRow || !rawRow) {
    LOG_ERR("VFR", "OOM allocating zoomed multi-bit BMP row buffers");
    file.close();
    return false;
  }

  int lastSy = -1;
  for (int dy = 0; dy < fitH; ++dy) {
    if ((dy & 63) == 0) resetTaskWatchdogIfSubscribed();
    const int sy = static_cast<int>(vp.srcY + (static_cast<uint32_t>(dy) * vp.srcH) / static_cast<uint32_t>(fitH));
    if (sy >= bitmap.getHeight()) break;
    if (sy != lastSy) {
      if (bitmap.readRowGray(sy, grayRow.get(), rawRow.get()) != BmpReaderError::Ok) break;
      lastSy = sy;
    }
    const int outY = padY + dy;
    for (int dx = 0; dx < fitW; ++dx) {
      const int sx = static_cast<int>(vp.srcX + (static_cast<uint32_t>(dx) * vp.srcW) / static_cast<uint32_t>(fitW));
      if (sx >= bitmap.getWidth()) break;
      if (grayRow[sx] < 160) {
        renderer.drawPixel(padX + dx, outY, true);
      }
    }
  }
  file.close();
  return true;
}

void VisualFileReaderActivity::drawZoomMinimap(const uint8_t activeZone, const uint16_t pageW,
                                               const uint16_t pageH) const {
  const auto vp = viewportForZone(activeZone, pageW, pageH);
  constexpr int boxW = 24;
  constexpr int boxH = 34;
  const int x0 = renderer.getScreenWidth() - boxW - 10;
  const int y0 = 10;
  renderer.fillRect(x0 - 2, y0 - 2, boxW + 4, boxH + 4, false);
  renderer.drawRect(x0, y0, boxW, boxH, true);

  const int subW = boxW / 2;
  const int subH = boxH / 2;
  const int sx = x0 + (vp.col == 0 ? 0 : (vp.col == 1 ? (boxW - subW) / 2 : (boxW - subW)));
  const int sy = y0 + (vp.row == 0 ? 0 : (vp.row == 1 ? (boxH - subH) / 2 : (boxH - subH)));
  renderer.fillRect(sx + 1, sy + 1, subW - 2, subH - 2, true);
}

void VisualFileReaderActivity::drawHudPill(const uint32_t pageIndex, const bool isZoomed,
                                           const uint8_t activeZone) const {
  const uint32_t total = getPageCount();
  char text[48];
  if (isZoomed) {
    snprintf(text, sizeof(text), "%lu / %lu · 2x %s", static_cast<unsigned long>(pageIndex + 1),
             static_cast<unsigned long>(total), zoneShortLabel(activeZone));
  } else {
    snprintf(text, sizeof(text), "%lu / %lu · %s · %s", static_cast<unsigned long>(pageIndex + 1),
             static_cast<unsigned long>(total), modeShortTag(), rtlMode ? "RTL" : "LTR");
  }

  const int textW = renderer.getTextWidth(SMALL_FONT_ID, text, EpdFontFamily::BOLD);
  const int textH = renderer.getLineHeight(SMALL_FONT_ID);
  const int pillW = textW + 20;
  const int pillH = textH + 8;

  int marginTop = 0, marginRight = 0, marginBottom = 0, marginLeft = 0;
  renderer.getOrientedViewableTRBL(&marginTop, &marginRight, &marginBottom, &marginLeft);
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();

  const int pillX = std::max(marginLeft + 4, (screenW - pillW) / 2);
  const int pillY = std::max(marginTop + 4, screenH - marginBottom - pillH - 10);

  renderer.fillRoundedRect(pillX - 2, pillY - 2, pillW + 4, pillH + 4, 9, Color::White);
  renderer.drawRoundedRect(pillX, pillY, pillW, pillH, 1, 8, true);
  renderer.drawText(SMALL_FONT_ID, pillX + 10, pillY + 4, text, true, EpdFontFamily::BOLD);
}

void VisualFileReaderActivity::drawOverlays(const uint32_t pageIndex, const bool isZoomed, const uint8_t activeZone,
                                            const uint16_t pageW, const uint16_t pageH) const {
  if (isZoomed) {
    drawZoomMinimap(activeZone, pageW, pageH);
  }
  if (hudVisible) {
    drawHudPill(pageIndex, isZoomed, activeZone);
  }
}

void VisualFileReaderActivity::renderBook() {
  if (getPageCount() == 0) return;

  if (quickMenu.isActive()) {
    quickMenu.processRender(renderer, mappedInput);
    return;
  }

  const ReaderUtils::ReaderRefreshScope readerRefresh(renderer);
  const uint32_t total = getPageCount();
  const uint32_t pageIndex = (currentPage < total) ? currentPage : (total - 1);
  const bool isZoomed = zoomState.zoomed;
  const uint8_t activeZone = zoomState.zone;
  const uint16_t screenW = static_cast<uint16_t>(renderer.getScreenWidth());
  const uint16_t screenH = static_cast<uint16_t>(renderer.getScreenHeight());

  std::string bmpPath;
  const bool prepared = preparePageBitmap(pageIndex, isZoomed, screenW, screenH, bmpPath);

  bool drawn = false;
  if (prepared) {
    drawn = isZoomed ? drawBmpZoomed(bmpPath, activeZone, screenW, screenH) : drawBmp1x(bmpPath, screenW, screenH);
  }

  if (!drawn) {
    renderer.clearScreen();
    renderer.drawCenteredText(UI_12_FONT_ID, screenH / 2 - 12, tr(STR_PAGE_LOAD_ERROR), true, EpdFontFamily::BOLD);
  }

  drawOverlays(pageIndex, isZoomed, activeZone, screenW, screenH);
  ReaderUtils::displayScrubWithRefreshCycle(renderer, pagesUntilFullRefresh);
  markPageRendered();

  if (progressDebouncer.shouldSave(0, static_cast<int>(pageIndex), static_cast<int>(total), millis())) {
    saveProgress();
  }
}

void VisualFileReaderActivity::onExit() {
  quickMenu.dismiss();
  flushProgress();
  cleanupTempFiles();

  cbzEntries.clear();
  cbzEntries.shrink_to_fit();
  imageEntries.clear();
  imageEntries.shrink_to_fit();
  pdfPages.clear();
  pdfPages.shrink_to_fit();

  ReaderActivity::onExit();
}

void VisualFileReaderActivity::prepareForSleep() {
  quickMenu.dismiss();
  flushProgress();
  ReaderActivity::prepareForSleep();
}

ScreenshotInfo VisualFileReaderActivity::getScreenshotInfo() const {
  ScreenshotInfo info;
  info.readerType = ScreenshotInfo::ReaderType::Xtc;
  snprintf(info.title, sizeof(info.title), "%s", title.c_str());

  const uint32_t total = getPageCount();
  info.totalPages = static_cast<int>(total);
  if (total > 0) {
    const uint32_t clamped = (currentPage >= total) ? (total - 1) : currentPage;
    info.currentPage = static_cast<int>(clamped) + 1;
    info.progressPercent = static_cast<int>((static_cast<uint64_t>(clamped + 1) * 100u) / total);
    info.endProgressPercent = info.progressPercent;
  } else {
    info.currentPage = 1;
  }
  return info;
}
