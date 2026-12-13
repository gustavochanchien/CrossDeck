#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "activities/Activity.h"
#include "components/UITheme.h"
#include "util/FreeBooksClient.h"

namespace apps {

// Native CrossDeck public-domain EPUB browser & downloader ("FreeBooks").
// Search / Popular Classics / Curated Topics / Starred Books / Downloads manager
// across Project Gutenberg (Gutendex), Internet Archive (non-lending EPUBs),
// Wikisource (WS Export), and optional Standard Ebooks OPDS (Patrons Circle).
// Hardened with HTTP Range + If-Range resume, automatic Wi-Fi reconnect,
// ZIP EOCD integrity checks, SD free-space safety reserves, and atomic commits.
class FreeBooksActivity final : public Activity {
 public:
  FreeBooksActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("FreeBooks", renderer, mappedInput) {}

  void onEnter() override;
  void onExit() override;
  void prepareForSleep() override { enteringSleep = true; }
  bool handleHomeGesture() override {
    onGoHome();
    return true;
  }
  void loop() override;
  void render(RenderLock&&) override;

  bool preventAutoSleep() override { return state == State::LOADING || state == State::DOWNLOADING; }
  bool acceptsRemoteInput() const override {
    return !wifiUsed && state != State::LOADING && state != State::DOWNLOADING;
  }

 private:
  enum class State : uint8_t {
    HOME = 0,
    POPULAR_CHARTS,
    CATEGORIES,
    BOOK_LIST,
    BOOK_DETAIL,
    DOWNLOADS,
    DOWNLOAD_ACTION,
    LOADING,
    DOWNLOADING,
    DONE,
    ERROR,
  };

  enum class ListMode : uint8_t {
    SEARCH = 0,
    POPULAR,
    TOPIC,
    STARRED,
  };

  enum class PendingAction : uint8_t {
    NONE = 0,
    FETCH_BOOKS,
    DOWNLOAD_BOOK,
  };

  enum class BookRowStatus : uint8_t {
    NONE = 0,
    ON_SD,
    PARTIAL,
  };

  struct DownloadedBook {
    std::string filename;
    std::string displayTitle;
    std::string fullPath;  // Full .epub path (for partials, the target .epub path without ".part")
    uint64_t sizeBytes = 0;
    bool isPartial = false;
  };

  enum class DetailActionKind : uint8_t {
    READ_NOW = 0,
    RESUME_PARTIAL,
    DOWNLOAD_STD,
    DOWNLOAD_TEXT_ONLY,
    DISCARD_PARTIAL,
    TOGGLE_STAR,
    DELETE_LOCAL,
  };

  struct DetailAction {
    DetailActionKind kind = DetailActionKind::DOWNLOAD_STD;
    std::string title;
    std::string sub;
  };

  State state = State::HOME;
  State returnState = State::HOME;
  ListMode listMode = ListMode::POPULAR;
  PendingAction pendingAction = PendingAction::NONE;

  freebooks::Source activeSource = freebooks::Source::ALL;
  std::string sePatronEmail;

  int homeSelected = 0;
  int popularChartSelected = 0;
  int categoryTab = 0;       // freebooks::CategoryGroup index
  int categorySelected = 0;  // Index within filtered category indices
  int activeTopicIdx = 0;    // Absolute index into curatedTopics()
  int bookSelected = 0;
  int detailSelected = 0;
  int downloadSelected = 0;
  int downloadActionSelected = 0;

  std::string searchQuery;
  int currentPage = 1;
  int totalEstimate = 0;
  bool hasNextPage = false;
  std::string listWarning;
  std::vector<freebooks::BookSummary> bookList;
  std::vector<BookRowStatus> bookRowStatuses;

  freebooks::BookSummary selectedBook;
  bool downloadNoImages = false;
  bool downloadResumeAllowed = true;
  std::string detailLocalPath;
  uint64_t detailLocalSize = 0;
  bool detailLocalDamaged = false;
  freebooks::PartialInfo detailPartial;
  bool detailPartialNoImages = false;
  std::vector<DetailAction> detailActions;

  std::vector<freebooks::BookSummary> starredBooks;
  std::vector<DownloadedBook> downloadedBooks;
  int completeDownloadCount = 0;
  int partialDownloadCount = 0;
  uint64_t totalDownloadedBytes = 0;
  bool sdSpaceKnown = false;
  uint64_t sdFreeBytes = 0;

  std::string statusTitle;
  std::string statusDetail;
  std::string statusMetrics;
  std::string statusBadge;
  std::string errorMsg;
  std::string readyEpubPath;
  uint64_t readyEpubBytes = 0;
  size_t progressDownloaded = 0;
  size_t progressTotal = 0;

  std::string cachedWifiSsid;
  std::string cachedWifiPass;
  bool wifiUsed = false;
  bool restartingToReader = false;
  bool enteringSleep = false;
  bool cancelByPowerOrHome = false;
  unsigned long lastCancelPollMs = 0;
  mutable State lastRenderedState = State::ERROR;
  mutable int lastRenderedPage = -1;
  mutable bool forceCleanRefresh = true;
  mutable uint8_t progressPulseStep = 0;

  // SD-card-only persistence (/.crossink/freebooks/config.json, starred.json, /Books/FreeBooks/*.epub)
  void loadConfig();
  void saveConfig() const;
  void loadStarredBooks();
  void saveStarredBooks() const;
  bool isStarred(const freebooks::BookSummary& book) const;
  void toggleStarred(const freebooks::BookSummary& book);
  void refreshSdFreeSpace();
  void scanDownloadedBooks(bool refreshFreeSpace = false);

  std::vector<int> filteredCategoryIndices() const;
  void refreshBookRowStatuses();
  std::string resolveExistingLocalPath(const freebooks::BookSummary& book, uint64_t* outSize = nullptr) const;
  void rebuildDetailActions();

  // Wi-Fi + input helpers
  static bool isWifiConnected();
  void captureWifiCredentials();
  bool reconnectWifiForDownload(bool& cancelled);
  void ensureWifiThen(PendingAction action, const char* loadingTitle, const char* loadingDetail);
  void launchSearchKeyboard();
  void launchPatronEmailKeyboard();
  void openEpubInReader(const std::string& epubPath);
  bool pollCancel(bool& cancelled);

  // Blocking network workflows driven from loop()
  void runPendingAction();
  void doFetchBooks();
  void doDownloadBook();

  // Rendering helpers
  void setError(const std::string& msg, State backTarget);
  void finishRender(bool allowCleanTransition = true, int activePage = -1) const;
  void drawHeader(const Rect& safe, const char* title, const std::string& rightBadge) const;
  int drawPillBadge(int rightEdgeX, int y, const char* text, bool fg) const;
  void drawOverflowFooter(int x, int w, int y, int footerH, const struct ListScrollMetrics& scroll) const;
  void drawScrollbar(int trackX, int trackTop, int trackH, int thumbY, int thumbH) const;
  int drawWrappedText(int fontId, const Rect& safe, int xOffset, int startY, int maxWidth, const std::string& text,
                      int maxLines, bool centered) const;
  void drawMenuButtonHints(const char* backLabel, const char* confirmLabel, const char* auxLeft = "",
                           const char* auxRight = "") const;
};

}  // namespace apps
