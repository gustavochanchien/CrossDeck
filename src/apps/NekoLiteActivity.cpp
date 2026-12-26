#include "NekoLiteActivity.h"

#include "util/CompactSort.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <BitmapHelpers.h>
#include <BlePageTurner.h>
#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <LibraryBuilder.h>
#include <Logging.h>
#include <Memory.h>
#include <PersistableStore.h>
#include <WiFi.h>
#include <Xtc.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "CrossPointSettings.h"
#include "util/EfficientUi.h"
#include "CrossPointState.h"
#include "SilentRestart.h"
#include "WifiCredentialStore.h"
#include "activities/home/HomeActivity.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/MangaLabelMode.h"
#include "util/MangaXtcBuilder.h"
#include "util/MangaZoom.h"
#include "util/TaskWatchdog.h"

namespace apps {

namespace {

constexpr const char* kNekoDir = "/.crossink/neko";
constexpr const char* kNekoTmpDir = "/.crossink/neko/tmp";
constexpr const char* kNekoTmpBmp = "/.crossink/neko/tmp/page.bmp";
constexpr const char* kNekoStreamImg = "/.crossink/neko/tmp/stream.img";
constexpr const char* kNekoStreamBmp = "/.crossink/neko/tmp/stream.bmp";
constexpr const char* kLibraryPath = "/.crossink/neko/library.json";
constexpr const char* kLibraryTmpPath = "/.crossink/neko/library.json.tmp";
constexpr const char* kLibraryBakPath = "/.crossink/neko/library.json.bak";
constexpr const char* kMangaRootDir = "/Manga";

constexpr int kOuterX = 28;
constexpr int kMangaPageSize = 8;
constexpr int kLatestBrowseBatch = 14;
constexpr int kChapterPageSize = 20;
constexpr size_t kMaxSavedSeries = 48;
constexpr size_t kMaxDownloadedSeriesScan = 128;
constexpr size_t kMaxSeriesChaptersScan = 512;
constexpr size_t kMaxLibraryBytes = 8192;
constexpr size_t kSeriesChunkSize = 4;
constexpr unsigned long kAtHomeMinIntervalMs = 1600;
constexpr unsigned long kWifiReconnectTimeoutMs = 15000;
constexpr unsigned long kLongPressLabelsMs = 600;

uint16_t readLE16(const uint8_t* p) { return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8); }
uint32_t readLE32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}
int32_t readLE32Signed(const uint8_t* p) { return static_cast<int32_t>(readLE32(p)); }

bool endsWithIgnoreCase(const std::string& s, const char* suffix) {
  const size_t slen = strlen(suffix);
  if (s.size() < slen) return false;
  const size_t off = s.size() - slen;
  for (size_t i = 0; i < slen; ++i) {
    char a = s[off + i];
    char b = suffix[i];
    if (a >= 'A' && a <= 'Z') a = static_cast<char>(a + 32);
    if (b >= 'A' && b <= 'Z') b = static_cast<char>(b + 32);
    if (a != b) return false;
  }
  return true;
}

std::string formatChapterRowLabel(const neko::MangaChapter& ch) {
  std::string out = ch.chapter.empty() ? "Oneshot" : ("Ch. " + ch.chapter);
  if (!ch.title.empty()) {
    out += " - " + ch.title;
  }
  return out;
}

}  // namespace

void NekoLiteActivity::onEnter() {
  Activity::onEnter();
  state = State::HOME;
  returnState = State::HOME;
  pendingAction = PendingAction::NONE;
  homeSelected = 0;
  streamPageReady = false;
  streamZoom.exitZoom();
  statusMetrics.clear();
  wifiUsed = isWifiConnected();
  restartingToReader = false;
  enteringSleep = false;
  cancelByPowerOrHome = false;

  loadSavedLibrary();
  readStore.load();
  scanDownloadedSeries();
  cleanupTempDir();
  requestUpdate();
}

void NekoLiteActivity::onExit() {
  cleanupTempDir();
  Activity::onExit();
  if (!enteringSleep && !restartingToReader && (wifiUsed || WiFi.getMode() != WIFI_MODE_NULL)) {
    WiFi.disconnect(false);
    WiFi.mode(WIFI_OFF);
    delay(30);
    silentRestart();
  }
}

bool NekoLiteActivity::isWifiConnected() {
  return WiFi.status() == WL_CONNECTED && WiFi.localIP() != IPAddress(0, 0, 0, 0);
}

void NekoLiteActivity::cleanupTempDir() const {
  if (Storage.exists(kNekoTmpDir)) {
    Storage.removeDir(kNekoTmpDir);
  }
}

void NekoLiteActivity::loadSavedLibrary() {
  savedLibrary.clear();
  std::string raw;
  if (!Storage.readFileToString("NEKO", kLibraryPath, kMaxLibraryBytes, raw)) {
    // Recover from .bak if a previous atomic swap was interrupted
    if (!Storage.readFileToString("NEKO", kLibraryBakPath, kMaxLibraryBytes, raw)) {
      return;
    }
  }

  JsonDocument doc;
  if (!PersistableStoreBase::parseJson(doc, raw.c_str(), raw.size())) return;
  JsonArrayConst arr = doc["series"].as<JsonArrayConst>();
  if (arr.isNull()) return;
  for (JsonObjectConst obj : arr) {
    if (savedLibrary.size() >= kMaxSavedSeries) break;
    const char* id = obj["id"].as<const char*>();
    const char* title = obj["title"].as<const char*>();
    if (!id || !title || !neko::isValidUuid(id) || title[0] == '\0') continue;
    savedLibrary.push_back(SavedSeries{id, title});
  }
}

void NekoLiteActivity::saveSavedLibrary() const {
  if (!Storage.ensureDirectoryExists(kNekoDir)) return;

  JsonDocument doc;
  JsonArray arr = doc["series"].to<JsonArray>();
  for (const auto& s : savedLibrary) {
    JsonObject obj = arr.add<JsonObject>();
    obj["id"] = s.id;
    obj["title"] = s.title;
  }

  std::string out;
  PersistableStoreBase::stringifyJson(doc, out);

  HalFile f;
  if (!Storage.openFileForWrite("NEKO", kLibraryTmpPath, f)) {
    LOG_ERR("NEKO", "Failed opening library temp file");
    return;
  }
  const size_t written = f.write(reinterpret_cast<const uint8_t*>(out.data()), out.size());
  f.flush();
  f.close();
  if (written != out.size()) {
    Storage.remove(kLibraryTmpPath);
    return;
  }
  if (!Storage.replaceFile(kLibraryTmpPath, kLibraryPath)) {
    LOG_ERR("NEKO", "Failed atomic replace for library.json");
    Storage.remove(kLibraryTmpPath);
  }
}

bool NekoLiteActivity::isSavedSeries(const std::string& id) const {
  for (const auto& s : savedLibrary) {
    if (s.id == id) return true;
  }
  return false;
}

void NekoLiteActivity::toggleSavedSeries(const std::string& id, const std::string& title) {
  for (auto it = savedLibrary.begin(); it != savedLibrary.end(); ++it) {
    if (it->id == id) {
      savedLibrary.erase(it);
      saveSavedLibrary();
      return;
    }
  }
  if (savedLibrary.size() < kMaxSavedSeries && neko::isValidUuid(id) && !title.empty()) {
    savedLibrary.push_back(SavedSeries{id, title});
    saveSavedLibrary();
  }
}

void NekoLiteActivity::refreshSdFreeSpace() {
  sdSpaceKnown = false;
  sdFreeBytes = 0;
  const uint64_t totalBytes = Storage.sdTotalBytes();
  uint64_t usedBytes = 0;
  if (totalBytes > 0 && Storage.sdUsedBytes(usedBytes)) {
    sdSpaceKnown = true;
    sdFreeBytes = (totalBytes > usedBytes) ? (totalBytes - usedBytes) : 0ULL;
  }
}

void NekoLiteActivity::scanDownloadedSeries(const bool refreshFreeSpace) {
  downloadedSeries.clear();
  totalDownloadedChapters = 0;
  totalMangaBytes = 0;
  if (refreshFreeSpace) {
    refreshSdFreeSpace();
  }

  if (!Storage.exists(kMangaRootDir)) {
    downloadedSeriesSelected = 0;
    return;
  }

  HalFile root = Storage.open(kMangaRootDir, O_RDONLY);
  if (!root || !root.isDirectory()) {
    downloadedSeriesSelected = 0;
    return;
  }

  char seriesName[96];
  char fileName[96];
  while (downloadedSeries.size() < kMaxDownloadedSeriesScan) {
    HalFile entry = root.openNextFile();
    if (!entry) break;
    if (!entry.isDirectory()) {
      entry.close();
      continue;
    }
    seriesName[0] = '\0';
    entry.getName(seriesName, sizeof(seriesName));
    if (seriesName[0] == '\0' || seriesName[0] == '.') {
      entry.close();
      continue;
    }

    DownloadedSeriesSummary sum;
    sum.series = seriesName;
    sum.dirPath = std::string(kMangaRootDir) + "/" + sum.series;

    while (sum.totalChapters < static_cast<int>(kMaxSeriesChaptersScan)) {
      HalFile chFile = entry.openNextFile();
      if (!chFile) break;
      if (chFile.isDirectory()) {
        chFile.close();
        continue;
      }
      fileName[0] = '\0';
      chFile.getName(fileName, sizeof(fileName));
      const uint64_t fsz = chFile.fileSize64();
      chFile.close();

      const std::string fnStr = fileName;
      if (fnStr.empty() || fnStr[0] == '.' || !endsWithIgnoreCase(fnStr, ".xtc")) continue;
      sum.totalChapters++;
      sum.totalBytes += fsz;
      if (readStore.isReadKey(neko::makeMangaKey(sum.series, fnStr))) {
        sum.readChapters++;
      }
    }
    entry.close();

    if (sum.totalChapters > 0) {
      totalDownloadedChapters += sum.totalChapters;
      totalMangaBytes += sum.totalBytes;
      downloadedSeries.push_back(std::move(sum));
    }
  }
  root.close();

  compact::sort(downloadedSeries.begin(), downloadedSeries.end(),
                [](const DownloadedSeriesSummary& a, const DownloadedSeriesSummary& b) { return a.series < b.series; });
  if (downloadedSeriesSelected >= static_cast<int>(downloadedSeries.size())) {
    downloadedSeriesSelected = downloadedSeries.empty() ? 0 : static_cast<int>(downloadedSeries.size()) - 1;
  }
  rebuildChapterDownloadedCache();
}

void NekoLiteActivity::rebuildChapterDownloadedCache() {
  if (chapterList.empty()) {
    if (!chapterDownloadedCache.empty()) {
      RenderLock lock(*this);
      chapterDownloadedCache.clear();
      chapterDownloadedCache.shrink_to_fit();
    }
    return;
  }
  std::vector<uint8_t> nextCache;
  nextCache.reserve(chapterList.size());
  for (const auto& ch : chapterList) {
    const std::string localPath = neko::buildChapterXtcPath(selectedManga.title, ch.chapter, ch.id);
    nextCache.push_back(Storage.exists(localPath.c_str()) ? 1 : 0);
  }
  {
    RenderLock lock(*this);
    chapterDownloadedCache = std::move(nextCache);
  }
}

void NekoLiteActivity::scanChaptersForSeries(const std::string& seriesDir) {
  activeDownloadedSeries = seriesDir;
  activeSeriesChapters.clear();
  if (seriesDir.empty()) {
    downloadedChapterSelected = 0;
    return;
  }

  const std::string dirPath = std::string(kMangaRootDir) + "/" + seriesDir;
  if (!Storage.exists(dirPath.c_str())) {
    downloadedChapterSelected = 0;
    return;
  }

  HalFile dir = Storage.open(dirPath.c_str(), O_RDONLY);
  if (!dir || !dir.isDirectory()) {
    downloadedChapterSelected = 0;
    return;
  }

  char fileName[96];
  while (activeSeriesChapters.size() < kMaxSeriesChaptersScan) {
    HalFile chFile = dir.openNextFile();
    if (!chFile) break;
    if (chFile.isDirectory()) {
      chFile.close();
      continue;
    }
    fileName[0] = '\0';
    chFile.getName(fileName, sizeof(fileName));
    const uint64_t fsz = chFile.fileSize64();
    chFile.close();

    const std::string fnStr = fileName;
    if (fnStr.empty() || fnStr[0] == '.' || !endsWithIgnoreCase(fnStr, ".xtc")) continue;
    const std::string fullPath = dirPath + "/" + fnStr;
    const bool isRead = readStore.isReadKey(neko::makeMangaKey(seriesDir, fnStr));
    activeSeriesChapters.push_back(DownloadedChapter{seriesDir, fnStr, fullPath, fsz, isRead});
  }
  dir.close();

  compact::sort(activeSeriesChapters.begin(), activeSeriesChapters.end(),
                [](const DownloadedChapter& a, const DownloadedChapter& b) { return a.filename < b.filename; });
  if (downloadedChapterSelected >= static_cast<int>(activeSeriesChapters.size())) {
    downloadedChapterSelected = activeSeriesChapters.empty() ? 0 : static_cast<int>(activeSeriesChapters.size()) - 1;
  }
}

int NekoLiteActivity::deleteReadChaptersInSeries(const std::string& seriesDir) {
  scanChaptersForSeries(seriesDir);
  int deleted = 0;
  for (const auto& dc : activeSeriesChapters) {
    if (!dc.isRead) continue;
    if (Storage.remove(dc.fullPath.c_str())) {
      deleted++;
    }
  }
  scanChaptersForSeries(seriesDir);
  if (activeSeriesChapters.empty()) {
    const std::string dirPath = std::string(kMangaRootDir) + "/" + seriesDir;
    Storage.removeDir(dirPath.c_str());
  }
  if (deleted > 0) {
    library::markLibraryIndexDirty();
  }
  scanDownloadedSeries(true);
  return deleted;
}

void NekoLiteActivity::markAllChaptersInSeries(const std::string& seriesDir, const bool read) {
  scanChaptersForSeries(seriesDir);
  bool changed = false;
  for (auto& dc : activeSeriesChapters) {
    if (readStore.setReadKey(neko::makeMangaKey(seriesDir, dc.filename), read)) {
      changed = true;
    }
    dc.isRead = read;
  }
  if (changed) {
    readStore.save();
  }
  scanDownloadedSeries();
}

void NekoLiteActivity::prepareSeriesDownloadConfirm() {
  refreshSdFreeSpace();
  seriesOptions.clear();
  seriesConfirmSelected = 0;

  // Estimate average pages per chapter from the current feed page (default 20 if unavailable),
  // deduplicating multiple scanlation groups that share the same chapter path.
  uint32_t pageSum = 0;
  uint32_t pageCounted = 0;
  int pageRemainingUnread = 0;
  int pageMissingAny = 0;
  std::vector<std::string> seenPreviewPaths;
  seenPreviewPaths.reserve(chapterList.size());
  for (const auto& ch : chapterList) {
    if (ch.pages > 0) {
      pageSum += ch.pages;
      pageCounted++;
    }
    const std::string localPath = neko::buildChapterXtcPath(selectedManga.title, ch.chapter, ch.id);
    if (std::find(seenPreviewPaths.begin(), seenPreviewPaths.end(), localPath) != seenPreviewPaths.end()) {
      continue;
    }
    seenPreviewPaths.push_back(localPath);
    const uint16_t hdMinW = static_cast<uint16_t>(renderer.getScreenWidth() * 2);
    const bool onSd = neko::isOfflineChapterComplete(localPath, ch.pages, hdMinW);
    const bool isRead = readStore.isReadPath(localPath);
    if (!onSd) pageMissingAny++;
    if (!onSd && !isRead) pageRemainingUnread++;
  }
  const uint32_t avgPages = (pageCounted > 0) ? std::max<uint32_t>(1u, (pageSum + pageCounted / 2) / pageCounted) : 20u;

  const std::string seriesFolder = neko::sanitizePathComponent(selectedManga.title, 44);
  const size_t readInSeries = readStore.countReadInSeries(seriesFolder);

  int remainingEst = 0;
  if (chapterTotal <= static_cast<int>(chapterList.size())) {
    remainingEst = pageRemainingUnread;
  } else {
    // Count already-downloaded chapters for this series on SD to refine the remaining estimate
    int alreadyLocal = 0;
    for (const auto& s : downloadedSeries) {
      if (s.series == seriesFolder) {
        alreadyLocal = s.totalChapters;
        break;
      }
    }
    remainingEst = std::max(1, chapterTotal - alreadyLocal);
  }

  const uint16_t page2xW = static_cast<uint16_t>(renderer.getScreenWidth() * 2);
  const uint16_t page2xH = static_cast<uint16_t>(renderer.getScreenHeight() * 2);
  seriesPlan = neko::estimateSeriesStorage(page2xW, page2xH, avgPages, remainingEst, sdSpaceKnown, sdFreeBytes);

  auto formatBatchSub = [&](int count, const char* note) -> std::string {
    const uint64_t est = static_cast<uint64_t>(count) * seriesPlan.bytesPerChapter;
    return "Est. ~" + neko::formatByteSize(est) + " · " + note;
  };

  if (seriesPlan.spaceKnown && !seriesPlan.fitsEntireSeries) {
    if (seriesPlan.maxChaptersThatFit <= 0) {
      seriesOptions.push_back(SeriesDownloadOption{SeriesOptionKind::OPEN_DOWNLOADS, 0, true,
                                                   "Manage Downloads (Free Space)",
                                                   "Delete read chapters to make room on SD"});
      seriesOptions.push_back(
          SeriesDownloadOption{SeriesOptionKind::CANCEL, 0, true, "Cancel", "Return to chapter list"});
      return;
    }

    char fitTitle[56];
    snprintf(fitTitle, sizeof(fitTitle), "Download Max That Fits (%d ch)", seriesPlan.maxChaptersThatFit);
    seriesOptions.push_back(SeriesDownloadOption{SeriesOptionKind::DOWNLOAD_BATCH, seriesPlan.maxChaptersThatFit, true,
                                                 fitTitle,
                                                 formatBatchSub(seriesPlan.maxChaptersThatFit, "leaves 64 MB free")});
    char fitAllTitle[64];
    snprintf(fitAllTitle, sizeof(fitAllTitle), "Download All Including Read (%d ch)", seriesPlan.maxChaptersThatFit);
    seriesOptions.push_back(SeriesDownloadOption{SeriesOptionKind::DOWNLOAD_BATCH, seriesPlan.maxChaptersThatFit, false,
                                                 fitAllTitle,
                                                 formatBatchSub(seriesPlan.maxChaptersThatFit, "ignores read status")});
    if (seriesPlan.maxChaptersThatFit > 10) {
      seriesOptions.push_back(SeriesDownloadOption{SeriesOptionKind::DOWNLOAD_BATCH, 10, true, "Download Next 10 Unread",
                                                   formatBatchSub(10, "quick batch")});
    }
    seriesOptions.push_back(
        SeriesDownloadOption{SeriesOptionKind::CANCEL, 0, true, "Cancel", "Delete read chapters in Downloads for more"});
    return;
  }

  std::string incReadSub;
  if (readInSeries > 0) {
    char buf[72];
    snprintf(buf, sizeof(buf), "Includes %u marked read · skips already offline", static_cast<unsigned>(readInSeries));
    incReadSub = buf;
  } else {
    incReadSub = "Downloads every missing chapter, ignores read status";
  }

  if (remainingEst == 0 && pageMissingAny > 0) {
    seriesOptions.push_back(
        SeriesDownloadOption{SeriesOptionKind::DOWNLOAD_BATCH, 0, false, "Download All Including Read", incReadSub});
    seriesOptions.push_back(
        SeriesDownloadOption{SeriesOptionKind::CANCEL, 0, true, "Cancel", "Return to chapter list"});
    return;
  }

  const int dispCount = std::max(1, remainingEst);
  char allTitle[56];
  snprintf(allTitle, sizeof(allTitle), "Download All Unread (%s%d ch)",
           chapterTotal > static_cast<int>(chapterList.size()) ? "up to " : "", dispCount);
  const std::string allSub = formatBatchSub(dispCount, "skips offline & read");

  if (dispCount > 25) {
    seriesOptions.push_back(SeriesDownloadOption{SeriesOptionKind::DOWNLOAD_BATCH, 10, true, "Download Next 10 Unread",
                                                 formatBatchSub(10, "fast batch, skips read/offline")});
    seriesOptions.push_back(SeriesDownloadOption{SeriesOptionKind::DOWNLOAD_BATCH, 25, true, "Download Next 25 Unread",
                                                 formatBatchSub(25, "medium batch, skips read/offline")});
    seriesOptions.push_back(SeriesDownloadOption{SeriesOptionKind::DOWNLOAD_BATCH, 0, true, allTitle, allSub});
  } else if (dispCount > 10) {
    seriesOptions.push_back(SeriesDownloadOption{SeriesOptionKind::DOWNLOAD_BATCH, 0, true, allTitle, allSub});
    seriesOptions.push_back(SeriesDownloadOption{SeriesOptionKind::DOWNLOAD_BATCH, 10, true, "Download Next 10 Unread",
                                                 formatBatchSub(10, "fast batch")});
  } else {
    seriesOptions.push_back(SeriesDownloadOption{SeriesOptionKind::DOWNLOAD_BATCH, 0, true, allTitle, allSub});
  }
  seriesOptions.push_back(
      SeriesDownloadOption{SeriesOptionKind::DOWNLOAD_BATCH, 0, false, "Download All Including Read", incReadSub});
  seriesOptions.push_back(SeriesDownloadOption{SeriesOptionKind::CANCEL, 0, true, "Cancel", "Return to chapter list"});
}

