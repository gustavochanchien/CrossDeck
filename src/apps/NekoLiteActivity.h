#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "activities/Activity.h"
#include "components/UITheme.h"
#include "util/MangaDexClient.h"

namespace apps {

// Native CrossDeck MangaDex reader & downloader ("Neko-Lite").
// Minimal flow: Search / Popular / Starred Books / Downloads ->
// either stream pages live over Wi-Fi (with 2x zoom) or download to native
// 1-bit Atkinson-dithered .xtc chapters under /Manga/<Title>/ with progress bar.
class NekoLiteActivity final : public Activity {
 public:
  NekoLiteActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("NekoLite", renderer, mappedInput) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;

  bool preventAutoSleep() override {
    return state == State::LOADING || state == State::DOWNLOADING || state == State::CONVERTING;
  }
  // Support BLE remote while browsing offline; stop BLE cleanly before activating Wi-Fi/TLS.
  bool acceptsRemoteInput() const override {
    return !wifiUsed && state != State::LOADING && state != State::DOWNLOADING && state != State::CONVERTING;
  }

 private:
  enum class State : uint8_t {
    HOME = 0,
    MANGA_LIST,
    CHAPTER_LIST,
    CHAPTER_ACTION,
    DOWNLOADED_LIST,
    STREAM_READER,
    LOADING,
    DOWNLOADING,
    CONVERTING,
    DONE,
    ERROR,
  };

  enum class ListMode : uint8_t {
    SEARCH = 0,
    POPULAR,
    SAVED,
  };

  enum class PendingAction : uint8_t {
    NONE = 0,
    FETCH_MANGA_LIST,
    FETCH_CHAPTERS,
    DOWNLOAD_CHAPTER,
    START_STREAM,
    FETCH_STREAM_PAGE,
  };

  struct SavedSeries {
    std::string id;
    std::string title;
  };

  struct DownloadedChapter {
    std::string series;
    std::string filename;
    std::string fullPath;
  };

  State state = State::HOME;
  State returnState = State::HOME;
  ListMode listMode = ListMode::POPULAR;
  PendingAction pendingAction = PendingAction::NONE;

  int homeSelected = 0;
  int mangaSelected = 0;
  int chapterSelected = 0;
  int actionSelected = 0;
  int downloadedSelected = 0;

  std::string searchQuery;
  int mangaOffset = 0;
  int mangaTotal = 0;
  std::vector<neko::MangaSummary> mangaList;

  neko::MangaSummary selectedManga;
  int chapterOffset = 0;
  int chapterTotal = 0;
  std::vector<neko::MangaChapter> chapterList;
  neko::MangaChapter selectedChapter;

  // Wi-Fi streaming reader state (one decoded page BMP on SD at a time)
  neko::AtHomeInfo streamAtHome;
  size_t streamPageIdx = 0;
  bool streamZoomed = false;
  uint8_t streamZoomZone = 0;
  bool streamPageReady = false;

  std::vector<SavedSeries> savedLibrary;
  std::vector<DownloadedChapter> downloadedChapters;

  std::string statusTitle;
  std::string statusDetail;
  std::string errorMsg;
  std::string readyXtcPath;
  int progressDone = 0;
  int progressTotal = 0;

  bool wifiUsed = false;
  bool restartingToReader = false;

  // SD-card-only persistence (/.crossink/neko/library.json & /Manga/*/*.xtc)
  void loadSavedLibrary();
  void saveSavedLibrary() const;
  bool isSavedSeries(const std::string& id) const;
  void toggleSavedSeries(const std::string& id, const std::string& title);
  void scanDownloadedChapters();
  void cleanupTempDir() const;

  // Wi-Fi + navigation helpers
  static bool isWifiConnected();
  void ensureWifiThen(PendingAction action, const char* loadingTitle = "Contacting MangaDex...",
                      const char* loadingDetail = "Streaming API response over HTTPS");
  void launchSearchKeyboard();
  void openXtcInReader(const std::string& xtcPath);

  // Blocking network / conversion workflows executed from loop()
  void runPendingAction();
  void doFetchMangaList();
  void doFetchChapters();
  void doDownloadAndConvertChapter();
  void doStartStream();
  void doFetchStreamPage();

  void renderStreamedBmpPage() const;
  void setError(const std::string& msg, State backTarget);
  void drawHeader(const Rect& safe, const char* title, const std::string& rightBadge) const;
  void drawMenuButtonHints(const char* backLabel, const char* confirmLabel, const char* auxLeft = "",
                           const char* auxRight = "") const;
};

}  // namespace apps
