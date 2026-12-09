#include "SleepActivity.h"

#include <BitmapHelpers.h>
#include <BmpToBmpConverter.h>
#include <Epub.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalDisplay.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Memory.h>
#include <PNGdec.h>
// PNGdec's bundled zlib internals leak this macro into later FreeInkUI headers.
#undef local
#include <Xtc.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <new>
#include <string_view>

#include "../home/RecentBookProgress.h"
#include "../reader/BookStatsTracking.h"
#include "../reader/BookStatsView.h"
#include "../reader/DailyReadingStats.h"
#include "../reader/EpubReaderActivity.h"
#include "../reader/EpubReaderUtils.h"
#include "../reader/TxtReaderActivity.h"
#include "../reader/XtcReaderActivity.h"
#include "AppCapabilities.h"
#include "AppVersion.h"
#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "ImageFolderIndex.h"
#include "RecentBooksStore.h"
#include "SleepCoverAssets.h"
#include "activities/reader/ReaderUtils.h"
#include "components/UITheme.h"
#include "components/themes/dashboard/DashboardTheme.h"
#include "components/themes/minimal/MinimalTheme.h"
#include "fontIds.h"
#include "images/Logo120.h"
#include "images/MoonIcon.h"
#include "util/AnkiStore.h"
#include "util/DailySnippetStore.h"
#include "util/WeatherStore.h"