void NekoLiteActivity::openXtcInReader(const std::string& xtcPath) {
  if (xtcPath.empty() || !Storage.exists(xtcPath.c_str())) {
    setError("Chapter file not found on SD card", State::HOME);
    return;
  }
  if (wifiUsed || WiFi.getMode() != WIFI_MODE_NULL) {
    // Reclaim Wi-Fi heap cleanly so XtcReaderActivity starts with full pristine RAM.
    restartingToReader = true;
    APP_STATE.openEpubPath = xtcPath;
    APP_STATE.saveToFile();
    WiFi.disconnect(false);
    WiFi.mode(WIFI_OFF);
    delay(30);
    silentRestartToReader();
    return;
  }
  onSelectBook(xtcPath);
}

void NekoLiteActivity::setError(const std::string& msg, State backTarget) {
  // A failed step ends any Continue in flight, so a later chapter fetch can't stream on its own.
  autoStreamAfterFetch = false;
  {
    RenderLock lock(*this);
    errorMsg = msg;
    returnState = backTarget;
    state = State::ERROR;
  }
  requestUpdate();
}

void NekoLiteActivity::captureWifiCredentials() {
  if (!isWifiConnected()) return;
  const String curSsid = WiFi.SSID();
  if (curSsid.length() > 0) {
    cachedWifiSsid = curSsid.c_str();
    const String curPass = WiFi.psk();
    cachedWifiPass = curPass.c_str();
    if (cachedWifiPass.empty()) {
      if (const auto cred = WIFI_STORE.findCredential(cachedWifiSsid)) {
        cachedWifiPass = cred->password;
      }
    }
    return;
  }
  const std::string lastSsid = WIFI_STORE.getLastConnectedSsid();
  if (!lastSsid.empty()) {
    if (const auto cred = WIFI_STORE.findCredential(lastSsid)) {
      cachedWifiSsid = cred->ssid;
      cachedWifiPass = cred->password;
    }
  }
}

bool NekoLiteActivity::reconnectWifiForBatch(bool* cancelFlag) {
  if (isWifiConnected()) return true;
  if (cachedWifiSsid.empty()) {
    const std::string lastSsid = WIFI_STORE.getLastConnectedSsid();
    if (!lastSsid.empty()) {
      if (const auto cred = WIFI_STORE.findCredential(lastSsid)) {
        cachedWifiSsid = cred->ssid;
        cachedWifiPass = cred->password;
      }
    }
  }
  if (cachedWifiSsid.empty()) return false;

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  if (cachedWifiPass.empty()) {
    WiFi.begin(cachedWifiSsid.c_str());
  } else {
    WiFi.begin(cachedWifiSsid.c_str(), cachedWifiPass.c_str());
  }

  const unsigned long t0 = millis();
  while (!isWifiConnected() && (millis() - t0) < kWifiReconnectTimeoutMs) {
    bool localCancel = cancelFlag ? *cancelFlag : false;
    if (pollDownloadCancel(localCancel)) {
      if (cancelFlag) *cancelFlag = true;
      WiFi.disconnect(true);
      WiFi.mode(WIFI_OFF);
      return false;
    }
    delay(25);
  }
  if (!isWifiConnected()) {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    return false;
  }
  wifiUsed = true;
  return true;
}

void NekoLiteActivity::ensureWifiThen(PendingAction action, const char* loadingTitle, const char* loadingDetail) {
  // Release cached SD font glyph slabs and offline listing before bringing up
  // Wi-Fi/wolfSSL so TLS always has maximum contiguous heap headroom on ESP32-C3.
  if (auto* fc = renderer.getFontCacheManager()) {
    fc->releaseSdFontCaches();
  }
  activeSeriesChapters.clear();
  activeSeriesChapters.shrink_to_fit();

  if (isWifiConnected()) {
    wifiUsed = true;
    captureWifiCredentials();
    {
      RenderLock lock(*this);
      pendingAction = action;
      state = State::LOADING;
      statusTitle = loadingTitle;
      statusDetail = loadingDetail;
      statusSubDetail.clear();
      statusMetrics.clear();
      statusBadge.clear();
    }
    requestUpdateAndWait();
    return;
  }

  wifiUsed = true;
  bleturner::stopNow(1000);
  WiFi.mode(WIFI_STA);
  auto wifi = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput);
  if (!wifi) {
    setError("Out of memory starting Wi-Fi setup", State::HOME);
    return;
  }
  const std::string lt = loadingTitle;
  const std::string ld = loadingDetail;
  startActivityForResult(std::move(wifi), [this, action, lt, ld](const ActivityResult& result) {
    if (result.isCancelled || !isWifiConnected()) {
      setError("Wi-Fi connection cancelled", State::HOME);
      return;
    }
    captureWifiCredentials();
    {
      RenderLock lock(*this);
      pendingAction = action;
      state = State::LOADING;
      statusTitle = lt;
      statusDetail = ld;
      statusSubDetail.clear();
      statusMetrics.clear();
      statusBadge.clear();
    }
    requestUpdate();
  });
}

void NekoLiteActivity::launchSearchKeyboard() {
  auto kb = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, "Search MangaDex", searchQuery, 48);
  if (!kb) {
    setError("Out of memory opening keyboard", State::HOME);
    return;
  }
  startActivityForResult(std::move(kb), [this](const ActivityResult& result) {
    if (result.isCancelled) {
      requestUpdate();
      return;
    }
    const std::string q = std::get<KeyboardResult>(result.data).text;
    if (q.empty()) {
      requestUpdate();
      return;
    }
    searchQuery = q;
    listMode = ListMode::SEARCH;
    mangaOffset = 0;
    mangaSelected = 0;
    ensureWifiThen(PendingAction::FETCH_MANGA_LIST);
  });
}

void NekoLiteActivity::runPendingAction() {
  const PendingAction act = pendingAction;
  pendingAction = PendingAction::NONE;
  switch (act) {
    case PendingAction::FETCH_MANGA_LIST:
      doFetchMangaList();
      break;
    case PendingAction::FETCH_CHAPTERS:
      doFetchChapters();
      break;
    case PendingAction::DOWNLOAD_CHAPTER:
      doDownloadAndConvertChapter();
      break;
    case PendingAction::DOWNLOAD_SERIES:
      doDownloadSeries();
      break;
    case PendingAction::START_STREAM:
      doStartStream();
      break;
    case PendingAction::FETCH_STREAM_PAGE:
      doFetchStreamPage();
      break;
    case PendingAction::NONE:
      break;
  }
}

void NekoLiteActivity::doFetchMangaList() {
  // Reclaim stale list memory before opening a TLS session.
  chapterList.clear();
  chapterList.shrink_to_fit();
  chapterDownloadedCache.clear();
  chapterDownloadedCache.shrink_to_fit();
  streamAtHome = neko::AtHomeInfo{};

  bool cancelled = false;
  cancelByPowerOrHome = false;
  lastCancelPollMs = 0;
  auto pollCancel = [this, &cancelled]() -> bool { return pollDownloadCancel(cancelled); };

  std::vector<neko::MangaSummary> results;
  int total = 0;
  std::string err;

  bool ok = false;
  if (listMode == ListMode::SEARCH) {
    ok = neko::fetchMangaList(searchQuery, kMangaPageSize, mangaOffset, results, total, err, pollCancel);
  } else {
    ok = neko::fetchLatestReadable(kLatestBrowseBatch, mangaOffset, results, total, err, pollCancel);
  }

  if (cancelled) {
    if (cancelByPowerOrHome) return;
    {
      RenderLock lock(*this);
      state = State::HOME;
    }
    requestUpdate();
    return;
  }
  if (!ok) {
    setError(err.empty() ? "MangaDex request failed" : err, State::HOME);
    return;
  }
  if (results.empty()) {
    setError(listMode == ListMode::SEARCH ? ("No manga found for \"" + searchQuery + "\"")
                                          : "No readable English manga returned",
             State::HOME);
    return;
  }

  {
    RenderLock lock(*this);
    mangaList = std::move(results);
    mangaTotal = total;
    mangaSelected = 0;
    state = State::MANGA_LIST;
  }
  requestUpdate();
}

void NekoLiteActivity::doFetchChapters() {
  // Continue from an end-of-chapter screen whose next chapter is on this page.
  const bool autoStream = autoStreamAfterFetch;
  autoStreamAfterFetch = false;
  chapterList.clear();
  chapterList.shrink_to_fit();
  chapterDownloadedCache.clear();
  chapterDownloadedCache.shrink_to_fit();
  streamAtHome = neko::AtHomeInfo{};

  bool cancelled = false;
  cancelByPowerOrHome = false;
  lastCancelPollMs = 0;
  auto pollCancel = [this, &cancelled]() -> bool { return pollDownloadCancel(cancelled); };

  std::vector<neko::MangaChapter> results;
  int total = 0;
  std::string err;
  const auto status =
      neko::fetchChapterList(selectedManga.id, kChapterPageSize, chapterOffset, results, total, err, pollCancel);
  if (cancelled) {
    if (cancelByPowerOrHome) return;
    {
      RenderLock lock(*this);
      state = State::MANGA_LIST;
    }
    requestUpdate();
    return;
  }
  if (status == neko::ChapterFeedStatus::NETWORK_ERROR) {
    setError(err.empty() ? "Failed to fetch chapter list" : err, State::MANGA_LIST);
    return;
  }
  if (status == neko::ChapterFeedStatus::EXTERNAL_ONLY_EN) {
    setError("Licensed / external-only on MangaDex (no hosted EN pages). Try a spin-off or Latest Readable.",
             State::MANGA_LIST);
    return;
  }
  if (status == neko::ChapterFeedStatus::OTHER_LANGUAGES_ONLY) {
    setError("No English chapters hosted on MangaDex (other languages only).", State::MANGA_LIST);
    return;
  }
  if (results.empty()) {
    setError("No downloadable English chapters found for this title.", State::MANGA_LIST);
    return;
  }

  // If this series already has offline chapters on SD but no series cover art yet,
  // backfill .cover.jpg opportunistically while Wi-Fi is already up.
  const std::string coverPath = neko::buildSeriesCoverPath(selectedManga.title);
  const size_t coverSlash = coverPath.rfind('/');
  if (coverSlash != std::string::npos && coverSlash > 0 && !Storage.exists(coverPath.c_str())) {
    const std::string seriesDirPath = coverPath.substr(0, coverSlash);
    if (Storage.exists(seriesDirPath.c_str())) {
      ensureSeriesCoverDownloaded(&cancelled, pollCancel);
      if (cancelled && cancelByPowerOrHome) return;
    }
  }

  std::vector<uint8_t> downloadedCache;
  downloadedCache.reserve(results.size());
  for (const auto& ch : results) {
    const std::string localPath = neko::buildChapterXtcPath(selectedManga.title, ch.chapter, ch.id);
    downloadedCache.push_back(Storage.exists(localPath.c_str()) ? 1 : 0);
  }

  // The first chapter after the one just finished (the page can start with more groups' copies of it).
  size_t autoIndex = 0;
  if (autoStream && !streamFinishedChapter.empty()) {
    while (autoIndex < results.size() && results[autoIndex].chapter == streamFinishedChapter) ++autoIndex;
  }
  const bool startNext = autoStream && autoIndex < results.size();

  {
    RenderLock lock(*this);
    chapterList = std::move(results);
    chapterDownloadedCache = std::move(downloadedCache);
    chapterTotal = total;
    // Row 0 is the "Download All Chapters" action; default highlight to first chapter (row 1) when present.
    chapterSelected = chapterList.empty() ? 0 : 1;
    if (startNext) {
      chapterSelected = static_cast<int>(autoIndex) + 1;
      selectedChapter = chapterList[autoIndex];
      statusDetail = "Connecting to page server...";
    }
    state = startNext ? State::LOADING : State::CHAPTER_LIST;
  }
  if (startNext) {
    // Wi-Fi is already up inside this pending action: stream straight on.
    doStartStream();
    return;
  }
  requestUpdate();
}

void NekoLiteActivity::enterStreamChapterEnd() {
  // Find the finished chapter by id (the list highlight may have moved), then the next
  // distinct chapter number after it.
  size_t current = chapterList.size();
  for (size_t i = 0; i < chapterList.size(); ++i) {
    if (chapterList[i].id == selectedChapter.id) {
      current = i;
      break;
    }
  }
  const auto numberAt = [](const void* list, const size_t index) {
    return (*static_cast<const std::vector<neko::MangaChapter>*>(list))[index].chapter.c_str();
  };
  streamNextIndex = current < chapterList.size()
                        ? chapterend::nextDistinctChapter(&chapterList, chapterList.size(), current, numberAt)
                        : chapterList.size();
  streamNextOnNextPage = streamNextIndex >= chapterList.size() && current < chapterList.size() &&
                         chapterOffset + static_cast<int>(chapterList.size()) < chapterTotal;

  const auto pageCount = static_cast<uint32_t>(streamAtHome.preferredPages().size());
  chapterend::Stats stats;
  {
    RenderLock lock(*this);
    stats = chapterend::compose(chapterend::History{}, streamDwell, streamCarry,
                                static_cast<uint16_t>(std::min<uint32_t>(pageCount, 0xFFFF)));
  }
  // Series progress against the whole MangaDex feed, as the chapter list counts it.
  const size_t readInSeries = readStore.countReadInSeries(neko::sanitizePathComponent(selectedManga.title, 44));
  if (chapterTotal > 0) {
    stats.seriesTotal = static_cast<uint16_t>(std::min(chapterTotal, 0xFFFF));
    stats.seriesRead = static_cast<uint16_t>(std::min<size_t>(readInSeries, 0xFFFF));
  }

  {
    RenderLock lock(*this);
    chapterend::formatSummary(stats, streamEndLines);
    streamEndSelected = 0;
    // The press that turned the final page must not continue straight away.
    streamEndContinueArmed = false;
    streamEndReversed = streamZoom.rtlControlsActive();
    streamZoom.exitZoom();
    state = State::STREAM_CHAPTER_END;
  }
  requestUpdate();
}

void NekoLiteActivity::leaveStreamToChapterList() {
  Storage.remove(kNekoStreamBmp);
  {
    RenderLock lock(*this);
    streamPageReady = false;
    streamZoom.exitZoom();
    // Highlight the next chapter when it is on this page, else keep the finished one.
    if (streamNextIndex < chapterList.size()) chapterSelected = static_cast<int>(streamNextIndex) + 1;
    state = State::CHAPTER_LIST;
  }
  requestUpdate();
}

void NekoLiteActivity::continueToNextChapter() {
  {
    RenderLock lock(*this);
    streamCarry = chapterend::carryForward(streamCarry, streamDwell);
  }
  Storage.remove(kNekoStreamBmp);
  streamPageReady = false;

  if (streamNextIndex < chapterList.size()) {
    selectedChapter = chapterList[streamNextIndex];
    chapterSelected = static_cast<int>(streamNextIndex) + 1;
    const std::string localXtc =
        neko::buildChapterXtcPath(selectedManga.title, selectedChapter.chapter, selectedChapter.id);
    const uint16_t hdMinW = static_cast<uint16_t>(renderer.getScreenWidth() * 2);
    if (neko::isOfflineChapterComplete(localXtc, selectedChapter.pages, hdMinW)) {
      // Same rule as the chapter list: a chapter already on the card opens offline.
      openXtcInReader(localXtc);
      return;
    }
    ensureWifiThen(PendingAction::START_STREAM, selectedManga.title.c_str(), "Connecting to page server...");
    return;
  }
  if (streamNextOnNextPage) {
    streamFinishedChapter = selectedChapter.chapter;
    autoStreamAfterFetch = true;
    chapterOffset += kChapterPageSize;
    ensureWifiThen(PendingAction::FETCH_CHAPTERS, selectedManga.title.c_str(), "Fetching next chapters...");
    return;
  }
  leaveStreamToChapterList();
}

bool NekoLiteActivity::pollDownloadCancel(bool& cancelled) {
  if (cancelled) return true;
  const unsigned long now = millis();
  if (lastCancelPollMs != 0 && (now - lastCancelPollMs) < 25) {
    return false;
  }
  lastCancelPollMs = now;
  resetTaskWatchdogIfSubscribed();
  mappedInput.update(true);
  const bool powerOrHome =
      mappedInput.powerSleepRequested() || mappedInput.powerSleepClick() || mappedInput.wasHomeGesture();
  if (powerOrHome || mappedInput.wasPressed(MappedInputManager::Button::Back) ||
      mappedInput.isPressed(MappedInputManager::Button::Back) ||
      mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    cancelled = true;
    cancelByPowerOrHome = cancelByPowerOrHome || powerOrHome;
    return true;
  }
  return false;
}

bool NekoLiteActivity::downloadBestPage(neko::PageSession& session, const neko::AtHomeInfo& atHome,
                                        const size_t pageIdx, const std::string& destPath, const bool* cancelFlag,
                                        std::string& outErr, const std::function<bool()>& shouldCancel,
                                        int* consecutiveFallbackCount) const {
  constexpr int kStickyFallbackThreshold = 2;
  auto isCancelled = [&]() -> bool { return (cancelFlag && *cancelFlag) || (shouldCancel && shouldCancel()); };
  const std::string primaryUrl = atHome.pageUrl(pageIdx);
  if (primaryUrl.empty()) {
    outErr = "Invalid page URL";
    return false;
  }
  const std::string fallbackUrl = atHome.fallbackPageUrl(pageIdx);

  Storage.remove(destPath.c_str());

  // After 2 consecutive pages reject oversized/unsupported /data/ in favor of crisp
  // full-res /data-saver/, go straight to /data-saver/ over one keep-alive TLS session.
  if (!fallbackUrl.empty() && consecutiveFallbackCount && *consecutiveFallbackCount >= kStickyFallbackThreshold) {
    std::string fbErr;
    if (session.downloadToFile(fallbackUrl, destPath, cancelFlag, fbErr, shouldCancel)) {
      const auto fbProbe = neko::probeImageFile(destPath);
      if (fbProbe.fullResDecodable && !fbProbe.oversizedForFastDownload) {
        return true;
      }
      Storage.remove(destPath.c_str());
    } else if (isCancelled()) {
      Storage.remove(destPath.c_str());
      outErr = "Download cancelled";
      return false;
    }
    *consecutiveFallbackCount = 0;
  }

  // When a /data-saver/ fallback exists, inspect the first header bytes mid-stream so
  // multi-megabyte print-master PNGs (> 2560x3840) or unsupported formats abort after
  // ~2 KB instead of downloading 6-13 MB only to be discarded.
  struct EarlyRejectCtx {
    neko::MangaImageProbe probe{};
  } earlyCtx;
  auto earlyRejectOversized = [](const uint8_t* prefix, size_t len, void* raw) -> bool {
    const auto probe = neko::probeImageHeaderBytes(prefix, len);
    if (neko::shouldEarlyRejectPrimary(probe)) {
      if (raw) static_cast<EarlyRejectCtx*>(raw)->probe = probe;
      return true;
    }
    return false;
  };
  bool earlyRejected = false;
  bool primaryOk = session.downloadToFile(primaryUrl, destPath, cancelFlag, outErr, shouldCancel,
                                          fallbackUrl.empty() ? nullptr : +earlyRejectOversized, &earlyCtx,
                                          &earlyRejected);
  if (isCancelled()) {
    Storage.remove(destPath.c_str());
    return false;
  }

  neko::MangaImageProbe primaryProbe{};
  if (primaryOk) {
    primaryProbe = neko::probeImageFile(destPath);
    if (primaryProbe.fullResDecodable && !primaryProbe.oversizedForFastDownload) {
      if (consecutiveFallbackCount) *consecutiveFallbackCount = 0;
      return true;
    }
    LOG_INF("NEKO", "Primary page %u requires fallback check (fmt=%u %dx%d prog=%d oversized=%d)",
            static_cast<unsigned>(pageIdx + 1), static_cast<unsigned>(primaryProbe.format), primaryProbe.width,
            primaryProbe.height, primaryProbe.progressiveJpeg ? 1 : 0,
            primaryProbe.oversizedForFastDownload ? 1 : 0);
  } else if (earlyRejected) {
    primaryProbe = earlyCtx.probe;
    // Clear internal early-reject reason so real fallback/SD errors are surfaced cleanly.
    outErr.clear();
    LOG_INF("NEKO", "Primary page %u early-rejected from header (fmt=%u %dx%d oversized=%d); switching to fallback",
            static_cast<unsigned>(pageIdx + 1), static_cast<unsigned>(primaryProbe.format), primaryProbe.width,
            primaryProbe.height, primaryProbe.oversizedForFastDownload ? 1 : 0);
  }

  if (!fallbackUrl.empty()) {
    const std::string fbPath = destPath + ".fb";
    Storage.remove(fbPath.c_str());
    std::string fbErr;
    bool saveFailed = false;
    if (session.downloadToFile(fallbackUrl, fbPath, cancelFlag, fbErr, shouldCancel)) {
      const auto fbProbe = neko::probeImageFile(fbPath);
      if (neko::shouldPreferFallback(primaryProbe, fbProbe)) {
        if (Storage.replaceFile(fbPath.c_str(), destPath.c_str())) {
          if (consecutiveFallbackCount && fbProbe.fullResDecodable && !fbProbe.oversizedForFastDownload) {
            (*consecutiveFallbackCount)++;
          }
          return true;
        }
        Storage.remove(fbPath.c_str());
        outErr = "SD card save error";
        saveFailed = true;
      } else {
        Storage.remove(fbPath.c_str());
      }
    } else {
      Storage.remove(fbPath.c_str());
      if (isCancelled()) {
        Storage.remove(destPath.c_str());
        outErr = "Download cancelled";
        return false;
      }
      if (!primaryOk && !fbErr.empty()) outErr = fbErr;
    }

    // If we aborted a decodable primary early expecting fallback, and fallback failed or returned
    // an undecodable/inferior body, retry primary without early-reject so decodable mega-PNGs
    // (<= 4608x6144) still succeed.
    if (earlyRejected && primaryProbe.decodable && !saveFailed) {
      std::string retryErr;
      primaryOk = session.downloadToFile(primaryUrl, destPath, cancelFlag, retryErr, shouldCancel);
      if (isCancelled()) {
        Storage.remove(destPath.c_str());
        outErr = "Download cancelled";
        return false;
      }
      if (primaryOk) {
        primaryProbe = neko::probeImageFile(destPath);
      } else if (!retryErr.empty()) {
        outErr = retryErr;
      }
    }
  }

  if (primaryOk && primaryProbe.decodable) {
    if (consecutiveFallbackCount) *consecutiveFallbackCount = 0;
    return true;
  }
  Storage.remove(destPath.c_str());
  if (outErr.empty()) outErr = "Unsupported or oversized manga image";
  return false;
}

