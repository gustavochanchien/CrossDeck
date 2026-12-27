#include "XtcReaderActivity.h"

#include <BitmapHelpers.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Memory.h>

#include <algorithm>

#include "CrossPointSettings.h"
#if FREEINK_CAP_FRONTLIGHT
#include "FrontlightEdgeSwipeHelper.h"
#endif
#include "ProgressFile.h"
#include "ReaderActivity.h"
#include "ReaderUtils.h"
#include "XtcReaderChapterSelectionActivity.h"
#include "activities/RenderLock.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/LibrarySeriesHelper.h"
#include "util/MangaLabelMode.h"
#include "util/MangaZoom.h"
#include "util/NekoReadStore.h"

bool XtcReaderActivity::loadBook() {
  auto loadedXtc = makeUniqueNoThrow<Xtc>(bookPath, "/.crosspoint");
  if (!loadedXtc) {
    LOG_ERR("XTR", "Failed to allocate XTC object");
    return false;
  }
  if (!loadedXtc->load()) {
    LOG_ERR("XTR", "Failed to load XTC");
    return false;
  }
  xtc = std::move(loadedXtc);
  xtc->setupCacheDir();
  loadProgress();

  // Always empty the hand-over slot, so a carry meant for this path can't outlive
  // the hand-over; only a manga chapter uses it.
  const chapterend::SessionCarry handedOver = chapterend::takeCarry(bookPath);
  mangaChapter = library::isMangaSeriesFolderPath(FsHelpers::extractFolderPath(bookPath));
  if (mangaChapter) {
    carry = handedOver;
    // Earlier sittings are read now, before this one can be flushed into the log.
    chapterend::loadChapterHistory(bookPath, history);
  }
  return true;
}

void XtcReaderActivity::openChapterSelection() {
  if (xtc && xtc->hasChapters() && !xtc->getChapters().empty()) {
    startActivityForResult(std::make_unique<XtcReaderChapterSelectionActivity>(renderer, mappedInput, xtc, currentPage),
                           [this](const ActivityResult& result) {
                             if (!result.isCancelled) {
                               {
                                 RenderLock lock(*this);
                                 currentPage = std::get<PageResult>(result.data).page;
                                 // A jump is navigation, not reading.
                                 dwell.leavePage(millis(), false);
                               }
                               requestUpdate();
                             }
                           });
  }
}

bool XtcReaderActivity::handleFormatInput() {
  if (!xtc) {
    return false;
  }

#if FREEINK_CAP_FRONTLIGHT
  {
    bool edgeUpdate = false;
    const bool edgeHandled = frontlightedge::handleReaderLoop(
        frontlightEdgeSwipe, frontlightEdgeFeedback, renderer, mappedInput,
        !isAtEndOfBook() && SETTINGS.touchReaderControls, millis(), edgeUpdate);
    if (edgeUpdate) requestUpdate();
    if (edgeHandled) {
      return true;
    }
  }
#endif

  // When zoomed in (2x), Back exits zoom cleanly back to normal 1x reading instead of leaving the book.
  if (zoomState.zoomed && mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    {
      RenderLock lock(*this);
      zoomState.exitZoom();
    }
    requestUpdate();
    return true;
  }

  // Long-press Confirm cycles reading control label modes (Off / Compact / Bottom Row / Full).
  const bool hasToc = xtc->hasChapters() && !xtc->getChapters().empty();
  if (!hasToc && mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, ReaderUtils::SKIP_HOLD_MS)) {
    {
      RenderLock lock(*this);
      neko::cycleAndSaveMangaLabelMode(1);
    }
    requestUpdate();
    return true;
  }

  // Enter chapter selection or toggle 2x guided manga zoom on Confirm release / touch menu gesture.
  const bool touchMenu = ReaderUtils::isTouchMenuGesture(renderer, mappedInput);
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm) || touchMenu) {
    if (zoomState.zoomed) {
      {
        RenderLock lock(*this);
        zoomState.exitZoom();
      }
      requestUpdate();
      return true;
    }
    const bool longConfirm = !touchMenu && mappedInput.getHeldTime() >= ReaderUtils::SKIP_HOLD_MS;
    if (hasToc && !longConfirm && !zoomState.autoZoomOnNext) {
      if (touchMenu) haptic_feedback::touchAction();
      openChapterSelection();
      return true;
    }
    // Enter guided 2x RTL manga zoom (starting at Top-Right zone)
    {
      RenderLock lock(*this);
      zoomState.enterZoom();
    }
    requestUpdate();
    return true;
  }
  return false;
}

