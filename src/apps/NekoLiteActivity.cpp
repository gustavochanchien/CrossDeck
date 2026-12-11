#include "NekoLiteActivity.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <BlePageTurner.h>
#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>
#include <WiFi.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "CrossPointState.h"
#include "SilentRestart.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/MangaXtcBuilder.h"
#include "util/MangaZoom.h"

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
constexpr size_t kMaxLibraryBytes = 8192;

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
  streamZoomed = false;
  streamZoomZone = 0;
  wifiUsed = isWifiConnected();
  restartingToReader = false;

  loadSavedLibrary();
  scanDownloadedChapters();
  cleanupTempDir();
  requestUpdate();
}

void NekoLiteActivity::onExit() {
  cleanupTempDir();
  Activity::onExit();
  if (!restartingToReader && (wifiUsed || WiFi.getMode() != WIFI_MODE_NULL)) {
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
  if (deserializeJson(doc, raw) != DeserializationError::Ok) return;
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
  serializeJson(doc, out);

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

void NekoLiteActivity::scanDownloadedChapters() {
  downloadedChapters.clear();
  if (!Storage.exists(kMangaRootDir)) return;

  HalFile root = Storage.open(kMangaRootDir, O_RDONLY);
  if (!root || !root.isDirectory()) return;

  char seriesName[96];
  char fileName[96];
  while (downloadedChapters.size() < 120) {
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

    const std::string seriesStr = seriesName;
    while (downloadedChapters.size() < 120) {
      HalFile chFile = entry.openNextFile();
      if (!chFile) break;
      if (chFile.isDirectory()) {
        chFile.close();
        continue;
      }
      fileName[0] = '\0';
      chFile.getName(fileName, sizeof(fileName));
      chFile.close();

      const std::string fnStr = fileName;
      if (fnStr.empty() || fnStr[0] == '.' || !endsWithIgnoreCase(fnStr, ".xtc")) continue;
      const std::string fullPath = std::string(kMangaRootDir) + "/" + seriesStr + "/" + fnStr;
      downloadedChapters.push_back(DownloadedChapter{seriesStr, fnStr, fullPath});
    }
    entry.close();
  }
  root.close();

  std::sort(downloadedChapters.begin(), downloadedChapters.end(),
            [](const DownloadedChapter& a, const DownloadedChapter& b) {
              if (a.series != b.series) return a.series < b.series;
              return a.filename < b.filename;
            });
  if (downloadedSelected >= static_cast<int>(downloadedChapters.size())) {
    downloadedSelected = downloadedChapters.empty() ? 0 : static_cast<int>(downloadedChapters.size()) - 1;
  }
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
  {
    RenderLock lock(*this);
    errorMsg = msg;
    returnState = backTarget;
    state = State::ERROR;
  }
  requestUpdate();
}

void NekoLiteActivity::ensureWifiThen(PendingAction action, const char* loadingTitle, const char* loadingDetail) {
  // Release cached SD font glyph slabs before bringing up Wi-Fi/wolfSSL so TLS
  // always has maximum contiguous heap headroom on ESP32-C3.
  if (auto* fc = renderer.getFontCacheManager()) {
    fc->releaseSdFontCaches();
  }

  if (isWifiConnected()) {
    wifiUsed = true;
    {
      RenderLock lock(*this);
      pendingAction = action;
      state = State::LOADING;
      statusTitle = loadingTitle;
      statusDetail = loadingDetail;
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
    {
      RenderLock lock(*this);
      pendingAction = action;
      state = State::LOADING;
      statusTitle = lt;
      statusDetail = ld;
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
  streamAtHome = neko::AtHomeInfo{};

  std::vector<neko::MangaSummary> results;
  int total = 0;
  std::string err;

  bool ok = false;
  if (listMode == ListMode::SEARCH) {
    ok = neko::fetchMangaList(searchQuery, kMangaPageSize, mangaOffset, results, total, err);
  } else {
    ok = neko::fetchLatestReadable(kLatestBrowseBatch, mangaOffset, results, total, err);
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
  chapterList.clear();
  chapterList.shrink_to_fit();
  streamAtHome = neko::AtHomeInfo{};

  std::vector<neko::MangaChapter> results;
  int total = 0;
  std::string err;
  const auto status = neko::fetchChapterList(selectedManga.id, kChapterPageSize, chapterOffset, results, total, err);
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

  {
    RenderLock lock(*this);
    chapterList = std::move(results);
    chapterTotal = total;
    chapterSelected = 0;
    state = State::CHAPTER_LIST;
  }
  requestUpdate();
}

void NekoLiteActivity::doStartStream() {
  neko::AtHomeInfo info;
  std::string err;
  if (!neko::fetchAtHomeServer(selectedChapter.id, info, err)) {
    setError(err.empty() ? "Failed fetching page server" : err, State::CHAPTER_ACTION);
    return;
  }
  if (info.preferredPages().empty()) {
    setError("Chapter has no streamable pages", State::CHAPTER_ACTION);
    return;
  }
  streamAtHome = std::move(info);
  streamPageIdx = 0;
  streamZoomed = false;
  streamZoomZone = 0;
  streamPageReady = false;
  doFetchStreamPage();
}

void NekoLiteActivity::doFetchStreamPage() {
  const auto& pages = streamAtHome.preferredPages();
  if (streamPageIdx >= pages.size()) {
    setError("End of chapter", State::CHAPTER_LIST);
    return;
  }

  char detail[64];
  snprintf(detail, sizeof(detail), "Streaming page %u / %u over Wi-Fi...", static_cast<unsigned>(streamPageIdx + 1),
           static_cast<unsigned>(pages.size()));
  {
    RenderLock lock(*this);
    state = State::LOADING;
    statusTitle = selectedManga.title;
    statusDetail = detail;
  }
  requestUpdateAndWait();

  if (!Storage.ensureDirectoryExists(kNekoTmpDir)) {
    setError("Failed creating SD temp folder", State::CHAPTER_ACTION);
    return;
  }

  const std::string pageUrl = streamAtHome.pageUrl(streamPageIdx);
  if (pageUrl.empty()) {
    setError("Invalid page URL from server", State::CHAPTER_ACTION);
    return;
  }

  bool cancelled = false;
  std::string err;
  Storage.remove(kNekoStreamImg);
  if (!neko::downloadPageToFile(pageUrl, kNekoStreamImg, &cancelled, err)) {
    Storage.remove(kNekoStreamImg);
    setError(err.empty() ? "Failed downloading streamed page" : err, State::CHAPTER_ACTION);
    return;
  }

  const int pageW = renderer.getScreenWidth();
  const int pageH = renderer.getScreenHeight();
  const bool decoded = neko::convertImageTo1BitBmp(kNekoStreamImg, kNekoStreamBmp, pageW, pageH);
  Storage.remove(kNekoStreamImg);

  if (!decoded) {
    Storage.remove(kNekoStreamBmp);
    setError("Page too large to decode with Wi-Fi on. Choose Download for Later (.xtc).", State::CHAPTER_ACTION);
    return;
  }

  {
    RenderLock lock(*this);
    streamPageReady = true;
    state = State::STREAM_READER;
  }
  requestUpdate();
}

void NekoLiteActivity::doDownloadAndConvertChapter() {
  // Phase 1: Fetch at-home page URLs & download raw pages over Wi-Fi to SD temp dir
  {
    RenderLock lock(*this);
    state = State::DOWNLOADING;
    statusTitle = selectedManga.title;
    statusDetail = "Requesting page server...";
    progressDone = 0;
    progressTotal = std::max<int>(1, selectedChapter.pages);
  }
  requestUpdateAndWait();

  neko::AtHomeInfo atHome;
  std::string err;
  if (!neko::fetchAtHomeServer(selectedChapter.id, atHome, err)) {
    setError(err.empty() ? "Failed fetching chapter pages" : err, State::CHAPTER_LIST);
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
  bool cancelled = false;
  neko::PageSession pageSession;

  for (size_t i = 0; i < pages.size(); ++i) {
    mappedInput.update();
    if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
      cancelled = true;
      break;
    }

    if (i == 0 || (i + 1) == pages.size() || (i % 2) == 0) {
      char msg[64];
      snprintf(msg, sizeof(msg), "Downloading page %u / %u...", static_cast<unsigned>(i + 1),
               static_cast<unsigned>(pages.size()));
      {
        RenderLock lock(*this);
        statusDetail = msg;
        progressDone = static_cast<int>(i);
        progressTotal = static_cast<int>(pages.size());
      }
      requestUpdateAndWait();
    }

    const std::string pageUrl = atHome.pageUrl(i);
    if (pageUrl.empty()) continue;

    char tmpPath[80];
    snprintf(tmpPath, sizeof(tmpPath), "%s/p%04u.img", kNekoTmpDir, static_cast<unsigned>(i));

    if (!pageSession.downloadToFile(pageUrl, tmpPath, &cancelled, err)) {
      if (cancelled) break;
      LOG_ERR("NEKO", "Skipping page %u: %s", static_cast<unsigned>(i + 1), err.c_str());
      Storage.remove(tmpPath);
      continue;
    }
    downloadedFiles.emplace_back(tmpPath);
  }
  pageSession.close();

  if (cancelled || downloadedFiles.empty()) {
    cleanupTempDir();
    setError(cancelled ? "Download cancelled" : "Failed to download any chapter pages", State::CHAPTER_LIST);
    return;
  }

  // Phase 2: Disconnect Wi-Fi BEFORE image decoding to reclaim ~50+ KB heap on ESP32-C3!
  {
    RenderLock lock(*this);
    state = State::CONVERTING;
    statusDetail = "Closing Wi-Fi & preparing converter...";
    progressDone = 0;
    progressTotal = static_cast<int>(downloadedFiles.size());
  }
  requestUpdateAndWait();

  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  delay(60);

  const uint16_t pageW = static_cast<uint16_t>(renderer.getScreenWidth());
  const uint16_t pageH = static_cast<uint16_t>(renderer.getScreenHeight());
  const std::string outXtcPath =
      neko::buildChapterXtcPath(selectedManga.title, selectedChapter.chapter, selectedChapter.id);
  const std::string xtcTitle =
      selectedManga.title + " - " + (selectedChapter.chapter.empty() ? "Oneshot" : ("Ch. " + selectedChapter.chapter));

  size_t packedPages = 0;
  const bool built = neko::buildChapterXtc(
      downloadedFiles, kNekoTmpBmp, outXtcPath, xtcTitle, "MangaDex / Neko-Lite", pageW, pageH,
      [this, &cancelled](size_t done, size_t total) {
        mappedInput.update();
        if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
          cancelled = true;
          return;
        }
        if (done == 0 || done == total || (done % 2) == 0) {
          char msg[64];
          snprintf(msg, sizeof(msg), "Converting page %u / %u to XTC...", static_cast<unsigned>(done),
                   static_cast<unsigned>(total));
          {
            RenderLock lock(*this);
            statusDetail = msg;
            progressDone = static_cast<int>(done);
            progressTotal = static_cast<int>(total);
          }
          requestUpdateAndWait();
        }
      },
      &cancelled, &packedPages);

  cleanupTempDir();
  if (!built || packedPages == 0) {
    setError(cancelled ? "Conversion cancelled" : "Failed converting pages to XTC", State::CHAPTER_LIST);
    return;
  }

  scanDownloadedChapters();
  {
    RenderLock lock(*this);
    readyXtcPath = outXtcPath;
    char msg[64];
    snprintf(msg, sizeof(msg), "%u pages packed to native 1-bit XTC", static_cast<unsigned>(packedPages));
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
      openXtcInReader(readyXtcPath);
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
      if (streamZoomed) {
        {
          RenderLock lock(*this);
          streamZoomed = false;
          streamZoomZone = 0;
        }
        requestUpdate();
        return;
      }
      Storage.remove(kNekoStreamBmp);
      {
        RenderLock lock(*this);
        streamPageReady = false;
        state = State::CHAPTER_LIST;
      }
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      {
        RenderLock lock(*this);
        streamZoomed = !streamZoomed;
        streamZoomZone = 0;
      }
      requestUpdate();
      return;
    }

    const bool goNext = mappedInput.wasPressed(navDown) || mappedInput.wasPressed(navRight);
    const bool goPrev = mappedInput.wasPressed(navUp) || mappedInput.wasPressed(navLeft);
    const size_t totalPages = streamAtHome.preferredPages().size();

    if (goNext) {
      if (streamZoomed && !neko::ZoomViewport::stepForward(streamZoomZone)) {
        requestUpdate();
        return;
      }
      if (streamPageIdx + 1 < totalPages) {
        streamPageIdx++;
        ensureWifiThen(PendingAction::FETCH_STREAM_PAGE, selectedManga.title.c_str(), "Loading next page...");
      } else {
        // End of chapter -> return cleanly to Chapter Action picker
        Storage.remove(kNekoStreamBmp);
        {
          RenderLock lock(*this);
          streamPageReady = false;
          streamZoomed = false;
          state = State::CHAPTER_LIST;
        }
        requestUpdate();
      }
      return;
    }
    if (goPrev) {
      if (streamZoomed && !neko::ZoomViewport::stepBack(streamZoomZone)) {
        requestUpdate();
        return;
      }
      if (streamPageIdx > 0) {
        streamPageIdx--;
        ensureWifiThen(PendingAction::FETCH_STREAM_PAGE, selectedManga.title.c_str(), "Loading previous page...");
      } else if (streamZoomed) {
        streamZoomZone = 0;
        requestUpdate();
      }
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
      actionSelected = (actionSelected + 1) % 3;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navUp)) {
      actionSelected = (actionSelected + 2) % 3;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      if (actionSelected == 0) {
        ensureWifiThen(PendingAction::START_STREAM, selectedManga.title.c_str(), "Connecting to page server...");
      } else if (actionSelected == 1) {
        ensureWifiThen(PendingAction::DOWNLOAD_CHAPTER, selectedManga.title.c_str(), "Preparing offline download...");
      } else {
        toggleSavedSeries(selectedManga.id, selectedManga.title);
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
      homeSelected = (homeSelected + 1) % 4;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navUp)) {
      homeSelected = (homeSelected + 3) % 4;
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
      } else {
        scanDownloadedChapters();
        {
          RenderLock lock(*this);
          state = State::DOWNLOADED_LIST;
        }
        requestUpdate();
      }
    }
    return;
  }

  if (state == State::MANGA_LIST) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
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
    const int count = static_cast<int>(chapterList.size());
    if (count == 0) return;

    if (mappedInput.wasPressed(navDown)) {
      chapterSelected = (chapterSelected + 1) % count;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navUp)) {
      chapterSelected = (chapterSelected + count - 1) % count;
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
      selectedChapter = chapterList[static_cast<size_t>(chapterSelected)];
      const std::string localXtc =
          neko::buildChapterXtcPath(selectedManga.title, selectedChapter.chapter, selectedChapter.id);
      if (Storage.exists(localXtc.c_str())) {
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

  if (state == State::DOWNLOADED_LIST) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
      {
        RenderLock lock(*this);
        state = State::HOME;
      }
      requestUpdate();
      return;
    }
    const int count = static_cast<int>(downloadedChapters.size());
    if (count == 0) return;

    if (mappedInput.wasPressed(navDown)) {
      downloadedSelected = (downloadedSelected + 1) % count;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navUp)) {
      downloadedSelected = (downloadedSelected + count - 1) % count;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navLeft)) {
      const std::string path = downloadedChapters[static_cast<size_t>(downloadedSelected)].fullPath;
      Storage.remove(path.c_str());
      scanDownloadedChapters();
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
      openXtcInReader(downloadedChapters[static_cast<size_t>(downloadedSelected)].fullPath);
    }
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
  auto rowBuf = makeUniqueNoThrow<uint8_t[]>(bmpRowBytes);
  if (!rowBuf) {
    bmp.close();
    renderer.displayBuffer();
    return;
  }

  const int padLeft = std::max<int>(0, (screenW - static_cast<int>(bmpW)) / 2);
  const int padTop = std::max<int>(0, (screenH - static_cast<int>(bmpH)) / 2);

  if (!streamZoomed) {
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
    const auto vp = neko::ZoomViewport::forZone(streamZoomZone, static_cast<uint16_t>(screenW),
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

    // Crisp 2x minimap in top-right corner
    const int boxW = 24;
    const int boxH = 34;
    const int x0 = screenW - boxW - 10;
    const int y0 = 10;
    renderer.fillRect(x0 - 2, y0 - 2, boxW + 4, boxH + 4, false);
    renderer.drawRect(x0, y0, boxW, boxH, true);
    const int subW = boxW / 2;
    const int subH = boxH / 2;
    const int sx = x0 + (vp.col == 1 ? (boxW - subW) : 0);
    const int sy = y0 + (vp.row == 0 ? 0 : (vp.row == 1 ? (boxH - subH) / 2 : (boxH - subH)));
    renderer.fillRect(sx + 1, sy + 1, subW - 2, subH - 2, true);
  }
  bmp.close();

  // Subtle page & Wi-Fi indicator pill at bottom-left
  char badge[48];
  snprintf(badge, sizeof(badge), "%u/%u%s · Wi-Fi", static_cast<unsigned>(streamPageIdx + 1),
           static_cast<unsigned>(streamAtHome.preferredPages().size()), streamZoomed ? " · 2x" : "");
  const int bw = renderer.getTextWidth(SMALL_FONT_ID, badge) + 14;
  const int bh = renderer.getLineHeight(SMALL_FONT_ID) + 6;
  const int bx = 10;
  const int by = screenH - bh - 8;
  renderer.fillRect(bx, by, bw, bh, false);
  renderer.drawRect(bx, by, bw, bh, true);
  renderer.drawText(SMALL_FONT_ID, bx + 7, by + 3, badge, true);

  renderer.displayBuffer();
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
    return;
  }

  renderer.clearScreen();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int contentW = safe.width - kOuterX * 2;
  const int bodyTop = safe.y + 8 + renderer.getLineHeight(UI_12_FONT_ID) + 22;
  const int bodyBottom = safe.y + safe.height - 54;

  if (state == State::HOME) {
    char badge[32];
    snprintf(badge, sizeof(badge), "%u ch · %u *", static_cast<unsigned>(downloadedChapters.size()),
             static_cast<unsigned>(savedLibrary.size()));
    drawHeader(safe, "Neko-Lite", badge);

    renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX, bodyTop, "Stream over Wi-Fi or save offline (.xtc + 2x zoom)",
                      true);

    struct HomeRow {
      const char* title;
      std::string sub;
    };
    char savedSub[48];
    snprintf(savedSub, sizeof(savedSub), "%u starred series saved on SD", static_cast<unsigned>(savedLibrary.size()));
    char dlSub[48];
    snprintf(dlSub, sizeof(dlSub), "%u offline chapters (/Manga)", static_cast<unsigned>(downloadedChapters.size()));

    const HomeRow rows[4] = {
        {"Search MangaDex...", searchQuery.empty() ? "Find any manga by title (Wi-Fi)" : ("Last: " + searchQuery)},
        {"Latest Readable (EN)", "Directly hosted English chapters (Wi-Fi)"},
        {"Starred Books", savedSub},
        {"Downloads", dlSub},
    };

    const int cardH = 82;
    const int cardGap = 14;
    int y = bodyTop + 34;
    for (int i = 0; i < 4; ++i) {
      const bool sel = (i == homeSelected);
      if (sel) {
        renderer.fillRoundedRect(safe.x + kOuterX, y, contentW, cardH, 10, Color::Black);
      } else {
        renderer.drawRoundedRect(safe.x + kOuterX, y, contentW, cardH, 2, 10, true);
      }
      renderer.drawText(UI_12_FONT_ID, safe.x + kOuterX + 18, y + 14, rows[i].title, !sel, EpdFontFamily::BOLD);
      const std::string sub = renderer.truncatedText(SMALL_FONT_ID, rows[i].sub.c_str(), contentW - 36);
      renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX + 18, y + 48, sub.c_str(), !sel);
      y += cardH + cardGap;
    }

    drawMenuButtonHints("Back", "Open");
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
        if (sel) {
          renderer.fillRoundedRect(safe.x + kOuterX, y, contentW, rowH - 6, 8, Color::Black);
        } else {
          renderer.drawLine(safe.x + kOuterX, y + rowH - 4, safe.x + safe.width - kOuterX, y + rowH - 4, true);
        }
        const bool saved = isSavedSeries(m.id);
        std::string titleLine = saved ? ("* " + m.title) : m.title;
        titleLine = renderer.truncatedText(UI_10_FONT_ID, titleLine.c_str(), contentW - 24, EpdFontFamily::BOLD);
        renderer.drawText(UI_10_FONT_ID, safe.x + kOuterX + 12, y + 6, titleLine.c_str(), !sel, EpdFontFamily::BOLD);

        char meta[48];
        if (m.year > 0) {
          snprintf(meta, sizeof(meta), "%s · %u%s", m.status.empty() ? "manga" : m.status.c_str(),
                   static_cast<unsigned>(m.year), saved ? " · Starred" : "");
        } else {
          snprintf(meta, sizeof(meta), "%s%s", m.status.empty() ? "manga" : m.status.c_str(),
                   saved ? " · Starred" : "");
        }
        renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX + 12, y + 32, meta, !sel);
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

    const int rowH = 58;
    const int maxVisible = std::max(1, (bodyBottom - bodyTop) / rowH);
    const int startIdx = (chapterSelected / maxVisible) * maxVisible;
    const int endIdx = std::min<int>(static_cast<int>(chapterList.size()), startIdx + maxVisible);

    int y = bodyTop;
    for (int i = startIdx; i < endIdx; ++i) {
      const auto& ch = chapterList[static_cast<size_t>(i)];
      const bool sel = (i == chapterSelected);
      const std::string localPath = neko::buildChapterXtcPath(selectedManga.title, ch.chapter, ch.id);
      const bool downloaded = Storage.exists(localPath.c_str());

      if (sel) {
        renderer.fillRoundedRect(safe.x + kOuterX, y, contentW, rowH - 6, 8, Color::Black);
      } else {
        renderer.drawLine(safe.x + kOuterX, y + rowH - 4, safe.x + safe.width - kOuterX, y + rowH - 4, true);
      }

      const char* tag = downloaded ? "[OFFLINE]" : "[OPEN]";
      const int tagW = renderer.getTextWidth(SMALL_FONT_ID, tag) + 12;
      const std::string label =
          renderer.truncatedText(UI_10_FONT_ID, formatChapterRowLabel(ch).c_str(), contentW - tagW - 20);
      renderer.drawText(UI_10_FONT_ID, safe.x + kOuterX + 12, y + 6, label.c_str(), !sel,
                        downloaded ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
      renderer.drawText(SMALL_FONT_ID, safe.x + safe.width - kOuterX - tagW, y + 10, tag, !sel);

      char meta[48];
      if (!ch.volume.empty()) {
        snprintf(meta, sizeof(meta), "Vol. %s · %u pages", ch.volume.c_str(), static_cast<unsigned>(ch.pages));
      } else {
        snprintf(meta, sizeof(meta), "%u pages", static_cast<unsigned>(ch.pages));
      }
      renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX + 12, y + 32, meta, !sel);
      y += rowH;
    }

    drawMenuButtonHints("Back", "Select", "<", isSavedSeries(selectedManga.id) ? "Unstar" : "Star");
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
    struct ActRow {
      const char* title;
      const char* sub;
    };
    const ActRow rows[3] = {
        {"Read over Wi-Fi", "Stream live with 2x zoom (uses more battery)"},
        {"Download for Later (.xtc)", "Save to SD with progress bar & offline zoom"},
        {starred ? "Remove Star" : "Star This Book",
         starred ? "Remove from Starred Books on SD" : "Bookmark in Starred Books on SD"},
    };

    const int cardH = 88;
    const int cardGap = 16;
    int y = bodyTop + 44;
    for (int i = 0; i < 3; ++i) {
      const bool sel = (i == actionSelected);
      if (sel) {
        renderer.fillRoundedRect(safe.x + kOuterX, y, contentW, cardH, 10, Color::Black);
      } else {
        renderer.drawRoundedRect(safe.x + kOuterX, y, contentW, cardH, 2, 10, true);
      }
      renderer.drawText(UI_12_FONT_ID, safe.x + kOuterX + 18, y + 16, rows[i].title, !sel, EpdFontFamily::BOLD);
      const std::string sub = renderer.truncatedText(SMALL_FONT_ID, rows[i].sub, contentW - 36);
      renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX + 18, y + 52, sub.c_str(), !sel);
      y += cardH + cardGap;
    }

    drawMenuButtonHints("Back", "Select");
    renderer.displayBuffer();
    return;
  }

  if (state == State::DOWNLOADED_LIST) {
    char badge[24];
    snprintf(badge, sizeof(badge), "%u offline", static_cast<unsigned>(downloadedChapters.size()));
    drawHeader(safe, "Downloads", badge);

    if (downloadedChapters.empty()) {
      renderer.drawCenteredText(UI_12_FONT_ID, bodyTop + 80, "No downloaded manga yet", true);
      renderer.drawCenteredText(SMALL_FONT_ID, bodyTop + 120, "Search MangaDex and choose Download for Later (.xtc).",
                                true);
    } else {
      const int rowH = 60;
      const int maxVisible = std::max(1, (bodyBottom - bodyTop) / rowH);
      const int startIdx = (downloadedSelected / maxVisible) * maxVisible;
      const int endIdx = std::min<int>(static_cast<int>(downloadedChapters.size()), startIdx + maxVisible);

      int y = bodyTop;
      for (int i = startIdx; i < endIdx; ++i) {
        const auto& dc = downloadedChapters[static_cast<size_t>(i)];
        const bool sel = (i == downloadedSelected);
        if (sel) {
          renderer.fillRoundedRect(safe.x + kOuterX, y, contentW, rowH - 6, 8, Color::Black);
        } else {
          renderer.drawLine(safe.x + kOuterX, y + rowH - 4, safe.x + safe.width - kOuterX, y + rowH - 4, true);
        }
        const std::string sLine =
            renderer.truncatedText(UI_10_FONT_ID, dc.series.c_str(), contentW - 24, EpdFontFamily::BOLD);
        renderer.drawText(UI_10_FONT_ID, safe.x + kOuterX + 12, y + 6, sLine.c_str(), !sel, EpdFontFamily::BOLD);
        const std::string fLine = renderer.truncatedText(SMALL_FONT_ID, dc.filename.c_str(), contentW - 24);
        renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX + 12, y + 32, fLine.c_str(), !sel);
        y += rowH;
      }
    }

    drawMenuButtonHints("Back", "Read", "Delete", "");
    renderer.displayBuffer();
    return;
  }

  if (state == State::LOADING || state == State::DOWNLOADING || state == State::CONVERTING) {
    const char* hdr = (state == State::DOWNLOADING) ? "Downloading Chapter"
                      : (state == State::CONVERTING) ? "Packing Offline XTC"
                                                     : "Neko-Lite";
    drawHeader(safe, hdr, "");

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
    }

    if (state != State::LOADING) {
      drawMenuButtonHints("Cancel", "");
    }
    renderer.displayBuffer();
    return;
  }

  if (state == State::DONE) {
    drawHeader(safe, "Chapter Ready", "1-bit XTC");
    const int midY = bodyTop + (bodyBottom - bodyTop) / 3;
    renderer.drawCenteredText(UI_12_FONT_ID, midY, "Saved for Offline Reading!", true, EpdFontFamily::BOLD);
    const std::string sub = renderer.truncatedText(UI_10_FONT_ID, selectedManga.title.c_str(), contentW);
    renderer.drawCenteredText(UI_10_FONT_ID, midY + 42, sub.c_str(), true);
    const std::string detail = renderer.truncatedText(SMALL_FONT_ID, statusDetail.c_str(), contentW);
    renderer.drawCenteredText(SMALL_FONT_ID, midY + 76, detail.c_str(), true);
    const std::string pathLine = renderer.truncatedText(SMALL_FONT_ID, readyXtcPath.c_str(), contentW);
    renderer.drawCenteredText(SMALL_FONT_ID, midY + 106, pathLine.c_str(), true);
    drawMenuButtonHints("Chapters", "Read Now");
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