void NekoLiteActivity::refreshSeriesCoverCaches(const std::string& seriesDirPath) const {
  HalFile dir = Storage.open(seriesDirPath.c_str(), O_RDONLY);
  if (!dir || !dir.isDirectory()) return;

  std::vector<std::string> xtcPaths;
  char name[96];
  while (xtcPaths.size() < kMaxSeriesChaptersScan) {
    HalFile f = dir.openNextFile();
    if (!f) break;
    if (!f.isDirectory()) {
      name[0] = '\0';
      f.getName(name, sizeof(name));
      const std::string fn(name);
      if (!fn.empty() && fn[0] != '.' && endsWithIgnoreCase(fn, ".xtc")) {
        xtcPaths.push_back(seriesDirPath + "/" + fn);
      }
    }
    f.close();
  }
  dir.close();

  for (const auto& p : xtcPaths) {
    Xtc xtc(p, "/.crosspoint");
    xtc.clearCoverCache();
  }
  HomeActivity::clearCoverFailureCache();
}

void NekoLiteActivity::ensureSeriesCoverDownloaded(const bool* cancelFlag,
                                                   const std::function<bool()>& shouldCancel) {
  auto isCancelled = [&]() -> bool { return (cancelFlag && *cancelFlag) || (shouldCancel && shouldCancel()); };
  if (isCancelled()) return;
  if (selectedManga.title.empty() || !neko::isValidUuid(selectedManga.id)) return;

  const std::string coverPath = neko::buildSeriesCoverPath(selectedManga.title);
  if (Storage.exists(coverPath.c_str())) return;

  if (selectedManga.coverFile.empty()) {
    std::string metaErr;
    if (!neko::fetchMangaCoverFilename(selectedManga.id, selectedManga.coverFile, metaErr, shouldCancel)) {
      LOG_INF("NEKO", "Cover metadata unavailable for %s: %s", selectedManga.id.c_str(), metaErr.c_str());
      return;
    }
  }
  if (isCancelled()) return;

  const std::string coverUrl = neko::buildCoverImageUrl(selectedManga.id, selectedManga.coverFile, 512);
  if (coverUrl.empty()) return;

  const size_t slash = coverPath.rfind('/');
  if (slash == std::string::npos || slash == 0) return;
  const std::string seriesDirPath = coverPath.substr(0, slash);
  if (!Storage.ensureDirectoryExists(seriesDirPath.c_str())) return;

  std::string dlErr;
  if (!neko::downloadPageToFile(coverUrl, coverPath, cancelFlag, dlErr, shouldCancel)) {
    LOG_INF("NEKO", "Cover download skipped (%s): %s", coverPath.c_str(), dlErr.c_str());
    return;
  }

  // Validate JPEG magic header (0xFF 0xD8) so an error body is never kept as .cover.jpg
  bool validJpeg = false;
  HalFile check;
  if (Storage.openFileForRead("NEKO", coverPath.c_str(), check)) {
    uint8_t magic[2] = {0, 0};
    validJpeg = (check.read(magic, 2) == 2 && magic[0] == 0xFF && magic[1] == 0xD8);
    check.close();
  }
  if (!validJpeg) {
    LOG_ERR("NEKO", "Downloaded cover was not valid JPEG; removing %s", coverPath.c_str());
    Storage.remove(coverPath.c_str());
    return;
  }

  LOG_INF("NEKO", "Saved series cover art: %s", coverPath.c_str());
  refreshSeriesCoverCaches(seriesDirPath);
}

void NekoLiteActivity::doStartStream() {
  bool cancelled = false;
  cancelByPowerOrHome = false;
  lastCancelPollMs = 0;
  auto pollCancel = [this, &cancelled]() -> bool { return pollDownloadCancel(cancelled); };

  neko::AtHomeInfo info;
  std::string err;
  if (!neko::fetchAtHomeServer(selectedChapter.id, info, err, pollCancel)) {
    if (cancelled) {
      if (cancelByPowerOrHome) return;
      {
        RenderLock lock(*this);
        state = State::CHAPTER_ACTION;
      }
      requestUpdate();
      return;
    }
    setError(err.empty() ? "Failed fetching page server" : err, State::CHAPTER_ACTION);
    return;
  }
  if (info.preferredPages().empty()) {
    setError("Chapter has no streamable pages", State::CHAPTER_ACTION);
    return;
  }
  streamAtHome = std::move(info);
  streamPageIdx = 0;
  streamConsecutiveFallbacks = 0;
  streamZoom.exitZoom();
  streamPageReady = false;
  {
    RenderLock lock(*this);
    streamDwell.reset();
  }
  doFetchStreamPage();
}

void NekoLiteActivity::doFetchStreamPage() {
  const auto& pages = streamAtHome.preferredPages();
  if (streamPageIdx >= pages.size()) {
    setError("End of chapter", State::CHAPTER_LIST);
    return;
  }

  bool cancelled = false;
  cancelByPowerOrHome = false;
  lastCancelPollMs = 0;
  auto pollCancel = [this, &cancelled]() -> bool { return pollDownloadCancel(cancelled); };
  struct StreamCancelCtx {
    NekoLiteActivity* self;
    bool* cancelled;
  } cancelCtx{this, &cancelled};
  auto cancelTrampoline = [](void* raw) -> bool {
    auto* c = static_cast<StreamCancelCtx*>(raw);
    return c->self->pollDownloadCancel(*c->cancelled);
  };

  char detail[64];
  snprintf(detail, sizeof(detail), "Streaming page %u / %u over Wi-Fi...", static_cast<unsigned>(streamPageIdx + 1),
           static_cast<unsigned>(pages.size()));
  {
    RenderLock lock(*this);
    state = State::LOADING;
    statusTitle = selectedManga.title;
    statusDetail = detail;
    statusSubDetail.clear();
    statusMetrics.clear();
    statusBadge.clear();
  }
  requestUpdateAndWait();
  if (pollCancel()) {
    if (cancelByPowerOrHome) return;
    {
      RenderLock lock(*this);
      state = streamPageReady ? State::STREAM_READER : State::CHAPTER_ACTION;
    }
    requestUpdate();
    return;
  }

  if (!Storage.ensureDirectoryExists(kNekoTmpDir)) {
    setError("Failed creating SD temp folder", State::CHAPTER_ACTION);
    return;
  }

  std::string err;
  bool decoded = false;
  const int pageW = renderer.getScreenWidth();
  const int pageH = renderer.getScreenHeight();
  const int page2xW = pageW * 2;
  const int page2xH = pageH * 2;

  {
    neko::PageSession session;
    if (!downloadBestPage(session, streamAtHome, streamPageIdx, kNekoStreamImg, &cancelled, err, pollCancel,
                          &streamConsecutiveFallbacks)) {
      session.close();
      Storage.remove(kNekoStreamImg);
      if (cancelled) {
        if (cancelByPowerOrHome) return;
        {
          RenderLock lock(*this);
          state = streamPageReady ? State::STREAM_READER : State::CHAPTER_ACTION;
        }
        requestUpdate();
        return;
      }
      setError(err.empty() ? "Failed downloading streamed page" : err, State::CHAPTER_ACTION);
      return;
    }
    session.close();
  }

  // Decode at 2x display resolution so 1x renders crisp 4-level grayscale and 2x zoom shows true native detail.
  decoded = neko::convertImageTo1BitBmp(kNekoStreamImg, kNekoStreamBmp, page2xW, page2xH, cancelTrampoline, &cancelCtx);

  // If a massive full-quality PNG hit Wi-Fi-on RAM headroom, retry with /data-saver/ at 2x, then 1x fallback.
  if (!decoded && !cancelled) {
    const std::string fallbackUrl = streamAtHome.fallbackPageUrl(streamPageIdx);
    if (!fallbackUrl.empty()) {
      neko::PageSession fbSession;
      std::string fbErr;
      Storage.remove(kNekoStreamImg);
      if (fbSession.downloadToFile(fallbackUrl, kNekoStreamImg, &cancelled, fbErr, pollCancel)) {
        fbSession.close();
        decoded =
            neko::convertImageTo1BitBmp(kNekoStreamImg, kNekoStreamBmp, page2xW, page2xH, cancelTrampoline, &cancelCtx);
        if (!decoded && !cancelled) {
          decoded =
              neko::convertImageTo1BitBmp(kNekoStreamImg, kNekoStreamBmp, pageW, pageH, cancelTrampoline, &cancelCtx);
        }
      }
      fbSession.close();
    } else {
      decoded = neko::convertImageTo1BitBmp(kNekoStreamImg, kNekoStreamBmp, pageW, pageH, cancelTrampoline, &cancelCtx);
    }
  }
  Storage.remove(kNekoStreamImg);

  if (cancelled) {
    if (cancelByPowerOrHome) return;
    {
      RenderLock lock(*this);
      state = streamPageReady ? State::STREAM_READER : State::CHAPTER_ACTION;
    }
    requestUpdate();
    return;
  }

  if (!decoded) {
    Storage.remove(kNekoStreamBmp);
    setError("Page too large to decode with Wi-Fi on. Choose Download for Later (.xtc).", State::CHAPTER_ACTION);
    return;
  }

  mappedInput.update(true);
  if (streamPageIdx + 1 >= pages.size()) {
    const std::string chPath =
        neko::buildChapterXtcPath(selectedManga.title, selectedChapter.chapter, selectedChapter.id);
    if (readStore.setReadPath(chPath, true)) {
      readStore.save();
    }
  }
  {
    RenderLock lock(*this);
    streamPageReady = true;
    streamIgnoreConfirmRelease = mappedInput.isPressed(MappedInputManager::Button::Confirm);
    state = State::STREAM_READER;
  }
  requestUpdate();
}

void NekoLiteActivity::doDownloadAndConvertChapter() {
  captureWifiCredentials();
  bool cancelled = false;
  cancelByPowerOrHome = false;
  lastCancelPollMs = 0;
  auto pollCancel = [this, &cancelled]() -> bool { return pollDownloadCancel(cancelled); };
  struct CancelPollCtx {
    NekoLiteActivity* self;
    bool* cancelled;
  } cancelCtx{this, &cancelled};
  auto cancelTrampoline = [](void* raw) -> bool {
    auto* c = static_cast<CancelPollCtx*>(raw);
    return c->self->pollDownloadCancel(*c->cancelled);
  };

  // Phase 1: Fetch at-home page URLs & download full-quality raw pages over Wi-Fi to SD temp dir
  {
    RenderLock lock(*this);
    state = State::DOWNLOADING;
    statusTitle = selectedManga.title;
    statusDetail = "Requesting page server...";
    statusSubDetail.clear();
    statusMetrics.clear();
    statusBadge = selectedChapter.chapter.empty() ? "Oneshot" : ("Ch. " + selectedChapter.chapter);
    progressDone = 0;
    progressTotal = std::max<int>(1, selectedChapter.pages);
  }
  requestUpdateAndWait();
  pollCancel();

  neko::AtHomeInfo atHome;
  std::string err;
  if (!neko::fetchAtHomeServer(selectedChapter.id, atHome, err, pollCancel)) {
    if (cancelled) {
      WiFi.disconnect(true);
      WiFi.mode(WIFI_OFF);
      if (cancelByPowerOrHome) return;
      mappedInput.update(true);
    }
    setError(cancelled ? "Download cancelled" : (err.empty() ? "Failed fetching chapter pages" : err),
             State::CHAPTER_LIST);
    return;
  }

  const auto& pages = atHome.preferredPages();
  if (pages.empty()) {
    setError("Chapter has no downloadable pages", State::CHAPTER_LIST);
    return;
  }

  cleanupTempDir();
  if (!Storage.ensureDirectoryExists(kNekoTmpDir)) {
    setError("Failed creating SD temp folder", State::CHAPTER_LIST);
    return;
  }

  std::vector<std::string> downloadedFiles;
  downloadedFiles.reserve(pages.size());
  neko::PageSession pageSession;
  uint64_t dlBytesTotal = 0;
  uint64_t dlElapsedMs = 0;
  uint64_t smoothedBps = 0;
  int consecutiveFallbacks = 0;

  for (size_t i = 0; i < pages.size(); ++i) {
    if (pollCancel()) break;

    char msg[64];
    snprintf(msg, sizeof(msg), "Downloading page %u / %u...", static_cast<unsigned>(i + 1),
             static_cast<unsigned>(pages.size()));
    std::string metrics;
    if (i == 0 || dlElapsedMs == 0) {
      metrics = "Measuring speed...";
    } else {
      const uint64_t bps = smoothedBps > 0 ? smoothedBps : ((dlBytesTotal * 1000ULL) / dlElapsedMs);
      const uint64_t etaSec = neko::estimateRemainingSeconds(dlElapsedMs, i, pages.size() - i);
      metrics = neko::formatTransferSpeed(bps) + " · ~" + neko::formatEtaDuration(etaSec) + " left";
    }
    {
      RenderLock lock(*this);
      statusDetail = msg;
      statusMetrics = metrics;
      progressDone = static_cast<int>(i);
      progressTotal = static_cast<int>(pages.size());
    }
    requestUpdateAndWait();
    if (pollCancel()) break;

    char tmpPath[80];
    snprintf(tmpPath, sizeof(tmpPath), "%s/p%04u.img", kNekoTmpDir, static_cast<unsigned>(i));

    const uint64_t bytesBefore = pageSession.totalBytesDownloaded();
    const unsigned long pageStartMs = millis();
    bool pageOk = downloadBestPage(pageSession, atHome, i, tmpPath, &cancelled, err, pollCancel, &consecutiveFallbacks);
    if (!pageOk) {
      if (cancelled) break;
      // If Wi-Fi dropped mid-chapter, close TLS, reconnect once, and retry this page.
      if (!isWifiConnected() && !cancelled) {
        pageSession.close();
        if (reconnectWifiForBatch(&cancelled)) {
          pageOk =
              downloadBestPage(pageSession, atHome, i, tmpPath, &cancelled, err, pollCancel, &consecutiveFallbacks);
        }
        if (cancelled) break;
      }
      if (!pageOk) {
        LOG_ERR("NEKO", "Skipping page %u: %s", static_cast<unsigned>(i + 1), err.c_str());
        Storage.remove(tmpPath);
        continue;
      }
    }
    const unsigned long pageMs = std::max<unsigned long>(1, millis() - pageStartMs);
    const uint64_t pageBytes = pageSession.totalBytesDownloaded() - bytesBefore;
    dlElapsedMs += pageMs;
    dlBytesTotal += pageBytes;
    if (pageBytes > 0) {
      const uint64_t instBps = (pageBytes * 1000ULL) / pageMs;
      smoothedBps = (smoothedBps == 0) ? instBps : ((smoothedBps * 3ULL + instBps * 2ULL) / 5ULL);
    }
    downloadedFiles.emplace_back(tmpPath);
  }
  pageSession.close();

  if (cancelled || downloadedFiles.empty()) {
    cleanupTempDir();
    if (cancelled) {
      WiFi.disconnect(true);
      WiFi.mode(WIFI_OFF);
      if (cancelByPowerOrHome) return;
      mappedInput.update(true);
    }
    setError(cancelled ? "Download cancelled" : "Failed to download any chapter pages", State::CHAPTER_LIST);
    return;
  }
  if (!neko::chapterDownloadMeetsCompleteness(downloadedFiles.size(), pages.size())) {
    char msg[96];
    snprintf(msg, sizeof(msg), "Incomplete download (%u/%u pages). Check Wi-Fi and retry.",
             static_cast<unsigned>(downloadedFiles.size()), static_cast<unsigned>(pages.size()));
    cleanupTempDir();
    setError(msg, State::CHAPTER_LIST);
    return;
  }

  // Fetch official MangaDex series cover art once per series while Wi-Fi is still connected.
  ensureSeriesCoverDownloaded(&cancelled, pollCancel);
  if (cancelled) {
    cleanupTempDir();
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    if (cancelByPowerOrHome) return;
    mappedInput.update(true);
    setError("Download cancelled", State::CHAPTER_LIST);
    return;
  }

  // Phase 2: Disconnect Wi-Fi BEFORE image decoding to reclaim ~50+ KB heap on ESP32-C3!
  {
    RenderLock lock(*this);
    state = State::CONVERTING;
    statusDetail = "Closing Wi-Fi & preparing 2x HD converter...";
    statusMetrics.clear();
    progressDone = 0;
    progressTotal = static_cast<int>(downloadedFiles.size());
  }
  requestUpdateAndWait();

  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  delay(60);
  if (pollCancel()) {
    cleanupTempDir();
    if (cancelByPowerOrHome) return;
    mappedInput.update(true);
    setError("Conversion cancelled", State::CHAPTER_LIST);
    return;
  }

  const uint16_t pageW = static_cast<uint16_t>(renderer.getScreenWidth() * 2);
  const uint16_t pageH = static_cast<uint16_t>(renderer.getScreenHeight() * 2);
  const std::string outXtcPath =
      neko::buildChapterXtcPath(selectedManga.title, selectedChapter.chapter, selectedChapter.id);
  const std::string xtcTitle =
      selectedManga.title + " - " + (selectedChapter.chapter.empty() ? "Oneshot" : ("Ch. " + selectedChapter.chapter));

  size_t packedPages = 0;
  const unsigned long packStartMs = millis();
  const bool built = neko::buildChapterXtc(
      downloadedFiles, kNekoTmpBmp, outXtcPath, xtcTitle, "MangaDex / Neko-Lite", pageW, pageH,
      [this, &cancelled, &pollCancel, packStartMs](size_t done, size_t total) {
        if (pollCancel()) return;
        char msg[64];
        snprintf(msg, sizeof(msg), "Packing HD page %u / %u to XTC...", static_cast<unsigned>(done),
                 static_cast<unsigned>(total));
        std::string metrics;
        if (done == 0) {
          metrics = "Preparing 2x HD pages...";
        } else if (done < total) {
          const uint64_t elapsed = std::max<uint64_t>(1, millis() - packStartMs);
          const uint64_t etaSec = neko::estimateRemainingSeconds(elapsed, done, total - done);
          const uint64_t tenths = (elapsed * 10ULL + done * 500ULL) / (done * 1000ULL);
          char mBuf[64];
          snprintf(mBuf, sizeof(mBuf), "%llu.%llu s/pg · ~%s left", static_cast<unsigned long long>(tenths / 10),
                   static_cast<unsigned long long>(tenths % 10), neko::formatEtaDuration(etaSec).c_str());
          metrics = mBuf;
        } else {
          metrics = "Finalizing XTC file...";
        }
        {
          RenderLock lock(*this);
          statusDetail = msg;
          statusMetrics = metrics;
          progressDone = static_cast<int>(done);
          progressTotal = static_cast<int>(total);
        }
        requestUpdateAndWait();
        pollCancel();
      },
      &cancelled, &packedPages, cancelTrampoline, &cancelCtx);

  cleanupTempDir();
  if (!built || packedPages == 0) {
    if (cancelled) {
      if (cancelByPowerOrHome) return;
      mappedInput.update(true);
    }
    setError(cancelled ? "Conversion cancelled" : "Failed converting pages to XTC", State::CHAPTER_LIST);
    return;
  }

  Xtc(outXtcPath, "/.crosspoint").clearCoverCache();
  library::markLibraryIndexDirty();
  scanDownloadedSeries();
  {
    RenderLock lock(*this);
    readyXtcPath = outXtcPath;
    doneHeader = "Chapter Ready";
    doneHeading = "Saved for Offline Reading!";
    char msg[64];
    snprintf(msg, sizeof(msg), "%u pages packed to 2x HD XTC", static_cast<unsigned>(packedPages));
    statusDetail = msg;
    state = State::DONE;
  }
  requestUpdate();
}