namespace {

constexpr bool TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH = true;
constexpr int sleepBuildInfoSideMargin = 20;

ImageToneProfile bookCoverToneProfile(const GfxRenderer& renderer) {
  if (SETTINGS.sleepScreenCoverFilter != CrossPointSettings::NO_FILTER) return ImageToneProfile::Legacy;
#if FREEINK_DEVICE_PICCO
  const char* controller = display.getControllerName();
  if (controller && std::string_view(controller) == "SSD2677") {
    return SETTINGS.sleepScreen == CrossPointSettings::COVER_OVERLAY ? ImageToneProfile::Even
                                                                     : ImageToneProfile::PiccoCover;
  }
#endif
  return imageToneProfile(renderer.supportsAbsoluteGrayscale());
}

bool sleepCoverFilterInvertsGeneratedScreen() {
  return SETTINGS.sleepScreenCoverFilter == CrossPointSettings::SLEEP_SCREEN_COVER_FILTER::INVERTED_BLACK_AND_WHITE;
}

void hideOverlayBatteryStrip(const GfxRenderer& renderer) {
  if (!SETTINGS.readerStatusBar(ReaderStatusBarPosition::Bottom).contains(ReaderStatusBarItem::Battery)) {
    return;
  }

  const ThemeMetrics& metrics = UITheme::getInstance().getMetrics();
  int orientedMarginTop, orientedMarginRight, orientedMarginBottom, orientedMarginLeft;
  renderer.getOrientedViewableTRBL(&orientedMarginTop, &orientedMarginRight, &orientedMarginBottom,
                                   &orientedMarginLeft);

  const int statusBarHeight = UITheme::getInstance().getStatusBarHeight(renderer);
  if (statusBarHeight <= 0) {
    return;
  }

  const int textY = renderer.getScreenHeight() - statusBarHeight - orientedMarginBottom - 4;
  const auto batteryStyle = SETTINGS.readerStatusBar(ReaderStatusBarPosition::Bottom).batteryStyle;
  const bool showBatteryIcon = batteryStyle != ReaderStatusBarBatteryStyle::PercentOnly;
  const bool showBatteryPercentage = batteryStyle != ReaderStatusBarBatteryStyle::IconOnly;

  // Reserve the full left-side status indicator lane used by bookmark + battery.
  // This keeps chapter/progress text readable while removing the battery glance target.
  static constexpr int bookmarkReserveWidth = 13;  // bookmark width + gap from BaseTheme::drawReaderStatusBar()
  static constexpr int batteryPercentSpacing = 4;  // matches BaseTheme::batteryPercentSpacing
  const int clearWidth = bookmarkReserveWidth + (showBatteryIcon ? metrics.batteryWidth : 0) +
                         (showBatteryPercentage ? (showBatteryIcon ? batteryPercentSpacing : 0) +
                                                      renderer.getTextWidth(UITheme::getReaderStatusBarFontId(), "100%")
                                                : 0);
  const int clearHeight =
      std::max(renderer.getTextHeight(UITheme::getReaderStatusBarFontId()),
               metrics.batteryHeight + 6 + renderer.getLineHeight(UITheme::getReaderStatusBarFontId()) -
                   renderer.getLineHeight(SMALL_FONT_ID));

  renderer.fillRect(metrics.statusBarHorizontalMargin + orientedMarginLeft + 1, textY, clearWidth, clearHeight, false);
}

// Context passed through PNGdec's decode() user-pointer to the per-scanline draw callback.
struct PngOverlayCtx {
  GfxRenderer* renderer;
  int screenW;
  int screenH;
  int srcWidth;
  int dstWidth;
  int dstX;
  int dstY;
  float yScale;
  int lastDstY;
  // Color-key transparency (tRNS chunk) for TRUECOLOR and GRAYSCALE images.
  // Initialized lazily on the first draw callback because tRNS is processed during decode(),
  // not during open() — so hasAlpha()/getTransparentColor() are only valid once decode() starts.
  // -2 = not yet read; -1 = no color key; >=0 = 0x00RRGGBB (TRUECOLOR) or low-byte gray.
  int32_t transparentColor;
  PNG* pngObj;  // for lazy-init of transparentColor on first callback
};

// PNGdec file I/O callbacks — mirror the pattern in PngToFramebufferConverter.cpp.
void* pngSleepOpen(const char* filename, int32_t* size) {
  FsFile* f = new (std::nothrow) FsFile();  // PNGdec owns it until pngSleepClose.
  if (!f) {
    LOG_ERR("SLP", "Failed to allocate PNG file handle");
    return nullptr;
  }
  if (!Storage.openFileForRead("SLP", std::string(filename), *f)) {
    delete f;
    return nullptr;
  }
  *size = f->size();
  return f;
}
void pngSleepClose(void* handle) {
  FsFile* f = reinterpret_cast<FsFile*>(handle);
  if (f) {
    f->close();
    delete f;
  }
}
int32_t pngSleepRead(PNGFILE* pFile, uint8_t* pBuf, int32_t len) {
  FsFile* f = reinterpret_cast<FsFile*>(pFile->fHandle);
  return f ? f->read(pBuf, len) : 0;
}
int32_t pngSleepSeek(PNGFILE* pFile, int32_t pos) {
  FsFile* f = reinterpret_cast<FsFile*>(pFile->fHandle);
  if (!f) return -1;
  return f->seek(pos);
}

// Per-scanline draw callback for PNG overlay compositing.
// Transparent pixels (alpha < 128) are skipped so the reader page shows through.
// Opaque pixels are drawn in their grayscale brightness (dark → black, light → white).
int pngOverlayDraw(PNGDRAW* pDraw) {
  PngOverlayCtx* ctx = reinterpret_cast<PngOverlayCtx*>(pDraw->pUser);

  // Lazy-init: tRNS chunk is processed during decode() before any IDAT data, so by the time
  // the first draw callback fires, hasAlpha() / getTransparentColor() are already valid.
  if (ctx->transparentColor == -2) {
    const int pt = pDraw->iPixelType;
    ctx->transparentColor = (pDraw->iHasAlpha && (pt == PNG_PIXEL_TRUECOLOR || pt == PNG_PIXEL_GRAYSCALE))
                                ? static_cast<int32_t>(ctx->pngObj->getTransparentColor())
                                : -1;
  }

  const int destY = ctx->dstY + (int)(pDraw->y * ctx->yScale);
  if (destY == ctx->lastDstY) return 1;  // skip duplicate rows from Y scaling
  ctx->lastDstY = destY;
  if (destY < 0 || destY >= ctx->screenH) return 1;

  const int srcWidth = ctx->srcWidth;
  const int dstWidth = ctx->dstWidth;
  const uint8_t* pixels = pDraw->pPixels;
  const int pixelType = pDraw->iPixelType;
  const int hasAlpha = pDraw->iHasAlpha;

  int srcX = 0, error = 0;
  for (int dstX = 0; dstX < dstWidth; dstX++) {
    const int outX = ctx->dstX + dstX;
    if (outX >= 0 && outX < ctx->screenW) {
      uint8_t alpha = 255, gray = 0;
      switch (pixelType) {
        case PNG_PIXEL_TRUECOLOR_ALPHA: {
          const uint8_t* p = &pixels[srcX * 4];
          alpha = p[3];
          gray = (uint8_t)((p[0] * 77 + p[1] * 150 + p[2] * 29) >> 8);
          break;
        }
        case PNG_PIXEL_GRAY_ALPHA:
          gray = pixels[srcX * 2];
          alpha = pixels[srcX * 2 + 1];
          break;
        case PNG_PIXEL_TRUECOLOR: {
          const uint8_t* p = &pixels[srcX * 3];
          gray = (uint8_t)((p[0] * 77 + p[1] * 150 + p[2] * 29) >> 8);
          // tRNS color-key: if pixel matches the designated transparent color, skip it
          if (ctx->transparentColor >= 0 && p[0] == (uint8_t)((ctx->transparentColor >> 16) & 0xFF) &&
              p[1] == (uint8_t)((ctx->transparentColor >> 8) & 0xFF) &&
              p[2] == (uint8_t)(ctx->transparentColor & 0xFF)) {
            alpha = 0;
          }
          break;
        }
        case PNG_PIXEL_GRAYSCALE:
          gray = pixels[srcX];
          // tRNS color-key: transparent gray value stored in low byte
          if (ctx->transparentColor >= 0 && gray == (uint8_t)(ctx->transparentColor & 0xFF)) {
            alpha = 0;
          }
          break;
        case PNG_PIXEL_INDEXED:
          if (pDraw->pPalette) {
            const uint8_t idx = pixels[srcX];
            const uint8_t* p = &pDraw->pPalette[idx * 3];
            gray = (uint8_t)((p[0] * 77 + p[1] * 150 + p[2] * 29) >> 8);
            if (hasAlpha) alpha = pDraw->pPalette[768 + idx];
          }
          break;
        default:
          gray = pixels[srcX];
          break;
      }

      if (alpha >= 128) {
        const auto mode = ctx->renderer->getRenderMode();
        if (mode == GfxRenderer::BW) {
          ctx->renderer->drawPixel(outX, destY, gray < 128);  // true = black, false = white
        } else {
          const auto pixel =
              grayPlanePixel(gray >> 6, mode == GfxRenderer::GRAYSCALE_MSB, ctx->renderer->grayPlanesAreAbsolute());
          if (pixel.write) ctx->renderer->drawPixel(outX, destY, pixel.black);
        }
      }
      // alpha < 128: transparent — leave the reader page pixel intact
    }

    // Bresenham-style X stepping (handles downscaling; 1:1 when srcWidth == dstWidth)
    error += srcWidth;
    while (error >= dstWidth) {
      error -= dstWidth;
      srcX++;
    }
  }
  return 1;
}

std::string filenameFromPath(const std::string& path) {
  const size_t lastSlash = path.find_last_of('/');
  return lastSlash == std::string::npos ? path : path.substr(lastSlash + 1);
}

std::string recentTitleForPath(const std::string& path) {
  const auto& books = RECENT_BOOKS.getBooks();
  const auto book = std::find_if(books.begin(), books.end(), [&path](const RecentBook& candidate) {
    return candidate.path == path && !candidate.title.empty();
  });
  return book == books.end() ? std::string{} : book->title;
}

RecentBook recentBookForPath(const std::string& path) {
  const auto& books = RECENT_BOOKS.getBooks();
  const auto book =
      std::find_if(books.begin(), books.end(), [&path](const RecentBook& candidate) { return candidate.path == path; });
  if (book != books.end()) {
    return *book;
  }

  RecentBook loadedBook = RECENT_BOOKS.getDataFromBook(path);
  if (loadedBook.title.empty()) {
    loadedBook.title = filenameFromPath(path);
  }
  return loadedBook;
}

std::string bookStatsCachePathFor(const std::string& path) {
  if (FsHelpers::hasEpubExtension(path)) {
    return Epub::cachePathForFilePath(path, "/.crosspoint");
  }
  if (FsHelpers::hasXtcExtension(path)) {
    return Xtc(path, "/.crosspoint").getCachePath();
  }
  return {};
}

BookReadingStats loadBookStatsForPath(const std::string& path) {
  const std::string cachePath = bookStatsCachePathFor(path);
  if (cachePath.empty()) {
    return BookReadingStats{};
  }
  BookReadingStats stats = BookReadingStats::load(cachePath);
  if (!BookStatsTracking::isEnabled(cachePath)) {
    BookReadingStats paceOnly;
    paceOnly.setAverageForwardPageMillis(stats.averageForwardPageMillis());
    paceOnly.paceSampleCount = stats.paceSampleCount;
    paceOnly.estimatedTimeLeftSeconds = stats.estimatedTimeLeftSeconds;
    return paceOnly;
  }
  return stats;
}

std::string loadChapterTitleForPath(const std::string& path) {
  if (!FsHelpers::hasEpubExtension(path)) {
    return {};
  }

  Epub epub(path, "/.crosspoint");
  if (!epub.load(false, true, Epub::XLocationLoadMode::Skip)) {
    return {};
  }

  EpubReaderUtils::Progress progress;
  if (!EpubReaderUtils::loadProgress(epub, progress, "SLP")) {
    return {};
  }

  const auto spineItem = epub.getSpineItem(progress.spineIndex);
  if (spineItem.tocIndex < 0) {
    return {};
  }

  const auto tocItem = epub.getTocItem(spineItem.tocIndex);
  return tocItem.title;
}

enum class OverlayDrawResult : uint8_t { NotFound, Drawn, Failed };

enum class SleepImageMode : uint8_t { Custom, Overlay };

struct SleepImageSelection {
  std::string path;
  bool isPng = false;
  ImageFolderIndex::Selection rotation;
};

// FAT timestamps can stay unchanged on no-RTC devices, including same-sized
// replacements. Read sequentially into a bounded stack chunk so cache identity
// reflects the actual content without retaining another image in RAM.
bool sleepImageFingerprint(FsFile& file, uint64_t& hash) {
  if (!file.seek(0)) {
    LOG_ERR("SLP", "Failed to rewind sleep image for fingerprint");
    return false;
  }
  hash = 14695981039346656037ULL;
  uint8_t chunk[256];
  size_t remaining = file.size();
  size_t sinceYield = 0;
  while (remaining > 0) {
    const size_t count = std::min(remaining, sizeof(chunk));
    if (file.read(chunk, count) != static_cast<int>(count)) {
      LOG_ERR("SLP", "Failed to read sleep image for fingerprint");
      return false;
    }
    for (size_t i = 0; i < count; ++i) {
      hash ^= chunk[i];
      hash *= 1099511628211ULL;
    }
    remaining -= count;
    sinceYield += count;
    if (sinceYield >= 65536) {
      vTaskDelay(1);
      sinceYield = 0;
    }
  }
  // The converter parses from the start; do not leave callers at EOF.
  if (file.seek(0)) return true;
  LOG_ERR("SLP", "Failed to rewind fingerprinted sleep image");
  return false;
}

bool isBmpSleepImagePath(const std::string& path) { return FsHelpers::hasBmpExtension(path); }

bool isPngSleepImagePath(const std::string& path) { return FsHelpers::hasPngExtension(path); }

bool tryOpenSleepDirectory(FsFile& dir, std::string& sleepDir, const std::string& candidate) {
  if (candidate.empty()) {
    return false;
  }

  dir = Storage.open(candidate.c_str());
  if (dir && dir.isDirectory()) {
    sleepDir = candidate;
    return true;
  }

  if (dir) {
    dir.close();
  }
  return false;
}

bool resolvePreferredSleepDirectory(std::string& sleepDir) {
  sleepDir.clear();

  const auto folderExists = [&sleepDir](const std::string& candidate) {
    if (candidate.empty() || !Storage.exists(candidate.c_str())) return false;
    sleepDir = candidate;
    return true;
  };

  if (folderExists(APP_STATE.preferredSleepFolderPath)) return true;

  if (!APP_STATE.preferredSleepFolderPath.empty()) {
    LOG_INF("SLP", "Preferred sleep folder missing, falling back: %s", APP_STATE.preferredSleepFolderPath.c_str());
  }

  char defaultSleepDir[16];
  if (FsHelpers::resolveRootDirectoryIgnoreCase("/.sleep", defaultSleepDir, sizeof(defaultSleepDir)) &&
      folderExists(defaultSleepDir)) {
    return true;
  }
  return FsHelpers::resolveRootDirectoryIgnoreCase("/sleep", defaultSleepDir, sizeof(defaultSleepDir)) &&
         folderExists(defaultSleepDir);
}

bool openPreferredSleepDirectory(FsFile& dir, std::string& sleepDir) {
  if (!resolvePreferredSleepDirectory(sleepDir)) return false;

  return tryOpenSleepDirectory(dir, sleepDir, sleepDir);
}

bool selectPinnedSleepImage(SleepImageMode mode, SleepImageSelection& selection) {
  const std::string& favorite = APP_STATE.favoriteSleepImagePath;
  if (favorite.empty()) {
    return false;
  }

  if (!Storage.exists(favorite.c_str())) {
    LOG_INF("SLP", "Pinned sleep image missing, falling back: %s", favorite.c_str());
    return false;
  }

  if (isBmpSleepImagePath(favorite)) {
    selection.path = favorite;
    selection.isPng = false;
    return true;
  }

  if (isPngSleepImagePath(favorite)) {
    if (mode == SleepImageMode::Overlay) {
      selection.path = favorite;
      selection.isPng = true;
      return true;
    }

    LOG_INF("SLP", "Pinned PNG sleep image requires Page Overlay mode, falling back: %s", favorite.c_str());
    return false;
  }

  LOG_ERR("SLP", "Pinned sleep image has unsupported extension: %s", favorite.c_str());
  return false;
}

bool selectRandomSleepImage(SleepImageMode mode, SleepImageSelection& selection, bool validateBmpHeaders = false,
                            bool bmpOnly = false) {
  selection.rotation = {};
  FsFile dir;
  std::string sleepDir;
  if (!resolvePreferredSleepDirectory(sleepDir)) return false;

  const bool allowPng = mode == SleepImageMode::Overlay && !bmpOnly;
  ImageFolderIndex::Selection indexedSelection;
  if (ImageFolderIndex::selectShuffled(sleepDir, mode == SleepImageMode::Overlay, validateBmpHeaders, indexedSelection,
                                       bmpOnly)) {
    selection.path = std::move(indexedSelection.path);
    selection.isPng = indexedSelection.isPng;
    APP_STATE.pushRecentSleep(indexedSelection.index);
    APP_STATE.saveToFile();
    selection.rotation = std::move(indexedSelection);
    return true;
  }
  // An exhausted retry subset must not bypass the deck through a random scan.
  if (indexedSelection.noEligibleRemaining) return false;

  // Cache creation is best-effort. Reopen the directory only for the legacy
  // reservoir fallback when the cache could not be loaded or written.
  if (!openPreferredSleepDirectory(dir, sleepDir)) return false;

  // Keep one reservoir for every candidate and one that excludes recent images.
  // This avoids holding the whole directory in RAM or opening every BMP just to
  // parse its header before picking one.
  std::string nonRecentPath;
  uint16_t candidateCount = 0;
  uint16_t selectedIndex = 0;
  uint16_t nonRecentCount = 0;
  uint16_t nonRecentIndex = 0;
  const uint8_t recentWindow = std::min(APP_STATE.recentSleepFill, CrossPointState::SLEEP_RECENT_COUNT);
  const auto setSleepImagePath = [&](std::string& path, std::string_view filename) {
    path = sleepDir;
    path += '/';
    path.append(filename.data(), filename.size());
  };
  char name[500];
  for (auto file = dir.openNextFile(); file; file = dir.openNextFile()) {
    if (file.isDirectory()) {
      file.close();
      continue;
    }

    file.getName(name, sizeof(name));
    const std::string_view filename(name);
    if (filename.empty() || filename.front() == '.') {
      file.close();
      continue;
    }

    const bool isBmp = FsHelpers::hasBmpExtension(filename);
    const bool isPng = allowPng && FsHelpers::hasPngExtension(filename);
    if (!isBmp && !isPng) {
      file.close();
      continue;
    }

    // The normal path defers this SD read until after selection so folders with
    // many wallpapers stay fast. Only use the slower validation pass after a
    // selected BMP failed to render.
    if (isBmp && validateBmpHeaders) {
      Bitmap bitmap(file);
      const BmpReaderError parseResult = bitmap.parseHeaders();
      if (parseResult != BmpReaderError::Ok) {
        LOG_ERR("SLP", "Skipping invalid BMP sleep image %s/%.*s: %s", sleepDir.c_str(),
                static_cast<int>(filename.size()), filename.data(), Bitmap::errorToString(parseResult));
        file.close();
        continue;
      }
    }

    if (candidateCount == UINT16_MAX) {
      file.close();
      continue;
    }

    candidateCount++;
    const uint16_t candidateIndex = candidateCount - 1;
    if (random(candidateCount) == 0) {
      setSleepImagePath(selection.path, filename);
      selectedIndex = candidateIndex;
    }

    if (!APP_STATE.isRecentSleep(candidateIndex, recentWindow)) {
      nonRecentCount++;
      if (random(nonRecentCount) == 0) {
        setSleepImagePath(nonRecentPath, filename);
        nonRecentIndex = candidateIndex;
      }
    }
    file.close();
  }
  dir.close();

  if (candidateCount == 0) {
    return false;
  }

  if (nonRecentCount > 0) {
    selection.path = std::move(nonRecentPath);
    selectedIndex = nonRecentIndex;
  }

  // With fewer images than the recent-history window, every candidate can be
  // recent. Fall back to the all-candidates reservoir so a custom sleep screen
  // still renders.
  APP_STATE.pushRecentSleep(selectedIndex);
  APP_STATE.saveToFile();
  selection.isPng = FsHelpers::hasPngExtension(selection.path);
  return true;
}

}  // namespace