void XtcReaderActivity::drawZoomMinimap(const bool isZoomed, const uint8_t activeZone) const {
  if (!isZoomed || !xtc) return;
  const auto vp = neko::ZoomViewport::forZone(activeZone, xtc->getPageWidth(), xtc->getPageHeight());
  const int boxW = 24;
  const int boxH = 34;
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

void XtcReaderActivity::drawReadingButtonHints(const bool isZoomed, const bool isAutoZoomOverview) const {
  if (!xtc) return;
  const auto labelMode = neko::getMangaLabelMode();
  if (labelMode == neko::MangaLabelMode::OFF) return;
  const bool hasToc = xtc->hasChapters() && !xtc->getChapters().empty();
  const bool diffGray = renderer.getRenderMode() != GfxRenderer::BW && !renderer.grayPlanesAreAbsolute();
  if (labelMode == neko::MangaLabelMode::COMPACT || labelMode == neko::MangaLabelMode::BOTTOM_ROW) {
    const auto confirmIcon = isZoomed ? neko::MangaConfirmIcon::ZOOM_OUT
                                      : ((hasToc && !isAutoZoomOverview) ? neko::MangaConfirmIcon::MENU
                                                                         : neko::MangaConfirmIcon::ZOOM_IN);
    neko::drawCompactOrAlignedMangaGuides(renderer, mappedInput, labelMode, confirmIcon, diffGray);
    return;
  }

  const bool rtlActive = isZoomed || isAutoZoomOverview;
  const char* backLabel = isZoomed ? "1x" : "Back";
  const char* confirmLabel = isZoomed ? "1x" : ((hasToc && !isAutoZoomOverview) ? "Chapters" : "2x Zoom");
  const char* prevLabel = rtlActive ? "<" : "Prev";
  const char* nextLabel = rtlActive ? ">" : "Next";
  const auto labels = mappedInput.mapLabels(backLabel, confirmLabel, prevLabel, nextLabel);
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);

  const char* fwdPill = rtlActive ? "<" : ">";
  const char* backPill = rtlActive ? ">" : "<";
  const char* sideTop = "";
  const char* sideBottom = "";
  switch (SETTINGS.sideButtonLayout) {
    case CrossPointSettings::SIDE_BUTTON_LAYOUT::PREV_NEXT:
      sideTop = rtlActive ? fwdPill : backPill;
      sideBottom = rtlActive ? backPill : fwdPill;
      break;
    case CrossPointSettings::SIDE_BUTTON_LAYOUT::NEXT_PREV:
      sideTop = rtlActive ? backPill : fwdPill;
      sideBottom = rtlActive ? fwdPill : backPill;
      break;
    case CrossPointSettings::SIDE_BUTTON_LAYOUT::NEXT_NEXT:
      sideTop = rtlActive ? backPill : fwdPill;
      sideBottom = sideTop;
      break;
    case CrossPointSettings::SIDE_BUTTON_LAYOUT::PREV_PREV:
      sideTop = rtlActive ? fwdPill : backPill;
      sideBottom = sideTop;
      break;
    case CrossPointSettings::SIDE_BUTTON_LAYOUT::SIDE_BUTTONS_DISABLED:
    default:
      break;
  }
  if (sideTop[0] != '\0' || sideBottom[0] != '\0') {
    const bool diffGray = renderer.getRenderMode() != GfxRenderer::BW && !renderer.grayPlanesAreAbsolute();
    if (diffGray) {
      // Mask side button hint boxes to 0 bits so differential grayscale passes leave BW labels sharp.
      const int sw = renderer.getScreenWidth();
      const int bw = UITheme::getInstance().getMetrics().sideButtonHintsWidth + 6;
      if (mappedInput.hasEdgeSideButtons()) {
        renderer.fillRect(0, 150, bw, 90, true);
        renderer.fillRect(sw - bw, 150, bw, 90, true);
      } else {
        renderer.fillRect(sw - bw, 300, bw, 220, true);
      }
    } else {
      GUI.drawSideButtonHints(renderer, sideTop, sideBottom);
    }
  }
}

void XtcReaderActivity::drawOverlays(const bool isGrayDifferentialPass, const uint32_t pageIndex, const bool isZoomed,
                                     const uint8_t activeZone, const bool isAutoZoomOverview) const {
  if (!isGrayDifferentialPass) {
    drawZoomMinimap(isZoomed, activeZone);
    if (SETTINGS.statusBarSpec().xtcMode == CrossPointSettings::XTC_STATUS_BAR_MODE::XTC_STATUS_BAR_TOP) {
      renderStatusBarOverlay(renderer, StatusBarOverlayPosition::Top, pageIndex);
    } else {
      renderStatusBarOverlay(renderer, StatusBarOverlayPosition::Bottom, pageIndex);
    }
  } else {
    // Mask status bar / minimap areas to 0 bits on differential LSB/MSB passes so UI text stays pure black/white.
    if (isZoomed) {
      const int x0 = renderer.getScreenWidth() - 24 - 10;
      renderer.fillRect(x0 - 2, 8, 28, 38, true);
    }
    const auto sb = SETTINGS.statusBarSpec();
    if (sb.xtcMode != CrossPointSettings::XTC_STATUS_BAR_MODE::XTC_STATUS_BAR_HIDE) {
      const int statusBarHeight = UITheme::getInstance().getStatusBarHeight();
      if (statusBarHeight > 0) {
        const int hintsPad =
            !BaseTheme::buttonHintsHidden()
                ? neko::mangaLabelLiftPx(neko::getMangaLabelMode(), UITheme::getInstance().getMetrics().buttonHintsHeight)
                : 0;
        if (sb.xtcMode == CrossPointSettings::XTC_STATUS_BAR_MODE::XTC_STATUS_BAR_BOTTOM) {
          const int clearY = std::max(0, renderer.getScreenHeight() - statusBarHeight - hintsPad - 6);
          renderer.fillRect(0, clearY, renderer.getScreenWidth(), statusBarHeight + 8, true);
        } else if (sb.xtcMode == CrossPointSettings::XTC_STATUS_BAR_MODE::XTC_STATUS_BAR_TOP) {
          renderer.fillRect(0, 0, renderer.getScreenWidth(), statusBarHeight + 8, true);
        }
      }
    }
  }
  drawReadingButtonHints(isZoomed, isAutoZoomOverview);
}

void XtcReaderActivity::applyInitialOrientation() { renderer.setOrientation(GfxRenderer::Orientation::Portrait); }

void XtcReaderActivity::markMangaReadIfFinished(const bool reachedEndOfBook) {
  if (markedMangaRead || !xtc) return;
  const uint32_t total = xtc->getPageCount();
  if (total == 0) return;
  // For 1-page chapters, don't mark as read merely upon opening page 1 (peeking at a download);
  // wait until the reader explicitly advances past the page to the end-of-book screen.
  if (total == 1) {
    if (!reachedEndOfBook) return;
  } else if (!reachedEndOfBook && currentPage + 1 < total) {
    return;
  }
  markedMangaRead = true;
  if (mangaChapter) {
    // Same read mark, plus the series count the end-of-chapter summary shows; the read
    // list is loaded once for both.
    chapterend::markReadAndCountSeries(bookPath, seriesRead, seriesTotal);
  } else {
    neko::NekoReadStore::markReadAndSave(bookPath);
  }
}

void XtcReaderActivity::renderBook() {
  if (!xtc) {
    return;
  }

  renderPage();
#if FREEINK_CAP_FRONTLIGHT
  frontlightedge::drawReaderFeedback(renderer, frontlightEdgeFeedback);
#endif
  dwell.pageShown(millis());
  const uint32_t total = xtc->getPageCount();
  const uint32_t clampedPage = (total > 0 && currentPage >= total) ? total - 1 : currentPage;
  if (progressDebouncer.shouldSave(0, static_cast<int>(clampedPage), 0, millis())) {
    saveProgress();
  }
  markMangaReadIfFinished(false);
}