void NekoLiteActivity::doDownloadSeries() {
  captureWifiCredentials();

  struct StagedChapter {
    neko::MangaChapter ch;
    std::string outXtcPath;
    std::string tmpDir;
    std::vector<std::string> files;
  };

  bool cancelled = false;
  cancelByPowerOrHome = false;
  lastCancelPollMs = 0;
  bool stoppedForLowSpace = false;
  int savedCount = 0;
  int alreadyOfflineCount = 0;
  int readSkippedCount = 0;
  int seenChapters = 0;
  std::string firstReadyPath;
  unsigned long lastAtHomeMs = 0;
  std::vector<std::string> failedPaths;

  auto recordFailedPath = [&](const std::string& path) {
    if (std::find(failedPaths.begin(), failedPaths.end(), path) == failedPaths.end()) {
      failedPaths.push_back(path);
    }
  };
  auto clearFailedPath = [&](const std::string& path) {
    failedPaths.erase(std::remove(failedPaths.begin(), failedPaths.end(), path), failedPaths.end());
  };

  const uint16_t pageW = static_cast<uint16_t>(renderer.getScreenWidth() * 2);
  const uint16_t pageH = static_cast<uint16_t>(renderer.getScreenHeight() * 2);
  const uint64_t bytesPerChapterEst =
      seriesPlan.bytesPerChapter > 0 ? seriesPlan.bytesPerChapter : (4ULL * 1024ULL * 1024ULL);
  const int targetCap = seriesDownloadMaxChapters;  // 0 = entire series

  auto hasRoomForAnotherChapter = [&]() -> bool {
    refreshSdFreeSpace();
    if (!sdSpaceKnown) return true;
    const uint64_t minRequired = neko::kSdSafetyReserveBytes + bytesPerChapterEst;
    if (sdFreeBytes < minRequired) {
      stoppedForLowSpace = true;
      return false;
    }
    return true;
  };

  auto formatProgressSummary = [&]() -> std::string {
    char buf[96];
    int pos = 0;
    if (targetCap > 0) {
      pos += snprintf(buf + pos, sizeof(buf) - static_cast<size_t>(pos), "Saved: %d/%d", savedCount, targetCap);
    } else {
      pos += snprintf(buf + pos, sizeof(buf) - static_cast<size_t>(pos), "Saved: %d", savedCount);
    }
    if (alreadyOfflineCount > 0 && pos < static_cast<int>(sizeof(buf)) - 1) {
      pos += snprintf(buf + pos, sizeof(buf) - static_cast<size_t>(pos), " · Offline: %d", alreadyOfflineCount);
    }
    if (readSkippedCount > 0 && pos < static_cast<int>(sizeof(buf)) - 1) {
      pos += snprintf(buf + pos, sizeof(buf) - static_cast<size_t>(pos), " · Read: %d", readSkippedCount);
    }
    if (!failedPaths.empty() && pos < static_cast<int>(sizeof(buf)) - 1) {
      snprintf(buf + pos, sizeof(buf) - static_cast<size_t>(pos), " · Failed: %u",
               static_cast<unsigned>(failedPaths.size()));
    }
    return buf;
  };

  auto updateSeriesUi = [&](State st, const std::string& badge, const std::string& detail, int done, int total,
                            const std::string& metrics = "") {
    const std::string sub = formatProgressSummary();
    {
      RenderLock lock(*this);
      state = st;
      statusTitle = selectedManga.title;
      statusBadge = badge;
      statusDetail = detail;
      statusSubDetail = sub;
      statusMetrics = metrics;
      progressDone = done;
      progressTotal = std::max(1, total);
    }
    requestUpdateAndWait();
  };

  uint64_t seriesDlBytes = 0;
  uint64_t seriesDlMs = 0;
  uint64_t seriesSmoothedBps = 0;
  size_t seriesDlPages = 0;
  bool coverChecked = false;

  auto checkCancel = [&]() -> bool { return pollDownloadCancel(cancelled); };
  struct CancelPollCtx {
    NekoLiteActivity* self;
    bool* cancelled;
  } cancelCtx{this, &cancelled};
  auto cancelTrampoline = [](void* raw) -> bool {
    auto* c = static_cast<CancelPollCtx*>(raw);
    return c->self->pollDownloadCancel(*c->cancelled);
  };
  lastCancelPollMs = 0;

  std::vector<std::string> handledPaths;
  std::vector<neko::MangaChapter> chunk;
  chunk.reserve(kSeriesChunkSize);

  auto unhandlePath = [&](const std::string& path) {
    handledPaths.erase(std::remove(handledPaths.begin(), handledPaths.end(), path), handledPaths.end());
  };

  auto processBatch = [&](const std::vector<neko::MangaChapter>& batch, int totalEstimate) {
    if (batch.empty() || cancelled || stoppedForLowSpace) return;
    if (!hasRoomForAnotherChapter()) return;

    std::vector<StagedChapter> staged;
    staged.reserve(batch.size());

    // Ensure Wi-Fi is up before downloading this chunk
    if (!isWifiConnected()) {
      updateSeriesUi(State::DOWNLOADING, "Wi-Fi", "Reconnecting Wi-Fi for next batch...", 0, 1);
      if (!reconnectWifiForBatch(&cancelled)) {
        for (const auto& ch : batch) {
          const std::string p = neko::buildChapterXtcPath(selectedManga.title, ch.chapter, ch.id);
          unhandlePath(p);
          recordFailedPath(p);
        }
        return;
      }
    }

    if (!coverChecked) {
      coverChecked = true;
      ensureSeriesCoverDownloaded(&cancelled, checkCancel);
      if (cancelled) return;
    }

    cleanupTempDir();
    if (!Storage.ensureDirectoryExists(kNekoTmpDir)) {
      for (const auto& ch : batch) {
        const std::string p = neko::buildChapterXtcPath(selectedManga.title, ch.chapter, ch.id);
        unhandlePath(p);
        recordFailedPath(p);
      }
      return;
    }

    for (size_t ci = 0; ci < batch.size() && !cancelled && !stoppedForLowSpace; ++ci) {
      if (checkCancel()) break;
      if (!hasRoomForAnotherChapter()) break;
      const auto& ch = batch[ci];
      const std::string outPath = neko::buildChapterXtcPath(selectedManga.title, ch.chapter, ch.id);
      const uint16_t hdMinW = static_cast<uint16_t>(renderer.getScreenWidth() * 2);
      if (neko::isOfflineChapterComplete(outPath, ch.pages, hdMinW)) {
        if (firstReadyPath.empty()) firstReadyPath = outPath;
        continue;
      }

      if (!isWifiConnected()) {
        updateSeriesUi(State::DOWNLOADING, "Wi-Fi", "Reconnecting Wi-Fi...", 0, 1);
        if (!reconnectWifiForBatch(&cancelled)) {
          unhandlePath(outPath);
          recordFailedPath(outPath);
          break;
        }
      }

      // Respect MangaDex /at-home/server/ rate limit (40 req/min)
      const unsigned long now = millis();
      if (lastAtHomeMs != 0 && (now - lastAtHomeMs) < kAtHomeMinIntervalMs) {
        const unsigned long waitMs = kAtHomeMinIntervalMs - (now - lastAtHomeMs);
        for (unsigned long w = 0; w < waitMs; w += 25) {
          if (checkCancel()) break;
          delay(25);
        }
        if (cancelled) break;
      }
      lastAtHomeMs = millis();

      seenChapters++;
      const int displayGoal = targetCap > 0 ? targetCap : std::max(seenChapters, totalEstimate);
      char badge[32];
      snprintf(badge, sizeof(badge), "Ch %d/%d", seenChapters, std::max(seenChapters, displayGoal));
      const std::string chTag = ch.chapter.empty() ? "Oneshot" : ("Ch. " + ch.chapter);
      updateSeriesUi(State::DOWNLOADING, badge, chTag + " — Contacting server...", 0, std::max<int>(1, ch.pages));
      if (checkCancel()) break;

      // IMPORTANT (ESP32-C3 RAM safety): Never hold a PageSession TLS connection open
      // while calling fetchAtHomeServer(). Each chapter opens and closes its own session.
      neko::AtHomeInfo atHome;
      std::string err;
      if (!neko::fetchAtHomeServer(ch.id, atHome, err, checkCancel)) {
        if (cancelled) break;
        LOG_ERR("NEKO", "Series batch: failed at-home for %s: %s", chTag.c_str(), err.c_str());
        unhandlePath(outPath);
        recordFailedPath(outPath);
        continue;
      }
      const auto& pages = atHome.preferredPages();
      if (pages.empty()) {
        unhandlePath(outPath);
        recordFailedPath(outPath);
        continue;
      }

      char chTmpDir[80];
      snprintf(chTmpDir, sizeof(chTmpDir), "%s/c%u", kNekoTmpDir, static_cast<unsigned>(ci));
      if (!Storage.ensureDirectoryExists(chTmpDir)) {
        unhandlePath(outPath);
        recordFailedPath(outPath);
        continue;
      }

      StagedChapter sc;
      sc.ch = ch;
      sc.outXtcPath = outPath;
      sc.tmpDir = chTmpDir;
      sc.files.reserve(pages.size());

      {
        neko::PageSession pageSession;
        uint64_t chDlMs = 0;
        int chConsecutiveFallbacks = 0;
        const int remChaptersAfter = std::max(0, displayGoal - seenChapters);
        for (size_t pi = 0; pi < pages.size(); ++pi) {
          if (checkCancel()) break;
          char detail[80];
          snprintf(detail, sizeof(detail), "%s — Downloading p. %u/%u...", chTag.c_str(),
                   static_cast<unsigned>(pi + 1), static_cast<unsigned>(pages.size()));
          std::string metrics;
          if (seriesDlPages == 0 || seriesDlMs == 0) {
            metrics = "Measuring speed...";
          } else {
            const uint64_t bps = seriesSmoothedBps > 0 ? seriesSmoothedBps : ((seriesDlBytes * 1000ULL) / seriesDlMs);
            const size_t chRemPages = pages.size() - pi;
            const uint64_t chEtaSec = (pi > 0 && chDlMs > 0)
                                          ? neko::estimateRemainingSeconds(chDlMs, pi, chRemPages)
                                          : neko::estimateRemainingSeconds(seriesDlMs, seriesDlPages, chRemPages);
            if (remChaptersAfter > 0) {
              const size_t avgP = std::max<size_t>(1, seriesPlan.avgPagesPerChapter);
              const size_t totalRemPages = chRemPages + static_cast<size_t>(remChaptersAfter) * avgP;
              const uint64_t totalEtaSec = neko::estimateRemainingSeconds(seriesDlMs, seriesDlPages, totalRemPages);
              metrics = neko::formatTransferSpeed(bps) + " · Ch ~" + neko::formatEtaDuration(chEtaSec) +
                        " · Total ~" + neko::formatEtaDuration(totalEtaSec);
            } else {
              metrics = neko::formatTransferSpeed(bps) + " · ~" + neko::formatEtaDuration(chEtaSec) + " left";
            }
          }
          updateSeriesUi(State::DOWNLOADING, badge, detail, static_cast<int>(pi), static_cast<int>(pages.size()),
                         metrics);
          if (checkCancel()) break;
          char tmpPath[96];
          snprintf(tmpPath, sizeof(tmpPath), "%s/p%04u.img", chTmpDir, static_cast<unsigned>(pi));
          const uint64_t bytesBefore = pageSession.totalBytesDownloaded();
          const unsigned long pageStartMs = millis();
          bool pageOk =
              downloadBestPage(pageSession, atHome, pi, tmpPath, &cancelled, err, checkCancel, &chConsecutiveFallbacks);
          if (!pageOk) {
            if (cancelled) break;
            if (!isWifiConnected() && !cancelled) {
              pageSession.close();
              updateSeriesUi(State::DOWNLOADING, "Wi-Fi", "Reconnecting Wi-Fi...", static_cast<int>(pi),
                             static_cast<int>(pages.size()));
              if (reconnectWifiForBatch(&cancelled)) {
                pageOk = downloadBestPage(pageSession, atHome, pi, tmpPath, &cancelled, err, checkCancel,
                                          &chConsecutiveFallbacks);
              }
              if (cancelled) break;
            }
            if (!pageOk) {
              LOG_ERR("NEKO", "Series batch: skipping %s p.%u: %s", chTag.c_str(), static_cast<unsigned>(pi + 1),
                      err.c_str());
              Storage.remove(tmpPath);
              continue;
            }
          }
          const unsigned long pageMs = std::max<unsigned long>(1, millis() - pageStartMs);
          const uint64_t pageBytes = pageSession.totalBytesDownloaded() - bytesBefore;
          chDlMs += pageMs;
          seriesDlMs += pageMs;
          seriesDlBytes += pageBytes;
          seriesDlPages++;
          if (pageBytes > 0) {
            const uint64_t instBps = (pageBytes * 1000ULL) / pageMs;
            seriesSmoothedBps =
                (seriesSmoothedBps == 0) ? instBps : ((seriesSmoothedBps * 3ULL + instBps * 2ULL) / 5ULL);
          }
          sc.files.emplace_back(tmpPath);
        }
        pageSession.close();
      }

      if (cancelled) {
        Storage.removeDir(chTmpDir);
        break;
      }
      if (neko::chapterDownloadMeetsCompleteness(sc.files.size(), pages.size())) {
        staged.push_back(std::move(sc));
      } else {
        LOG_ERR("NEKO", "Series batch: rejecting incomplete %s (%u/%u pages)", chTag.c_str(),
                static_cast<unsigned>(sc.files.size()), static_cast<unsigned>(pages.size()));
        Storage.removeDir(chTmpDir);
        unhandlePath(outPath);
        recordFailedPath(outPath);
      }
    }

    if (staged.empty()) {
      cleanupTempDir();
      return;
    }

    // Disconnect Wi-Fi before image decoding to reclaim full ESP32-C3 heap
    updateSeriesUi(State::CONVERTING, "Packing", "Closing Wi-Fi & packing HD chapters...", 0,
                   static_cast<int>(staged.size()));
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    delay(60);

    size_t batchTotalPages = 0;
    for (const auto& sc : staged) batchTotalPages += sc.files.size();
    size_t batchDoneBefore = 0;
    const unsigned long batchPackStartMs = millis();

    for (size_t si = 0; si < staged.size() && !cancelled; ++si) {
      if (checkCancel()) break;
      const auto& sc = staged[si];
      const std::string chTag = sc.ch.chapter.empty() ? "Oneshot" : ("Ch. " + sc.ch.chapter);
      const std::string xtcTitle = selectedManga.title + " - " + chTag;
      char badge[32];
      snprintf(badge, sizeof(badge), "Pack %u/%u", static_cast<unsigned>(si + 1), static_cast<unsigned>(staged.size()));

      size_t packedPages = 0;
      const bool built = neko::buildChapterXtc(
          sc.files, kNekoTmpBmp, sc.outXtcPath, xtcTitle, "MangaDex / Neko-Lite", pageW, pageH,
          [&](size_t done, size_t total) {
            if (checkCancel()) return;
            char detail[80];
            snprintf(detail, sizeof(detail), "%s — Packing HD p. %u/%u...", chTag.c_str(),
                     static_cast<unsigned>(done), static_cast<unsigned>(total));
            const size_t overallDone = batchDoneBefore + done;
            std::string metrics;
            if (overallDone == 0) {
              metrics = "Preparing 2x HD pages...";
            } else if (overallDone < batchTotalPages) {
              const uint64_t elapsed = std::max<uint64_t>(1, millis() - batchPackStartMs);
              const uint64_t etaSec = neko::estimateRemainingSeconds(elapsed, overallDone, batchTotalPages - overallDone);
              const uint64_t tenths = (elapsed * 10ULL + overallDone * 500ULL) / (overallDone * 1000ULL);
              char mBuf[64];
              snprintf(mBuf, sizeof(mBuf), "%llu.%llu s/pg · ~%s left", static_cast<unsigned long long>(tenths / 10),
                       static_cast<unsigned long long>(tenths % 10), neko::formatEtaDuration(etaSec).c_str());
              metrics = mBuf;
            } else {
              metrics = "Finalizing XTC...";
            }
            updateSeriesUi(State::CONVERTING, badge, detail, static_cast<int>(done), static_cast<int>(total), metrics);
            checkCancel();
          },
          &cancelled, &packedPages, cancelTrampoline, &cancelCtx);
      batchDoneBefore += sc.files.size();

      // Immediately free SD scratch for this chapter
      Storage.removeDir(sc.tmpDir.c_str());
      if (built && neko::chapterDownloadMeetsCompleteness(packedPages, sc.files.size())) {
        savedCount++;
        Xtc(sc.outXtcPath, "/.crosspoint").clearCoverCache();
        library::markLibraryIndexDirty();
        clearFailedPath(sc.outXtcPath);
        if (firstReadyPath.empty()) firstReadyPath = sc.outXtcPath;
      } else {
        if (built) Storage.remove(sc.outXtcPath.c_str());
        if (!cancelled) {
          unhandlePath(sc.outXtcPath);
          recordFailedPath(sc.outXtcPath);
        }
      }
    }
    cleanupTempDir();
  };

  auto capReached = [&]() -> bool { return targetCap > 0 && (savedCount + static_cast<int>(chunk.size())) >= targetCap; };

  auto enqueueChapters = [&](const std::vector<neko::MangaChapter>& feedPage, int totalEstimate) {
    for (const auto& ch : feedPage) {
      if (cancelled || stoppedForLowSpace || capReached()) break;
      const std::string outPath = neko::buildChapterXtcPath(selectedManga.title, ch.chapter, ch.id);
      // Deduplicate multiple scanlation groups sharing the same chapter number BEFORE
      // checking Storage.exists() so a duplicate scanlation for a chapter we just saved
      // in this run never falsely increments alreadyOfflineCount / readSkippedCount.
      if (std::find(handledPaths.begin(), handledPaths.end(), outPath) != handledPaths.end()) {
        continue;
      }
      const uint16_t hdMinW = static_cast<uint16_t>(renderer.getScreenWidth() * 2);
      if (neko::isOfflineChapterComplete(outPath, ch.pages, hdMinW)) {
        handledPaths.push_back(outPath);
        if (firstReadyPath.empty()) firstReadyPath = outPath;
        alreadyOfflineCount++;
        continue;
      }
      if (seriesDownloadSkipRead && readStore.isReadPath(outPath)) {
        handledPaths.push_back(outPath);
        readSkippedCount++;
        continue;
      }

      handledPaths.push_back(outPath);
      chunk.push_back(ch);
      if (chunk.size() >= kSeriesChunkSize || capReached()) {
        processBatch(chunk, totalEstimate);
        chunk.clear();
      }
    }
  };

  // Page through the MangaDex English chapter feed from offset 0..total until done, capped, cancelled, or low space
  int feedOffset = 0;
  int feedTotal = std::max(chapterTotal, static_cast<int>(chapterList.size()));
  while (!cancelled && !stoppedForLowSpace && !capReached()) {
    if (!hasRoomForAnotherChapter()) break;
    std::vector<neko::MangaChapter> pageChapters;
    if (feedOffset == chapterOffset && !chapterList.empty()) {
      pageChapters = chapterList;
    } else {
      if (!isWifiConnected()) {
        updateSeriesUi(State::DOWNLOADING, "Wi-Fi", "Reconnecting Wi-Fi for chapter list...", 0, 1);
        if (!reconnectWifiForBatch(&cancelled)) break;
      }
      char badge[32];
      snprintf(badge, sizeof(badge), "Feed %d+", feedOffset + 1);
      updateSeriesUi(State::DOWNLOADING, badge, "Fetching next chapter list page...", 0, 1);
      int fetchedTotal = 0;
      std::string err;
      auto st = neko::fetchChapterList(selectedManga.id, kChapterPageSize, feedOffset, pageChapters, fetchedTotal, err,
                                       checkCancel);
      if (cancelled) break;
      if (st != neko::ChapterFeedStatus::OK && !cancelled && !isWifiConnected()) {
        updateSeriesUi(State::DOWNLOADING, "Wi-Fi", "Reconnecting Wi-Fi for chapter list...", 0, 1);
        if (reconnectWifiForBatch(&cancelled)) {
          st = neko::fetchChapterList(selectedManga.id, kChapterPageSize, feedOffset, pageChapters, fetchedTotal, err,
                                      checkCancel);
        }
      }
      if (cancelled || st != neko::ChapterFeedStatus::OK || pageChapters.empty()) {
        break;
      }
      if (fetchedTotal > 0) feedTotal = fetchedTotal;
    }

    enqueueChapters(pageChapters, feedTotal);
    feedOffset += kChapterPageSize;
    if (feedOffset >= feedTotal) break;
  }

  if (!chunk.empty() && !cancelled && !stoppedForLowSpace) {
    processBatch(chunk, feedTotal);
    chunk.clear();
  }

  cleanupTempDir();
  if (cancelled) {
    if (isWifiConnected()) {
      WiFi.disconnect(true);
      WiFi.mode(WIFI_OFF);
    }
    if (cancelByPowerOrHome) return;
    mappedInput.update(true);
  }
  scanDownloadedSeries();

  const int totalSkipped = alreadyOfflineCount + readSkippedCount;
  if (savedCount == 0 && totalSkipped == 0) {
    if (stoppedForLowSpace) {
      setError("Not enough free SD space (64 MB reserve). Delete read chapters in Downloads first.",
               State::CHAPTER_LIST);
    } else {
      setError(cancelled ? "Series download cancelled" : "Could not download any chapters in this series",
               State::CHAPTER_LIST);
    }
    return;
  }

  {
    RenderLock lock(*this);
    readyXtcPath = firstReadyPath;
    if (stoppedForLowSpace) {
      doneHeader = "SD Space Low";
      doneHeading = "Stopped to Keep SD Safe";
    } else if (cancelled) {
      doneHeader = "Download Stopped";
      doneHeading = "Partial Batch Saved";
    } else if (savedCount == 0 && totalSkipped > 0) {
      doneHeader = "Up To Date";
      doneHeading = "All Chapters Read or Offline!";
    } else if (targetCap > 0) {
      doneHeader = "Batch Ready";
      doneHeading = "Batch Saved Offline!";
    } else {
      doneHeader = "Series Ready";
      doneHeading = "Series Saved Offline!";
    }
    char msg[112];
    if (stoppedForLowSpace && sdSpaceKnown) {
      snprintf(msg, sizeof(msg), "%d saved · %s free (delete read ch in Downloads)", savedCount,
               neko::formatByteSize(sdFreeBytes).c_str());
    } else {
      int pos = snprintf(msg, sizeof(msg), "%d chapter%s saved", savedCount, savedCount == 1 ? "" : "s");
      if (alreadyOfflineCount > 0 && pos < static_cast<int>(sizeof(msg)) - 1) {
        pos += snprintf(msg + pos, sizeof(msg) - static_cast<size_t>(pos), " · %d offline", alreadyOfflineCount);
      }
      if (readSkippedCount > 0 && pos < static_cast<int>(sizeof(msg)) - 1) {
        pos += snprintf(msg + pos, sizeof(msg) - static_cast<size_t>(pos), " · %d read", readSkippedCount);
      }
      if (!failedPaths.empty() && pos < static_cast<int>(sizeof(msg)) - 1) {
        snprintf(msg + pos, sizeof(msg) - static_cast<size_t>(pos), " · %u failed",
                 static_cast<unsigned>(failedPaths.size()));
      }
    }
    statusDetail = msg;
    state = State::DONE;
  }
  requestUpdate();
}

