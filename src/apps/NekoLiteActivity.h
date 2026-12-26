#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "activities/Activity.h"
#include "components/UITheme.h"
#include "util/ChapterEndStats.h"
#include "util/MangaDexClient.h"
#include "util/MangaZoom.h"
#include "util/NekoReadStore.h"

namespace apps {

// Native CrossDeck MangaDex reader & downloader ("Neko-Lite").
// Search / Latest Readable / Starred Books / Downloads manager (with read tracking
// and space-aware series batch downloads) -> stream live over Wi-Fi or save 2x HD
// .xtc chapters under /Manga/<Title>/.
class NekoLiteActivity final : public Activity {
 public:
  NekoLiteActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("NekoLite", renderer, mappedInput) {}

  void onEnter() override;
  void onExit() override;
  void prepareForSleep() override { enteringSleep = true; }
  bool handleHomeGesture() override {
    onGoHome();
    return true;
  }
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
    SERIES_DOWNLOAD_CONFIRM,
    DOWNLOADED_SERIES,
    DOWNLOADED_SERIES_ACTION,
    DOWNLOADED_CHAPTERS,
    DOWNLOADED_CHAPTER_ACTION,
    STREAM_READER,
    STREAM_CHAPTER_END,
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
    DOWNLOAD_SERIES,
    START_STREAM,
    FETCH_STREAM_PAGE,
  };

  struct SavedSeries {
    std::string id;
    std::string title;
  };

  struct DownloadedSeriesSummary {
    std::string series;
    std::string dirPath;
    int totalChapters = 0;
    int readChapters = 0;
    uint64_t totalBytes = 0;
  };

  struct DownloadedChapter {
    std::string series;
    std::string filename;
    std::string fullPath;
    uint64_t sizeBytes = 0;
    bool isRead = false;
  };

  enum class SeriesOptionKind : uint8_t {
    DOWNLOAD_BATCH = 0,
    OPEN_DOWNLOADS,
    CANCEL,
  };

  struct SeriesDownloadOption {
    SeriesOptionKind kind = SeriesOptionKind::CANCEL;
    int maxChapters = 0;  // 0 = all remaining
    bool skipRead = true;
    std::string title;
    std::string sub;
  };

  State state = State::HOME;
  State returnState = State::HOME;
  ListMode listMode = ListMode::POPULAR;
  PendingAction pendingAction = PendingAction::NONE;

  int homeSelected = 0;
  int mangaSelected = 0;
  int chapterSelected = 0;
  int actionSelected = 0;
  int seriesConfirmSelected = 0;
  int downloadedSeriesSelected = 0;
  int downloadedSeriesActionSelected = 0;
  int downloadedChapterSelected = 0;
  int downloadedChapterActionSelected = 0;

  int seriesDownloadMaxChapters = 0;  // 0 = entire series; >0 = cap to N chapters
  bool seriesDownloadSkipRead = true;
  neko::SeriesStoragePlan seriesPlan;
  std::vector<SeriesDownloadOption> seriesOptions;

  std::string searchQuery;
  int mangaOffset = 0;
  int mangaTotal = 0;
  std::vector<neko::MangaSummary> mangaList;

  neko::MangaSummary selectedManga;
  int chapterOffset = 0;
  int chapterTotal = 0;
  std::vector<neko::MangaChapter> chapterList;
  std::vector<uint8_t> chapterDownloadedCache;
  neko::MangaChapter selectedChapter;

  // Wi-Fi streaming reader state (one decoded high-res page BMP on SD at a time)
  neko::AtHomeInfo streamAtHome;
  size_t streamPageIdx = 0;
  int streamConsecutiveFallbacks = 0;
  neko::GuidedZoomState streamZoom;
  bool streamPageReady = false;
  bool streamIgnoreConfirmRelease = false;