void SleepActivity::onEnter() {
  Activity::onEnter();
  monochromeFrame = false;
  const bool renderQuickResume = SETTINGS.usesQuickResumeSleep(fromTimeout);

  // Sleep screens draw directly, outside ActivityManager's normal render path.
  // Quick Resume and Page Overlay retain the current screen, including its
  // Night Mode output. Generated sleep screens use their normal polarity.
  const bool retainPageColors = renderQuickResume || SETTINGS.sleepScreen == CrossPointSettings::OVERLAY;
  display.setInverted(retainPageColors && SETTINGS.screenInverted != 0);

  if (renderQuickResume) {
    return renderLastScreenSleepScreen();
  }

  const auto sleepScreen = SETTINGS.sleepScreen;
  const bool sleepScreenUsesRecentBooks = sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::READING_STATS_SLEEP ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::MINIMAL_SLEEP ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::MINIMAL_STATS_SLEEP ||
                                          sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::DASHBOARD_SLEEP;
  const std::string& recentBookPath = currentBookPath.empty() ? APP_STATE.openEpubPath : currentBookPath;
  if (sleepScreenUsesRecentBooks &&
      (!recentBookPath.empty() || sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::DASHBOARD_SLEEP)) {
    RECENT_BOOKS.ensureLoaded();
  }

  if (!sleepPopupShown) showSleepPopup();
  if (APP_STATE.lastSleepFromReader) renderer.setOrientation(GfxRenderer::Orientation::Portrait);

  switch (sleepScreen) {
    case (CrossPointSettings::SLEEP_SCREEN_MODE::BLANK):
      return renderBlankSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::CUSTOM):
      return renderCustomSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::COVER_OVERLAY):
    case (CrossPointSettings::SLEEP_SCREEN_MODE::COVER):
      return renderCoverSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::COVER_CUSTOM):
      if (APP_STATE.lastSleepFromReader) {
        return renderCoverSleepScreen();
      } else {
        return renderCustomSleepScreen();
      }
    case (CrossPointSettings::SLEEP_SCREEN_MODE::OVERLAY):
      return renderOverlaySleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::READING_STATS_SLEEP):
      if (!BookStatsTracking::isEnabled(bookStatsCachePathFor(recentBookPath))) return renderMinimalSleepScreen();
      return renderReadingStatsSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::MINIMAL_SLEEP):
      return renderMinimalSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::MINIMAL_STATS_SLEEP):
      if (!BookStatsTracking::isEnabled(bookStatsCachePathFor(recentBookPath))) return renderMinimalSleepScreen();
      return renderMinimalStatsSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::DASHBOARD_SLEEP):
      return renderDashboardSleepScreen();
    default:
      return renderDefaultSleepScreen();
  }
}

void SleepActivity::showSleepPopup() {
  const auto orientation = renderer.getOrientation();
  if (APP_STATE.lastSleepFromReader) renderer.setOrientation(sleepPopupOrientation);
  // Leave only the panel showing the popup when the final screen needs these pixels.
  const bool quickResume = SETTINGS.usesQuickResumeSleep(fromTimeout);
  const bool overlay = SETTINGS.sleepScreen == CrossPointSettings::OVERLAY && !quickResume;
  const char* message = tr(STR_ENTERING_SLEEP);
  if (GUI.drawPopup(renderer, message, overlay || quickResume).width > 0) {
    overlayBackgroundAvailable = overlay;
  } else if (quickResume) {
    renderLastScreenSleepScreen();
  } else {
    // No scratch for the popup rectangle. Show feedback and rebuild the page on entry.
    GUI.drawPopup(renderer, message);
  }
  renderer.setOrientation(orientation);
  sleepPopupShown = true;
}

bool SleepActivity::rendersBeforeExit() const {
  // Quick Resume handles a visible reader page before plugin preparation.
  if (SETTINGS.usesQuickResumeSleep(fromTimeout)) return false;
  // Keep the reader's cleanup first on devices without PSRAM. Covers and custom
  // images can otherwise compete with the reader for scarce internal memory.
  if (!psramHeapAvailable()) return false;
  switch (SETTINGS.sleepScreen) {
    case CrossPointSettings::SLEEP_SCREEN_MODE::DARK:
    case CrossPointSettings::SLEEP_SCREEN_MODE::LIGHT:
    case CrossPointSettings::SLEEP_SCREEN_MODE::BLANK:
    case CrossPointSettings::SLEEP_SCREEN_MODE::CUSTOM:
      return true;
    case CrossPointSettings::SLEEP_SCREEN_MODE::COVER:
    case CrossPointSettings::SLEEP_SCREEN_MODE::COVER_CUSTOM: {
      if (SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::COVER_CUSTOM &&
          !APP_STATE.lastSleepFromReader) {
        return true;
      }
      const std::string& path = currentBookPath.empty() ? APP_STATE.openEpubPath : currentBookPath;
      if (path.empty()) return true;
      // Uncached covers still need the memory and file handles released on exit.
      const bool cropped = SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::CROP;
      return !SleepCoverAssets::cachedCoverPathFor(path, cropped, bookCoverToneProfile(renderer)).empty();
    }
    default:
      // Stats and overlay screens need the latest persisted reader state.
      return false;
  }
}

bool SleepActivity::renderCustomSleepBmp(const std::string& path) const {
  FsFile file;
  if (!Storage.openFileForRead("SLP", path, file)) {
    LOG_ERR("SLP", "Failed to open custom sleep image: %s", path.c_str());
    return false;
  }
  LOG_INF("SLP", "Loading custom sleep image: %s", path.c_str());
  const auto toneProfile =
      imageToneProfile(renderer.supportsAbsoluteGrayscale() &&
                       SETTINGS.sleepScreenCoverFilter == CrossPointSettings::SLEEP_SCREEN_COVER_FILTER::NO_FILTER);
  const bool crop = SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::CROP;
  uint64_t fingerprint = 0;
  if (!sleepImageFingerprint(file, fingerprint)) {
    file.close();
    return false;
  }
  // Rebuild when the image, screen bounds, sizing mode or tone mapping changes.
  const std::string key = path + '|' + std::to_string(fingerprint) + '|' + std::to_string(renderer.getScreenWidth()) +
                          'x' + std::to_string(renderer.getScreenHeight()) + (crop ? "|c" : "|f") +
                          coverToneSuffix(toneProfile) + "|v2";
  const std::string cachePath = "/.crosspoint/sleep_" + std::to_string(std::hash<std::string>{}(key)) + ".bmp";
  if (!Storage.exists(cachePath.c_str())) {
    const std::string tmpPath = cachePath + ".tmp";
    FsFile out;
    bool ok = Storage.openFileForWrite("SLP", tmpPath, out) &&
              BmpToBmpConverter::bmpFileToBmpStream(file, out, renderer.getScreenWidth(), renderer.getScreenHeight(),
                                                    crop, toneProfile);
    if (out.isOpen()) ok = out.close() && ok;
    if (ok) ok = Storage.rename(tmpPath.c_str(), cachePath.c_str());
    if (!ok) {
      LOG_ERR("SLP", "Failed to convert custom sleep BMP: %s", path.c_str());
      Storage.remove(tmpPath.c_str());
    }
  }
  // SdFat permits only one reader per path. Release the source before reading
  // either the converted BMP or the original as an allocation/write fallback.
  file.close();
  if (Storage.openFileForRead("SLP", cachePath, file)) {
    Bitmap bitmap(file);
    const bool success = bitmap.parseHeaders() == BmpReaderError::Ok && renderBitmapSleepScreen(bitmap);
    file.close();
    if (success) return true;
    LOG_ERR("SLP", "Failed to render cached sleep BMP: %s", cachePath.c_str());
    Storage.remove(cachePath.c_str());
  }
  LOG_INF("SLP", "Drawing custom sleep BMP directly: %s", path.c_str());
  if (!Storage.openFileForRead("SLP", path, file)) return false;
  Bitmap bitmap(file, true, toneProfile);
  const auto result = bitmap.parseHeaders();
  if (result != BmpReaderError::Ok) {
    LOG_ERR("SLP", "Failed to parse custom sleep BMP %s: %s", path.c_str(), Bitmap::errorToString(result));
    file.close();
    return false;
  }
  const bool success = renderBitmapSleepScreen(bitmap);
  file.close();
  return success;
}

void SleepActivity::renderCustomSleepScreen() const {
  const auto tryRenderSelection = [&](const SleepImageSelection& image) {
    const bool displayed = renderCustomSleepBmp(image.path);
    ImageFolderIndex::recordSleepAttempt(image.rotation, displayed);
    return displayed;
  };

  SleepImageSelection selection;
  if (selectPinnedSleepImage(SleepImageMode::Custom, selection) && tryRenderSelection(selection)) {
    return;
  }

  if (selectRandomSleepImage(SleepImageMode::Custom, selection) && tryRenderSelection(selection)) {
    return;
  }

  // A corrupt BMP should not make an otherwise valid custom folder fall back
  // to the dark default screen. Re-scan only on this error path and choose
  // from the files whose headers are valid.
  if (!selection.path.empty() && selectRandomSleepImage(SleepImageMode::Custom, selection, true) &&
      tryRenderSelection(selection)) {
    return;
  }

  // Look for sleep.bmp on the root of the sd card to determine if we should
  // render a custom sleep screen instead of the default.
  if (renderCustomSleepBmp("/sleep.bmp")) return;

  renderDefaultSleepScreen();
}