void NekoLiteActivity::loop() {
  if (pendingAction != PendingAction::NONE && state == State::LOADING) {
    runPendingAction();
    return;
  }

  const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
  const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
  const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
  const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);

  if (state == State::ERROR) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Back) ||
        mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      if (returnState == State::HOME) {
        scanDownloadedSeries();
      }
      {
        RenderLock lock(*this);
        state = returnState;
      }
      requestUpdate();
    }
    return;
  }

  if (state == State::DONE) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      if (!readyXtcPath.empty()) {
        openXtcInReader(readyXtcPath);
      }
      return;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
      {
        RenderLock lock(*this);
        state = State::CHAPTER_LIST;
      }
      requestUpdate();
    }
    return;
  }

  if (state == State::STREAM_READER) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
      if (streamZoom.zoomed) {
        {
          RenderLock lock(*this);
          streamZoom.exitZoom();
        }
        requestUpdate();
        return;
      }
      Storage.remove(kNekoStreamBmp);
      {
        RenderLock lock(*this);
        streamPageReady = false;
        streamZoom.exitZoom();
        state = State::CHAPTER_LIST;
      }
      requestUpdate();
      return;
    }
    if (mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, kLongPressLabelsMs)) {
      streamIgnoreConfirmRelease = false;
      {
        RenderLock lock(*this);
        neko::cycleAndSaveMangaLabelMode(1);
      }
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      if (streamIgnoreConfirmRelease) {
        streamIgnoreConfirmRelease = false;
        return;
      }
      {
        RenderLock lock(*this);
        if (streamZoom.zoomed) {
          streamZoom.exitZoom();
        } else {
          streamZoom.enterZoom();
        }
      }
      requestUpdate();
      return;
    }

    bool goNext = mappedInput.wasPressed(navDown) || mappedInput.wasPressed(navRight);
    bool goPrev = mappedInput.wasPressed(navUp) || mappedInput.wasPressed(navLeft);
    if (streamZoom.rtlControlsActive()) {
      // RTL zoomed controls: Left-edge & Bottom-Left advance forward (right-to-left across panels).
      std::swap(goNext, goPrev);
    }
    const size_t totalPages = streamAtHome.preferredPages().size();

    if (goNext) {
      neko::GuidedZoomState::StepResult step;
      {
        RenderLock lock(*this);
        step = streamZoom.stepForward();
      }
      if (step == neko::GuidedZoomState::StepResult::RedrawSamePage) {
        requestUpdate();
        return;
      }
      {
        // Zoom steps returned above: a page's dwell runs across its panels, and it ends
        // here, before the next page downloads.
        RenderLock lock(*this);
        streamDwell.leavePage(millis(), true);
      }
      if (streamPageIdx + 1 < totalPages) {
        streamPageIdx++;
        ensureWifiThen(PendingAction::FETCH_STREAM_PAGE, selectedManga.title.c_str(), "Loading next page...");
      } else {
        // End of chapter -> auto-mark read & show the end-of-chapter summary
        const std::string chPath =
            neko::buildChapterXtcPath(selectedManga.title, selectedChapter.chapter, selectedChapter.id);
        if (readStore.setReadPath(chPath, true)) {
          readStore.save();
        }
        enterStreamChapterEnd();
      }
      return;
    }
    if (goPrev) {
      neko::GuidedZoomState::StepResult step;
      {
        RenderLock lock(*this);
        step = streamZoom.stepBack();
      }
      if (step == neko::GuidedZoomState::StepResult::RedrawSamePage) {
        requestUpdate();
        return;
      }
      if (streamPageIdx > 0) {
        streamPageIdx--;
        {
          RenderLock lock(*this);
          streamDwell.leavePage(millis(), false);
        }
        ensureWifiThen(PendingAction::FETCH_STREAM_PAGE, selectedManga.title.c_str(), "Loading previous page...");
      } else {
        {
          RenderLock lock(*this);
          streamZoom.onPrevPageBlocked();
        }
        requestUpdate();
      }
    }
    return;
  }

  if (state == State::STREAM_CHAPTER_END) {
    // As in the stream reader: the side button that turned pages forward (Down, or Up
    // when the chapter ended zoomed in) continues, the other side button returns to the
    // last page, and the front Left/Right move the selection. A page turner's Next
    // click continues and must not also move the selection.
    const auto continueSide = streamEndReversed ? navUp : navDown;
    const auto otherSide = streamEndReversed ? navDown : navUp;
    const bool remoteNext = mappedInput.remoteButton() == RemoteButton::Next;
    chapterend::KeyFrame frame;
    frame.confirmReleased = mappedInput.wasReleased(MappedInputManager::Button::Confirm);
    frame.continuePressed = mappedInput.wasPressed(continueSide) || remoteNext;
    frame.continueReleased = mappedInput.wasReleased(continueSide) || remoteNext;
    frame.previousTriggered = !remoteNext && mappedInput.wasPressed(navLeft);
    frame.nextTriggered = !remoteNext && mappedInput.wasPressed(navRight);
    frame.backShortReleased =
        mappedInput.wasReleased(MappedInputManager::Button::Back) || mappedInput.wasReleased(otherSide);
    const int optionCount = streamEndHasNext() ? 2 : 1;
    switch (chapterend::routeMenuKeys(frame, streamEndContinueArmed)) {
      case chapterend::MenuKey::Activate:
        if (streamEndHasNext() && streamEndSelected == 0) {
          continueToNextChapter();
        } else {
          leaveStreamToChapterList();
        }
        return;
      case chapterend::MenuKey::LastPage:
        // The final page is still decoded on SD: back to it without a download.
        {
          RenderLock lock(*this);
          streamZoom.exitZoom();
          state = State::STREAM_READER;
        }
        requestUpdate();
        return;
      case chapterend::MenuKey::Previous:
        streamEndSelected = (streamEndSelected + optionCount - 1) % optionCount;
        requestUpdate();
        return;
      case chapterend::MenuKey::Next:
        streamEndSelected = (streamEndSelected + 1) % optionCount;
        requestUpdate();
        return;
      case chapterend::MenuKey::None:
        return;
    }
    return;
  }

  if (state == State::CHAPTER_ACTION) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
      {
        RenderLock lock(*this);
        state = State::CHAPTER_LIST;
      }
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navDown)) {
      actionSelected = (actionSelected + 1) % 4;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navUp)) {
      actionSelected = (actionSelected + 3) % 4;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      if (actionSelected == 0) {
        // Streaming picked from the list starts a new session; Continue on the
        // end-of-chapter screen carries it instead.
        streamCarry = chapterend::SessionCarry{};
        ensureWifiThen(PendingAction::START_STREAM, selectedManga.title.c_str(), "Connecting to page server...");
      } else if (actionSelected == 1) {
        ensureWifiThen(PendingAction::DOWNLOAD_CHAPTER, selectedManga.title.c_str(), "Preparing offline download...");
      } else if (actionSelected == 2) {
        const std::string localXtc =
            neko::buildChapterXtcPath(selectedManga.title, selectedChapter.chapter, selectedChapter.id);
        const std::string key = neko::extractMangaKey(localXtc);
        readStore.toggleReadKey(key);
        readStore.save();
        requestUpdate();
      } else {
        toggleSavedSeries(selectedManga.id, selectedManga.title);
        requestUpdate();
      }
    }
    return;
  }

  if (state == State::SERIES_DOWNLOAD_CONFIRM) {
    const int optionCount = static_cast<int>(seriesOptions.size());
    if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
      {
        RenderLock lock(*this);
        state = State::CHAPTER_LIST;
      }
      requestUpdate();
      return;
    }
    if (optionCount == 0) return;
    if (mappedInput.wasPressed(navDown)) {
      seriesConfirmSelected = (seriesConfirmSelected + 1) % optionCount;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navUp)) {
      seriesConfirmSelected = (seriesConfirmSelected + optionCount - 1) % optionCount;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      const auto& opt = seriesOptions[static_cast<size_t>(seriesConfirmSelected)];
      if (opt.kind == SeriesOptionKind::DOWNLOAD_BATCH) {
        seriesDownloadMaxChapters = opt.maxChapters;
        seriesDownloadSkipRead = opt.skipRead;
        ensureWifiThen(PendingAction::DOWNLOAD_SERIES, selectedManga.title.c_str(),
                       opt.maxChapters > 0 ? "Starting chapter batch download..." : "Starting full series download...");
      } else if (opt.kind == SeriesOptionKind::OPEN_DOWNLOADS) {
        readStore.load();
        scanDownloadedSeries(true);
        {
          RenderLock lock(*this);
          state = State::DOWNLOADED_SERIES;
        }
        requestUpdate();
      } else {
        {
          RenderLock lock(*this);
          state = State::CHAPTER_LIST;
        }
        requestUpdate();
      }
    }
    return;
  }

  if (state == State::HOME) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
      finishAfterBackPress();
      return;
    }
    if (mappedInput.wasPressed(navDown)) {
      homeSelected = (homeSelected + 1) % 5;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navUp)) {
      homeSelected = (homeSelected + 4) % 5;
      requestUpdate();
      return;
    }
    if (homeSelected == 4 && (mappedInput.wasPressed(navRight) || mappedInput.wasPressed(navLeft))) {
      neko::cycleAndSaveMangaLabelMode(mappedInput.wasPressed(navLeft) ? -1 : 1);
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      if (homeSelected == 0) {
        launchSearchKeyboard();
      } else if (homeSelected == 1) {
        listMode = ListMode::POPULAR;
        mangaOffset = 0;
        mangaSelected = 0;
        ensureWifiThen(PendingAction::FETCH_MANGA_LIST);
      } else if (homeSelected == 2) {
        listMode = ListMode::SAVED;
        mangaList.clear();
        for (const auto& s : savedLibrary) {
          neko::MangaSummary m;
          m.id = s.id;
          m.title = s.title;
          m.status = "starred";
          mangaList.push_back(std::move(m));
        }
        mangaTotal = static_cast<int>(mangaList.size());
        mangaOffset = 0;
        mangaSelected = 0;
        {
          RenderLock lock(*this);
          state = State::MANGA_LIST;
        }
        requestUpdate();
      } else if (homeSelected == 3) {
        readStore.load();
        scanDownloadedSeries(true);
        {
          RenderLock lock(*this);
          state = State::DOWNLOADED_SERIES;
        }
        requestUpdate();
      } else {
        neko::cycleAndSaveMangaLabelMode(1);
        requestUpdate();
      }
    }
    return;
  }

  if (state == State::MANGA_LIST) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
      scanDownloadedSeries();
      {
        RenderLock lock(*this);
        state = State::HOME;
      }
      requestUpdate();
      return;
    }
    const int count = static_cast<int>(mangaList.size());
    if (count == 0) return;

    if (mappedInput.wasPressed(navDown)) {
      mangaSelected = (mangaSelected + 1) % count;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navUp)) {
      mangaSelected = (mangaSelected + count - 1) % count;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navRight)) {
      const int pageStep = (listMode == ListMode::SEARCH) ? kMangaPageSize : kLatestBrowseBatch;
      if (listMode != ListMode::SAVED && mangaOffset + pageStep < mangaTotal) {
        mangaOffset += pageStep;
        ensureWifiThen(PendingAction::FETCH_MANGA_LIST);
      } else {
        const auto& m = mangaList[static_cast<size_t>(mangaSelected)];
        toggleSavedSeries(m.id, m.title);
        if (listMode == ListMode::SAVED) {
          mangaList.erase(mangaList.begin() + mangaSelected);
          mangaTotal = static_cast<int>(mangaList.size());
          if (mangaSelected >= static_cast<int>(mangaList.size()) && mangaSelected > 0) mangaSelected--;
        }
        requestUpdate();
      }
      return;
    }
    if (mappedInput.wasPressed(navLeft)) {
      const int pageStep = (listMode == ListMode::SEARCH) ? kMangaPageSize : kLatestBrowseBatch;
      if (listMode != ListMode::SAVED && mangaOffset >= pageStep) {
        mangaOffset -= pageStep;
        ensureWifiThen(PendingAction::FETCH_MANGA_LIST);
      } else {
        const auto& m = mangaList[static_cast<size_t>(mangaSelected)];
        toggleSavedSeries(m.id, m.title);
        if (listMode == ListMode::SAVED) {
          mangaList.erase(mangaList.begin() + mangaSelected);
          mangaTotal = static_cast<int>(mangaList.size());
          if (mangaSelected >= static_cast<int>(mangaList.size()) && mangaSelected > 0) mangaSelected--;
        }
        requestUpdate();
      }
      return;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      selectedManga = mangaList[static_cast<size_t>(mangaSelected)];
      chapterOffset = 0;
      chapterSelected = 0;
      ensureWifiThen(PendingAction::FETCH_CHAPTERS);
    }
    return;
  }

  if (state == State::CHAPTER_LIST) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
      {
        RenderLock lock(*this);
        state = State::MANGA_LIST;
      }
      requestUpdate();
      return;
    }
    const int chCount = static_cast<int>(chapterList.size());
    if (chCount == 0) return;
    // Row 0 is "Download All Chapters", rows 1..chCount are the fetched chapters.
    const int totalRows = chCount + 1;
    if (chapterSelected >= totalRows) chapterSelected = totalRows - 1;

    if (mappedInput.wasPressed(navDown)) {
      chapterSelected = (chapterSelected + 1) % totalRows;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navUp)) {
      chapterSelected = (chapterSelected + totalRows - 1) % totalRows;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navRight)) {
      if (chapterOffset + kChapterPageSize < chapterTotal) {
        chapterOffset += kChapterPageSize;
        ensureWifiThen(PendingAction::FETCH_CHAPTERS);
      } else {
        toggleSavedSeries(selectedManga.id, selectedManga.title);
        requestUpdate();
      }
      return;
    }
    if (mappedInput.wasPressed(navLeft)) {
      if (chapterOffset >= kChapterPageSize) {
        chapterOffset -= kChapterPageSize;
        ensureWifiThen(PendingAction::FETCH_CHAPTERS);
      } else {
        toggleSavedSeries(selectedManga.id, selectedManga.title);
        requestUpdate();
      }
      return;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      if (chapterSelected == 0) {
        prepareSeriesDownloadConfirm();
        {
          RenderLock lock(*this);
          state = State::SERIES_DOWNLOAD_CONFIRM;
        }
        requestUpdate();
        return;
      }
      selectedChapter = chapterList[static_cast<size_t>(chapterSelected - 1)];
      const std::string localXtc =
          neko::buildChapterXtcPath(selectedManga.title, selectedChapter.chapter, selectedChapter.id);
      const uint16_t hdMinW = static_cast<uint16_t>(renderer.getScreenWidth() * 2);
      if (neko::isOfflineChapterComplete(localXtc, selectedChapter.pages, hdMinW)) {
        openXtcInReader(localXtc);
      } else {
        actionSelected = 0;
        {
          RenderLock lock(*this);
          state = State::CHAPTER_ACTION;
        }
        requestUpdate();
      }
    }
    return;
  }

  if (state == State::DOWNLOADED_SERIES) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
      {
        RenderLock lock(*this);
        state = State::HOME;
      }
      requestUpdate();
      return;
    }
    const int count = static_cast<int>(downloadedSeries.size());
    if (count == 0) return;
    if (downloadedSeriesSelected >= count) downloadedSeriesSelected = count - 1;

    if (mappedInput.wasPressed(navDown)) {
      downloadedSeriesSelected = (downloadedSeriesSelected + 1) % count;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navUp)) {
      downloadedSeriesSelected = (downloadedSeriesSelected + count - 1) % count;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navLeft) || mappedInput.wasPressed(navRight)) {
      downloadedSeriesActionSelected = 0;
      {
        RenderLock lock(*this);
        state = State::DOWNLOADED_SERIES_ACTION;
      }
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      downloadedChapterSelected = 0;
      scanChaptersForSeries(downloadedSeries[static_cast<size_t>(downloadedSeriesSelected)].series);
      {
        RenderLock lock(*this);
        state = State::DOWNLOADED_CHAPTERS;
      }
      requestUpdate();
    }
    return;
  }

  if (state == State::DOWNLOADED_SERIES_ACTION) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Back) || downloadedSeries.empty()) {
      {
        RenderLock lock(*this);
        state = State::DOWNLOADED_SERIES;
      }
      requestUpdate();
      return;
    }
    const auto& s = downloadedSeries[static_cast<size_t>(downloadedSeriesSelected)];
    const bool hasRead = s.readChapters > 0;
    // Options: [0] Open Chapters, [1?] Delete Read Chapters, [next] Mark All Read/Unread, [last] Delete Entire Series
    const int optCount = hasRead ? 4 : 3;
    if (downloadedSeriesActionSelected >= optCount) downloadedSeriesActionSelected = optCount - 1;

    if (mappedInput.wasPressed(navDown)) {
      downloadedSeriesActionSelected = (downloadedSeriesActionSelected + 1) % optCount;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navUp)) {
      downloadedSeriesActionSelected = (downloadedSeriesActionSelected + optCount - 1) % optCount;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      const std::string seriesName = s.series;
      const std::string dirPath = s.dirPath;
      const bool markAllAsRead = (s.readChapters < s.totalChapters);
      int idx = downloadedSeriesActionSelected;
      if (idx == 0) {
        downloadedChapterSelected = 0;
        scanChaptersForSeries(seriesName);
        {
          RenderLock lock(*this);
          state = State::DOWNLOADED_CHAPTERS;
        }
        requestUpdate();
        return;
      }
      if (hasRead && idx == 1) {
        deleteReadChaptersInSeries(seriesName);
        {
          RenderLock lock(*this);
          state = State::DOWNLOADED_SERIES;
        }
        requestUpdate();
        return;
      }
      const int markIdx = hasRead ? 2 : 1;
      if (idx == markIdx) {
        markAllChaptersInSeries(seriesName, markAllAsRead);
        {
          RenderLock lock(*this);
          state = State::DOWNLOADED_SERIES;
        }
        requestUpdate();
        return;
      }
      // Delete entire series folder from SD and clear its read history so re-downloads start clean.
      Storage.removeDir(dirPath.c_str());
      library::markLibraryIndexDirty();
      if (readStore.clearSeries(seriesName) > 0) {
        readStore.save();
      }
      scanDownloadedSeries(true);
      {
        RenderLock lock(*this);
        state = State::DOWNLOADED_SERIES;
      }
      requestUpdate();
    }
    return;
  }

  if (state == State::DOWNLOADED_CHAPTERS) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
      activeSeriesChapters.clear();
      activeSeriesChapters.shrink_to_fit();
      scanDownloadedSeries();
      {
        RenderLock lock(*this);
        state = State::DOWNLOADED_SERIES;
      }
      requestUpdate();
      return;
    }
    const int count = static_cast<int>(activeSeriesChapters.size());
    if (count == 0) return;
    if (downloadedChapterSelected >= count) downloadedChapterSelected = count - 1;

    if (mappedInput.wasPressed(navDown)) {
      downloadedChapterSelected = (downloadedChapterSelected + 1) % count;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navUp)) {
      downloadedChapterSelected = (downloadedChapterSelected + count - 1) % count;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navRight)) {
      // Quick one-tap toggle Read / Unread on the selected offline chapter
      auto& dc = activeSeriesChapters[static_cast<size_t>(downloadedChapterSelected)];
      dc.isRead = readStore.toggleReadKey(neko::makeMangaKey(dc.series, dc.filename));
      readStore.save();
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navLeft)) {
      downloadedChapterActionSelected = 0;
      {
        RenderLock lock(*this);
        state = State::DOWNLOADED_CHAPTER_ACTION;
      }
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      openXtcInReader(activeSeriesChapters[static_cast<size_t>(downloadedChapterSelected)].fullPath);
    }
    return;
  }

  if (state == State::DOWNLOADED_CHAPTER_ACTION) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Back) || activeSeriesChapters.empty()) {
      {
        RenderLock lock(*this);
        state = State::DOWNLOADED_CHAPTERS;
      }
      requestUpdate();
      return;
    }
    if (downloadedChapterSelected >= static_cast<int>(activeSeriesChapters.size())) {
      downloadedChapterSelected = static_cast<int>(activeSeriesChapters.size()) - 1;
    }
    int readInSeries = 0;
    for (const auto& c : activeSeriesChapters) {
      if (c.isRead) readInSeries++;
    }
    bool anyUnreadUpToHere = false;
    for (int i = 0; i <= downloadedChapterSelected; ++i) {
      if (!activeSeriesChapters[static_cast<size_t>(i)].isRead) {
        anyUnreadUpToHere = true;
        break;
      }
    }
    // Dynamic actions: Read, Toggle Read/Unread, [Mark 1..Here Read], Delete This Chapter, [Delete All Read]
    const int optCount = 3 + (anyUnreadUpToHere ? 1 : 0) + (readInSeries > 0 ? 1 : 0);
    if (downloadedChapterActionSelected >= optCount) downloadedChapterActionSelected = optCount - 1;

    if (mappedInput.wasPressed(navDown)) {
      downloadedChapterActionSelected = (downloadedChapterActionSelected + 1) % optCount;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navUp)) {
      downloadedChapterActionSelected = (downloadedChapterActionSelected + optCount - 1) % optCount;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      auto& dc = activeSeriesChapters[static_cast<size_t>(downloadedChapterSelected)];
      int slot = 0;
      if (downloadedChapterActionSelected == slot++) {
        openXtcInReader(dc.fullPath);
        return;
      }
      if (downloadedChapterActionSelected == slot++) {
        dc.isRead = readStore.toggleReadKey(neko::makeMangaKey(dc.series, dc.filename));
        readStore.save();
        {
          RenderLock lock(*this);
          state = State::DOWNLOADED_CHAPTERS;
        }
        requestUpdate();
        return;
      }
      if (anyUnreadUpToHere && downloadedChapterActionSelected == slot++) {
        bool changed = false;
        for (int i = 0; i <= downloadedChapterSelected; ++i) {
          auto& item = activeSeriesChapters[static_cast<size_t>(i)];
          if (readStore.setReadKey(neko::makeMangaKey(item.series, item.filename), true)) {
            changed = true;
          }
          item.isRead = true;
        }
        if (changed) readStore.save();
        {
          RenderLock lock(*this);
          state = State::DOWNLOADED_CHAPTERS;
        }
        requestUpdate();
        return;
      }
      if (downloadedChapterActionSelected == slot++) {
        const std::string path = dc.fullPath;
        const std::string series = dc.series;
        Storage.remove(path.c_str());
        library::markLibraryIndexDirty();
        scanChaptersForSeries(series);
        rebuildChapterDownloadedCache();
        if (activeSeriesChapters.empty()) {
          const std::string dirPath = std::string(kMangaRootDir) + "/" + series;
          Storage.removeDir(dirPath.c_str());
          scanDownloadedSeries(true);
          {
            RenderLock lock(*this);
            state = State::DOWNLOADED_SERIES;
          }
        } else {
          {
            RenderLock lock(*this);
            state = State::DOWNLOADED_CHAPTERS;
          }
        }
        requestUpdate();
        return;
      }
      // Delete all read chapters in this series
      const std::string series = dc.series;
      deleteReadChaptersInSeries(series);
      {
        RenderLock lock(*this);
        state = activeSeriesChapters.empty() ? State::DOWNLOADED_SERIES : State::DOWNLOADED_CHAPTERS;
      }
      requestUpdate();
    }
    return;
  }
}