void XtcReaderActivity::onEndOfBookRendered() { markMangaReadIfFinished(true); }

bool XtcReaderActivity::prepareChapterEndStats(chapterend::Stats& out) {
  if (!mangaChapter || !xtc) return false;
  // A 1-page chapter is marked read only on reaching this screen: mark it (and count
  // the series) before the summary is drawn.
  markMangaReadIfFinished(true);
  out = chapterend::compose(history, dwell, carry,
                            static_cast<uint16_t>(std::min<uint32_t>(xtc->getPageCount(), 0xFFFF)));
  out.seriesRead = seriesRead;
  out.seriesTotal = seriesTotal;
  return true;
}

void XtcReaderActivity::onOpenFromEndOfBook(const std::string& path) {
  if (!mangaChapter) return;
  RenderLock lock(*this);
  chapterend::stashCarry(path, chapterend::carryForward(carry, dwell));
}

XtcReaderActivity::StatusBarInfo XtcReaderActivity::getStatusBarInfo(const uint32_t pageIndex) const {
  const auto sb = SETTINGS.statusBarSpec();
  const int bookPageCount = static_cast<int>(xtc->getPageCount());
  const int bookPage = static_cast<int>(pageIndex) + 1;
  std::string title = sb.titleMode == CrossPointSettings::STATUS_BAR_TITLE::BOOK_TITLE ? xtc->getTitle() : "";

  if (!xtc->hasChapters()) {
    return StatusBarInfo{bookPage, bookPageCount, std::move(title)};
  }

  const auto& chapters = xtc->getChapters();
  const auto chapterIt = std::find_if(chapters.begin(), chapters.end(), [pageIndex](const xtc::ChapterInfo& chapter) {
    return pageIndex >= chapter.startPage && pageIndex <= chapter.endPage;
  });

  if (chapterIt == chapters.end() || chapterIt->endPage < chapterIt->startPage) {
    return StatusBarInfo{bookPage, bookPageCount, std::move(title)};
  }

  if (sb.titleMode == CrossPointSettings::STATUS_BAR_TITLE::CHAPTER_TITLE) {
    title = chapterIt->name.empty() ? tr(STR_UNNAMED) : chapterIt->name;
  }

  return StatusBarInfo{static_cast<int>(pageIndex - chapterIt->startPage) + 1,
                       static_cast<int>(chapterIt->endPage - chapterIt->startPage) + 1, std::move(title)};
}

void XtcReaderActivity::renderStatusBarOverlay(GfxRenderer& renderer, const StatusBarOverlayPosition position,
                                               const uint32_t pageIndex) const {
  const auto sb = SETTINGS.statusBarSpec();
  const bool drawBottom = sb.xtcMode == CrossPointSettings::XTC_STATUS_BAR_MODE::XTC_STATUS_BAR_BOTTOM &&
                          position == StatusBarOverlayPosition::Bottom;
  const bool drawTop = sb.xtcMode == CrossPointSettings::XTC_STATUS_BAR_MODE::XTC_STATUS_BAR_TOP &&
                       position == StatusBarOverlayPosition::Top;
  if (!drawBottom && !drawTop) {
    return;
  }

  const int statusBarHeight = UITheme::getInstance().getStatusBarHeight();
  if (statusBarHeight <= 0) {
    return;
  }

  int orientedMarginTop, orientedMarginRight, orientedMarginBottom, orientedMarginLeft;
  renderer.getOrientedViewableTRBL(&orientedMarginTop, &orientedMarginRight, &orientedMarginBottom,
                                   &orientedMarginLeft);

  int clearY;
  int paddingBottom = 0;
  const int hintsLift =
      !BaseTheme::buttonHintsHidden()
          ? neko::mangaLabelLiftPx(neko::getMangaLabelMode(), UITheme::getInstance().getMetrics().buttonHintsHeight)
          : 0;
  if (position == StatusBarOverlayPosition::Bottom) {
    paddingBottom = hintsLift;
    clearY = renderer.getScreenHeight() - orientedMarginBottom - statusBarHeight - paddingBottom - 4;
    if (clearY < 0) {
      clearY = 0;
    }
  } else {
    clearY = orientedMarginTop;
    paddingBottom = renderer.getScreenHeight() - statusBarHeight - orientedMarginBottom - orientedMarginTop - 4;
  }
  const int clearHeight = position == StatusBarOverlayPosition::Bottom
                              ? std::max(0, renderer.getScreenHeight() - orientedMarginBottom - hintsLift - clearY)
                              : statusBarHeight + 4;
  if (clearHeight > 0) {
    renderer.fillRect(0, clearY, renderer.getScreenWidth(), clearHeight, false);
  }

  const int pageCount = static_cast<int>(xtc->getPageCount());
  const int displayPage = static_cast<int>(pageIndex) + 1;
  const float progress = pageCount > 0 ? (static_cast<float>(displayPage) * 100.0f) / pageCount : 0.0f;
  const auto pageInfo = getStatusBarInfo(pageIndex);
  GUI.drawStatusBar(renderer, progress, pageInfo.currentPage, pageInfo.pageCount, pageInfo.title, paddingBottom);
}

