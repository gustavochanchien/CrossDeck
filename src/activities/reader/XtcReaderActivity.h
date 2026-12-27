#pragma once

#include <BoardConfig.h>
#include <Xtc.h>

#include <memory>
#include <string>

#include "ProgressPersistence.h"
#include "ReaderActivity.h"
#if FREEINK_CAP_FRONTLIGHT
#include "FrontlightEdgeSwipe.h"
#endif
#include "util/ChapterEndStats.h"
#include "util/MangaZoom.h"

class XtcReaderActivity final : public ReaderActivity {
  std::shared_ptr<Xtc> xtc;
  uint32_t currentPage = 0;
  neko::GuidedZoomState zoomState;
  // Zoom (right-to-left turns) was on when the last page was turned past; pageTurn()
  // exits zoom there, so remember it for the chapter-end screen's Continue button.
  bool endReachedZoomed = false;
  bool markedMangaRead = false;
  readerprogress::ProgressDebouncer progressDebouncer;
#if FREEINK_CAP_FRONTLIGHT
  frontlightedge::Controller frontlightEdgeSwipe;
  frontlightedge::FeedbackState frontlightEdgeFeedback;
#endif

  // End-of-chapter summary for a chapter in a /Manga/<series>/ folder (mangaChapter).
  // dwell is shared between pageTurn() (main task) and render (render task); both hold
  // the RenderLock. history and carry are set once in loadBook().
  bool mangaChapter = false;
  chapterend::DwellTimer dwell;
  chapterend::History history;
  chapterend::SessionCarry carry;
  uint16_t seriesRead = 0;
  uint16_t seriesTotal = 0;

  enum class StatusBarOverlayPosition { Bottom, Top };
  struct StatusBarInfo {
    int currentPage;
    int pageCount;
    std::string title;
  };

  void renderPage();
  bool renderHighRes1BitPage(uint32_t pageIndex, bool isZoomed, uint8_t activeZone, bool isAutoZoomOverview,
                             uint16_t screenW, uint16_t screenH);
  void drawZoomMinimap(bool isZoomed, uint8_t activeZone) const;
  void drawReadingButtonHints(bool isZoomed, bool isAutoZoomOverview) const;
  void drawOverlays(bool isGrayDifferentialPass, uint32_t pageIndex, bool isZoomed, uint8_t activeZone,
                    bool isAutoZoomOverview) const;
  void openChapterSelection();
  void renderStatusBarOverlay(GfxRenderer& renderer, StatusBarOverlayPosition position, uint32_t pageIndex) const;
  StatusBarInfo getStatusBarInfo(uint32_t pageIndex) const;
  bool saveProgress();
  void flushProgress();
  void loadProgress();
  void markMangaReadIfFinished(bool reachedEndOfBook = false);

  bool loadBook() override;
  std::string getBookTitle() const override { return xtc ? xtc->getTitle() : ""; }
  std::string getBookAuthor() const override { return xtc ? xtc->getAuthor() : ""; }
  std::string getBookThumbBmpPath() const override { return xtc ? xtc->getThumbBmpPath() : ""; }
  bool handleFormatInput() override;
  bool reversePageTurnButtons() const override { return !isAtEndOfBook() && zoomState.rtlControlsActive(); }
  bool endedWithReversedTurns() const override { return endReachedZoomed; }
  void renderBook() override;
  void onEndOfBookRendered() override;
  bool prepareChapterEndStats(chapterend::Stats& out) override;
  void onOpenFromEndOfBook(const std::string& path) override;
  void applyInitialOrientation() override;

 public:
  explicit XtcReaderActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string bookPath,
                             bool allowFastInitialRefresh)
      : ReaderActivity("XtcReader", renderer, mappedInput, std::move(bookPath), allowFastInitialRefresh) {}
  ~XtcReaderActivity() override = default;

  void onExit() override;
  void prepareForSleep() override;

  bool pageTurn(bool isForward) override;
  bool skipPages(int amount) override;
  bool isAtEndOfBook() const override;
  bool onReturnFromEndOfBook() override;

  ScreenshotInfo getScreenshotInfo() const override;
};