void NekoLiteActivity::drawStreamOverlays(const bool isGrayDifferentialPass) const {
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  const bool isZoomed = streamZoom.zoomed;
  const bool isAutoZoomOverview = !isZoomed && streamZoom.autoZoomOnNext;
  const bool rtlActive = streamZoom.rtlControlsActive();

  // Crisp 2x minimap in top-right corner when zoomed
  if (isZoomed) {
    const auto vp = neko::ZoomViewport::forZone(streamZoom.zone, static_cast<uint16_t>(screenW * 2),
                                                static_cast<uint16_t>(screenH * 2));
    const int boxW = 24;
    const int boxH = 34;
    const int x0 = screenW - boxW - 10;
    const int y0 = 10;
    if (isGrayDifferentialPass) {
      renderer.fillRect(x0 - 2, y0 - 2, boxW + 4, boxH + 4, true);
    } else {
      renderer.fillRect(x0 - 2, y0 - 2, boxW + 4, boxH + 4, false);
      renderer.drawRect(x0, y0, boxW, boxH, true);
      const int subW = boxW / 2;
      const int subH = boxH / 2;
      const int sx = x0 + (vp.col == 0 ? 0 : (vp.col == 1 ? (boxW - subW) / 2 : (boxW - subW)));
      const int sy = y0 + (vp.row == 0 ? 0 : (vp.row == 1 ? (boxH - subH) / 2 : (boxH - subH)));
      renderer.fillRect(sx + 1, sy + 1, subW - 2, subH - 2, true);
    }
  }

  const auto labelMode = neko::getMangaLabelMode();
  if (labelMode == neko::MangaLabelMode::OFF) {
    return;
  }

  // Subtle page & Wi-Fi indicator pill at top-left (zero overlap with bottom guides)
  char badge[48];
  snprintf(badge, sizeof(badge), "%u/%u%s · Wi-Fi", static_cast<unsigned>(streamPageIdx + 1),
           static_cast<unsigned>(streamAtHome.preferredPages().size()), isZoomed ? " · 2x" : "");
  const int bw = renderer.getTextWidth(SMALL_FONT_ID, badge) + 14;
  const int bh = renderer.getLineHeight(SMALL_FONT_ID) + 6;
  const int bx = 10;
  const int by = 10;
  if (isGrayDifferentialPass) {
    renderer.fillRect(bx, by, bw, bh, true);
  } else {
    renderer.fillRect(bx, by, bw, bh, false);
    renderer.drawRect(bx, by, bw, bh, true);
    renderer.drawText(SMALL_FONT_ID, bx + 7, by + 3, badge, true);
  }

  // Reading control labels: Compact / Bottom Row (regular reader styles) or Full text labels
  if (labelMode == neko::MangaLabelMode::COMPACT || labelMode == neko::MangaLabelMode::BOTTOM_ROW) {
    const auto confirmIcon = isZoomed ? neko::MangaConfirmIcon::ZOOM_OUT : neko::MangaConfirmIcon::ZOOM_IN;
    neko::drawCompactOrAlignedMangaGuides(renderer, mappedInput, labelMode, confirmIcon, isGrayDifferentialPass);
    return;
  }

  const char* backLabel = isZoomed ? "1x" : "Back";
  const char* confirmLabel = isZoomed ? "1x" : "2x Zoom";
  const char* leftLabel = rtlActive ? "<" : "Prev";
  const char* rightLabel = rtlActive ? ">" : "Next";
  const char* sideLeft = "<";
  const char* sideRight = ">";
  const bool sideHoriz = mappedInput.usesHorizontalSideButtonsInMenus();
  const auto hints = mappedInput.mapMenuHints(backLabel, confirmLabel, sideHoriz ? leftLabel : sideLeft,
                                              sideHoriz ? rightLabel : sideRight, sideHoriz ? sideLeft : leftLabel,
                                              sideHoriz ? sideRight : rightLabel);
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  if (isGrayDifferentialPass) {
    const int sbw = UITheme::getInstance().getMetrics().sideButtonHintsWidth + 6;
    if (mappedInput.hasEdgeSideButtons()) {
      renderer.fillRect(0, 150, sbw, 90, true);
      renderer.fillRect(screenW - sbw, 150, sbw, 90, true);
    } else {
      renderer.fillRect(screenW - sbw, 300, sbw, 220, true);
    }
  } else {
    GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  }
}

void NekoLiteActivity::renderStreamedBmpPage() const {
  renderer.clearScreen();
  HalFile bmp;
  if (!streamPageReady || !Storage.openFileForRead("NEKO", kNekoStreamBmp, bmp)) {
    renderer.drawCenteredText(UI_12_FONT_ID, 300, "Could not render streamed page", true, EpdFontFamily::BOLD);
    renderer.displayBuffer();
    return;
  }

  uint8_t hdr[54];
  if (bmp.read(hdr, sizeof(hdr)) != static_cast<int>(sizeof(hdr)) || hdr[0] != 'B' || hdr[1] != 'M') {
    bmp.close();
    renderer.displayBuffer();
    return;
  }

  const uint32_t pixelOffset = readLE32(hdr + 10);
  const int32_t bmpW = readLE32Signed(hdr + 18);
  const int32_t bmpHSigned = readLE32Signed(hdr + 22);
  const uint16_t bpp = readLE16(hdr + 28);
  const bool topDown = bmpHSigned < 0;
  const int32_t bmpH = topDown ? -bmpHSigned : bmpHSigned;

  if (bpp != 1 || bmpW <= 0 || bmpH <= 0 || bmpW > 4096 || bmpH > 4096) {
    bmp.close();
    renderer.displayBuffer();
    return;
  }

  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  const size_t bmpRowBytes = static_cast<size_t>(((bmpW + 31) / 32) * 4);
  const bool isHighRes2x = (bmpW > screenW || bmpH > screenH);

  if (isHighRes2x) {
    const int canvas2xW = screenW * 2;
    const int canvas2xH = screenH * 2;
    const int padLeft2x = std::max<int>(0, (canvas2xW - static_cast<int>(bmpW)) / 2);
    const int padTop2x = std::max<int>(0, (canvas2xH - static_cast<int>(bmpH)) / 2);

    if (streamZoom.zoomed) {
      // True native 2x zoom: read 1:1 pixels directly from the 2x-resolution BMP!
      auto rowBuf = makeUniqueNoThrow<uint8_t[]>(bmpRowBytes);
      if (!rowBuf) {
        bmp.close();
        renderer.displayBuffer();
        return;
      }
      const auto vp = neko::ZoomViewport::forZone(streamZoom.zone, static_cast<uint16_t>(canvas2xW),
                                                  static_cast<uint16_t>(canvas2xH));
      for (int dy = 0; dy < screenH; ++dy) {
        const int sy = static_cast<int>(vp.srcY) + dy - padTop2x;
        if (sy < 0 || sy >= bmpH) continue;
        const int fileRow = topDown ? sy : (bmpH - 1 - sy);
        if (!bmp.seek(static_cast<size_t>(pixelOffset) + static_cast<size_t>(fileRow) * bmpRowBytes)) break;
        if (bmp.read(rowBuf.get(), bmpRowBytes) != static_cast<int>(bmpRowBytes)) break;
        for (int dx = 0; dx < screenW; ++dx) {
          const int sx = static_cast<int>(vp.srcX) + dx - padLeft2x;
          if (sx < 0 || sx >= bmpW) continue;
          const uint8_t bit = (rowBuf[sx >> 3] >> (7 - (sx & 7))) & 1U;
          if (bit == 0) {
            renderer.drawPixel(dx, dy, true);
          }
        }
      }
      bmp.close();
      drawStreamOverlays(false);
      renderer.displayBufferScrub();
      return;
    }

    // 1x full-page view of 2x BMP -> crisp 4-level e-ink grayscale!
    auto twoRows = makeUniqueNoThrow<uint8_t[]>(bmpRowBytes * 2);
    if (!twoRows) {
      bmp.close();
      renderer.displayBuffer();
      return;
    }
    uint8_t* row0 = twoRows.get();
    uint8_t* row1 = row0 + bmpRowBytes;
    const bool directGray = renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Direct).supported();
    const bool absolute = directGray || renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Absolute).supported();

    auto readBmpRow = [&](int sy, uint8_t* dst) -> bool {
      if (sy < 0 || sy >= bmpH) return false;
      const int fileRow = topDown ? sy : (bmpH - 1 - sy);
      if (!bmp.seek(static_cast<size_t>(pixelOffset) + static_cast<size_t>(fileRow) * bmpRowBytes)) return false;
      return bmp.read(dst, bmpRowBytes) == static_cast<int>(bmpRowBytes);
    };

    auto drawDownsampledPass = [&](const GfxRenderer::RenderMode mode) {
      const bool isBw = (mode == GfxRenderer::BW);
      const bool isMsb = (mode == GfxRenderer::GRAYSCALE_MSB);
      for (int dy = 0; dy < screenH; ++dy) {
        const int sy0 = dy * 2 - padTop2x;
        const int sy1 = sy0 + 1;
        const bool has0 = readBmpRow(sy0, row0);
        const bool has1 = readBmpRow(sy1, row1);
        if (!has0 && !has1) continue;
        for (int dx = 0; dx < screenW; ++dx) {
          const int sx0 = dx * 2 - padLeft2x;
          const int sx1 = sx0 + 1;
          uint8_t blackCount = 0;
          if (has0) {
            if (sx0 >= 0 && sx0 < bmpW && (((row0[sx0 >> 3] >> (7 - (sx0 & 7))) & 1U) == 0)) blackCount++;
            if (sx1 >= 0 && sx1 < bmpW && (((row0[sx1 >> 3] >> (7 - (sx1 & 7))) & 1U) == 0)) blackCount++;
          }
          if (has1) {
            if (sx0 >= 0 && sx0 < bmpW && (((row1[sx0 >> 3] >> (7 - (sx0 & 7))) & 1U) == 0)) blackCount++;
            if (sx1 >= 0 && sx1 < bmpW && (((row1[sx1 >> 3] >> (7 - (sx1 & 7))) & 1U) == 0)) blackCount++;
          }
          if (blackCount == 0) continue;
          const uint8_t level = neko::mapBlackCoverageToGrayLevel(blackCount, 4);
          if (isBw) {
            renderer.drawPixel(dx, dy, true);
          } else {
            const auto px = grayPlanePixel(level, isMsb, absolute);
            if (px.write && (!absolute || px.black)) renderer.drawPixel(dx, dy, px.black);
          }
        }
      }
    };

    if (directGray && renderer.displayGrayscaleBase(HalDisplay::GrayscaleMode::Direct, HalDisplay::FAST_REFRESH)) {
      for (const auto mode : {GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
        renderer.clearScreen(0xFF);
        renderer.setRenderMode(mode);
        drawDownsampledPass(mode);
        drawStreamOverlays(false);
        if (mode == GfxRenderer::GRAYSCALE_LSB) {
          renderer.copyGrayscaleLsbBuffers();
        } else {
          renderer.copyGrayscaleMsbBuffers();
        }
      }
      renderer.displayGrayBuffer();
      renderer.setRenderMode(GfxRenderer::BW);
      bmp.close();
      return;
    }

    renderer.setRenderMode(GfxRenderer::BW);
    renderer.clearScreen();
    drawDownsampledPass(GfxRenderer::BW);
    drawStreamOverlays(false);
    if (absolute) {
      if (!renderer.displayGrayscaleBase(HalDisplay::GrayscaleMode::Absolute, HalDisplay::FAST_REFRESH)) {
        bmp.close();
        renderer.displayBuffer();
        return;
      }
    } else if (renderer.grayscaleCapabilities().base == HalDisplay::GrayscaleBase::Combined) {
      renderer.displayGrayscaleBase(HalDisplay::HALF_REFRESH);
    } else {
      renderer.displayBuffer(HalDisplay::HALF_REFRESH);
      renderer.preconditionGrayscale();
    }

    const bool bwStored = renderer.storeBwBuffer();
    for (const auto mode : {GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
      renderer.clearScreen(absolute ? 0xFF : 0x00);
      renderer.setRenderMode(mode);
      drawDownsampledPass(mode);
      drawStreamOverlays(!absolute);
      if (mode == GfxRenderer::GRAYSCALE_LSB) {
        renderer.copyGrayscaleLsbBuffers();
      } else {
        renderer.copyGrayscaleMsbBuffers();
      }
    }

    renderer.displayGrayBuffer();

    renderer.setRenderMode(GfxRenderer::BW);
    if (bwStored) {
      renderer.restoreBwBuffer(true);
    } else {
      renderer.clearScreen();
      drawDownsampledPass(GfxRenderer::BW);
      drawStreamOverlays(false);
      renderer.cleanupGrayscaleWithFrameBuffer();
    }
    bmp.close();
    return;
  }

  // Fallback path when BMP was decoded at 1x resolution
  auto rowBuf = makeUniqueNoThrow<uint8_t[]>(bmpRowBytes);
  if (!rowBuf) {
    bmp.close();
    renderer.displayBuffer();
    return;
  }

  const int padLeft = std::max<int>(0, (screenW - static_cast<int>(bmpW)) / 2);
  const int padTop = std::max<int>(0, (screenH - static_cast<int>(bmpH)) / 2);

  if (!streamZoom.zoomed) {
    const int drawH = std::min<int>(bmpH, screenH);
    const int drawW = std::min<int>(bmpW, screenW);
    for (int sy = 0; sy < drawH; ++sy) {
      const int fileRow = topDown ? sy : (bmpH - 1 - sy);
      if (!bmp.seek(static_cast<size_t>(pixelOffset) + static_cast<size_t>(fileRow) * bmpRowBytes)) break;
      if (bmp.read(rowBuf.get(), bmpRowBytes) != static_cast<int>(bmpRowBytes)) break;
      const int dy = padTop + sy;
      for (int sx = 0; sx < drawW; ++sx) {
        const uint8_t bit = (rowBuf[sx >> 3] >> (7 - (sx & 7))) & 1U;
        if (bit == 0) {
          renderer.drawPixel(padLeft + sx, dy, true);
        }
      }
    }
  } else {
    const auto vp = neko::ZoomViewport::forZone(streamZoom.zone, static_cast<uint16_t>(screenW),
                                                static_cast<uint16_t>(screenH));
    int lastLoadedSy = -1;
    for (int dy = 0; dy < screenH; ++dy) {
      const int pageY = static_cast<int>(vp.srcY) + (dy >> 1);
      const int sy = pageY - padTop;
      if (sy < 0 || sy >= bmpH) continue;
      if (sy != lastLoadedSy) {
        const int fileRow = topDown ? sy : (bmpH - 1 - sy);
        if (!bmp.seek(static_cast<size_t>(pixelOffset) + static_cast<size_t>(fileRow) * bmpRowBytes)) break;
        if (bmp.read(rowBuf.get(), bmpRowBytes) != static_cast<int>(bmpRowBytes)) break;
        lastLoadedSy = sy;
      }
      for (int dx = 0; dx < screenW; ++dx) {
        const int pageX = static_cast<int>(vp.srcX) + (dx >> 1);
        const int sx = pageX - padLeft;
        if (sx < 0 || sx >= bmpW) continue;
        const uint8_t bit = (rowBuf[sx >> 3] >> (7 - (sx & 7))) & 1U;
        if (bit == 0) {
          renderer.drawPixel(dx, dy, true);
        }
      }
    }
  }
  bmp.close();

  drawStreamOverlays(false);
  renderer.displayBufferScrub();
}