  // End of a streamed chapter (STREAM_CHAPTER_END): a reading summary and Next chapter /
  // Back to chapters, with the front Right button continuing (chapterend::routeMenuKeys).
  // streamDwell times the chapter being streamed; streamCarry holds the session's earlier
  // chapters, continued from this screen. Main task only, except streamDwell.pageShown()
  // on the render task: every streamDwell access holds the RenderLock.
  chapterend::DwellTimer streamDwell;
  chapterend::SessionCarry streamCarry;
  chapterend::Lines streamEndLines;
  size_t streamNextIndex = 0;  // chapterList index of the next chapter; size() when it is not loaded
  bool streamNextOnNextPage = false;
  int streamEndSelected = 0;
  bool streamEndContinueArmed = false;
  // Zoom (right-to-left turns, Up advancing) was on when the chapter ended: Up continues.
  bool streamEndReversed = false;
  // Set by Continue when the next chapter is on the next chapter-feed page: the fetch
  // then streams the first chapter after streamFinishedChapter.
  bool autoStreamAfterFetch = false;
  std::string streamFinishedChapter;

  std::vector<SavedSeries> savedLibrary;
  neko::NekoReadStore readStore;

  std::vector<DownloadedSeriesSummary> downloadedSeries;
  int totalDownloadedChapters = 0;
  uint64_t totalMangaBytes = 0;
  bool sdSpaceKnown = false;
  uint64_t sdFreeBytes = 0;

  std::string activeDownloadedSeries;
  std::vector<DownloadedChapter> activeSeriesChapters;

  std::string statusTitle;
  std::string statusDetail;
  std::string statusSubDetail;
  std::string statusMetrics;
  std::string statusBadge;
  std::string doneHeader;
  std::string doneHeading;
  std::string errorMsg;
  std::string readyXtcPath;
  int progressDone = 0;
  int progressTotal = 0;

  std::string cachedWifiSsid;
  std::string cachedWifiPass;
  bool wifiUsed = false;
  bool restartingToReader = false;
  bool enteringSleep = false;
  bool cancelByPowerOrHome = false;
  unsigned long lastCancelPollMs = 0;

  // SD-card-only persistence (/.crossink/neko/library.json, read_state.txt, /Manga/*/*.xtc)
  void loadSavedLibrary();
  void saveSavedLibrary() const;
  bool isSavedSeries(const std::string& id) const;
  void toggleSavedSeries(const std::string& id, const std::string& title);
  void refreshSdFreeSpace();
  void scanDownloadedSeries(bool refreshFreeSpace = false);
  void rebuildChapterDownloadedCache();
  void scanChaptersForSeries(const std::string& seriesDir);
  int deleteReadChaptersInSeries(const std::string& seriesDir);
  void markAllChaptersInSeries(const std::string& seriesDir, bool read);
  void cleanupTempDir() const;

  void prepareSeriesDownloadConfirm();

  // Wi-Fi + navigation helpers
  static bool isWifiConnected();
  void captureWifiCredentials();
  bool reconnectWifiForBatch(bool* cancelFlag);
  void ensureWifiThen(PendingAction action, const char* loadingTitle = "Contacting MangaDex...",
                      const char* loadingDetail = "Streaming API response over HTTPS");
  void launchSearchKeyboard();
  void openXtcInReader(const std::string& xtcPath);

  // Blocking network / conversion workflows executed from loop()
  void runPendingAction();
  void doFetchMangaList();
  void doFetchChapters();
  bool pollDownloadCancel(bool& cancelled);
  bool downloadBestPage(neko::PageSession& session, const neko::AtHomeInfo& atHome, size_t pageIdx,
                        const std::string& destPath, const bool* cancelFlag, std::string& outErr,
                        const std::function<bool()>& shouldCancel = {},
                        int* consecutiveFallbackCount = nullptr) const;
  void refreshSeriesCoverCaches(const std::string& seriesDirPath) const;
  void ensureSeriesCoverDownloaded(const bool* cancelFlag, const std::function<bool()>& shouldCancel = {});
  void doDownloadAndConvertChapter();
  void doDownloadSeries();
  void doStartStream();
  void doFetchStreamPage();

  void enterStreamChapterEnd();
  bool streamEndHasNext() const { return streamNextIndex < chapterList.size() || streamNextOnNextPage; }
  void continueToNextChapter();
  void leaveStreamToChapterList();

  void drawStreamOverlays(bool isGrayDifferentialPass) const;
  void renderStreamedBmpPage() const;
  void setError(const std::string& msg, State backTarget);
  void drawHeader(const Rect& safe, const char* title, const std::string& rightBadge) const;
  void drawMenuButtonHints(const char* backLabel, const char* confirmLabel, const char* auxLeft = "",
                           const char* auxRight = "") const;
};

}  // namespace apps
