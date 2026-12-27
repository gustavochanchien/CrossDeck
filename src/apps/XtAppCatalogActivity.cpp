#include "XtAppCatalogActivity.h"

#include <HalStorage.h>
#include <Logging.h>

#include <cstdio>
#include <cstring>
#include <vector>

#include "AppRegistry.h"
#include "XtAppStore.h"
#include "components/CatalogScreens.h"
#include "components/UITheme.h"

namespace apps {
namespace {

constexpr const char* LICORICE_BASE_URL =
    "https://raw.githubusercontent.com/omer-faruq-xteink/touch-licorice-apps/main/apps/";

constexpr const char* kBasicGameFiles[] = {"manifest.json", "index.lua"};
constexpr const char* kSudokuFiles[] = {"manifest.json",   "index.lua",     "data/easy.txt",
                                        "data/medium.txt", "data/hard.txt", "data/diabolical.txt"};
constexpr const char* kChessFiles[] = {"manifest.json", "index.lua",       "data/mate1.txt", "data/mate2.txt",
                                       "data/easy.txt", "data/medium.txt", "data/hard.txt",  "data/expert.txt"};
constexpr const char* kLockscreenFiles[] = {"manifest.json", "index.lua", "lockscreen.lua"};
constexpr const char* kTasksFiles[] = {"manifest.json", "index.lua", "lockscreen.lua", "lib/remote.lua"};

struct CatalogEntry {
  const char* id;
  const char* name;
  const char* category;
  const char* subtitle;
  const char* const* files;
  uint8_t fileCount;
  bool appendLitClockHours;
};

template <size_t N>
constexpr uint8_t arrLen(const char* const (&)[N]) {
  return static_cast<uint8_t>(N);
}

constexpr CatalogEntry kCatalog[] = {
    {"game2048", "2048", "Game", "Classic 4x4 sliding tile puzzle", kBasicGameFiles, arrLen(kBasicGameFiles), false},
    {"minesweeper", "Minesweeper", "Game", "Minefield logic puzzle", kBasicGameFiles, arrLen(kBasicGameFiles), false},
    {"lightsout", "Lights Out", "Game", "5x5 toggle grid puzzle", kBasicGameFiles, arrLen(kBasicGameFiles), false},
    {"slidepuzzle", "Slide Puzzle", "Game", "15-tile sliding puzzle", kBasicGameFiles, arrLen(kBasicGameFiles), false},
    {"sudoku", "Sudoku", "Game", "4 difficulty packs included", kSudokuFiles, arrLen(kSudokuFiles), false},
    {"chess", "Chess", "Game", "Mate puzzles & chess engine", kChessFiles, arrLen(kChessFiles), false},
    {"wordclock", "Word Clock", "Lockscreen", "Typographic word clock", kLockscreenFiles, arrLen(kLockscreenFiles),
     false},
    {"litclock", "Literary Clock", "Lockscreen", "Book quotes for every minute", kLockscreenFiles,
     arrLen(kLockscreenFiles), true},
    {"weather", "Weather", "Lockscreen", "Forecast & live lockscreen", kLockscreenFiles, arrLen(kLockscreenFiles),
     false},
    {"notes", "Notes", "Lockscreen", "Quick notes & lockscreen sticky", kLockscreenFiles, arrLen(kLockscreenFiles),
     false},
    {"tasks", "Tasks", "Lockscreen", "Checklist & lockscreen tasks", kTasksFiles, arrLen(kTasksFiles), false},
    {"xkcd", "XKCD", "Lockscreen", "Daily XKCD comic viewer", kLockscreenFiles, arrLen(kLockscreenFiles), false},
};

static_assert(sizeof(kCatalog) / sizeof(kCatalog[0]) == 12, "Expected 12 curated Licorice XTApps");

std::vector<std::string> buildFileList(const CatalogEntry& entry) {
  std::vector<std::string> files;
  files.reserve(entry.fileCount + (entry.appendLitClockHours ? 24u : 0u));
  for (uint8_t i = 0; i < entry.fileCount; ++i) {
    files.emplace_back(entry.files[i]);
  }
  if (entry.appendLitClockHours) {
    char hourBuf[20];
    for (int h = 0; h < 24; ++h) {
      std::snprintf(hourBuf, sizeof(hourBuf), "data/h%02d.txt", h);
      files.emplace_back(hourBuf);
    }
  }
  return files;
}

void cleanupStaged(const std::string& appDir, const std::vector<std::string>& files) {
  for (const auto& rel : files) {
    const std::string staged = appDir + "/" + rel + ".new";
    if (Storage.exists(staged.c_str())) {
      Storage.remove(staged.c_str());
    }
  }
}

bool ensureParentDirForFile(const std::string& filePath) {
  const size_t slash = filePath.rfind('/');
  if (slash == std::string::npos || slash == 0) return true;
  const std::string dir = filePath.substr(0, slash);
  return Storage.exists(dir.c_str()) || Storage.ensureDirectoryExists(dir.c_str());
}

}  // namespace

XtAppCatalogActivity::XtAppCatalogActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : CatalogActivity("XtAppCatalog", renderer, mappedInput) {}

void XtAppCatalogActivity::onEnter() {
  CatalogActivity::onEnter();
  refreshInstalledFlags();
  {
    RenderLock lock(*this);
    state = State::BROWSING;
    pendingInstallIndex = -1;
    doneTitle.clear();
  }
  requestUpdate();
}

void XtAppCatalogActivity::refreshInstalledFlags() {
  std::array<bool, CATALOG_COUNT> next{};
  for (size_t i = 0; i < CATALOG_COUNT; ++i) {
    const std::string manifestPath = std::string(xtapp::XTAPPS_DIR) + "/" + kCatalog[i].id + "/manifest.json";
    next[i] = Storage.exists(manifestPath.c_str());
  }
  {
    RenderLock lock(*this);
    installed = next;
    rowsDirty = true;
  }
}

void XtAppCatalogActivity::rebuildRowItems() {
  for (size_t i = 0; i < CATALOG_COUNT; ++i) {
    freeink::ui::ListItem item;
    item.label = kCatalog[i].name;
    item.subtitle = kCatalog[i].subtitle;
    item.value = installed[i] ? "[Installed]" : kCatalog[i].category;
    item.actionValue = static_cast<int16_t>(i);
    rowItems[i] = item;
  }
  rowsDirty = false;
}

void XtAppCatalogActivity::activateIndex(const int index) {
  if (state != State::BROWSING) return;
  if (index < 0 || index >= static_cast<int>(CATALOG_COUNT)) return;
  app.clearTapFlash();
  pendingInstallIndex = index;

  if (wifiConnected()) {
    startBrowse();
    return;
  }

  {
    RenderLock lock(*this);
    state = State::CHECK_WIFI;
    statusMessage = tr(STR_CHECKING_WIFI);
  }
  requestUpdate();
  checkAndConnectWifi();
}

void XtAppCatalogActivity::startBrowse() {
  if (pendingInstallIndex < 0 || pendingInstallIndex >= static_cast<int>(CATALOG_COUNT)) {
    {
      RenderLock lock(*this);
      state = State::BROWSING;
    }
    requestUpdate();
    return;
  }

  const CatalogEntry& entry = kCatalog[pendingInstallIndex];
  char initMsg[80];
  std::snprintf(initMsg, sizeof(initMsg), "%s - Preparing...", entry.name);
  beginDownload(initMsg);
  requestUpdateAndWait();
  const auto result = installAppByIndex(pendingInstallIndex);
  if (result == HttpDownloader::HTTP_ERROR && lastDownloadStatus > 0) {
    char detail[24];
    std::snprintf(detail, sizeof(detail), "HTTP %d", lastDownloadStatus);
    finishDownload(result, detail);
  } else {
    finishDownload(result);
  }
}

HttpDownloader::DownloadError XtAppCatalogActivity::installAppByIndex(const int index) {
  const CatalogEntry& entry = kCatalog[index];
  if (!Storage.exists(xtapp::XTAPPS_DIR) && !Storage.ensureDirectoryExists(xtapp::XTAPPS_DIR)) {
    LOG_ERR("XTCAT", "Unable to create %s", xtapp::XTAPPS_DIR);
    return HttpDownloader::FILE_ERROR;
  }

  const std::string appDir = std::string(xtapp::XTAPPS_DIR) + "/" + entry.id;
  const bool appDirExisted = Storage.exists(appDir.c_str());
  if (!appDirExisted && !Storage.ensureDirectoryExists(appDir.c_str())) {
    LOG_ERR("XTCAT", "Unable to create %s", appDir.c_str());
    return HttpDownloader::FILE_ERROR;
  }

  const std::vector<std::string> files = buildFileList(entry);
  cleanupStaged(appDir, files);

  const size_t totalFiles = files.size();
  for (size_t i = 0; i < totalFiles; ++i) {
    const std::string& rel = files[i];
    const std::string dest = appDir + "/" + rel;
    const std::string staged = dest + ".new";
    if (!ensureParentDirForFile(dest)) {
      LOG_ERR("XTCAT", "Unable to create parent dir for %s", dest.c_str());
      cleanupStaged(appDir, files);
      if (!appDirExisted) Storage.removeDir(appDir.c_str());
      return HttpDownloader::FILE_ERROR;
    }

    char msg[96];
    std::snprintf(msg, sizeof(msg), "%s - Downloading %u/%u...", entry.name, static_cast<unsigned>(i + 1),
                  static_cast<unsigned>(totalFiles));
    {
      RenderLock lock(*this);
      statusMessage = msg;
      downloadProgress = i;
      downloadTotal = totalFiles;
    }
    requestUpdate(true);

    const std::string url = std::string(LICORICE_BASE_URL) + entry.id + "/" + rel;
    const auto err = downloadFile(url, staged);
    if (err != HttpDownloader::OK) {
      LOG_ERR("XTCAT", "Failed downloading %s (%d)", url.c_str(), static_cast<int>(err));
      cleanupStaged(appDir, files);
      if (!appDirExisted) Storage.removeDir(appDir.c_str());
      return err;
    }
  }

  for (const auto& rel : files) {
    const std::string dest = appDir + "/" + rel;
    const std::string staged = dest + ".new";
    if (!Storage.replaceFile(staged.c_str(), dest.c_str())) {
      LOG_ERR("XTCAT", "Atomic swap failed for %s", dest.c_str());
      cleanupStaged(appDir, files);
      return HttpDownloader::FILE_ERROR;
    }
  }

  AppRegistry::instance().refreshXtApps();
  refreshInstalledFlags();
  LOG_INF("XTCAT", "Installed XTApp '%s' (%u files)", entry.id, static_cast<unsigned>(totalFiles));
  return HttpDownloader::OK;
}

void XtAppCatalogActivity::wifiSelectionCancelled() {
  {
    RenderLock lock(*this);
    state = State::BROWSING;
    pendingInstallIndex = -1;
  }
  requestUpdate();
}

void XtAppCatalogActivity::downloadFinished(const bool cancelled) {
  if (cancelled) {
    {
      RenderLock lock(*this);
      state = State::BROWSING;
      pendingInstallIndex = -1;
    }
    requestUpdate();
    return;
  }

  const char* appName = (pendingInstallIndex >= 0 && pendingInstallIndex < static_cast<int>(CATALOG_COUNT))
                            ? kCatalog[pendingInstallIndex].name
                            : "App";
  {
    RenderLock lock(*this);
    doneTitle = std::string("Installed ") + appName + "!";
    state = State::DONE;
  }
  requestUpdate();
}

bool XtAppCatalogActivity::handleCustomInput() {
  if (CatalogActivity::handleCustomInput()) return true;
  if (state != State::DONE) return false;

  int x = 0, y = 0;
  if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
      mappedInput.wasReleased(MappedInputManager::Button::Confirm) || mappedInput.wasScreenTapped(x, y)) {
    {
      RenderLock lock(*this);
      state = State::BROWSING;
      pendingInstallIndex = -1;
    }
    requestUpdate();
  }
  return true;
}