void NekoLiteActivity::drawHeader(const Rect& safe, const char* title, const std::string& rightBadge) const {
  const int headerY = safe.y + 8;
  const int contentW = safe.width - kOuterX * 2;
  const int badgeW = rightBadge.empty() ? 0 : renderer.getTextWidth(SMALL_FONT_ID, rightBadge.c_str()) + 12;
  const std::string truncTitle =
      renderer.truncatedText(UI_12_FONT_ID, title, contentW - badgeW, EpdFontFamily::BOLD);
  renderer.drawText(UI_12_FONT_ID, safe.x + kOuterX, headerY, truncTitle.c_str(), true, EpdFontFamily::BOLD);
  if (!rightBadge.empty()) {
    const int bw = renderer.getTextWidth(SMALL_FONT_ID, rightBadge.c_str());
    renderer.drawText(SMALL_FONT_ID, safe.x + safe.width - kOuterX - bw, headerY + 6, rightBadge.c_str(), true);
  }
  const int divY = headerY + renderer.getLineHeight(UI_12_FONT_ID) + 10;
  renderer.drawLine(safe.x + kOuterX, divY, safe.x + safe.width - kOuterX, divY, true);
}

void NekoLiteActivity::drawMenuButtonHints(const char* backLabel, const char* confirmLabel, const char* auxLeft,
                                           const char* auxRight) const {
  const bool sideHoriz = mappedInput.usesHorizontalSideButtonsInMenus();
  const auto hints = mappedInput.mapMenuHints(backLabel, confirmLabel, sideHoriz ? "Up" : "^", sideHoriz ? "Down" : "v",
                                              auxLeft, auxRight);
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
}

