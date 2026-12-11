#include "NekoLiteActivity.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <BlePageTurner.h>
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

namespace apps {

namespace {

constexpr const char* kNekoDir = "/.crossink/neko";
constexpr const char* kNekoTmpDir = "/.crossink/neko/tmp";
constexpr const char* kNekoTmpBmp = "/.crossink/neko/tmp/page.bmp";
constexpr const char* kLibraryPath = "/.crossink/neko/library.json";
constexpr const char* kLibraryTmpPath = "/.crossink/neko/library.json.tmp";
constexpr const char* kLibraryBakPath = "/.crossink/neko/library.json.bak";
constexpr const char* kMangaRootDir = "/Manga";

constexpr int kOuterX = 28;
constexpr int kMangaPageSize = 12;
constexpr int kChapterPageSize = 20;
constexpr size_t kMaxSavedSeries = 48;
constexpr size_t kMaxLibraryBytes = 8192;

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

void NekoLiteActivity::ensureWifiThen(PendingAction action) {
  if (isWifiConnected()) {
    wifiUsed = true;
    {
      RenderLock lock(*this);
      pendingAction = action;
      state = State::LOADING;
      statusTitle = "Contacting MangaDex...";
      statusDetail = "Streaming API response over HTTPS";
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
  startActivityForResult(std::move(wifi), [this, action](const ActivityResult& result) {
    if (result.isCancelled || !isWifiConnected()) {
      setError("Wi-Fi connection cancelled", State::HOME);
      return;
    }
    {
      RenderLock lock(*this);
      pendingAction = action;
      state = State::LOADING;
      statusTitle = "Contacting MangaDex...";
      statusDetail = "Streaming API response over HTTPS";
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
    case PendingAction::NONE:
      break;
  }
}

void NekoLiteActivity::doFetchMangaList() {
  std::vector<neko::MangaSummary> results;
  int total = 0;
  std::string err;
  const std::string q = (listMode == ListMode::SEARCH) ? searchQuery : "";

  if (!neko::fetchMangaList(q, kMangaPageSize, mangaOffset, results, total, err)) {
    setError(err.empty() ? "MangaDex search failed" : err, State::HOME);
    return;
  }
  if (results.empty()) {
    setError(listMode == ListMode::SEARCH ? ("No manga found for \"" + searchQuery + "\"") : "No manga returned",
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
  std::vector<neko::MangaChapter> results;
  int total = 0;
  std::string err;
  if (!neko::fetchChapterList(selectedManga.id, kChapterPageSize, chapterOffset, results, total, err)) {
    setError(err.empty() ? "Failed to fetch chapter list" : err, State::MANGA_LIST);
    return;
  }
  if (results.empty()) {
    setError("No downloadable English chapters found", State::MANGA_LIST);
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

    if (!neko::downloadPageToFile(pageUrl, tmpPath, &cancelled, err)) {
      if (cancelled) break;
      LOG_INF("NEKO", "Retrying page %u after error: %s", static_cast<unsigned>(i + 1), err.c_str());
      delay(250);
      if (!neko::downloadPageToFile(pageUrl, tmpPath, &cancelled, err)) {
        if (cancelled) break;
        LOG_ERR("NEKO", "Skipping page %u: %s", static_cast<unsigned>(i + 1), err.c_str());
        Storage.remove(tmpPath);
        continue;
      }
    }
    downloadedFiles.emplace_back(tmpPath);
  }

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
          m.status = "saved";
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
      // Bookmark toggle or next page
      if (listMode != ListMode::SAVED && mangaOffset + kMangaPageSize < mangaTotal) {
        mangaOffset += kMangaPageSize;
        ensureWifiThen(PendingAction::FETCH_MANGA_LIST);
      } else {
        const auto& m = mangaList[static_cast<size_t>(mangaSelected)];
        toggleSavedSeries(m.id, m.title);
        if (listMode == ListMode::SAVED) {
          mangaList.erase(mangaList.begin() + mangaSelected);
          if (mangaSelected >= static_cast<int>(mangaList.size()) && mangaSelected > 0) mangaSelected--;
        }
        requestUpdate();
      }
      return;
    }
    if (mappedInput.wasPressed(navLeft)) {
      if (listMode != ListMode::SAVED && mangaOffset >= kMangaPageSize) {
        mangaOffset -= kMangaPageSize;
        ensureWifiThen(PendingAction::FETCH_MANGA_LIST);
      } else {
        const auto& m = mangaList[static_cast<size_t>(mangaSelected)];
        toggleSavedSeries(m.id, m.title);
        if (listMode == ListMode::SAVED) {
          mangaList.erase(mangaList.begin() + mangaSelected);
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
        ensureWifiThen(PendingAction::DOWNLOAD_CHAPTER);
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
      // Delete selected chapter .xtc to free SD space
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

void NekoLiteActivity::drawFooterHints(const Rect& safe, const char* leftHint, const char* midHint,
                                       const char* rightHint) const {
  const int footerY = safe.y + safe.height - renderer.getLineHeight(SMALL_FONT_ID) - 10;
  renderer.drawLine(safe.x + kOuterX, footerY - 8, safe.x + safe.width - kOuterX, footerY - 8, true);
  if (leftHint && leftHint[0]) {
    renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX, footerY, leftHint, true);
  }
  if (midHint && midHint[0]) {
    renderer.drawCenteredText(SMALL_FONT_ID, footerY, midHint, true);
  }
  if (rightHint && rightHint[0]) {
    const int rw = renderer.getTextWidth(SMALL_FONT_ID, rightHint);
    renderer.drawText(SMALL_FONT_ID, safe.x + safe.width - kOuterX - rw, footerY, rightHint, true);
  }
}

void NekoLiteActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int contentW = safe.width - kOuterX * 2;
  const int bodyTop = safe.y + 8 + renderer.getLineHeight(UI_12_FONT_ID) + 22;
  const int bodyBottom = safe.y + safe.height - renderer.getLineHeight(SMALL_FONT_ID) - 24;

  if (state == State::HOME) {
    char badge[32];
    snprintf(badge, sizeof(badge), "%u ch · %u saved", static_cast<unsigned>(downloadedChapters.size()),
             static_cast<unsigned>(savedLibrary.size()));
    drawHeader(safe, "Neko-Lite", badge);

    renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX, bodyTop,
                      "MangaDex downloader & native e-ink .xtc reader", true);

    struct HomeRow {
      const char* title;
      std::string sub;
    };
    char savedSub[48];
    snprintf(savedSub, sizeof(savedSub), "%u bookmarked series on SD", static_cast<unsigned>(savedLibrary.size()));
    char dlSub[48];
    snprintf(dlSub, sizeof(dlSub), "%u chapters ready offline (/Manga)",
             static_cast<unsigned>(downloadedChapters.size()));

    const HomeRow rows[4] = {
        {"Search MangaDex...", searchQuery.empty() ? "Find manga by title (Wi-Fi)" : ("Last: " + searchQuery)},
        {"Popular Manga", "Top English-translated series (Wi-Fi)"},
        {"Saved Library", savedSub},
        {"Downloaded Chapters", dlSub},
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

    drawFooterHints(safe, "Back: Exit", "Up/Down: Move", "Select: Open");
    renderer.displayBuffer();
    return;
  }

  if (state == State::MANGA_LIST) {
    const char* title = (listMode == ListMode::SEARCH)    ? "Search Results"
                        : (listMode == ListMode::POPULAR) ? "Popular Manga"
                                                          : "Saved Library";
    char badge[32];
    snprintf(badge, sizeof(badge), "%d-%d / %d", mangaList.empty() ? 0 : mangaOffset + 1,
             mangaOffset + static_cast<int>(mangaList.size()), mangaTotal);
    drawHeader(safe, title, badge);

    if (mangaList.empty()) {
      renderer.drawCenteredText(UI_12_FONT_ID, bodyTop + 80, "No saved manga yet", true);
      renderer.drawCenteredText(SMALL_FONT_ID, bodyTop + 120, "Use Search or Popular, then Left/Right to save.", true);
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
                   static_cast<unsigned>(m.year), saved ? " · Saved" : "");
        } else {
          snprintf(meta, sizeof(meta), "%s%s", m.status.empty() ? "manga" : m.status.c_str(),
                   saved ? " · Saved" : "");
        }
        renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX + 12, y + 32, meta, !sel);
        y += rowH;
      }
    }

    const char* sideHint = (listMode == ListMode::SAVED) ? "L/R: Remove" : "L/R: Page / Save";
    drawFooterHints(safe, "Back", sideHint, "Select: Chapters");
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

      const char* tag = downloaded ? "[READ]" : "[DL]";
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

    const char* sideHint = isSavedSeries(selectedManga.id) ? "L/R: Page / Unsave" : "L/R: Page / Save";
    drawFooterHints(safe, "Back", sideHint, "Select: Read/DL");
    renderer.displayBuffer();
    return;
  }

  if (state == State::DOWNLOADED_LIST) {
    char badge[24];
    snprintf(badge, sizeof(badge), "%u offline", static_cast<unsigned>(downloadedChapters.size()));
    drawHeader(safe, "Downloaded Chapters", badge);

    if (downloadedChapters.empty()) {
      renderer.drawCenteredText(UI_12_FONT_ID, bodyTop + 80, "No downloaded manga yet", true);
      renderer.drawCenteredText(SMALL_FONT_ID, bodyTop + 120, "Search MangaDex to download chapters straight to SD.",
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

    drawFooterHints(safe, "Back", "Left: Delete", "Select: Read");
    renderer.displayBuffer();
    return;
  }

  if (state == State::LOADING || state == State::DOWNLOADING || state == State::CONVERTING) {
    const char* hdr = (state == State::DOWNLOADING) ? "Downloading Chapter"
                      : (state == State::CONVERTING) ? "Packing Native XTC"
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

    drawFooterHints(safe, state == State::LOADING ? "" : "Back: Cancel", "", "");
    renderer.displayBuffer();
    return;
  }

  if (state == State::DONE) {
    drawHeader(safe, "Chapter Ready", "1-bit XTC");
    const int midY = bodyTop + (bodyBottom - bodyTop) / 3;
    renderer.drawCenteredText(UI_12_FONT_ID, midY, "Ready to Read!", true, EpdFontFamily::BOLD);
    const std::string sub = renderer.truncatedText(UI_10_FONT_ID, selectedManga.title.c_str(), contentW);
    renderer.drawCenteredText(UI_10_FONT_ID, midY + 42, sub.c_str(), true);
    const std::string detail = renderer.truncatedText(SMALL_FONT_ID, statusDetail.c_str(), contentW);
    renderer.drawCenteredText(SMALL_FONT_ID, midY + 76, detail.c_str(), true);
    const std::string pathLine = renderer.truncatedText(SMALL_FONT_ID, readyXtcPath.c_str(), contentW);
    renderer.drawCenteredText(SMALL_FONT_ID, midY + 106, pathLine.c_str(), true);
    drawFooterHints(safe, "Back: Chapters", "", "Select: Read Now");
    renderer.displayBuffer();
    return;
  }

  // State::ERROR
  drawHeader(safe, "Neko-Lite", "Notice");
  const int midY = bodyTop + (bodyBottom - bodyTop) / 3;
  renderer.drawCenteredText(UI_12_FONT_ID, midY, "Could not complete request", true, EpdFontFamily::BOLD);
  const std::string errLine = renderer.truncatedText(SMALL_FONT_ID, errorMsg.c_str(), contentW);
  renderer.drawCenteredText(SMALL_FONT_ID, midY + 46, errLine.c_str(), true);
  drawFooterHints(safe, "Back: Return", "", "Select: OK");
  renderer.displayBuffer();
}

}  // namespace apps