void XtAppCatalogActivity::onBackButton() {
  if (state == State::ERROR || state == State::DONE) {
    {
      RenderLock lock(*this);
      state = State::BROWSING;
      pendingInstallIndex = -1;
    }
    requestUpdate();
    return;
  }
  finish();
}

void XtAppCatalogActivity::drawFooter() {
  MappedInputManager::Labels labels;
  switch (state) {
    case State::BROWSING: {
      const bool isInstalled =
          nav.selected >= 0 && nav.selected < static_cast<int>(CATALOG_COUNT) && installed[nav.selected];
      labels =
          mappedInput.mapLabels(tr(STR_BACK), isInstalled ? "Reinstall" : "Install", tr(STR_DIR_UP), tr(STR_DIR_DOWN));
      break;
    }
    case State::DOWNLOADING:
      labels = mappedInput.mapLabels(tr(STR_CANCEL), "", "", "");
      break;
    case State::ERROR:
      labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_RETRY), "", "");
      break;
    case State::DONE:
      labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_SELECT), "", "");
      break;
    default:
      labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
      break;
  }
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

void XtAppCatalogActivity::buildScreen(UiScreen& screen) {
  screenHeader(screen, "Licorice Apps");
  if (buildStatusScreen(screen, true, true)) return;

  if (state == State::DONE) {
    catalogCenteredBlock(screen, {{doneTitle.c_str(), true}, {"Press Select to return."}});
    return;
  }

  if (rowsDirty) {
    rebuildRowItems();
  }

  freeink::ui::ListProps props;
  props.items = rowItems.data();
  props.count = static_cast<uint16_t>(rowItems.size());
  props.action = ACTION_ROW;
  props.inputMask = freeink::ui::InputTouch;
  props.valueInset = 8;
  props.subtitleText = screen.theme().smallText;
  props.subtitleText.maxLines = 1;
  syncListViewport(screen, props);
  screen.list(props);
}

}  // namespace apps