void NekoLiteActivity::render(RenderLock&&) {
  if (state == State::STREAM_READER) {
    renderStreamedBmpPage();
    streamDwell.pageShown(millis());
    return;
  }

  renderer.clearScreen();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int contentW = safe.width - kOuterX * 2;
  const int bodyTop = safe.y + 8 + renderer.getLineHeight(UI_12_FONT_ID) + 22;
  const int bodyBottom = safe.y + safe.height - 54;

  if (state == State::STREAM_CHAPTER_END) {
    drawHeader(safe, selectedManga.title.c_str(), "");
    int y = bodyTop;
    UITheme::drawCenteredText(renderer, safe, UI_12_FONT_ID, y, tr(STR_EOB_END_OF_CHAPTER), true, EpdFontFamily::BOLD);
    y += renderer.getLineHeight(UI_12_FONT_ID) + 4;
    const std::string finished =
        renderer.truncatedText(UI_10_FONT_ID, formatChapterRowLabel(selectedChapter).c_str(), contentW);
    UITheme::drawCenteredText(renderer, safe, UI_10_FONT_ID, y, finished.c_str());
    y += renderer.getLineHeight(UI_10_FONT_ID) + 18;
    chapterend::drawSummary(renderer, safe, y, streamEndLines);
    y += chapterend::summaryHeight(renderer, streamEndLines) + 24;

    const bool hasNext = streamEndHasNext();
    const int optionCount = hasNext ? 2 : 1;
    const int rowH = 58;
    for (int i = 0; i < optionCount && y + rowH <= bodyBottom + 6; ++i) {
      const bool sel = i == streamEndSelected;
      const bool isNext = hasNext && i == 0;
      if (sel) {
        renderer.fillRoundedRect(safe.x + kOuterX, y, contentW, rowH - 6, 8, Color::Black);
      } else {
        renderer.drawRoundedRect(safe.x + kOuterX, y, contentW, rowH - 6, 2, 8, true);
      }
      const char* title = isNext ? tr(STR_CHAPTER_END_NEXT_CHAPTER) : tr(STR_CHAPTER_END_BACK_TO_CHAPTERS);
      const std::string label = renderer.truncatedText(UI_10_FONT_ID, title, contentW - 24, EpdFontFamily::BOLD);
      renderer.drawText(UI_10_FONT_ID, safe.x + kOuterX + 12, y + 6, label.c_str(), !sel, EpdFontFamily::BOLD);
      if (isNext && streamNextIndex < chapterList.size()) {
        const std::string next = renderer.truncatedText(
            SMALL_FONT_ID, formatChapterRowLabel(chapterList[streamNextIndex]).c_str(), contentW - 24);
        renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX + 12, y + 32, next.c_str(), !sel);
      }
      y += rowH;
    }

    const bool onNext = hasNext && streamEndSelected == 0;
    // Side buttons: Continue on the one that was turning pages forward, Last page on the
    // other; front Left/Right move the selection (see the STREAM_CHAPTER_END input).
    const char* continueLabel = onNext ? tr(STR_EOB_CONTINUE) : tr(STR_SELECT);
    const char* upLabel = streamEndReversed ? continueLabel : tr(STR_EOB_LAST_PAGE);
    const char* downLabel = streamEndReversed ? tr(STR_EOB_LAST_PAGE) : continueLabel;
    const auto hints = mappedInput.mapMenuHints(tr(STR_BACK), tr(STR_OPEN), upLabel, downLabel, tr(STR_DIR_UP),
                                                tr(STR_DIR_DOWN));
    GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
    GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
    renderer.displayBuffer();
    return;
  }

  if (state == State::HOME) {
    char badge[32];
    snprintf(badge, sizeof(badge), "%d ch · %u *", totalDownloadedChapters,
             static_cast<unsigned>(savedLibrary.size()));
    drawHeader(safe, "Neko-Lite", badge);

    renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX, bodyTop, "HD manga streaming & offline 2x zoom (.xtc)", true);

    struct HomeRow {
      std::string title;
      std::string sub;
    };
    char savedSub[48];
    snprintf(savedSub, sizeof(savedSub), "%u starred series saved on SD", static_cast<unsigned>(savedLibrary.size()));
    char dlSub[72];
    if (downloadedSeries.empty()) {
      snprintf(dlSub, sizeof(dlSub), "0 offline chapters (/Manga)");
    } else if (sdSpaceKnown) {
      snprintf(dlSub, sizeof(dlSub), "%u series · %d ch (%s) · %s free",
               static_cast<unsigned>(downloadedSeries.size()), totalDownloadedChapters,
               neko::formatByteSize(totalMangaBytes).c_str(), neko::formatByteSize(sdFreeBytes).c_str());
    } else {
      snprintf(dlSub, sizeof(dlSub), "%u series · %d ch (%s)", static_cast<unsigned>(downloadedSeries.size()),
               totalDownloadedChapters, neko::formatByteSize(totalMangaBytes).c_str());
    }

    const auto labelMode = neko::getMangaLabelMode();
    const std::string labelTitle = std::string("Reading Labels: ") + neko::mangaLabelModeName(labelMode);
    const HomeRow rows[5] = {
        {"Search MangaDex...", searchQuery.empty() ? "Find any manga by title (Wi-Fi)" : ("Last: " + searchQuery)},
        {"Latest Readable (EN)", "Directly hosted English chapters (Wi-Fi)"},
        {"Starred Books", savedSub},
        {"Downloads", dlSub},
        {labelTitle, neko::mangaLabelModeSubtitle(labelMode)},
    };

    const int cardH = 74;
    const int cardGap = 11;
    int y = bodyTop + 28;
    for (int i = 0; i < 5; ++i) {
      const bool sel = (i == homeSelected);
      const bool fg = efficientui::drawSelectableCard(renderer, safe.x + kOuterX, y, contentW, cardH, 10, sel,
                                                      /*drawUnselectedBorder=*/true, /*unselectedBorderWidth=*/2);
      renderer.drawText(UI_12_FONT_ID, safe.x + kOuterX + 18, y + 11, rows[i].title.c_str(), fg, EpdFontFamily::BOLD);
      const std::string sub = renderer.truncatedText(SMALL_FONT_ID, rows[i].sub.c_str(), contentW - 36);
      renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX + 18, y + 43, sub.c_str(), fg);
      y += cardH + cardGap;
    }

    drawMenuButtonHints("Back", homeSelected == 4 ? "Toggle" : "Open");
    renderer.displayBuffer();
    return;
  }

  if (state == State::MANGA_LIST) {
    const char* title = (listMode == ListMode::SEARCH)    ? "Search Results"
                        : (listMode == ListMode::POPULAR) ? "Latest Readable"
                                                          : "Starred Books";
    char badge[32];
    snprintf(badge, sizeof(badge), "%d-%d / %d", mangaList.empty() ? 0 : mangaOffset + 1,
             mangaOffset + static_cast<int>(mangaList.size()), mangaTotal);
    drawHeader(safe, title, badge);

    if (mangaList.empty()) {
      renderer.drawCenteredText(UI_12_FONT_ID, bodyTop + 80, "No starred books yet", true);
      renderer.drawCenteredText(SMALL_FONT_ID, bodyTop + 120, "Search or browse Popular, then Star any series.", true);
    } else {
      const int rowH = 62;
      const int maxVisible = std::max(1, (bodyBottom - bodyTop) / rowH);
      const int startIdx = (mangaSelected / maxVisible) * maxVisible;
      const int endIdx = std::min<int>(static_cast<int>(mangaList.size()), startIdx + maxVisible);

      int y = bodyTop;
      for (int i = startIdx; i < endIdx; ++i) {
        const auto& m = mangaList[static_cast<size_t>(i)];
        const bool sel = (i == mangaSelected);
        const bool fg = efficientui::drawSelectableCard(renderer, safe.x + kOuterX, y, contentW, rowH - 6, 8, sel,
                                                        /*drawUnselectedBorder=*/false);
        if (!sel) {
          renderer.drawLine(safe.x + kOuterX, y + rowH - 4, safe.x + safe.width - kOuterX, y + rowH - 4, true);
        }
        const bool saved = isSavedSeries(m.id);
        std::string titleLine = saved ? ("* " + m.title) : m.title;
        titleLine = renderer.truncatedText(UI_10_FONT_ID, titleLine.c_str(), contentW - 24, EpdFontFamily::BOLD);
        renderer.drawText(UI_10_FONT_ID, safe.x + kOuterX + 12, y + 6, titleLine.c_str(), fg, EpdFontFamily::BOLD);

        char meta[48];
        if (m.year > 0) {
          snprintf(meta, sizeof(meta), "%s · %u%s", m.status.empty() ? "manga" : m.status.c_str(),
                   static_cast<unsigned>(m.year), saved ? " · Starred" : "");
        } else {
          snprintf(meta, sizeof(meta), "%s%s", m.status.empty() ? "manga" : m.status.c_str(),
                   saved ? " · Starred" : "");
        }
        renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX + 12, y + 32, meta, fg);
        y += rowH;
      }
    }

    drawMenuButtonHints("Back", "Open", listMode == ListMode::SAVED ? "Unstar" : "<",
                        listMode == ListMode::SAVED ? "Unstar" : "Star/>");
    renderer.displayBuffer();
    return;
  }

  if (state == State::CHAPTER_LIST) {
    char badge[32];
    snprintf(badge, sizeof(badge), "%d-%d / %d", chapterList.empty() ? 0 : chapterOffset + 1,
             chapterOffset + static_cast<int>(chapterList.size()), chapterTotal);
    drawHeader(safe, selectedManga.title.c_str(), badge);

    const int totalRows = 1 + static_cast<int>(chapterList.size());
    const int rowH = 58;
    const int maxVisible = std::max(1, (bodyBottom - bodyTop) / rowH);
    const int startIdx = (chapterSelected / maxVisible) * maxVisible;
    const int endIdx = std::min<int>(totalRows, startIdx + maxVisible);

    int y = bodyTop;
    for (int i = startIdx; i < endIdx; ++i) {
      const bool sel = (i == chapterSelected);
      if (i == 0) {
        // Pinned Row 0: Download Entire Series / Batch action
        const bool fg = efficientui::drawSelectableCard(renderer, safe.x + kOuterX, y, contentW, rowH - 6, 8, sel,
                                                        /*drawUnselectedBorder=*/true, /*unselectedBorderWidth=*/2);
        const char* tag = "[SERIES]";
        const int tagW = renderer.getTextWidth(SMALL_FONT_ID, tag) + 12;
        const std::string label =
            renderer.truncatedText(UI_10_FONT_ID, "Download All Chapters", contentW - tagW - 20, EpdFontFamily::BOLD);
        renderer.drawText(UI_10_FONT_ID, safe.x + kOuterX + 12, y + 6, label.c_str(), fg, EpdFontFamily::BOLD);
        renderer.drawText(SMALL_FONT_ID, safe.x + safe.width - kOuterX - tagW, y + 10, tag, fg);

        char meta[64];
        snprintf(meta, sizeof(meta), "Save all %d ch offline (2x HD .xtc · skips downloaded)",
                 std::max(chapterTotal, static_cast<int>(chapterList.size())));
        const std::string metaStr = renderer.truncatedText(SMALL_FONT_ID, meta, contentW - 24);
        renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX + 12, y + 32, metaStr.c_str(), fg);
        y += rowH;
        continue;
      }

      const size_t chIdx = static_cast<size_t>(i - 1);
      const auto& ch = chapterList[chIdx];
      const std::string localPath = neko::buildChapterXtcPath(selectedManga.title, ch.chapter, ch.id);
      const bool useCache = efficientui::enabled() && chapterDownloadedCache.size() == chapterList.size();
      const bool downloaded = useCache ? (chapterDownloadedCache[chIdx] != 0) : Storage.exists(localPath.c_str());
      const bool isRead = readStore.isReadPath(localPath);

      const bool fg = efficientui::drawSelectableCard(renderer, safe.x + kOuterX, y, contentW, rowH - 6, 8, sel,
                                                      /*drawUnselectedBorder=*/false);
      if (!sel) {
        renderer.drawLine(safe.x + kOuterX, y + rowH - 4, safe.x + safe.width - kOuterX, y + rowH - 4, true);
      }

      const char* tag = (downloaded && isRead) ? "[READ · SD]"
                        : downloaded           ? "[OFFLINE]"
                        : isRead               ? "[READ]"
                                               : "[OPEN]";
      const int tagW = renderer.getTextWidth(SMALL_FONT_ID, tag) + 12;
      const std::string label =
          renderer.truncatedText(UI_10_FONT_ID, formatChapterRowLabel(ch).c_str(), contentW - tagW - 20);
      renderer.drawText(UI_10_FONT_ID, safe.x + kOuterX + 12, y + 6, label.c_str(), fg,
                        downloaded ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
      renderer.drawText(SMALL_FONT_ID, safe.x + safe.width - kOuterX - tagW, y + 10, tag, fg);

      char meta[48];
      if (!ch.volume.empty()) {
        snprintf(meta, sizeof(meta), "Vol. %s · %u pages", ch.volume.c_str(), static_cast<unsigned>(ch.pages));
      } else {
        snprintf(meta, sizeof(meta), "%u pages", static_cast<unsigned>(ch.pages));
      }
      renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX + 12, y + 32, meta, fg);
      y += rowH;
    }

    drawMenuButtonHints("Back", "Select", "<", isSavedSeries(selectedManga.id) ? "Unstar" : "Star");
    renderer.displayBuffer();
    return;
  }

  if (state == State::SERIES_DOWNLOAD_CONFIRM) {
    char badge[32];
    if (seriesPlan.spaceKnown) {
      snprintf(badge, sizeof(badge), "%s free", neko::formatByteSize(seriesPlan.freeBytes).c_str());
    } else {
      snprintf(badge, sizeof(badge), "%d ch", std::max(chapterTotal, static_cast<int>(chapterList.size())));
    }
    drawHeader(safe, selectedManga.title.c_str(), badge);

    char infoLine1[80];
    snprintf(infoLine1, sizeof(infoLine1), "Est. ~%s for %d ch (~%u p/ch)",
             neko::formatByteSize(seriesPlan.estimatedNeedBytes).c_str(), seriesPlan.remainingChapters,
             static_cast<unsigned>(seriesPlan.avgPagesPerChapter));
    const std::string l1 = renderer.truncatedText(UI_10_FONT_ID, infoLine1, contentW, EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, safe.x + kOuterX, bodyTop, l1.c_str(), true, EpdFontFamily::BOLD);

    const std::string seriesFolder = neko::sanitizePathComponent(selectedManga.title, 44);
    const size_t readInSeries = readStore.countReadInSeries(seriesFolder);
    std::string infoLine2;
    if (seriesPlan.spaceKnown && !seriesPlan.fitsEntireSeries) {
      if (seriesPlan.maxChaptersThatFit <= 0) {
        infoLine2 = "SD almost full (" + neko::formatByteSize(seriesPlan.freeBytes) + " free; 64 MB reserve)";
      } else {
        char warn[80];
        snprintf(warn, sizeof(warn), "Not enough SD space for all — fits ~%d ch (%s free)",
                 seriesPlan.maxChaptersThatFit, neko::formatByteSize(seriesPlan.freeBytes).c_str());
        infoLine2 = warn;
      }
    } else if (seriesPlan.spaceKnown) {
      if (readInSeries > 0) {
        char note[96];
        snprintf(note, sizeof(note), "%s free · %u marked read · skips offline",
                 neko::formatByteSize(seriesPlan.freeBytes).c_str(), static_cast<unsigned>(readInSeries));
        infoLine2 = note;
      } else {
        infoLine2 = neko::formatByteSize(seriesPlan.freeBytes) + " free on SD · skips offline · cancel anytime";
      }
    } else {
      infoLine2 = "Saves 2x HD .xtc chapters · skips offline & read";
    }
    const std::string l2 = renderer.truncatedText(SMALL_FONT_ID, infoLine2.c_str(), contentW);
    renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX, bodyTop + 26, l2.c_str(), true);

    const int optCount = static_cast<int>(seriesOptions.size());
    const int cardH = (optCount >= 5) ? 66 : ((optCount >= 4) ? 74 : 84);
    const int cardGap = (optCount >= 5) ? 8 : ((optCount >= 4) ? 10 : 14);
    int y = bodyTop + 56;
    for (int i = 0; i < optCount; ++i) {
      const bool sel = (i == seriesConfirmSelected);
      const bool fg = efficientui::drawSelectableCard(renderer, safe.x + kOuterX, y, contentW, cardH, 10, sel,
                                                      /*drawUnselectedBorder=*/true, /*unselectedBorderWidth=*/2);
      const std::string t = renderer.truncatedText(UI_12_FONT_ID, seriesOptions[static_cast<size_t>(i)].title.c_str(),
                                                   contentW - 36, EpdFontFamily::BOLD);
      renderer.drawText(UI_12_FONT_ID, safe.x + kOuterX + 18, y + (cardH >= 80 ? 14 : (cardH >= 72 ? 11 : 8)),
                        t.c_str(), fg, EpdFontFamily::BOLD);
      const std::string sub =
          renderer.truncatedText(SMALL_FONT_ID, seriesOptions[static_cast<size_t>(i)].sub.c_str(), contentW - 36);
      renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX + 18, y + (cardH >= 80 ? 48 : (cardH >= 72 ? 43 : 38)),
                        sub.c_str(), fg);
      y += cardH + cardGap;
    }

    drawMenuButtonHints("Back", "Select");
    renderer.displayBuffer();
    return;
  }

  if (state == State::CHAPTER_ACTION) {
    char badge[24];
    snprintf(badge, sizeof(badge), "%u pages", static_cast<unsigned>(selectedChapter.pages));
    drawHeader(safe, selectedManga.title.c_str(), badge);

    const std::string chLine = renderer.truncatedText(UI_10_FONT_ID, formatChapterRowLabel(selectedChapter).c_str(),
                                                      contentW, EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, safe.x + kOuterX, bodyTop, chLine.c_str(), true, EpdFontFamily::BOLD);

    const bool starred = isSavedSeries(selectedManga.id);
    const std::string localXtc =
        neko::buildChapterXtcPath(selectedManga.title, selectedChapter.chapter, selectedChapter.id);
    const bool isRead = readStore.isReadPath(localXtc);
    const bool partialOnSd = Storage.exists(localXtc.c_str());
    const uint16_t hdMinW = static_cast<uint16_t>(renderer.getScreenWidth() * 2);
    uint16_t localW = 0, localH = 0;
    const uint16_t localPages = partialOnSd ? neko::readXtcPageCount(localXtc, &localW, &localH) : 0;
    const bool isLowResOnSd = partialOnSd && localPages > 0 && localW > 0 && localW < hdMinW;
    char dlSub[80];
    if (isLowResOnSd) {
      snprintf(dlSub, sizeof(dlSub), "Local file is low-res (%ux%u) — upgrade to 2x HD",
               static_cast<unsigned>(localW), static_cast<unsigned>(localH));
    } else if (partialOnSd) {
      if (localPages > 0) {
        snprintf(dlSub, sizeof(dlSub), "Local file has %u/%u pages — redownload full 2x HD",
                 static_cast<unsigned>(localPages), static_cast<unsigned>(selectedChapter.pages));
      } else {
        snprintf(dlSub, sizeof(dlSub), "Local .xtc is incomplete/damaged — redownload 2x HD");
      }
    } else {
      snprintf(dlSub, sizeof(dlSub), "Save 2x HD .xtc to SD for crisp offline zoom");
    }
    struct ActRow {
      const char* title;
      const char* sub;
    };
    const ActRow rows[4] = {
        {"Read over Wi-Fi", "Stream 2x HD live with grayscale & native zoom"},
        {isLowResOnSd ? "Upgrade to 2x HD (.xtc)"
                      : (partialOnSd ? "Redownload Incomplete (.xtc)" : "Download for Later (.xtc)"),
         dlSub},
        {isRead ? "Mark as Unread" : "Mark as Read",
         isRead ? "Clear read badge for this chapter" : "Mark finished so batch downloads skip it"},
        {starred ? "Remove Star" : "Star This Book",
         starred ? "Remove from Starred Books on SD" : "Bookmark in Starred Books on SD"},
    };

    const int cardH = 76;
    const int cardGap = 12;
    int y = bodyTop + 36;
    for (int i = 0; i < 4; ++i) {
      const bool sel = (i == actionSelected);
      const bool fg = efficientui::drawSelectableCard(renderer, safe.x + kOuterX, y, contentW, cardH, 10, sel,
                                                      /*drawUnselectedBorder=*/true, /*unselectedBorderWidth=*/2);
      renderer.drawText(UI_12_FONT_ID, safe.x + kOuterX + 18, y + 12, rows[i].title, fg, EpdFontFamily::BOLD);
      const std::string sub = renderer.truncatedText(SMALL_FONT_ID, rows[i].sub, contentW - 36);
      renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX + 18, y + 44, sub.c_str(), fg);
      y += cardH + cardGap;
    }

    drawMenuButtonHints("Back", "Select");
    renderer.displayBuffer();
    return;
  }

  if (state == State::DOWNLOADED_SERIES) {
    std::string badge;
    if (sdSpaceKnown) {
      badge = neko::formatByteSize(totalMangaBytes) + " · " + neko::formatByteSize(sdFreeBytes) + " free";
    } else {
      badge = neko::formatByteSize(totalMangaBytes);
    }
    drawHeader(safe, "Downloads", badge);

    if (downloadedSeries.empty()) {
      renderer.drawCenteredText(UI_12_FONT_ID, bodyTop + 80, "No downloaded manga yet", true);
      renderer.drawCenteredText(SMALL_FONT_ID, bodyTop + 120,
                                "Search MangaDex and download chapters or a full series.", true);
    } else {
      const int rowH = 62;
      const int maxVisible = std::max(1, (bodyBottom - bodyTop) / rowH);
      const int startIdx = (downloadedSeriesSelected / maxVisible) * maxVisible;
      const int endIdx = std::min<int>(static_cast<int>(downloadedSeries.size()), startIdx + maxVisible);

      int y = bodyTop;
      for (int i = startIdx; i < endIdx; ++i) {
        const auto& s = downloadedSeries[static_cast<size_t>(i)];
        const bool sel = (i == downloadedSeriesSelected);
        const bool fg = efficientui::drawSelectableCard(renderer, safe.x + kOuterX, y, contentW, rowH - 6, 8, sel,
                                                        /*drawUnselectedBorder=*/false);
        if (!sel) {
          renderer.drawLine(safe.x + kOuterX, y + rowH - 4, safe.x + safe.width - kOuterX, y + rowH - 4, true);
        }
        char tag[24];
        const int unread = std::max(0, s.totalChapters - s.readChapters);
        if (unread == 0) {
          snprintf(tag, sizeof(tag), "[ALL READ]");
        } else {
          snprintf(tag, sizeof(tag), "%d unread", unread);
        }
        const int tagW = renderer.getTextWidth(SMALL_FONT_ID, tag) + 12;
        const std::string sLine =
            renderer.truncatedText(UI_10_FONT_ID, s.series.c_str(), contentW - tagW - 20, EpdFontFamily::BOLD);
        renderer.drawText(UI_10_FONT_ID, safe.x + kOuterX + 12, y + 6, sLine.c_str(), fg, EpdFontFamily::BOLD);
        renderer.drawText(SMALL_FONT_ID, safe.x + safe.width - kOuterX - tagW, y + 10, tag, fg);

        char meta[64];
        snprintf(meta, sizeof(meta), "%d ch · %d read · %s", s.totalChapters, s.readChapters,
                 neko::formatByteSize(s.totalBytes).c_str());
        renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX + 12, y + 33, meta, fg);
        y += rowH;
      }
    }

    drawMenuButtonHints("Back", downloadedSeries.empty() ? "" : "Open", "", downloadedSeries.empty() ? "" : "Manage");
    renderer.displayBuffer();
    return;
  }

  if (state == State::DOWNLOADED_SERIES_ACTION && !downloadedSeries.empty()) {
    const auto& s = downloadedSeries[static_cast<size_t>(downloadedSeriesSelected)];
    char badge[36];
    snprintf(badge, sizeof(badge), "%d/%d read · %s", s.readChapters, s.totalChapters,
             neko::formatByteSize(s.totalBytes).c_str());
    drawHeader(safe, s.series.c_str(), badge);

    struct SeriesAct {
      std::string title;
      std::string sub;
    };
    std::vector<SeriesAct> acts;
    acts.push_back({"Open Chapters", "Browse, read, and toggle individual chapters"});
    if (s.readChapters > 0) {
      char t[48];
      snprintf(t, sizeof(t), "Delete Read Chapters (%d ch)", s.readChapters);
      acts.push_back({t, "Frees SD space while keeping read history"});
    }
    if (s.readChapters < s.totalChapters) {
      char sub[56];
      snprintf(sub, sizeof(sub), "Marks all %d offline chapters as read", s.totalChapters);
      acts.push_back({"Mark All Chapters Read", sub});
    } else {
      acts.push_back({"Mark All Chapters Unread", "Clears read badges for all offline chapters"});
    }
    char delTitle[48];
    snprintf(delTitle, sizeof(delTitle), "Delete Entire Series (%d ch)", s.totalChapters);
    acts.push_back({delTitle, "Frees " + neko::formatByteSize(s.totalBytes) + " · resets read state"});

    const int cardH = (acts.size() >= 4) ? 76 : 86;
    const int cardGap = 12;
    int y = bodyTop + 16;
    for (int i = 0; i < static_cast<int>(acts.size()); ++i) {
      const bool sel = (i == downloadedSeriesActionSelected);
      const bool fg = efficientui::drawSelectableCard(renderer, safe.x + kOuterX, y, contentW, cardH, 10, sel,
                                                      /*drawUnselectedBorder=*/true, /*unselectedBorderWidth=*/2);
      const std::string t =
          renderer.truncatedText(UI_12_FONT_ID, acts[static_cast<size_t>(i)].title.c_str(), contentW - 36,
                                 EpdFontFamily::BOLD);
      renderer.drawText(UI_12_FONT_ID, safe.x + kOuterX + 18, y + 12, t.c_str(), fg, EpdFontFamily::BOLD);
      const std::string sub =
          renderer.truncatedText(SMALL_FONT_ID, acts[static_cast<size_t>(i)].sub.c_str(), contentW - 36);
      renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX + 18, y + 44, sub.c_str(), fg);
      y += cardH + cardGap;
    }

    drawMenuButtonHints("Back", "Select");
    renderer.displayBuffer();
    return;
  }

  if (state == State::DOWNLOADED_CHAPTERS) {
    int readCount = 0;
    for (const auto& c : activeSeriesChapters) {
      if (c.isRead) readCount++;
    }
    char badge[32];
    snprintf(badge, sizeof(badge), "%d/%u read", readCount, static_cast<unsigned>(activeSeriesChapters.size()));
    drawHeader(safe, activeDownloadedSeries.c_str(), badge);

    if (activeSeriesChapters.empty()) {
      renderer.drawCenteredText(UI_12_FONT_ID, bodyTop + 80, "No chapters left in series", true);
    } else {
      const int rowH = 58;
      const int maxVisible = std::max(1, (bodyBottom - bodyTop) / rowH);
      const int startIdx = (downloadedChapterSelected / maxVisible) * maxVisible;
      const int endIdx = std::min<int>(static_cast<int>(activeSeriesChapters.size()), startIdx + maxVisible);

      int y = bodyTop;
      for (int i = startIdx; i < endIdx; ++i) {
        const auto& dc = activeSeriesChapters[static_cast<size_t>(i)];
        const bool sel = (i == downloadedChapterSelected);
        const bool fg = efficientui::drawSelectableCard(renderer, safe.x + kOuterX, y, contentW, rowH - 6, 8, sel,
                                                        /*drawUnselectedBorder=*/false);
        if (!sel) {
          renderer.drawLine(safe.x + kOuterX, y + rowH - 4, safe.x + safe.width - kOuterX, y + rowH - 4, true);
        }
        const char* tag = dc.isRead ? "[READ]" : "[UNREAD]";
        const int tagW = renderer.getTextWidth(SMALL_FONT_ID, tag) + 12;
        const std::string titleStr = neko::formatOfflineChapterTitle(dc.filename);
        const std::string tLine = renderer.truncatedText(UI_10_FONT_ID, titleStr.c_str(), contentW - tagW - 20,
                                                         dc.isRead ? EpdFontFamily::REGULAR : EpdFontFamily::BOLD);
        renderer.drawText(UI_10_FONT_ID, safe.x + kOuterX + 12, y + 6, tLine.c_str(), fg,
                          dc.isRead ? EpdFontFamily::REGULAR : EpdFontFamily::BOLD);
        renderer.drawText(SMALL_FONT_ID, safe.x + safe.width - kOuterX - tagW, y + 10, tag, fg);

        const std::string meta = neko::formatByteSize(dc.sizeBytes) + " · " + dc.filename;
        const std::string mLine = renderer.truncatedText(SMALL_FONT_ID, meta.c_str(), contentW - 24);
        renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX + 12, y + 32, mLine.c_str(), fg);
        y += rowH;
      }
    }

    const bool selRead = !activeSeriesChapters.empty() &&
                         activeSeriesChapters[static_cast<size_t>(downloadedChapterSelected)].isRead;
    drawMenuButtonHints("Back", activeSeriesChapters.empty() ? "" : "Read",
                        activeSeriesChapters.empty() ? "" : "Options",
                        activeSeriesChapters.empty() ? "" : (selRead ? "Unread" : "Done"));
    renderer.displayBuffer();
    return;
  }

  if (state == State::DOWNLOADED_CHAPTER_ACTION && !activeSeriesChapters.empty()) {
    const auto& dc = activeSeriesChapters[static_cast<size_t>(downloadedChapterSelected)];
    const std::string chTitle = neko::formatOfflineChapterTitle(dc.filename);
    drawHeader(safe, activeDownloadedSeries.c_str(), chTitle);

    int readInSeries = 0;
    uint64_t readBytes = 0;
    for (const auto& c : activeSeriesChapters) {
      if (c.isRead) {
        readInSeries++;
        readBytes += c.sizeBytes;
      }
    }
    bool anyUnreadUpToHere = false;
    for (int i = 0; i <= downloadedChapterSelected; ++i) {
      if (!activeSeriesChapters[static_cast<size_t>(i)].isRead) {
        anyUnreadUpToHere = true;
        break;
      }
    }

    struct ChAct {
      std::string title;
      std::string sub;
    };
    std::vector<ChAct> acts;
    acts.push_back({"Read Chapter", chTitle + " · " + neko::formatByteSize(dc.sizeBytes)});
    acts.push_back({dc.isRead ? "Mark as Unread" : "Mark as Read",
                    dc.isRead ? "Clear read status on SD" : "Mark chapter finished on SD"});
    if (anyUnreadUpToHere) {
      char t[48];
      snprintf(t, sizeof(t), "Mark First %d Chapters Read", downloadedChapterSelected + 1);
      acts.push_back({t, "Marks chapters 1 through " + chTitle + " as read"});
    }
    acts.push_back({"Delete This Chapter", "Frees " + neko::formatByteSize(dc.sizeBytes) + " from SD"});
    if (readInSeries > 0) {
      char t[48];
      snprintf(t, sizeof(t), "Delete All Read (%d ch)", readInSeries);
      acts.push_back({t, "Frees " + neko::formatByteSize(readBytes) + " · keeps read history"});
    }

    const int cardH = (acts.size() >= 5) ? 68 : 76;
    const int cardGap = (acts.size() >= 5) ? 9 : 12;
    int y = bodyTop + 10;
    for (int i = 0; i < static_cast<int>(acts.size()); ++i) {
      const bool sel = (i == downloadedChapterActionSelected);
      const bool fg = efficientui::drawSelectableCard(renderer, safe.x + kOuterX, y, contentW, cardH, 10, sel,
                                                      /*drawUnselectedBorder=*/true, /*unselectedBorderWidth=*/2);
      const std::string t =
          renderer.truncatedText(UI_12_FONT_ID, acts[static_cast<size_t>(i)].title.c_str(), contentW - 36,
                                 EpdFontFamily::BOLD);
      renderer.drawText(UI_12_FONT_ID, safe.x + kOuterX + 18, y + (cardH >= 74 ? 11 : 9), t.c_str(), fg,
                        EpdFontFamily::BOLD);
      const std::string sub =
          renderer.truncatedText(SMALL_FONT_ID, acts[static_cast<size_t>(i)].sub.c_str(), contentW - 36);
      renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX + 18, y + (cardH >= 74 ? 42 : 38), sub.c_str(), fg);
      y += cardH + cardGap;
    }

    drawMenuButtonHints("Back", "Select");
    renderer.displayBuffer();
    return;
  }

  if (state == State::LOADING || state == State::DOWNLOADING || state == State::CONVERTING) {
    const char* hdr = (state == State::DOWNLOADING)
                          ? (statusSubDetail.empty() ? "Downloading Chapter" : "Downloading Series")
                      : (state == State::CONVERTING) ? "Packing HD XTC"
                                                     : "Neko-Lite";
    drawHeader(safe, hdr, statusBadge);

    const int midY = bodyTop + (bodyBottom - bodyTop) / 3;
    const std::string tLine = renderer.truncatedText(UI_12_FONT_ID, statusTitle.c_str(), contentW, EpdFontFamily::BOLD);
    renderer.drawCenteredText(UI_12_FONT_ID, midY, tLine.c_str(), true, EpdFontFamily::BOLD);
    const std::string dLine = renderer.truncatedText(SMALL_FONT_ID, statusDetail.c_str(), contentW);
    renderer.drawCenteredText(SMALL_FONT_ID, midY + 42, dLine.c_str(), true);

    if (state != State::LOADING && progressTotal > 0) {
      const int barW = contentW - 40;
      const int barH = 18;
      const int barX = safe.x + kOuterX + 20;
      const int barY = midY + 84;
      renderer.drawRoundedRect(barX, barY, barW, barH, 2, 6, true);
      const int fillW = std::max(0, std::min(barW - 4, (barW - 4) * progressDone / progressTotal));
      if (fillW > 0) {
        renderer.fillRect(barX + 2, barY + 2, fillW, barH - 4, true);
      }
      int nextY = barY + 30;
      if (!statusMetrics.empty()) {
        const std::string mLine = renderer.truncatedText(SMALL_FONT_ID, statusMetrics.c_str(), contentW);
        renderer.drawCenteredText(SMALL_FONT_ID, nextY, mLine.c_str(), true);
        nextY += 26;
      }
      if (!statusSubDetail.empty()) {
        const std::string sLine = renderer.truncatedText(SMALL_FONT_ID, statusSubDetail.c_str(), contentW);
        renderer.drawCenteredText(SMALL_FONT_ID, nextY, sLine.c_str(), true);
      }
    }

    if (state != State::LOADING) {
      drawMenuButtonHints("Cancel", "");
    }
    renderer.displayBuffer();
    return;
  }

  if (state == State::DONE) {
    drawHeader(safe, doneHeader.empty() ? "Chapter Ready" : doneHeader.c_str(), "2x HD XTC");
    const int midY = bodyTop + (bodyBottom - bodyTop) / 3;
    renderer.drawCenteredText(UI_12_FONT_ID, midY,
                              doneHeading.empty() ? "Saved for Offline Reading!" : doneHeading.c_str(), true,
                              EpdFontFamily::BOLD);
    const std::string sub = renderer.truncatedText(UI_10_FONT_ID, selectedManga.title.c_str(), contentW);
    renderer.drawCenteredText(UI_10_FONT_ID, midY + 42, sub.c_str(), true);
    const std::string detail = renderer.truncatedText(SMALL_FONT_ID, statusDetail.c_str(), contentW);
    renderer.drawCenteredText(SMALL_FONT_ID, midY + 76, detail.c_str(), true);
    const std::string pathLine = renderer.truncatedText(SMALL_FONT_ID, readyXtcPath.c_str(), contentW);
    renderer.drawCenteredText(SMALL_FONT_ID, midY + 106, pathLine.c_str(), true);
    drawMenuButtonHints("Chapters", readyXtcPath.empty() ? "" : "Read Now");
    renderer.displayBuffer();
    return;
  }

  // State::ERROR (word-wrap up to 4 lines so full explanations stay readable)
  drawHeader(safe, "Neko-Lite", "Notice");
  const int midY = bodyTop + (bodyBottom - bodyTop) / 4;
  renderer.drawCenteredText(UI_12_FONT_ID, midY, "Could not complete request", true, EpdFontFamily::BOLD);
  const int lineH = renderer.getLineHeight(SMALL_FONT_ID) + 6;
  std::string rem = errorMsg;
  int lineY = midY + 46;
  for (int lineIdx = 0; lineIdx < 4 && !rem.empty(); ++lineIdx) {
    if (renderer.getTextWidth(SMALL_FONT_ID, rem.c_str()) <= contentW || lineIdx == 3) {
      const std::string line = renderer.truncatedText(SMALL_FONT_ID, rem.c_str(), contentW);
      renderer.drawCenteredText(SMALL_FONT_ID, lineY, line.c_str(), true);
      break;
    }
    size_t bestCut = 0;
    for (size_t pos = 0; pos < rem.size();) {
      const size_t nextSpace = rem.find(' ', pos);
      const size_t end = (nextSpace == std::string::npos) ? rem.size() : nextSpace;
      const std::string cand = rem.substr(0, end);
      if (renderer.getTextWidth(SMALL_FONT_ID, cand.c_str()) <= contentW) {
        bestCut = end;
        if (nextSpace == std::string::npos) break;
        pos = nextSpace + 1;
      } else {
        break;
      }
    }
    if (bestCut == 0) {
      const std::string line = renderer.truncatedText(SMALL_FONT_ID, rem.c_str(), contentW);
      renderer.drawCenteredText(SMALL_FONT_ID, lineY, line.c_str(), true);
      break;
    }
    const std::string line = rem.substr(0, bestCut);
    renderer.drawCenteredText(SMALL_FONT_ID, lineY, line.c_str(), true);
    rem.erase(0, bestCut);
    while (!rem.empty() && rem.front() == ' ') rem.erase(rem.begin());
    lineY += lineH;
  }
  drawMenuButtonHints("Back", "OK");
  renderer.displayBuffer();
}

}  // namespace apps