// Sleep screens paint with a single HALF refresh (stock parity): the OEM X4
// firmware's only clean refresh in normal operation is the single-pass 0xD7
// sequence, used once for the sleep image. It never runs the multi-flash GC
// waveform (0xF7) that FULL_REFRESH selects (#2471's blinking complaint).
void SleepActivity::renderDefaultSleepScreen() const {
  // Page Overlay can fall back here after keeping the reader's Night Mode.
  display.setInverted(false);
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();

  renderer.clearScreen();
  renderer.drawImage(Logo120, (pageWidth - 120) / 2, (pageHeight - 120) / 2, 120, 120);
  renderer.drawCenteredText(UI_10_FONT_ID, pageHeight / 2 + 70, tr(STR_CROSSINK), true, EpdFontFamily::BOLD);
  renderer.drawCenteredText(SMALL_FONT_ID, pageHeight / 2 + 95, tr(STR_SLEEPING));

  // Make sleep screen dark unless light is selected in settings
  const bool lightSleepScreen = SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::LIGHT;
  if (!lightSleepScreen) {
    renderer.invertScreen();
  }

#ifdef CROSSINK_SHOW_SLEEP_BUILD_INFO
  const std::string buildInfo = std::string(CROSSINK_BUILD_ENV) + " " + AppVersion::version();
  const std::string visibleBuildInfo =
      renderer.truncatedText(SMALL_FONT_ID, buildInfo.c_str(), pageWidth - sleepBuildInfoSideMargin * 2);
  renderer.drawCenteredText(SMALL_FONT_ID, pageHeight / 2 + 118, visibleBuildInfo.c_str(), lightSleepScreen);
#endif

  renderer.displayBuffer(HalDisplay::HALF_REFRESH, TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
  monochromeFrame = true;
}

SleepActivity::BitmapPlacement SleepActivity::prepareSleepBitmap(Bitmap& bitmap) const {
  int x, y;
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();
  float cropX = 0, cropY = 0;

  // Average source pixels before dithering on the screen-sized grid: skipping
  // pixels can erase thin details, while resizing dithered pixels creates seams.
  const bool fit = SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::FIT;
  if ((fit && (bitmap.getWidth() > pageWidth || bitmap.getHeight() > pageHeight)) ||
      (!fit && bitmap.getToneProfile() == ImageToneProfile::PiccoCover && bitmap.getWidth() > pageWidth &&
       bitmap.getHeight() > pageHeight)) {
    const float scaleX = static_cast<float>(pageWidth) / bitmap.getWidth();
    const float scaleY = static_cast<float>(pageHeight) / bitmap.getHeight();
    const float scale = fit ? std::min(scaleX, scaleY) : std::max(scaleX, scaleY);
    const int targetWidth = static_cast<int>(std::floor((bitmap.getWidth() - 1) * scale)) + 1;
    const int targetHeight = static_cast<int>(std::floor((bitmap.getHeight() - 1) * scale)) + 1;
    bitmap.setDitheredOutputSize(targetWidth, targetHeight);
  }

  if (bitmap.getWidth() > pageWidth || bitmap.getHeight() > pageHeight) {
    // image will scale, make sure placement is right
    float ratio = static_cast<float>(bitmap.getWidth()) / static_cast<float>(bitmap.getHeight());
    const float screenRatio = static_cast<float>(pageWidth) / static_cast<float>(pageHeight);

    if (ratio > screenRatio) {
      // image wider than viewport ratio, scaled down image needs to be centered vertically
      if (SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::CROP) {
        cropX = 1.0f - (screenRatio / ratio);
        ratio = (1.0f - cropX) * static_cast<float>(bitmap.getWidth()) / static_cast<float>(bitmap.getHeight());
      }
      x = 0;
      y = std::round((static_cast<float>(pageHeight) - static_cast<float>(pageWidth) / ratio) / 2);
    } else {
      // image taller than viewport ratio, scaled down image needs to be centered horizontally
      if (SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::CROP) {
        cropY = 1.0f - (ratio / screenRatio);
        ratio = static_cast<float>(bitmap.getWidth()) / ((1.0f - cropY) * static_cast<float>(bitmap.getHeight()));
      }
      x = std::round((static_cast<float>(pageWidth) - static_cast<float>(pageHeight) * ratio) / 2);
      y = 0;
    }
  } else {
    // center the image
    x = (pageWidth - bitmap.getWidth()) / 2;
    y = (pageHeight - bitmap.getHeight()) / 2;
  }

  return {x, y, pageWidth, pageHeight, cropX, cropY};
}

bool SleepActivity::drawSleepBitmap(Bitmap& bitmap, const BitmapPlacement& placement) const {
  if (bitmap.rewindToData() != BmpReaderError::Ok) {
    LOG_ERR("SLP", "Failed to rewind sleep image");
    return false;
  }
  const auto mode = renderer.getRenderMode();
  const bool filtered = SETTINGS.sleepScreenCoverFilter != CrossPointSettings::NO_FILTER;
  // A filtered cover is monochrome in both absolute gray planes. Switching
  // the render mode to BW here would cancel the active grayscale session.
  renderer.clearScreen(mode == GfxRenderer::BW || renderer.grayPlanesAreAbsolute() ? 0xFF : 0x00);
  const bool success = renderer.drawBitmap(bitmap, placement.x, placement.y, placement.width, placement.height,
                                           placement.cropX, placement.cropY, filtered);
  if (SETTINGS.sleepScreenCoverFilter == CrossPointSettings::INVERTED_BLACK_AND_WHITE) renderer.invertScreen();
  return success;
}

bool SleepActivity::renderBitmapSleepScreen(Bitmap& bitmap) const {
  const auto placement = prepareSleepBitmap(bitmap);
  renderer.clearScreen();

  const bool hasGreyscale = bitmap.hasGreyscale() &&
                            SETTINGS.sleepScreenCoverFilter == CrossPointSettings::SLEEP_SCREEN_COVER_FILTER::NO_FILTER;
  const bool absolute = renderer.supportsAbsoluteGrayscale();
  const bool direct = absolute && renderer.supportsDirectGrayscale();

  // Direct grayscale consumes only the two complete gray planes. Other modes
  // still need the B/W base, so only Direct can skip this extra image decode.
  if (!hasGreyscale || !direct) {
    if (!drawSleepBitmap(bitmap, placement)) return false;
  }

  if (!hasGreyscale) {
    renderer.displayBuffer(HalDisplay::HALF_REFRESH, TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
    monochromeFrame = true;
    return true;
  }

  // Prefer the Direct waveform where the panel implements it: it folds the B/W
  // base into the grayscale pass rather than pushing a separate base refresh
  // first. Cover tone selection is independent of the panel refresh mode.
  if (absolute) {
    if (!(direct ? renderer.displayDirectGrayscaleBase() : renderer.displayAbsoluteGrayscaleBase())) return false;
  } else {
    renderer.displayGrayscaleBase(HalDisplay::HALF_REFRESH);
  }

  for (const auto mode : {GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
    renderer.setRenderMode(mode);
    if (!drawSleepBitmap(bitmap, placement)) {
      renderer.setRenderMode(GfxRenderer::BW);
      return false;
    }
    if (mode == GfxRenderer::GRAYSCALE_LSB)
      renderer.copyGrayscaleLsbBuffers();
    else
      renderer.copyGrayscaleMsbBuffers();
  }
  renderer.displayGrayBuffer(TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
  renderer.setRenderMode(GfxRenderer::BW);
  return true;
}

void SleepActivity::renderCoverSleepScreen() const {
  const auto renderNoCoverSleepScreen = [this]() {
    if (SETTINGS.sleepScreen == CrossPointSettings::COVER_OVERLAY)
      renderOverlaySleepScreen();
    else if (SETTINGS.sleepScreen == CrossPointSettings::COVER_CUSTOM)
      renderCustomSleepScreen();
    else
      renderDefaultSleepScreen();
  };

  const std::string& path = currentBookPath.empty() ? APP_STATE.openEpubPath : currentBookPath;
  if (path.empty()) {
    return renderNoCoverSleepScreen();
  }

  const auto toneProfile = bookCoverToneProfile(renderer);
  bool cropped = SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::CROP;
  bool sourceBitmap = false;
  std::string coverBmpPath = SleepCoverAssets::cachedCoverPathFor(path, cropped, toneProfile, &sourceBitmap);
  if (coverBmpPath.empty() && SleepCoverAssets::prepareFullCoverForPath(path, cropped, &renderer, toneProfile)) {
    coverBmpPath = SleepCoverAssets::cachedCoverPathFor(path, cropped, toneProfile, &sourceBitmap);
  }
  if (coverBmpPath.empty()) {
    return renderNoCoverSleepScreen();
  }

  FsFile file;
  if (Storage.openFileForRead("SLP", coverBmpPath, file)) {
    // Converted caches already contain panel levels; copied BMPs and XTC covers contain source levels.
    const bool useImageLevels = toneProfile != ImageToneProfile::Legacy;
    Bitmap bitmap(file, useImageLevels, sourceBitmap ? toneProfile : imageToneProfile(useImageLevels));
    if (bitmap.parseHeaders() == BmpReaderError::Ok) {
      LOG_DBG("SLP", "Rendering sleep cover: %s", coverBmpPath.c_str());
      if (SETTINGS.sleepScreen == CrossPointSettings::COVER_OVERLAY) {
        renderOverlaySleepScreen(&bitmap);
        file.close();
        return;
      }
      const bool success = renderBitmapSleepScreen(bitmap);
      file.close();
      if (success) return;
    }
  }

  file.close();
  return renderNoCoverSleepScreen();
}

void SleepActivity::renderReadingStatsSleepScreen() const {
  BookReadingStats bookStats;
  std::string bookTitle = tr(STR_READING_STATS);
  float progressPercent = -1.0f;

  const std::string& path = currentBookPath.empty() ? APP_STATE.openEpubPath : currentBookPath;
  if (!path.empty()) {
    const std::string recentTitle = recentTitleForPath(path);
    bookTitle = recentTitle.empty() ? filenameFromPath(path) : recentTitle;

    bookStats = loadBookStatsForPath(path);
    progressPercent = RecentBookProgress::loadPercent(recentBookForPath(path));
  }

  if (!halClock.isAvailable()) {
    const GlobalReadingStats deviceStats = GlobalReadingStats::load();
    const bool hasSyncedStats = GlobalReadingStats::hasSyncedStats();
    const GlobalReadingStats allDevicesStats =
        hasSyncedStats ? GlobalReadingStats::loadAggregated(deviceStats) : GlobalReadingStats{};
    renderNoRtcCombinedStatsPage(renderer, nullptr, bookTitle, bookStats, progressPercent, false, 0, deviceStats,
                                 hasSyncedStats ? &allDevicesStats : nullptr, false);
  } else {
    renderPerBookStatsPage(renderer, nullptr, bookTitle, bookStats, progressPercent, false, 0, false, false, false);
  }
  if (!sleepCoverFilterInvertsGeneratedScreen()) {
    renderer.invertScreen();
  }
  renderer.displayBuffer(HalDisplay::HALF_REFRESH, TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
  monochromeFrame = true;
}

void SleepActivity::renderMinimalSleepScreen() const {
  const std::string& path = currentBookPath.empty() ? APP_STATE.openEpubPath : currentBookPath;
  if (path.empty()) {
    return renderDefaultSleepScreen();
  }

  RecentBook book = recentBookForPath(path);
  book.coverBmpPath = SleepCoverAssets::cachedMinimalCoverPathFor(path, renderer);
  if (book.coverBmpPath.empty() && SleepCoverAssets::prepareMinimalCoverForPath(path, renderer)) {
    book.coverBmpPath = SleepCoverAssets::cachedMinimalCoverPathFor(path, renderer);
  }

  const BookReadingStats bookStats = loadBookStatsForPath(path);
  const float progressPercent = RecentBookProgress::loadPercent(book);
  MinimalTheme theme;
  theme.drawSleepScreen(renderer, book,
                        BookStatsTracking::isEnabled(bookStatsCachePathFor(path)) ? &bookStats : nullptr,
                        progressPercent, sleepCoverFilterInvertsGeneratedScreen());
  renderer.displayBuffer(HalDisplay::HALF_REFRESH, TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
  monochromeFrame = true;
}

void SleepActivity::renderMinimalStatsSleepScreen() const {
  const std::string& path = currentBookPath.empty() ? APP_STATE.openEpubPath : currentBookPath;
  if (path.empty()) {
    return renderDefaultSleepScreen();
  }

  RecentBook book = recentBookForPath(path);
  book.coverBmpPath = SleepCoverAssets::cachedMinimalCoverPathFor(path, renderer, true);
  if (book.coverBmpPath.empty() && SleepCoverAssets::prepareMinimalCoverForPath(path, renderer, true)) {
    book.coverBmpPath = SleepCoverAssets::cachedMinimalCoverPathFor(path, renderer, true);
  }

  const BookReadingStats bookStats = loadBookStatsForPath(path);
  const GlobalReadingStats globalStats = GlobalReadingStats::load();
  const float progressPercent = RecentBookProgress::loadPercent(book);
  MinimalTheme theme;
  theme.drawStatsSleepScreen(renderer, book, &bookStats, &globalStats, progressPercent,
                             sleepCoverFilterInvertsGeneratedScreen());
  renderer.displayBuffer(HalDisplay::HALF_REFRESH, TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
  monochromeFrame = true;
}

void SleepActivity::renderDashboardSleepScreen() const {
  const bool invert = sleepCoverFilterInvertsGeneratedScreen();
  const bool fg = !invert;
  const Color bgCol = invert ? Color::Black : Color::White;
  const Color fgCol = invert ? Color::White : Color::Black;

  renderer.clearScreen(invert ? 0x00 : 0xFF);

  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  const int mx = 20;
  const int contentW = std::max(240, screenW - mx * 2);
  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10H = renderer.getLineHeight(UI_10_FONT_ID);
  const int ui12H = renderer.getLineHeight(UI_12_FONT_ID);

  auto formatBytesGb = [](const uint64_t bytes, char* buf, const size_t len) {
    const double gb = static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0);
    if (gb >= 100.0) {
      std::snprintf(buf, len, "%.0f GB", gb);
    } else if (gb >= 1.0) {
      std::snprintf(buf, len, "%.1f GB", gb);
    } else {
      const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
      std::snprintf(buf, len, "%.0f MB", mb);
    }
  };

  // --- 1. Header Bar (Date, Time, Battery) ---
  int curY = 18;
  char dateBuf[48] = {0};
  if (!halClock.isAvailable() ||
      !halClock.formatDate(dateBuf, sizeof(dateBuf), SETTINGS.clockUtcOffsetQ, HalClock::MONTH_DAY_YEAR_LONG)) {
    std::snprintf(dateBuf, sizeof(dateBuf), "Daily Dashboard");
  }
  renderer.drawText(UI_12_FONT_ID, mx, curY, dateBuf, fg, EpdFontFamily::BOLD);

  const uint16_t battPct = powerManager.getBatteryPercentage();
  char timeBuf[16] = {0};
  char rightHdr[48] = {0};
  if (halClock.isAvailable() &&
      halClock.formatTime(timeBuf, sizeof(timeBuf), SETTINGS.clockUtcOffsetQ, SETTINGS.clockFormat == 1)) {
    std::snprintf(rightHdr, sizeof(rightHdr), "%s  ·  %u%%", timeBuf, static_cast<unsigned>(battPct));
  } else {
    std::snprintf(rightHdr, sizeof(rightHdr), "Battery %u%%", static_cast<unsigned>(battPct));
  }
  const int hdrRightW = renderer.getTextWidth(UI_10_FONT_ID, rightHdr);
  renderer.drawText(UI_10_FONT_ID, mx + contentW - hdrRightW, curY + 3, rightHdr, fg);

  curY += ui12H + 10;
  renderer.drawLine(mx, curY, mx + contentW, curY, fg);
  curY += 12;

  // --- 2. Weather Card (14-day cache + AQI / UV / Pollen) ---
  const int weatherH = std::clamp((screenH * 22) / 100, 158, 184);
  const Rect weatherRect{mx, curY, contentW, weatherH};
  renderer.fillRoundedRect(weatherRect.x, weatherRect.y, weatherRect.width, weatherRect.height, 12, bgCol);
  renderer.drawRoundedRect(weatherRect.x, weatherRect.y, weatherRect.width, weatherRect.height, 2, 12, fg);

  const weather::ResolvedWeather w = weather::resolveNow();
  const int wx = weatherRect.x + 14;
  const int ww = weatherRect.width - 28;
  int wy = weatherRect.y + 10;

  if (w.freshness == weather::Freshness::LiveToday || w.freshness == weather::Freshness::CachedDay) {
    char locHdr[48];
    if (w.location[0] != '\0') {
      std::snprintf(locHdr, sizeof(locHdr), "WEATHER  ·  %s", w.location);
    } else {
      std::snprintf(locHdr, sizeof(locHdr), "WEATHER");
    }
    const std::string clippedLoc = renderer.truncatedText(SMALL_FONT_ID, locHdr, ww - 110);
    renderer.drawText(SMALL_FONT_ID, wx, wy, clippedLoc.c_str(), fg);

    char freshTag[32];
    if (w.freshness == weather::Freshness::LiveToday) {
      std::snprintf(freshTag, sizeof(freshTag), "Today");
    } else {
      std::snprintf(freshTag, sizeof(freshTag), "%ud offline cache", static_cast<unsigned>(w.cacheAgeDays));
    }
    const int fw = renderer.getTextWidth(SMALL_FONT_ID, freshTag);
    renderer.drawText(SMALL_FONT_ID, wx + ww - fw, wy, freshTag, fg);

    const int midY = wy + smallH + 8;
    const int iconS = 44;
    weather::drawIcon(renderer, wx + 2, midY, iconS, w.code, invert);

    const char unitCh = w.useCelsius ? 'C' : 'F';
    char tempMain[48];
    std::snprintf(tempMain, sizeof(tempMain), "%d°%c  %s", static_cast<int>(w.displayTemp), unitCh,
                  weather::codeLabel(w.code));
    renderer.drawText(UI_12_FONT_ID, wx + iconS + 16, midY + 2, tempMain, fg, EpdFontFamily::BOLD);

    char hiLoBuf[56];
    std::snprintf(hiLoBuf, sizeof(hiLoBuf), "High %d°%c  ·  Low %d°%c  ·  Rain %u%%", static_cast<int>(w.tempHi),
                  unitCh, static_cast<int>(w.tempLo), unitCh, static_cast<unsigned>(w.precipPct));
    renderer.drawText(UI_10_FONT_ID, wx + iconS + 16, midY + ui12H + 4, hiLoBuf, fg);

    // Optional environmental row: US AQI · UV Max · Pollen
    std::string envLine;
    char envPart[32];
    if (w.aqi >= 0) {
      std::snprintf(envPart, sizeof(envPart), "AQI %d %s", static_cast<int>(w.aqi), weather::aqiCategoryLabel(w.aqi));
      envLine += envPart;
    }
    if (w.uvMax >= 0) {
      if (!envLine.empty()) envLine += "  ·  ";
      std::snprintf(envPart, sizeof(envPart), "UV %d %s", static_cast<int>(w.uvMax),
                    weather::uvCategoryLabel(w.uvMax));
      envLine += envPart;
    }
    if (w.pollenLevel > 0) {
      if (!envLine.empty()) envLine += "  ·  ";
      std::snprintf(envPart, sizeof(envPart), "Pollen %s", weather::pollenLevelLabel(w.pollenLevel));
      envLine += envPart;
    }
    if (!envLine.empty()) {
      const int envY = midY + ui12H + ui10H + 8;
      const std::string clippedEnv = renderer.truncatedText(SMALL_FONT_ID, envLine.c_str(), ww - iconS - 16);
      renderer.drawText(SMALL_FONT_ID, wx + iconS + 16, envY, clippedEnv.c_str(), fg);
    }

    // 3-day outlook strip at bottom of weather card
    if (w.outlookCount > 0) {
      const int stripY = weatherRect.y + weatherRect.height - smallH - 18;
      renderer.drawLine(wx, stripY - 6, wx + ww, stripY - 6, fg);
      const int colW = ww / std::max<int>(1, w.outlookCount);
      for (uint8_t i = 0; i < w.outlookCount; ++i) {
        const auto& d = w.outlook[i];
        const int colX = wx + i * colW;
        if (i > 0) renderer.drawLine(colX - 4, stripY - 3, colX - 4, stripY + smallH + 3, fg);
        char dayLine[40];
        std::snprintf(dayLine, sizeof(dayLine), "%s %d/%d° %s", weather::shortWeekdayFromYmd(d.date),
                      static_cast<int>(d.tempHi), static_cast<int>(d.tempLo), weather::shortCodeLabel(d.code));
        const std::string clipped = renderer.truncatedText(SMALL_FONT_ID, dayLine, colW - 6);
        renderer.drawText(SMALL_FONT_ID, colX + 2, stripY, clipped.c_str(), fg);
      }
    }
  } else {
    renderer.drawText(SMALL_FONT_ID, wx, wy, "WEATHER", fg);
    const char* title =
        (w.freshness == weather::Freshness::Expired) ? "14-day weather cache expired" : "Weather not synced yet";
    const char* sub = "Connect to App or Wi-Fi to pull a 14-day forecast.";
    const int tw = renderer.getTextWidth(UI_12_FONT_ID, title, EpdFontFamily::BOLD);
    renderer.drawText(UI_12_FONT_ID, weatherRect.x + std::max(14, (weatherRect.width - tw) / 2),
                      weatherRect.y + weatherRect.height / 2 - ui12H - 4, title, fg, EpdFontFamily::BOLD);
    const auto subLines = renderer.wrappedText(UI_10_FONT_ID, sub, ww, 2);
    int subY = weatherRect.y + weatherRect.height / 2 + 6;
    for (const auto& ln : subLines) {
      const int lw = renderer.getTextWidth(UI_10_FONT_ID, ln.c_str());
      renderer.drawText(UI_10_FONT_ID, weatherRect.x + std::max(14, (weatherRect.width - lw) / 2), subY, ln.c_str(),
                        fg);
      subY += ui10H + 2;
    }
  }

  curY = weatherRect.y + weatherRect.height + 12;

  // --- 3. Book Progress & Reading Stats Card ---
  const int bookH = std::clamp((screenH * 24) / 100, 168, 192);
  const Rect bookRect{mx, curY, contentW, bookH};
  renderer.fillRoundedRect(bookRect.x, bookRect.y, bookRect.width, bookRect.height, 12, bgCol);
  renderer.drawRoundedRect(bookRect.x, bookRect.y, bookRect.width, bookRect.height, 1, 12, fg);

  std::string path = currentBookPath.empty() ? APP_STATE.openEpubPath : currentBookPath;
  if (path.empty() && !RECENT_BOOKS.getBooks().empty()) {
    path = RECENT_BOOKS.getBooks().front().path;
  }

  const GlobalReadingStats globalStats = GlobalReadingStats::load();
  uint32_t todayReadSec = 0;
  uint16_t readStreak = 0;
  ReadingStatsDateTime localNow;
  if (getCurrentLocalDailyReadingDateTime(localNow)) {
    DailyReadingStats::secondsFor(readingStatsDayIndex(localNow.date), todayReadSec);
    readStreak = globalStats.currentReadingStreak(&localNow.date);
  } else {
    readStreak = globalStats.displayLongestReadingStreak();
  }

  const int bx = bookRect.x + 14;
  const int by = bookRect.y + 12;
  const int bw = bookRect.width - 28;
  const int bh = bookRect.height - 24;

  if (!path.empty()) {
    RecentBook book = recentBookForPath(path);
    const std::string fallbackCoverPath = book.coverBmpPath;
    book.coverBmpPath = SleepCoverAssets::cachedDashboardCoverPathFor(path, renderer);
    if (book.coverBmpPath.empty() && SleepCoverAssets::prepareDashboardCoverForPath(path, renderer)) {
      book.coverBmpPath = SleepCoverAssets::cachedDashboardCoverPathFor(path, renderer);
    }
    if (book.coverBmpPath.empty()) book.coverBmpPath = fallbackCoverPath;

    const BookReadingStats bookStats = loadBookStatsForPath(path);
    const float progressPercent = RecentBookProgress::loadPercent(book);
    const std::string chapterTitle = loadChapterTitleForPath(path);

    const int covH = bh;
    const int covW = std::min((bw * 28) / 100, (covH * 2) / 3);
    const Rect covRect{bx, by, covW, covH};
    bool covDrawn = false;
    if (!book.coverBmpPath.empty() && Storage.exists(book.coverBmpPath.c_str())) {
      FsFile f;
      if (Storage.openFileForRead("SLP", book.coverBmpPath.c_str(), f)) {
        Bitmap bmp(f);
        if (bmp.parseHeaders() == BmpReaderError::Ok && bmp.getWidth() > 0 && bmp.getHeight() > 0) {
          const float scale = std::min(static_cast<float>(covRect.width) / bmp.getWidth(),
                                       static_cast<float>(covRect.height) / bmp.getHeight());
          const int dw = std::max(1, static_cast<int>(std::lround(bmp.getWidth() * scale)));
          const int dh = std::max(1, static_cast<int>(std::lround(bmp.getHeight() * scale)));
          const int dx = covRect.x + (covRect.width - dw) / 2;
          const int dy = covRect.y + (covRect.height - dh) / 2;
          renderer.drawBitmap(bmp, dx, dy, dw, dh);
          renderer.drawRect(dx, dy, dw, dh, fg);
          covDrawn = true;
        }
        f.close();
      }
    }
    if (!covDrawn) {
      renderer.fillRoundedRect(covRect.x, covRect.y, covRect.width, covRect.height, 6,
                               invert ? Color::DarkGray : Color::LightGray);
      renderer.drawRoundedRect(covRect.x, covRect.y, covRect.width, covRect.height, 1, 6, fg);
    }

    const int tx = covRect.x + covRect.width + 14;
    const int tw = std::max(80, bx + bw - tx);
    int ty = by;
    renderer.drawText(SMALL_FONT_ID, tx, ty, "CURRENTLY READING", fg);
    ty += smallH + 6;

    const auto titleLines = renderer.wrappedText(UI_12_FONT_ID, book.title.c_str(), tw, 2, EpdFontFamily::BOLD);
    for (const auto& line : titleLines) {
      renderer.drawText(UI_12_FONT_ID, tx, ty, line.c_str(), fg, EpdFontFamily::BOLD);
      ty += ui12H + 2;
    }

    const std::string subMeta = !chapterTitle.empty() ? chapterTitle : book.author;
    if (!subMeta.empty() && ty + ui10H < by + bh - 54) {
      const std::string clipped = renderer.truncatedText(UI_10_FONT_ID, subMeta.c_str(), tw);
      renderer.drawText(UI_10_FONT_ID, tx, ty + 2, clipped.c_str(), fg);
    }

    // Book stats + Progress bar + Global reading footer
    const int globalY = by + bh - smallH;
    const int barH = 10;
    const int barY = globalY - barH - 10;
    const int statsY = barY - smallH - 6;

    std::string bstat;
    char part[32];
    if (bookStats.estimatedTimeLeftSeconds >= 60) {
      formatCompactReadingDuration(bookStats.estimatedTimeLeftSeconds, part, sizeof(part));
      bstat += part;
      bstat += " left";
    }
    if (bookStats.totalReadingSeconds >= 60) {
      if (!bstat.empty()) bstat += "  ·  ";
      formatCompactReadingDuration(bookStats.totalReadingSeconds, part, sizeof(part));
      bstat += part;
      bstat += " read";
    }
    if (bookStats.totalPagesTurned > 0) {
      if (!bstat.empty()) bstat += "  ·  ";
      std::snprintf(part, sizeof(part), "%up", static_cast<unsigned>(bookStats.totalPagesTurned));
      bstat += part;
    }
    if (!bstat.empty()) {
      const std::string clipped = renderer.truncatedText(SMALL_FONT_ID, bstat.c_str(), tw);
      renderer.drawText(SMALL_FONT_ID, tx, statsY, clipped.c_str(), fg);
    }

    const float pct = std::clamp(progressPercent >= 0.0f ? progressPercent : 0.0f, 0.0f, 100.0f);
    char pctBuf[16];
    std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", static_cast<int>(std::lround(pct)));
    const int pctW = renderer.getTextWidth(SMALL_FONT_ID, pctBuf);
    const int barW = std::max(40, tw - pctW - 10);
    renderer.drawRoundedRect(tx, barY, barW, barH, 1, 4, fg);
    const int fillW = static_cast<int>(std::lround((barW - 4) * (pct / 100.0f)));
    if (fillW > 0) renderer.fillRoundedRect(tx + 2, barY + 2, fillW, barH - 4, 2, fgCol);
    renderer.drawText(SMALL_FONT_ID, tx + barW + 8, barY - (smallH - barH) / 2, pctBuf, fg);

    char gBuf[72];
    char todayDur[16];
    formatCompactReadingDuration(todayReadSec, todayDur, sizeof(todayDur));
    std::snprintf(gBuf, sizeof(gBuf), "Today %s  ·  %ud streak  ·  %u finished",
                  todayReadSec >= 60 ? todayDur : "0m", static_cast<unsigned>(readStreak),
                  static_cast<unsigned>(globalStats.completedBooks));
    const std::string clippedG = renderer.truncatedText(SMALL_FONT_ID, gBuf, tw);
    renderer.drawText(SMALL_FONT_ID, tx, globalY, clippedG.c_str(), fg);
  } else {
    renderer.drawText(SMALL_FONT_ID, bx, by, "READING PROGRESS", fg);
    renderer.drawText(UI_12_FONT_ID, bx, by + smallH + 14, "No book open yet", fg, EpdFontFamily::BOLD);
    char gBuf[96];
    char totDur[16];
    formatCompactReadingDuration(globalStats.totalReadingSeconds, totDur, sizeof(totDur));
    std::snprintf(gBuf, sizeof(gBuf), "Total read: %s  ·  %u pages  ·  %ud streak",
                  globalStats.totalReadingSeconds >= 60 ? totDur : "0m",
                  static_cast<unsigned>(globalStats.totalPagesTurned), static_cast<unsigned>(readStreak));
    renderer.drawText(UI_10_FONT_ID, bx, by + smallH + ui12H + 26, gBuf, fg);
  }

  curY = bookRect.y + bookRect.height + 12;

  // --- 4. Anki Progress Card ---
  const int ankiH = std::clamp((screenH * 17) / 100, 118, 138);
  const Rect ankiRect{mx, curY, contentW, ankiH};
  renderer.fillRoundedRect(ankiRect.x, ankiRect.y, ankiRect.width, ankiRect.height, 12, bgCol);
  renderer.drawRoundedRect(ankiRect.x, ankiRect.y, ankiRect.width, ankiRect.height, 1, 12, fg);

  const anki::Summary as = anki::loadSummary();
  const int ax = ankiRect.x + 14;
  const int aw = ankiRect.width - 28;
  const int ay = ankiRect.y + 10;

  renderer.drawText(SMALL_FONT_ID, ax, ay, "ANKI PROGRESS", fg);
  if (!as.activeDeckName.empty()) {
    const std::string dname = renderer.truncatedText(SMALL_FONT_ID, as.activeDeckName.c_str(), aw - 120);
    const int dw = renderer.getTextWidth(SMALL_FONT_ID, dname.c_str());
    renderer.drawText(SMALL_FONT_ID, ax + aw - dw, ay, dname.c_str(), fg);
  }

  if (as.deckCount == 0) {
    const char* emptyMsg = "No decks synced — open Hotspot to add .apkg or cards";
    const std::string clipped = renderer.truncatedText(UI_10_FONT_ID, emptyMsg, aw);
    renderer.drawText(UI_10_FONT_ID, ax, ay + smallH + 28, clipped.c_str(), fg);
  } else {
    const int statY = ay + smallH + 14;
    const int colW = aw / 3;
    char v1[24], v2[24], v3[24];
    std::snprintf(v1, sizeof(v1), "%u", static_cast<unsigned>(as.totalDue + as.totalNew));
    std::snprintf(v2, sizeof(v2), "%u / %u", static_cast<unsigned>(as.doneToday), static_cast<unsigned>(as.dailyGoal));
    std::snprintf(v3, sizeof(v3), "%ud", static_cast<unsigned>(as.streakDays));

    auto drawStatCol = [&](const int idx, const char* val, const char* lbl) {
      const int cx = ax + idx * colW;
      renderer.drawText(UI_12_FONT_ID, cx, statY, val, fg, EpdFontFamily::BOLD);
      renderer.drawText(SMALL_FONT_ID, cx, statY + ui12H + 4, lbl, fg);
    };
    drawStatCol(0, v1, "Due & New");
    drawStatCol(1, v2, "Today's Goal");
    drawStatCol(2, v3, "Study Streak");

    // Daily goal bar
    const int barH = 10;
    const int barY = ankiRect.y + ankiRect.height - barH - 14;
    const uint16_t goal = std::max<uint16_t>(1, as.dailyGoal);
    const float goalPct = std::min(1.0f, static_cast<float>(as.doneToday) / static_cast<float>(goal));
    char pctBuf[16];
    std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", static_cast<int>(std::lround(goalPct * 100.0f)));
    const int pctW = renderer.getTextWidth(SMALL_FONT_ID, pctBuf);
    const int barW = std::max(40, aw - pctW - 10);
    renderer.drawRoundedRect(ax, barY, barW, barH, 1, 4, fg);
    const int fillW = static_cast<int>(std::lround((barW - 4) * goalPct));
    if (fillW > 0) renderer.fillRoundedRect(ax + 2, barY + 2, fillW, barH - 4, 2, fgCol);
    renderer.drawText(SMALL_FONT_ID, ax + barW + 8, barY - (smallH - barH) / 2, pctBuf, fg);
  }

  curY = ankiRect.y + ankiRect.height + 12;

  // --- 5. Daily Quotes / Word / Medical Term Card (or Storage fallback if disabled) ---
  const int footerH = std::max(110, screenH - curY - 18);
  const Rect footRect{mx, curY, contentW, footerH};
  renderer.fillRoundedRect(footRect.x, footRect.y, footRect.width, footRect.height, 12, bgCol);
  renderer.drawRoundedRect(footRect.x, footRect.y, footRect.width, footRect.height, 1, 12, fg);

  const int fx = footRect.x + 14;
  const int fw = footRect.width - 28;
  int fy = footRect.y + 10;

  daily::DailyConfig dailyCfg;
  daily::loadConfig(dailyCfg);
  daily::DailySnippet snippet;
  const bool showDailyQuote = dailyCfg.showOnSleepDashboard && daily::resolveCurrentSnippet(true, snippet);

  if (showDailyQuote) {
    std::string hdr = snippet.sourceLabel;
    for (char& c : hdr) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    const std::string clippedHdr = renderer.truncatedText(SMALL_FONT_ID, hdr.c_str(), fw - 100);
    renderer.drawText(SMALL_FONT_ID, fx, fy, clippedHdr.c_str(), fg);

    const char* cadLbl = daily::cadenceLabel(dailyCfg.cadence);
    const int cw = renderer.getTextWidth(SMALL_FONT_ID, cadLbl);
    renderer.drawText(SMALL_FONT_ID, fx + fw - cw, fy, cadLbl, fg);
    fy += smallH + 6;

    const int bodyBottom = footRect.y + footRect.height - smallH - 10;
    if (!snippet.title.empty()) {
      const std::string t = renderer.truncatedText(UI_12_FONT_ID, snippet.title.c_str(), fw, EpdFontFamily::BOLD);
      renderer.drawText(UI_12_FONT_ID, fx, fy, t.c_str(), fg, EpdFontFamily::BOLD);
      fy += ui12H + 2;
    }

    const int availH = std::max(smallH, bodyBottom - fy);
    const auto qLines10 = renderer.wrappedText(UI_10_FONT_ID, snippet.body.c_str(), fw, 4);
    const bool fitsUi10 = (static_cast<int>(qLines10.size()) * (ui10H + 1) <= availH);
    const int bodyFont = fitsUi10 ? UI_10_FONT_ID : SMALL_FONT_ID;
    const int bodyLineH = fitsUi10 ? (ui10H + 1) : (smallH + 2);
    const size_t maxLines = static_cast<size_t>(std::clamp(availH / std::max(12, bodyLineH), 1, 5));
    const auto qLines = fitsUi10 ? qLines10 : renderer.wrappedText(SMALL_FONT_ID, snippet.body.c_str(), fw, maxLines);
    for (size_t i = 0; i < qLines.size() && i < maxLines; ++i) {
      if (fy + (fitsUi10 ? ui10H : smallH) > bodyBottom) break;
      renderer.drawText(bodyFont, fx, fy, qLines[i].c_str(), fg);
      fy += bodyLineH;
    }

    char footLine[96];
    if (!snippet.attribution.empty()) {
      std::snprintf(footLine, sizeof(footLine), "— %s  ·  Hold Power to wake", snippet.attribution.c_str());
    } else {
      std::snprintf(footLine, sizeof(footLine), "%s  ·  Hold Power to wake",
                    gpio.deviceIsX3() ? "Xteink X3" : "CrossDeck");
    }
    const std::string clippedFoot = renderer.truncatedText(SMALL_FONT_ID, footLine, fw);
    renderer.drawText(SMALL_FONT_ID, fx, footRect.y + footRect.height - smallH - 8, clippedFoot.c_str(), fg);
  } else {
    renderer.drawText(SMALL_FONT_ID, fx, fy, "STORAGE & DEVICE", fg);
    const char* devTag = gpio.deviceIsX3() ? "Xteink X3" : "CrossDeck";
    const int dtw = renderer.getTextWidth(SMALL_FONT_ID, devTag);
    renderer.drawText(SMALL_FONT_ID, fx + fw - dtw, fy, devTag, fg);
    fy += smallH + 10;

    const uint64_t sdTotal = Storage.totalBytes();
    const uint64_t sdUsed = Storage.usedBytes();
    const uint64_t sdFree = (sdTotal >= sdUsed) ? (sdTotal - sdUsed) : 0;
    char usedBuf[16], totBuf[16], freeBuf[16];
    formatBytesGb(sdUsed, usedBuf, sizeof(usedBuf));
    formatBytesGb(sdTotal, totBuf, sizeof(totBuf));
    formatBytesGb(sdFree, freeBuf, sizeof(freeBuf));

    char sdLine[72];
    if (sdTotal > 0) {
      std::snprintf(sdLine, sizeof(sdLine), "SD Card: %s / %s used  ·  %s free", usedBuf, totBuf, freeBuf);
    } else {
      std::snprintf(sdLine, sizeof(sdLine), "SD Card: Ready");
    }
    renderer.drawText(UI_10_FONT_ID, fx, fy, sdLine, fg);
    fy += ui10H + 8;

    if (sdTotal > 0 && fy + 10 < footRect.y + footRect.height - smallH - 8) {
      const int barH = 8;
      const float usedRatio = std::clamp(static_cast<float>(sdUsed) / static_cast<float>(sdTotal), 0.0f, 1.0f);
      renderer.drawRoundedRect(fx, fy, fw, barH, 1, 3, fg);
      const int fillW = static_cast<int>(std::lround((fw - 4) * usedRatio));
      if (fillW > 0) renderer.fillRoundedRect(fx + 2, fy + 2, fillW, barH - 4, 2, fgCol);
    }

    char metaFoot[80];
    std::snprintf(metaFoot, sizeof(metaFoot), "Decks: %u (%u cards)  ·  Press Power to wake",
                  static_cast<unsigned>(as.deckCount), static_cast<unsigned>(as.totalCards));
    renderer.drawText(SMALL_FONT_ID, fx, footRect.y + footRect.height - smallH - 10, metaFoot, fg);
  }

  renderer.displayBuffer(HalDisplay::HALF_REFRESH, TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
  monochromeFrame = true;
}

void SleepActivity::renderLastScreenSleepScreen() const {
  const auto safe = UITheme::getInstance().getScreenSafeArea(renderer);
  if (ReaderUtils::readerDarkModeEnabled()) {
    renderer.drawImageInverted(MoonIcon, safe.x, safe.y + safe.height - MOONICON_HEIGHT, MOONICON_WIDTH,
                               MOONICON_HEIGHT);
  } else {
    renderer.drawImage(MoonIcon, safe.x, safe.y + safe.height - MOONICON_HEIGHT, MOONICON_WIDTH, MOONICON_HEIGHT);
  }
  // Only the moon differs from the displayed frame, so a differential FAST
  // update avoids the flashing clean pass on an inverted night-mode page.
  if (gpio.deviceIsX3()) {
    renderer.displayGrayscaleBase(HalDisplay::FAST_REFRESH);
  } else {
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  }
}

void SleepActivity::renderBlankSleepScreen() const {
  renderer.clearScreen();
  renderer.displayBuffer(HalDisplay::HALF_REFRESH, TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
  monochromeFrame = true;
}

void SleepActivity::renderOverlaySleepScreen(Bitmap* cover) const {
  // Overlay pictures always use portrait orientation regardless of the reader's orientation preference.
  const auto savedOrientation = renderer.getOrientation();
  renderer.setOrientation(GfxRenderer::Portrait);
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();
  const bool shouldUseReaderPageBackground = !cover && canSnapshotOverlayBackground;
  const std::string path = shouldUseReaderPageBackground
                               ? (currentBookPath.empty() ? APP_STATE.openEpubPath : currentBookPath)
                               : std::string{};

  auto renderSavedReaderPage = [&]() -> bool {
    if (path.empty()) {
      return false;
    }

    if (FsHelpers::checkFileExtension(path, ".xtc") || FsHelpers::checkFileExtension(path, ".xtch")) {
      return XtcReaderActivity::drawCurrentPageToBuffer(path, renderer);
    }
    if (FsHelpers::checkFileExtension(path, ".txt")) {
      return TxtReaderActivity::drawCurrentPageToBuffer(path, renderer);
    }
    if (FsHelpers::checkFileExtension(path, ".epub")) {
      return EpubReaderActivity::drawCurrentPageToBuffer(path, renderer);
    }
    return false;
  };
  const bool backgroundSupportsGrayscale =
      FsHelpers::checkFileExtension(path, ".txt") || FsHelpers::checkFileExtension(path, ".epub");
  bool backgroundWasRebuilt = false;
  bool backgroundAvailable = false;

  const BitmapPlacement coverPlacement = cover ? prepareSleepBitmap(*cover) : BitmapPlacement{};
  const auto redrawCover = [&]() { return !cover || drawSleepBitmap(*cover, coverPlacement); };

  // The popup restored its rectangle in the draw buffer. If that failed, rebuild the saved page.
  if (cover) {
    backgroundAvailable = redrawCover();
  } else if (overlayBackgroundAvailable) {
    backgroundAvailable = true;
  } else if (shouldUseReaderPageBackground && !path.empty()) {
    backgroundWasRebuilt = renderSavedReaderPage();
    backgroundAvailable = backgroundWasRebuilt;

    if (!backgroundWasRebuilt) {
      LOG_DBG("SLP", "Page re-render failed, using white background");
      renderer.clearScreen();
    }
  } else {
    LOG_DBG("SLP", "No current screen snapshot available for overlay sleep screen");
    renderer.clearScreen();
  }

  // Remove the live battery strip from the preserved/reconstructed reader page so the
  // overlay sleep screen still shows chapter/progress details without the battery glance target.
  if (shouldUseReaderPageBackground && backgroundAvailable) {
    hideOverlayBatteryStrip(renderer);
  }

  // Step 2: Load the overlay image using the same selection logic as renderCustomSleepScreen.
  // BMP: white pixels are skipped (transparent via drawBitmap), black pixels composited on top.
  // PNG: pixels with alpha < 128 are skipped; opaque pixels are drawn with their grayscale value.
  bool pngOverlayGrayscaleDisplayed = false;
  bool pngOverlayFallbackMustUseDefault = false;
  auto tryDrawOverlay = [&](const std::string& filename) -> OverlayDrawResult {
    FsFile file;
    if (!Storage.openFileForRead("SLP", filename, file)) {
      if (Storage.exists(filename.c_str())) {
        LOG_ERR("SLP", "BMP overlay exists but could not be opened: %s", filename.c_str());
        return OverlayDrawResult::Failed;
      }
      LOG_DBG("SLP", "BMP overlay not found: %s", filename.c_str());
      return OverlayDrawResult::NotFound;
    }
    // Keep dithering off here: error diffusion can make nominally white
    // transparent pixels visible over the preserved reader page.
    Bitmap bitmap(file);
    const BmpReaderError parseResult = bitmap.parseHeaders();
    if (parseResult != BmpReaderError::Ok) {
      LOG_ERR("SLP", "BMP overlay header parse failed for %s: %s", filename.c_str(),
              Bitmap::errorToString(parseResult));
      file.close();
      return OverlayDrawResult::Failed;
    }

    int x, y;
    float cropX = 0, cropY = 0;
    if (bitmap.getWidth() > pageWidth || bitmap.getHeight() > pageHeight) {
      float ratio = static_cast<float>(bitmap.getWidth()) / static_cast<float>(bitmap.getHeight());
      const float screenRatio = static_cast<float>(pageWidth) / static_cast<float>(pageHeight);
      if (ratio > screenRatio) {
        x = 0;
        y = std::round((static_cast<float>(pageHeight) - static_cast<float>(pageWidth) / ratio) / 2);
      } else {
        x = std::round((static_cast<float>(pageWidth) - static_cast<float>(pageHeight) * ratio) / 2);
        y = 0;
      }
    } else {
      x = (pageWidth - bitmap.getWidth()) / 2;
      y = (pageHeight - bitmap.getHeight()) / 2;
    }

    // Draw without clearScreen so the reader page remains in the frame buffer beneath
    LOG_INF("SLP", "Drawing BMP overlay: %s", filename.c_str());
    if (!redrawCover() || !renderer.drawBitmap(bitmap, x, y, pageWidth, pageHeight, cropX, cropY)) {
      file.close();
      return OverlayDrawResult::Failed;
    }
    if (cover && cover->hasGreyscale() && SETTINGS.sleepScreenCoverFilter == CrossPointSettings::NO_FILTER &&
        renderer.supportsAbsoluteGrayscale() &&
        (renderer.supportsDirectGrayscale() ? renderer.displayDirectGrayscaleBase()
                                            : renderer.displayAbsoluteGrayscaleBase())) {
      bool success = true;
      for (const auto mode : {GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
        renderer.setRenderMode(mode);
        if (!redrawCover() || bitmap.rewindToData() != BmpReaderError::Ok) {
          success = false;
          break;
        }
        // Keep the absolute session active while applying the same black mask
        // to both planes; white overlay pixels leave the cover untouched.
        if (!renderer.drawBitmap(bitmap, x, y, pageWidth, pageHeight, cropX, cropY, true)) {
          success = false;
          break;
        }
        if (mode == GfxRenderer::GRAYSCALE_LSB)
          renderer.copyGrayscaleLsbBuffers();
        else
          renderer.copyGrayscaleMsbBuffers();
      }
      if (!success) {
        renderer.setRenderMode(GfxRenderer::BW);
        pngOverlayFallbackMustUseDefault = true;
        file.close();
        return OverlayDrawResult::Failed;
      }
      renderer.displayGrayBuffer(TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
      renderer.setRenderMode(GfxRenderer::BW);
      pngOverlayGrayscaleDisplayed = true;
    }
    file.close();
    return OverlayDrawResult::Drawn;
  };

  auto tryDrawPngOverlay = [&](const std::string& filename) -> OverlayDrawResult {
    if (!Storage.exists(filename.c_str())) {
      LOG_DBG("SLP", "PNG overlay not found: %s", filename.c_str());
      return OverlayDrawResult::NotFound;
    }

    // The reader activity has already released its document/layout state, and
    // Page Overlay has captured the page framebuffer. Its active SD-font glyph
    // cache is therefore regenerable and not needed for the final sleep frame.
    // Free it before PNGdec requests its contiguous decode buffer.
    const uint32_t freeBeforeRelease = ESP.getFreeHeap();
    const uint32_t maxAllocBeforeRelease = ESP.getMaxAllocHeap();
    if (renderer.releaseSdCardFontForLowMemory(SETTINGS.getReaderFontId())) {
      LOG_DBG("SLP", "Released reader font cache for PNG overlay: free=%u->%u maxAlloc=%u->%u", freeBeforeRelease,
              ESP.getFreeHeap(), maxAllocBeforeRelease, ESP.getMaxAllocHeap());
    }

    constexpr size_t MIN_FREE_HEAP = 60 * 1024;  // PNG decoder ~42 KB + overhead
    if (ESP.getFreeHeap() < MIN_FREE_HEAP) {
      LOG_ERR("SLP", "Not enough heap for PNG overlay decoder: %u free, need %u for %s", ESP.getFreeHeap(),
              static_cast<unsigned>(MIN_FREE_HEAP), filename.c_str());
      return OverlayDrawResult::Failed;
    }
    auto png = std::unique_ptr<PNG>(new (std::nothrow) PNG());
    if (!png) {
      LOG_ERR("SLP", "Failed to allocate PNG overlay decoder for %s", filename.c_str());
      return OverlayDrawResult::Failed;
    }

    int rc = png->open(filename.c_str(), pngSleepOpen, pngSleepClose, pngSleepRead, pngSleepSeek, pngOverlayDraw);
    if (rc != PNG_SUCCESS) {
      LOG_ERR("SLP", "PNG overlay open failed for %s: %d", filename.c_str(), rc);
      return OverlayDrawResult::Failed;
    }

    const int srcW = png->getWidth(), srcH = png->getHeight();
    float yScale = 1.0f;
    int dstW = srcW, dstH = srcH;
    if (srcW > pageWidth || srcH > pageHeight) {
      const float scaleX = (float)pageWidth / srcW, scaleY = (float)pageHeight / srcH;
      const float scale = (scaleX < scaleY) ? scaleX : scaleY;
      dstW = (int)(srcW * scale);
      dstH = (int)(srcH * scale);
      yScale = (float)dstH / srcH;
    }

    PngOverlayCtx ctx;
    ctx.renderer = &renderer;
    ctx.screenW = pageWidth;
    ctx.screenH = pageHeight;
    ctx.srcWidth = srcW;
    ctx.dstWidth = dstW;
    ctx.dstX = (pageWidth - dstW) / 2;
    ctx.dstY = (pageHeight - dstH) / 2;
    ctx.yScale = yScale;
    ctx.lastDstY = -1;
    ctx.transparentColor = -2;  // will be resolved on first draw callback (after tRNS is parsed)
    ctx.pngObj = png.get();

    if (!redrawCover()) {
      png->close();
      return OverlayDrawResult::Failed;
    }
    LOG_INF("SLP", "Drawing PNG overlay: %s", filename.c_str());
    rc = png->decode(&ctx, 0);
    png->close();
    if (rc != PNG_SUCCESS) {
      LOG_ERR("SLP", "PNG overlay decode failed for %s: %d", filename.c_str(), rc);
      return OverlayDrawResult::Failed;
    }

    const bool absolute = renderer.supportsAbsoluteGrayscale();
    if (!absolute) return OverlayDrawResult::Drawn;
    if (!(renderer.supportsDirectGrayscale() ? renderer.displayDirectGrayscaleBase()
                                             : renderer.displayAbsoluteGrayscaleBase())) {
      return OverlayDrawResult::Drawn;
    }

    // Absolute gray planes preserve the reader page underneath transparent PNG
    // pixels while rewriting each opaque pixel at its exact four-level tone.
    bool lsbCopied = false;
    const auto grayscaleFallback = [&]() {
      renderer.setRenderMode(GfxRenderer::BW);
      // Cover redraws replace the original BW frame before decoding the first
      // gray plane. Rebuild the plain cover even if that first decode failed.
      const bool mustRebuild = cover || lsbCopied;
      if (mustRebuild) {
        renderer.clearScreen();
        pngOverlayFallbackMustUseDefault = true;
      }
      return mustRebuild ? OverlayDrawResult::Failed : OverlayDrawResult::Drawn;
    };
    for (const auto mode : {GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
      png.reset();
      png = std::unique_ptr<PNG>(new (std::nothrow) PNG());
      if (!png) {
        LOG_ERR("SLP", "Failed to allocate PNG grayscale decoder for %s", filename.c_str());
        return grayscaleFallback();
      }
      rc = png->open(filename.c_str(), pngSleepOpen, pngSleepClose, pngSleepRead, pngSleepSeek, pngOverlayDraw);
      if (rc != PNG_SUCCESS) {
        LOG_ERR("SLP", "PNG grayscale open failed for %s: %d", filename.c_str(), rc);
        return grayscaleFallback();
      }

      ctx.pngObj = png.get();
      ctx.lastDstY = -1;
      ctx.transparentColor = -2;
      renderer.setRenderMode(mode);
      if (!redrawCover()) {
        png->close();
        return grayscaleFallback();
      }
      rc = png->decode(&ctx, 0);
      png->close();
      if (rc != PNG_SUCCESS) {
        LOG_ERR("SLP", "PNG grayscale decode failed for %s: %d", filename.c_str(), rc);
        return grayscaleFallback();
      }
      if (mode == GfxRenderer::GRAYSCALE_LSB) {
        renderer.copyGrayscaleLsbBuffers();
        lsbCopied = true;
      } else {
        renderer.copyGrayscaleMsbBuffers();
      }
    }
    renderer.displayGrayBuffer(TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
    renderer.setRenderMode(GfxRenderer::BW);
    pngOverlayGrayscaleDisplayed = true;
    return OverlayDrawResult::Drawn;
  };

  bool overlayDrawn = false;
  bool overlayCandidateFailed = false;
  SleepImageSelection selection;
  auto trySelectedOverlay = [&](const SleepImageSelection& image) {
    LOG_INF("SLP", "Selected overlay image: %s", image.path.c_str());
    const OverlayDrawResult result = image.isPng ? tryDrawPngOverlay(image.path) : tryDrawOverlay(image.path);
    overlayDrawn = result == OverlayDrawResult::Drawn;
    overlayCandidateFailed = overlayCandidateFailed || result == OverlayDrawResult::Failed;
    ImageFolderIndex::recordSleepAttempt(image.rotation, overlayDrawn);
  };

  if (selectPinnedSleepImage(SleepImageMode::Overlay, selection)) {
    trySelectedOverlay(selection);
  }
  if (!overlayDrawn && !pngOverlayFallbackMustUseDefault &&
      selectRandomSleepImage(SleepImageMode::Overlay, selection)) {
    trySelectedOverlay(selection);
  }

  // Page Overlay can mix PNGs and BMPs. PNG decoding needs a sizeable
  // temporary buffer while the reader page is still resident, so an otherwise
  // valid PNG can fail on C3 devices. Try another folder image before using
  // the root/default fallback: use BMP-only after a PNG failure, or validate
  // BMP headers after a failed BMP selection.
  if (!overlayDrawn && !pngOverlayFallbackMustUseDefault && overlayCandidateFailed && !selection.path.empty() &&
      selectRandomSleepImage(SleepImageMode::Overlay, selection,
                             /*validateBmpHeaders=*/!selection.isPng,
                             /*bmpOnly=*/selection.isPng)) {
    trySelectedOverlay(selection);
  }

  if (!overlayDrawn && !pngOverlayFallbackMustUseDefault) {
    const OverlayDrawResult result = tryDrawOverlay("/sleep.bmp");
    overlayDrawn = result == OverlayDrawResult::Drawn;
    overlayCandidateFailed = overlayCandidateFailed || result == OverlayDrawResult::Failed;
  }
  if (!overlayDrawn && !pngOverlayFallbackMustUseDefault) {
    const OverlayDrawResult result = tryDrawPngOverlay("/sleep.png");
    overlayDrawn = result == OverlayDrawResult::Drawn;
    overlayCandidateFailed = overlayCandidateFailed || result == OverlayDrawResult::Failed;
  }

  if (!overlayDrawn) {
    if (cover) {
      renderer.setRenderMode(GfxRenderer::BW);
      const bool success = renderBitmapSleepScreen(*cover);
      renderer.setOrientation(savedOrientation);
      if (!success) renderDefaultSleepScreen();
      return;
    }
    if (overlayCandidateFailed) {
      LOG_ERR("SLP", "Overlay image was found but could not be drawn; falling back to default sleep screen");
      renderer.setOrientation(savedOrientation);
      return renderDefaultSleepScreen();
    }
    if (!backgroundAvailable) {
      LOG_DBG("SLP", "No overlay image or current screen snapshot available, falling back to default sleep screen");
      renderer.setOrientation(savedOrientation);
      return renderDefaultSleepScreen();
    }
    LOG_DBG("SLP", "No overlay image found, displaying background without overlay");
  }

  renderer.setOrientation(savedOrientation);
  if (pngOverlayGrayscaleDisplayed) return;
  // The grayscale re-render has no mask for the overlay image. If an overlay was
  // drawn, keep the composited BW frame intact instead of painting page glyphs
  // over the sleep image.
  const bool shouldRunGrayscalePass = shouldUseReaderPageBackground && backgroundSupportsGrayscale && !overlayDrawn &&
                                      (backgroundWasRebuilt || (overlayBackgroundAvailable && !path.empty()));
  renderer.displayBuffer(HalDisplay::HALF_REFRESH, !shouldRunGrayscalePass && TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);

  if (!shouldRunGrayscalePass) {
    return;
  }

  if (!renderer.storeBwBuffer()) {
    LOG_ERR("SLP", "Overlay: failed to store BW buffer for grayscale pass");
    return;
  }

  renderer.setRenderMode(GfxRenderer::GRAYSCALE_LSB);
  if (!renderSavedReaderPage()) {
    LOG_ERR("SLP", "Overlay: failed to rebuild page for grayscale LSB pass");
    renderer.setRenderMode(GfxRenderer::BW);
    renderer.restoreBwBuffer();
    return;
  }
  renderer.copyGrayscaleLsbBuffers();

  renderer.setRenderMode(GfxRenderer::GRAYSCALE_MSB);
  if (!renderSavedReaderPage()) {
    LOG_ERR("SLP", "Overlay: failed to rebuild page for grayscale MSB pass");
    renderer.setRenderMode(GfxRenderer::BW);
    renderer.restoreBwBuffer();
    return;
  }
  renderer.copyGrayscaleMsbBuffers();

  renderer.displayGrayBuffer(TURN_OFF_SCREEN_AFTER_SLEEP_REFRESH);
  renderer.setRenderMode(GfxRenderer::BW);
  renderer.restoreBwBuffer();
}