bool XtcReaderActivity::renderHighRes1BitPage(const uint32_t pageIndex, const bool isZoomed, const uint8_t activeZone,
                                              const bool isAutoZoomOverview, const uint16_t screenW,
                                              const uint16_t screenH) {
  uint64_t dataOffset = 0;
  uint16_t srcW = 0;
  uint16_t srcH = 0;
  if (!xtc->openPageStream(pageIndex, dataOffset, srcW, srcH)) {
    return false;
  }

  const size_t srcRowBytes = (srcW + 7) / 8;
  constexpr uint16_t kStripRows = 16;
  auto stripBuf = makeUniqueNoThrow<uint8_t[]>(srcRowBytes * kStripRows);
  if (!stripBuf) {
    xtc->closePageStream();
    return false;
  }

  if (isZoomed) {
    // True native 2x zoom: stream the selected RTL zone directly at 1:1 display pixels
    // from the high-resolution page (zero pixel-doubling of 1x dithering).
    const auto vp = neko::ZoomViewport::forZone(activeZone, srcW, srcH);
    renderer.clearScreen();
    const bool exact1To1 = (vp.srcW == screenW && vp.srcH == screenH);
    if (exact1To1) {
      for (uint16_t dy = 0; dy < screenH; dy += kStripRows) {
        const uint16_t rows = static_cast<uint16_t>(std::min<int>(kStripRows, screenH - dy));
        const uint16_t syStart = static_cast<uint16_t>(vp.srcY + dy);
        if (syStart >= srcH) break;
        const uint16_t availRows = static_cast<uint16_t>(std::min<int>(rows, srcH - syStart));
        const size_t needBytes = static_cast<size_t>(availRows) * srcRowBytes;
        if (xtc->readPageStreamAt(dataOffset + static_cast<uint64_t>(syStart) * srcRowBytes, stripBuf.get(),
                                  needBytes) != needBytes) {
          break;
        }
        for (uint16_t r = 0; r < availRows; ++r) {
          const uint8_t* rowPtr = stripBuf.get() + static_cast<size_t>(r) * srcRowBytes;
          const uint16_t outY = static_cast<uint16_t>(dy + r);
          for (uint16_t dx = 0; dx < screenW; ++dx) {
            const uint16_t sx = static_cast<uint16_t>(vp.srcX + dx);
            if (sx >= srcW) break;
            const uint8_t b = rowPtr[sx >> 3];
            if (b == 0xFF && (sx & 7) == 0 && dx + 8 <= screenW) {
              dx += 7;
              continue;
            }
            if (!((b >> (7 - (sx & 7))) & 1U)) {
              renderer.drawPixel(dx, outY, true);
            }
          }
        }
      }
    } else {
      // Cross-device high-res zoom (e.g. X3 chapter opened on X4 screen)
      int loadedStripStart = -1;
      int loadedStripCount = 0;
      for (uint16_t dy = 0; dy < screenH; ++dy) {
        const uint16_t sy = static_cast<uint16_t>(vp.srcY + (static_cast<uint32_t>(dy) * vp.srcH) / screenH);
        if (sy >= srcH) break;
        if (loadedStripStart < 0 || sy < loadedStripStart || sy >= loadedStripStart + loadedStripCount) {
          const uint16_t rows = static_cast<uint16_t>(std::min<int>(kStripRows, srcH - sy));
          const size_t needBytes = static_cast<size_t>(rows) * srcRowBytes;
          if (xtc->readPageStreamAt(dataOffset + static_cast<uint64_t>(sy) * srcRowBytes, stripBuf.get(), needBytes) !=
              needBytes) {
            break;
          }
          loadedStripStart = sy;
          loadedStripCount = rows;
        }
        const uint8_t* rowPtr = stripBuf.get() + static_cast<size_t>(sy - loadedStripStart) * srcRowBytes;
        for (uint16_t dx = 0; dx < screenW; ++dx) {
          const uint16_t sx = static_cast<uint16_t>(vp.srcX + (static_cast<uint32_t>(dx) * vp.srcW) / screenW);
          if (sx >= srcW) break;
          if (!((rowPtr[sx >> 3] >> (7 - (sx & 7))) & 1U)) {
            renderer.drawPixel(dx, dy, true);
          }
        }
      }
    }
    xtc->closePageStream();
    drawOverlays(false, pageIndex, isZoomed, activeZone, isAutoZoomOverview);
    ReaderUtils::displayScrubWithRefreshCycle(renderer, pagesUntilFullRefresh);
    LOG_DBG("XTR", "Rendered high-res page %lu/%lu (native 2x zoom zone %u)", pageIndex + 1, xtc->getPageCount(),
            activeZone);
    markPageRendered();
    return true;
  }

  // 1x full-page view: downsample the 2x high-res 1-bit page to 4-level e-ink grayscale
  // so thin ink lines stay continuous and screentones look smooth instead of grainy.
  const bool exact2x = (srcW == static_cast<uint16_t>(screenW * 2) && srcH == static_cast<uint16_t>(screenH * 2));
  int fitW = screenW;
  int fitH = screenH;
  int padX = 0;
  int padY = 0;
  if (!exact2x) {
    const uint32_t scaleW_num = static_cast<uint32_t>(screenW) * srcH;
    const uint32_t scaleH_num = static_cast<uint32_t>(screenH) * srcW;
    if (scaleW_num <= scaleH_num) {
      fitW = screenW;
      fitH = std::max(1, static_cast<int>((static_cast<uint32_t>(srcH) * screenW) / srcW));
    } else {
      fitH = screenH;
      fitW = std::max(1, static_cast<int>((static_cast<uint32_t>(srcW) * screenH) / srcH));
    }
    padX = std::max(0, (static_cast<int>(screenW) - fitW) / 2);
    padY = std::max(0, (static_cast<int>(screenH) - fitH) / 2);
  }

  const bool directGray = renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Direct).supported();
  const bool absolute = directGray || renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Absolute).supported();

  auto drawDownsampledPass = [&](const GfxRenderer::RenderMode mode) {
    const bool isBw = (mode == GfxRenderer::BW);
    const bool isMsb = (mode == GfxRenderer::GRAYSCALE_MSB);
    if (exact2x) {
      static constexpr uint8_t kZeroBits[4] = {2, 1, 1, 0};
      for (uint16_t dy = 0; dy < screenH; dy += (kStripRows / 2)) {
        const uint16_t dstRows = static_cast<uint16_t>(std::min<int>(kStripRows / 2, screenH - dy));
        const uint16_t srcRows = static_cast<uint16_t>(dstRows * 2);
        const size_t needBytes = static_cast<size_t>(srcRows) * srcRowBytes;
        if (xtc->readPageStreamAt(dataOffset + static_cast<uint64_t>(dy * 2) * srcRowBytes, stripBuf.get(),
                                  needBytes) != needBytes) {
          break;
        }
        for (uint16_t r = 0; r < dstRows; ++r) {
          const uint8_t* r0 = stripBuf.get() + static_cast<size_t>(r * 2) * srcRowBytes;
          const uint8_t* r1 = r0 + srcRowBytes;
          const uint16_t outY = static_cast<uint16_t>(dy + r);
          for (uint16_t byteIdx = 0; byteIdx < srcRowBytes; ++byteIdx) {
            const uint8_t byte0 = r0[byteIdx];
            const uint8_t byte1 = r1[byteIdx];
            // Fast-skip 4 consecutive pure-white output pixels (all 1-bits in both source rows).
            if ((byte0 & byte1) == 0xFF) continue;
            const uint16_t baseDx = static_cast<uint16_t>(byteIdx * 4);
            for (uint8_t k = 0; k < 4; ++k) {
              const uint16_t dx = static_cast<uint16_t>(baseDx + k);
              if (dx >= screenW) break;
              const uint8_t shift = static_cast<uint8_t>(6 - k * 2);
              const uint8_t p0 = (byte0 >> shift) & 3U;
              const uint8_t p1 = (byte1 >> shift) & 3U;
              const uint8_t blackCount = static_cast<uint8_t>(kZeroBits[p0] + kZeroBits[p1]);
              if (blackCount == 0) continue;
              const uint8_t level = neko::mapBlackCoverageToGrayLevel(blackCount, 4);
              if (isBw) {
                renderer.drawPixel(dx, outY, true);
              } else {
                const auto px = grayPlanePixel(level, isMsb, absolute);
                // Absolute passes start from clearScreen(0xFF) (white), so only draw black=true bits.
                if (px.write && (!absolute || px.black)) renderer.drawPixel(dx, outY, px.black);
              }
            }
          }
        }
      }
    } else {
      for (int dy = 0; dy < fitH; ++dy) {
        const uint16_t sy0 = static_cast<uint16_t>((static_cast<uint32_t>(dy) * srcH) / fitH);
        uint16_t sy1 = static_cast<uint16_t>((static_cast<uint32_t>(dy + 1) * srcH) / fitH);
        if (sy1 <= sy0) sy1 = static_cast<uint16_t>(sy0 + 1);
        if (sy1 > srcH) sy1 = srcH;
        const uint16_t spanY = static_cast<uint16_t>(std::min<int>(kStripRows, sy1 - sy0));
        const size_t needBytes = static_cast<size_t>(spanY) * srcRowBytes;
        if (xtc->readPageStreamAt(dataOffset + static_cast<uint64_t>(sy0) * srcRowBytes, stripBuf.get(), needBytes) !=
            needBytes) {
          break;
        }
        const int outY = padY + dy;
        for (int dx = 0; dx < fitW; ++dx) {
          const uint16_t sx0 = static_cast<uint16_t>((static_cast<uint32_t>(dx) * srcW) / fitW);
          uint16_t sx1 = static_cast<uint16_t>((static_cast<uint32_t>(dx + 1) * srcW) / fitW);
          if (sx1 <= sx0) sx1 = static_cast<uint16_t>(sx0 + 1);
          if (sx1 > srcW) sx1 = srcW;
          uint16_t blackCount = 0;
          uint16_t totalSamples = 0;
          for (uint16_t ry = 0; ry < spanY; ++ry) {
            const uint8_t* rowPtr = stripBuf.get() + static_cast<size_t>(ry) * srcRowBytes;
            for (uint16_t sx = sx0; sx < sx1; ++sx) {
              if (!((rowPtr[sx >> 3] >> (7 - (sx & 7))) & 1U)) blackCount++;
              totalSamples++;
            }
          }
          if (blackCount == 0) continue;
          const uint8_t level = neko::mapBlackCoverageToGrayLevel(blackCount, totalSamples);
          if (isBw) {
            renderer.drawPixel(padX + dx, outY, true);
          } else {
            const auto px = grayPlanePixel(level, isMsb, absolute);
            if (px.write && (!absolute || px.black)) renderer.drawPixel(padX + dx, outY, px.black);
          }
        }
      }
    }
  };

  // Single-pass stock Direct 4-gray (e.g. X3 UC8253): clears and paints all 4 shades
  // directly from scratch without a B&W flash or differential baseline ghosting.
  if (directGray && renderer.displayGrayscaleBase(HalDisplay::GrayscaleMode::Direct, HalDisplay::FAST_REFRESH)) {
    for (const auto mode : {GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
      renderer.clearScreen(0xFF);
      renderer.setRenderMode(mode);
      drawDownsampledPass(mode);
      drawOverlays(false, pageIndex, isZoomed, activeZone, isAutoZoomOverview);
      if (mode == GfxRenderer::GRAYSCALE_LSB) {
        renderer.copyGrayscaleLsbBuffers();
      } else {
        renderer.copyGrayscaleMsbBuffers();
      }
    }
    renderer.displayGrayBuffer();
    renderer.setRenderMode(GfxRenderer::BW);
    pagesUntilFullRefresh = SETTINGS.getRefreshFrequency();
    xtc->closePageStream();
    LOG_DBG("XTR", "Rendered high-res page %lu/%lu (1x direct 4-level grayscale from %ux%u)", pageIndex + 1,
            xtc->getPageCount(), srcW, srcH);
    markPageRendered();
    return true;
  }

  // Pass 1: BW base + UI overlays
  renderer.setRenderMode(GfxRenderer::BW);
  renderer.clearScreen();
  drawDownsampledPass(GfxRenderer::BW);
  drawOverlays(false, pageIndex, isZoomed, activeZone, isAutoZoomOverview);

  const bool needCleanBase = (pagesUntilFullRefresh <= 1);
  if (absolute) {
    const auto baseMode = needCleanBase ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH;
    if (!renderer.displayGrayscaleBase(HalDisplay::GrayscaleMode::Absolute, baseMode)) {
      xtc->closePageStream();
      ReaderUtils::displayWithRefreshCycle(renderer, pagesUntilFullRefresh);
      markPageRendered();
      return true;
    }
    pagesUntilFullRefresh = needCleanBase ? SETTINGS.getRefreshFrequency() : (pagesUntilFullRefresh - 1);
  } else if (needCleanBase) {
    if (renderer.grayscaleCapabilities().base == HalDisplay::GrayscaleBase::Combined) {
      renderer.displayGrayscaleBase(HalDisplay::HALF_REFRESH);
    } else {
      renderer.displayBuffer(HalDisplay::HALF_REFRESH);
      renderer.preconditionGrayscale();
    }
    pagesUntilFullRefresh = SETTINGS.getRefreshFrequency();
  } else {
    renderer.displayGrayscaleBase(HalDisplay::FAST_REFRESH);
    pagesUntilFullRefresh--;
  }

  // Snapshot the BW framebuffer in small chunks so cleanup doesn't need a 4th SD pass!
  const bool bwStored = renderer.storeBwBuffer();

  // Pass 2 (LSB) and Pass 3 (MSB)
  for (const auto mode : {GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
    renderer.clearScreen(absolute ? 0xFF : 0x00);
    renderer.setRenderMode(mode);
    drawDownsampledPass(mode);
    drawOverlays(!absolute, pageIndex, isZoomed, activeZone, isAutoZoomOverview);
    if (mode == GfxRenderer::GRAYSCALE_LSB) {
      renderer.copyGrayscaleLsbBuffers();
    } else {
      renderer.copyGrayscaleMsbBuffers();
    }
  }

  renderer.displayGrayBuffer();

  // Restore clean BW baseline into framebuffer + controller RAM
  renderer.setRenderMode(GfxRenderer::BW);
  if (bwStored) {
    renderer.restoreBwBuffer(true);
  } else {
    renderer.clearScreen();
    drawDownsampledPass(GfxRenderer::BW);
    drawOverlays(false, pageIndex, isZoomed, activeZone, isAutoZoomOverview);
    renderer.cleanupGrayscaleWithFrameBuffer();
  }

  xtc->closePageStream();
  LOG_DBG("XTR", "Rendered high-res page %lu/%lu (1x 4-level grayscale from %ux%u)", pageIndex + 1, xtc->getPageCount(),
          srcW, srcH);
  markPageRendered();
  return true;
}

void XtcReaderActivity::renderPage() {
  const ReaderUtils::ReaderRefreshScope readerRefresh;
  const uint32_t pageIndex = currentPage;
  const bool isZoomed = zoomState.zoomed;
  const uint8_t activeZone = zoomState.zone;
  const bool isAutoZoomOverview = !isZoomed && zoomState.autoZoomOnNext;
  const uint16_t pageWidth = xtc->getPageWidth();
  const uint16_t pageHeight = xtc->getPageHeight();
  const uint8_t bitDepth = xtc->getBitDepth();
  const uint16_t screenW = static_cast<uint16_t>(renderer.getScreenWidth());
  const uint16_t screenH = static_cast<uint16_t>(renderer.getScreenHeight());

  // Stream high-resolution 1-bit XTC pages (e.g. 2x Neko-Lite manga) without a >60 KB heap alloc.
  if (bitDepth == 1 && (pageWidth > screenW || pageHeight > screenH)) {
    if (renderHighRes1BitPage(pageIndex, isZoomed, activeZone, isAutoZoomOverview, screenW, screenH)) {
      return;
    }
  }

  size_t pageBufferSize;
  if (bitDepth == 2) {
    pageBufferSize = static_cast<size_t>(pageWidth) * ((static_cast<size_t>(pageHeight) + 7) / 8) * 2;
  } else {
    pageBufferSize = ((pageWidth + 7) / 8) * pageHeight;
  }

  uint8_t* pageBuffer = static_cast<uint8_t*>(malloc(pageBufferSize));
  if (!pageBuffer) {
    LOG_ERR("XTR", "Failed to allocate page buffer (%lu bytes)", pageBufferSize);
    renderer.clearScreen();
    renderer.drawCenteredText(UI_12_FONT_ID, 300, tr(STR_MEMORY_ERROR), true, EpdFontFamily::BOLD);
    renderer.displayBuffer();
    return;
  }

  size_t bytesRead = xtc->loadPage(pageIndex, pageBuffer, pageBufferSize);
  if (bytesRead == 0) {
    LOG_ERR("XTR", "Failed to load page %lu: bufferSize=%lu bitDepth=%u error=%s", pageIndex, pageBufferSize, bitDepth,
            xtc::errorToString(xtc->getLastError()));
    free(pageBuffer);
    renderer.clearScreen();
    renderer.drawCenteredText(UI_12_FONT_ID, 300, tr(STR_PAGE_LOAD_ERROR), true, EpdFontFamily::BOLD);
    renderer.displayBuffer();
    return;
  }

  renderer.clearScreen();

  const auto vp = neko::ZoomViewport::forZone(activeZone, pageWidth, pageHeight);

  if (bitDepth == 2) {
    const size_t planeSize = static_cast<size_t>(pageWidth) * ((static_cast<size_t>(pageHeight) + 7) / 8);
    const uint8_t* plane1 = pageBuffer;
    const uint8_t* plane2 = pageBuffer + planeSize;
    const size_t colBytes = (pageHeight + 7) / 8;

    auto getPixelValue = [&](uint16_t x, uint16_t y) -> uint8_t {
      const size_t colIndex = pageWidth - 1 - x;
      const size_t byteInCol = y / 8;
      const size_t bitInByte = 7 - (y % 8);
      const size_t byteOffset = colIndex * colBytes + byteInCol;
      const uint8_t bit1 = (plane1[byteOffset] >> bitInByte) & 1;
      const uint8_t bit2 = (plane2[byteOffset] >> bitInByte) & 1;
      return (bit1 << 1) | bit2;
    };

    auto sampleValue = [&](uint16_t dx, uint16_t dy) -> uint8_t {
      if (!isZoomed) {
        return (dx < pageWidth && dy < pageHeight) ? getPixelValue(dx, dy) : 0;
      }
      const uint16_t sx = static_cast<uint16_t>(vp.srcX + (dx >> 1));
      const uint16_t sy = static_cast<uint16_t>(vp.srcY + (dy >> 1));
      return (sx < pageWidth && sy < pageHeight) ? getPixelValue(sx, sy) : 0;
    };

    const uint16_t drawW = isZoomed ? screenW : pageWidth;
    const uint16_t drawH = isZoomed ? screenH : pageHeight;

    // Unzoomed full-page portrait frames take GfxRenderer's byte-plane blit,
    // which writes the whole framebuffer from plane1/plane2 in one pass (about
    // 9x faster than drawPixel on C3). It declines (returns false) for zoom,
    // rotation, clipping or a page that does not fill the panel, and the
    // per-pixel loops below handle those.
    auto blitPlane = [&](const GfxRenderer::RenderMode mode) {
      return !isZoomed && renderer.drawXthPortraitPlane(plane1, plane2, pageWidth, pageHeight, mode);
    };

    if (renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Direct).supported() &&
        renderer.displayGrayscaleBase(HalDisplay::GrayscaleMode::Direct, HalDisplay::FAST_REFRESH)) {
      static constexpr uint8_t kXtc2BitToLevel[4] = {3, 1, 2, 0};
      for (const auto mode : {GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
        const bool isMsb = (mode == GfxRenderer::GRAYSCALE_MSB);
        renderer.clearScreen(0xFF);
        renderer.setRenderMode(mode);
        for (uint16_t y = 0; y < drawH; y++) {
          for (uint16_t x = 0; x < drawW; x++) {
            const uint8_t pv = sampleValue(x, y);
            if (pv == 0) continue;
            const auto px = grayPlanePixel(kXtc2BitToLevel[pv], isMsb, true);
            if (px.write && px.black) renderer.drawPixel(x, y, true);
          }
        }
        drawOverlays(false, pageIndex, isZoomed, activeZone, isAutoZoomOverview);
        if (mode == GfxRenderer::GRAYSCALE_LSB) {
          renderer.copyGrayscaleLsbBuffers();
        } else {
          renderer.copyGrayscaleMsbBuffers();
        }
      }
      renderer.displayGrayBuffer();
      renderer.setRenderMode(GfxRenderer::BW);
      pagesUntilFullRefresh = SETTINGS.getRefreshFrequency();
      free(pageBuffer);
      LOG_DBG("XTR", "Rendered page %lu/%lu (direct 2-bit grayscale, zoom=%d)", pageIndex + 1, xtc->getPageCount(),
              isZoomed);
      markPageRendered();
      return;
    }

    if (!blitPlane(GfxRenderer::BW)) {
      for (uint16_t y = 0; y < drawH; y++) {
        for (uint16_t x = 0; x < drawW; x++) {
          if (sampleValue(x, y) >= 1) {
            renderer.drawPixel(x, y, true);
          }
        }
      }
    }
    drawOverlays(false, pageIndex, isZoomed, activeZone, isAutoZoomOverview);

    if (pagesUntilFullRefresh <= 1) {
      if (renderer.grayscaleCapabilities().base == HalDisplay::GrayscaleBase::Combined) {
        renderer.displayGrayscaleBase(HalDisplay::HALF_REFRESH);
      } else {
        renderer.displayBuffer(HalDisplay::HALF_REFRESH);
        renderer.preconditionGrayscale();
      }
      pagesUntilFullRefresh = SETTINGS.getRefreshFrequency();
    } else {
      renderer.displayGrayscaleBase(HalDisplay::FAST_REFRESH);
      pagesUntilFullRefresh--;
    }

    renderer.clearScreen(0x00);
    renderer.setRenderMode(GfxRenderer::GRAYSCALE_LSB);
    if (!blitPlane(GfxRenderer::GRAYSCALE_LSB)) {
      for (uint16_t y = 0; y < drawH; y++) {
        for (uint16_t x = 0; x < drawW; x++) {
          if (sampleValue(x, y) == 1) {
            renderer.drawPixel(x, y, false);
          }
        }
      }
    }
    drawOverlays(true, pageIndex, isZoomed, activeZone, isAutoZoomOverview);
    renderer.copyGrayscaleLsbBuffers();

    renderer.clearScreen(0x00);
    renderer.setRenderMode(GfxRenderer::GRAYSCALE_MSB);
    if (!blitPlane(GfxRenderer::GRAYSCALE_MSB)) {
      for (uint16_t y = 0; y < drawH; y++) {
        for (uint16_t x = 0; x < drawW; x++) {
          const uint8_t pv = sampleValue(x, y);
          if (pv == 1 || pv == 2) {
            renderer.drawPixel(x, y, false);
          }
        }
      }
    }
    drawOverlays(true, pageIndex, isZoomed, activeZone, isAutoZoomOverview);
    renderer.copyGrayscaleMsbBuffers();

    renderer.displayGrayBuffer();

    renderer.setRenderMode(GfxRenderer::BW);
    renderer.clearScreen();
    if (!blitPlane(GfxRenderer::BW)) {
      for (uint16_t y = 0; y < drawH; y++) {
        for (uint16_t x = 0; x < drawW; x++) {
          if (sampleValue(x, y) >= 1) {
            renderer.drawPixel(x, y, true);
          }
        }
      }
    }
    drawOverlays(false, pageIndex, isZoomed, activeZone, isAutoZoomOverview);

    renderer.cleanupGrayscaleWithFrameBuffer();

    free(pageBuffer);

    LOG_DBG("XTR", "Rendered page %lu/%lu (2-bit grayscale, zoom=%d)", pageIndex + 1, xtc->getPageCount(), isZoomed);
    markPageRendered();
    return;
  } else {
    const size_t srcRowBytes = (pageWidth + 7) / 8;

    if (!isZoomed) {
      for (uint16_t srcY = 0; srcY < pageHeight; srcY++) {
        const size_t srcRowStart = srcY * srcRowBytes;
        for (uint16_t srcX = 0; srcX < pageWidth; srcX++) {
          const size_t srcByte = srcRowStart + srcX / 8;
          const size_t srcBit = 7 - (srcX % 8);
          if (!((pageBuffer[srcByte] >> srcBit) & 1)) {
            renderer.drawPixel(srcX, srcY, true);
          }
        }
      }
    } else {
      for (uint16_t dy = 0; dy < screenH; dy++) {
        const uint16_t sy = static_cast<uint16_t>(vp.srcY + (dy >> 1));
        if (sy >= pageHeight) break;
        const size_t srcRowStart = sy * srcRowBytes;
        for (uint16_t dx = 0; dx < screenW; dx++) {
          const uint16_t sx = static_cast<uint16_t>(vp.srcX + (dx >> 1));
          if (sx >= pageWidth) break;
          const size_t srcByte = srcRowStart + (sx >> 3);
          const size_t srcBit = 7 - (sx & 7);
          if (!((pageBuffer[srcByte] >> srcBit) & 1)) {
            renderer.drawPixel(dx, dy, true);
          }
        }
      }
      drawZoomMinimap(isZoomed, activeZone);
    }
  }

  free(pageBuffer);

  drawOverlays(false, pageIndex, isZoomed, activeZone, isAutoZoomOverview);

  ReaderUtils::displayScrubWithRefreshCycle(renderer, pagesUntilFullRefresh);

  LOG_DBG("XTR", "Rendered page %lu/%lu (%u-bit)", pageIndex + 1, xtc->getPageCount(), bitDepth);
  markPageRendered();
}

bool XtcReaderActivity::pageTurn(bool isForward) {
  if (!xtc) return false;
  RenderLock lock(*this);
  const auto step = isForward ? zoomState.stepForward() : zoomState.stepBack();
  if (step == neko::GuidedZoomState::StepResult::RedrawSamePage) {
    return true;
  }
  if (step == neko::GuidedZoomState::StepResult::NextPage) {
    if (currentPage < xtc->getPageCount()) {
      currentPage++;
      // Zoom steps above return early: a page's dwell runs across all its panels.
      dwell.leavePage(millis(), true);
      if (currentPage >= xtc->getPageCount()) {
        endReachedZoomed = zoomState.rtlControlsActive();
        zoomState.exitZoom();
      }
      return true;
    }
    return false;
  }
  if (currentPage > 0) {
    currentPage--;
    dwell.leavePage(millis(), false);
    return true;
  }
  zoomState.onPrevPageBlocked();
  return false;
}

bool XtcReaderActivity::skipPages(int amount) {
  if (!xtc) return false;
  RenderLock lock(*this);
  zoomState.zone = 0;
  if (zoomState.zoomed) zoomState.zoomed = false;
  int newPage = static_cast<int>(currentPage) + amount;
  if (newPage < 0) newPage = 0;
  if (newPage > static_cast<int>(xtc->getPageCount())) newPage = static_cast<int>(xtc->getPageCount());
  if (newPage != static_cast<int>(currentPage)) {
    currentPage = static_cast<uint32_t>(newPage);
    // A skip is navigation, not reading (as in ReaderActivity's session).
    dwell.leavePage(millis(), false);
    if (currentPage >= xtc->getPageCount()) {
      endReachedZoomed = false;  // a skip left zoom above
      zoomState.exitZoom();
    }
    return true;
  }
  return false;
}

bool XtcReaderActivity::isAtEndOfBook() const { return xtc && currentPage >= xtc->getPageCount(); }

bool XtcReaderActivity::onReturnFromEndOfBook() {
  RenderLock lock(*this);
  endReachedZoomed = false;  // back on the last page at 1x
  // The end screen's time is not reading; the last page starts a fresh dwell.
  dwell.leavePage(millis(), false);
  if (xtc && xtc->getPageCount() > 0) {
    currentPage = xtc->getPageCount() - 1;
    return true;
  }
  currentPage = 0;
  return false;
}

void XtcReaderActivity::onExit() {
#if FREEINK_CAP_FRONTLIGHT
  frontlightEdgeSwipe.reset();
  frontlightEdgeFeedback.clear();
#endif
  flushProgress();
  ReaderActivity::onExit();
}

void XtcReaderActivity::prepareForSleep() {
#if FREEINK_CAP_FRONTLIGHT
  frontlightEdgeSwipe.reset();
  frontlightEdgeFeedback.clear();
#endif
  flushProgress();
  ReaderActivity::prepareForSleep();
}

bool XtcReaderActivity::saveProgress() {
  if (!xtc) return false;
  const uint32_t total = xtc->getPageCount();
  const uint32_t pageToSave = (total > 0 && currentPage >= total) ? total - 1 : currentPage;
  uint8_t data[4];
  data[0] = pageToSave & 0xFF;
  data[1] = (pageToSave >> 8) & 0xFF;
  data[2] = (pageToSave >> 16) & 0xFF;
  data[3] = (pageToSave >> 24) & 0xFF;
  if (!ProgressFile::writeAtomic(xtc->getCachePath(), data, sizeof(data))) {
    LOG_ERR("XTC", "Failed to save progress: page %lu", static_cast<unsigned long>(pageToSave));
    return false;
  }
  progressDebouncer.markSaved(0, static_cast<int>(pageToSave), 0, millis());
  return true;
}

void XtcReaderActivity::flushProgress() {
  if (!xtc) return;
  const uint32_t total = xtc->getPageCount();
  const uint32_t pageToSave = (total > 0 && currentPage >= total) ? total - 1 : currentPage;
  if (progressDebouncer.isDirty() ||
      (pageRendered.load(std::memory_order_acquire) &&
       progressDebouncer.needsFlush(0, static_cast<int>(pageToSave), 0))) {
    saveProgress();
  }
}

void XtcReaderActivity::loadProgress() {
  if (!xtc) return;
  uint8_t data[4];
  const int dataSize = ProgressFile::readWithRecovery(
      "XTC", xtc->getCachePath(), data, sizeof(data), [](size_t len) { return len == 4; });
  if (dataSize == 4) {
    currentPage = data[0] | (data[1] << 8) | (data[2] << 16) | (data[3] << 24);
    if (currentPage >= xtc->getPageCount() && xtc->getPageCount() > 0) {
      currentPage = xtc->getPageCount() - 1;
    }
    progressDebouncer.seedSaved(0, static_cast<int>(currentPage), 0, millis());
    LOG_DBG("XTC", "Loaded progress: page %lu/%lu", currentPage + 1, xtc->getPageCount());
  } else {
    progressDebouncer.reset();
  }
}

ScreenshotInfo XtcReaderActivity::getScreenshotInfo() const {
  ScreenshotInfo info;
  info.readerType = ScreenshotInfo::ReaderType::Xtc;
  if (xtc) {
    const std::string t = xtc->getTitle();
    snprintf(info.title, sizeof(info.title), "%s", t.c_str());
    const uint32_t pageCount = xtc->getPageCount();
    info.totalPages = pageCount;
    uint32_t clampedPage = (pageCount > 0 && currentPage >= pageCount) ? pageCount - 1 : currentPage;
    info.progressPercent = pageCount > 0 ? xtc->calculateProgress(clampedPage) : 0;
    // XTC progress already counts the visible page as read.
    info.endProgressPercent = info.progressPercent;
    info.currentPage = static_cast<int>(clampedPage) + 1;
  } else {
    info.currentPage = currentPage + 1;
  }
  return info;
}
