#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "ProgressPersistence.h"
#include "ReaderActivity.h"
#include "components/OptionPopup.h"
#include "util/LitePdf.h"
#include "util/MangaZoom.h"

// Visual page-based reader for CBZ comic/manga archives, standalone images /
// image folders (.jpg/.jpeg/.png/.webp/.bmp), and scanned JPEG PDF pages.
// Inherits ReaderActivity so ReaderActivity::create() dispatches directly here.
class VisualFileReaderActivity final : public ReaderActivity {
 public:
  explicit VisualFileReaderActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string bookPath,
                                    bool allowFastInitialRefresh)
      : ReaderActivity("VisualFileReader", renderer, mappedInput, std::move(bookPath), allowFastInitialRefresh) {}
  ~VisualFileReaderActivity() override = default;

  void onExit() override;
  void prepareForSleep() override;

  bool pageTurn(bool isForward) override;
  bool skipPages(int amount) override;
  bool isAtEndOfBook() const override;
  bool onReturnFromEndOfBook() override;

  ScreenshotInfo getScreenshotInfo() const override;

 private:
  enum class Mode : uint8_t {
    Cbz = 0,
    ImageFolder,
    ImagePdf,
  };

  Mode mode = Mode::ImageFolder;
  std::string title;
  std::string folderPath;
  std::string loadErrorMessage;

  // Mode-specific page tables (only one vector is populated per session).
  std::vector<std::string> cbzEntries;
  std::vector<std::string> imageEntries;
  std::vector<litepdf::PdfImagePage> pdfPages;

  uint32_t currentPage = 0;
  bool rtlMode = false;
  bool hudVisible = true;
  bool endReachedRtl = false;
  neko::GuidedZoomState zoomState;
  readerprogress::ProgressDebouncer progressDebouncer;
  OptionPopup quickMenu;

  // Cached decoded BMP state on SD (/.crosspoint/tmp/fr_page.bmp) so stepping
  // through guided zoom zones or dismissing overlays avoids re-decoding.
  uint32_t cachedPageIndex = UINT32_MAX;
  bool cachedHighRes = false;
  bool cachedSourceIsDirectBmp = false;
  std::string cachedDirectBmpPath;

  uint32_t getPageCount() const;
  const char* modeShortTag() const;
  void invalidatePageCache();
  void cleanupTempFiles();

  bool loadCbz();
  bool loadImageFolder();
  bool loadImagePdf();

  std::string progressFilePath() const;
  void loadProgress(bool restorePage);
  bool saveProgress();
  void flushProgress();

  void openQuickMenu();
  neko::ZoomViewport viewportForZone(uint8_t zone, uint16_t pageW, uint16_t pageH) const;
  const char* zoneShortLabel(uint8_t zone) const;

  bool preparePageBitmap(uint32_t pageIndex, bool wantHighRes, uint16_t screenW, uint16_t screenH,
                         std::string& outBmpPath);
  bool drawBmp1x(const std::string& bmpPath, uint16_t screenW, uint16_t screenH);
  bool drawBmpZoomed(const std::string& bmpPath, uint8_t activeZone, uint16_t screenW, uint16_t screenH);
  void drawZoomMinimap(uint8_t activeZone, uint16_t pageW, uint16_t pageH) const;
  void drawHudPill(uint32_t pageIndex, bool isZoomed, uint8_t activeZone) const;
  void drawOverlays(uint32_t pageIndex, bool isZoomed, uint8_t activeZone, uint16_t pageW, uint16_t pageH) const;

  // ReaderActivity hooks
  bool loadBook() override;
  bool handleLoadFailure() override;
  std::string getBookTitle() const override { return title; }
  std::string getBookAuthor() const override { return ""; }
  std::string getBookThumbBmpPath() const override { return ""; }
  bool handleFormatInput() override;
  bool reversePageTurnButtons() const override { return !isAtEndOfBook() && rtlMode; }
  bool endedWithReversedTurns() const override { return endReachedRtl; }
  bool inputOverPage() const override { return quickMenu.isActive() || endOfBookMenuActive(); }
  bool remoteShortcut(bool readerMenu) override;
  void applyInitialOrientation() override;
  void renderBook() override;
};
