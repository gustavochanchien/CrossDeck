#include "SleepActivity.h"

#include <BitmapHelpers.h>
#include <BmpToBmpConverter.h>
#include <BoardConfig.h>
#include <Epub.h>
#include <Epub/converters/PngToFramebufferConverter.h>
#include <FontCacheManager.h>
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
#include <Txt.h>
#include <Xtc.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <string>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "RecentBooksStore.h"
#include "activities/RenderLock.h"
#include "activities/reader/ReaderUtils.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "images/Logo120.h"
#include "images/MoonIcon.h"
#include "util/AnkiStore.h"
#include "util/BookProgress.h"
#include "util/DailySnippetStore.h"
#include "util/ReadingStats.h"
#include "util/SleepImageInstaller.h"
#include "util/WeatherStore.h"

namespace {
// The clean pass every sleep screen paints with. Default HALF: the stock
// single pass, not the multi-flash GC waveform (#2471's blinking complaint).
// On X4-class panels HALF is the "warmed" OTP pass that can stop a shade below
// white, leaving faint residue of the previous screen (its battery indicator,
// the last page), so Settings > Display > Sleep Screen Refresh > Complete opts
// into FULL, the panel's own complete waveform. Metalio: B/W sleep images
// always use the full 0xF7 waveform instead of HALF (two 0xFC partials),
// matching the clean pass before absolute gray below.
HalDisplay::RefreshMode sleepCleanMode() {
#if FREEINK_DEVICE_METALIO_EINK4
  return HalDisplay::FULL_REFRESH;
#else
  // The X3 HAL already turns HALF into a resynced full-bank clean, so the
  // setting is hidden (and ignored) there; see sleepScreenRefreshSupported().
  return CrossPointSettings::sleepScreenRefreshSupported() &&
                 SETTINGS.sleepScreenRefresh == CrossPointSettings::SLEEP_REFRESH_COMPLETE
             ? HalDisplay::FULL_REFRESH
             : HalDisplay::HALF_REFRESH;
#endif
}

// The absolute gray paint has no base pass. On Metalio the prior screen shows
// through it after the panel sits unpowered, so clean with 0xF7 first; a
// Complete sleep refresh asks for the same clean on other panels.
void cleanBeforeAbsoluteGray(GfxRenderer& renderer) {
  if (sleepCleanMode() == HalDisplay::FULL_REFRESH) renderer.displayBuffer(HalDisplay::FULL_REFRESH);
}

HalDisplay::GrayscaleMode sleepGrayscaleMode(const GfxRenderer& renderer) {
  return renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Direct).supported()
             ? HalDisplay::GrayscaleMode::Direct
             : HalDisplay::GrayscaleMode::Absolute;
}

// SSD absolute images use the new thresholds; other panels retain legacy tuning.
bool useOriginalCoverThresholds(const GfxRenderer& renderer) {
  return renderer.grayscaleCapabilities(sleepGrayscaleMode(renderer)).supported() &&
         display.getController() == HalDisplay::Controller::SSD1677 &&
         SETTINGS.sleepScreenCoverFilter == CrossPointSettings::SLEEP_SCREEN_COVER_FILTER::NO_FILTER;
}

// Kept separate from normal custom sleep sources so alpha-overlay art does not mix with full-screen wallpapers.
constexpr char TRANSPARENT_SLEEP_ROOT_BMP[] = "/sleep-overlay.bmp";
constexpr char TRANSPARENT_SLEEP_ROOT_PNG[] = "/sleep-overlay.png";
constexpr char TRANSPARENT_SLEEP_DIR[] = "/.sleep-overlay";
constexpr char TRANSPARENT_SLEEP_LEGACY_DIR[] = "/sleep-overlay";
constexpr size_t MAX_SLEEP_FILE_NAME_LEN = 256;
constexpr uint8_t MIN_VISIBLE_ALPHA = 8;

struct BitmapPlacement {
  int x = 0;
  int y = 0;
  float cropX = 0.0f;
  float cropY = 0.0f;
};

struct OverlayBmpInfo {
  int width = 0;
  int height = 0;
  bool topDown = false;
  uint32_t dataOffset = 0;
  uint32_t rowBytes = 0;
};

uint16_t readLE16(HalFile& file) {
  const int c0 = file.read();
  const int c1 = file.read();
  const auto b0 = static_cast<uint8_t>(c0 < 0 ? 0 : c0);
  const auto b1 = static_cast<uint8_t>(c1 < 0 ? 0 : c1);
  return static_cast<uint16_t>(b0) | (static_cast<uint16_t>(b1) << 8);
}

uint32_t readLE32(HalFile& file) {
  const int c0 = file.read();
  const int c1 = file.read();
  const int c2 = file.read();
  const int c3 = file.read();
  const auto b0 = static_cast<uint8_t>(c0 < 0 ? 0 : c0);
  const auto b1 = static_cast<uint8_t>(c1 < 0 ? 0 : c1);
  const auto b2 = static_cast<uint8_t>(c2 < 0 ? 0 : c2);
  const auto b3 = static_cast<uint8_t>(c3 < 0 ? 0 : c3);
  return static_cast<uint32_t>(b0) | (static_cast<uint32_t>(b1) << 8) | (static_cast<uint32_t>(b2) << 16) |
         (static_cast<uint32_t>(b3) << 24);
}

uint32_t readBE32(HalFile& file) {
  const int c0 = file.read();
  const int c1 = file.read();
  const int c2 = file.read();
  const int c3 = file.read();
  if (c0 < 0 || c1 < 0 || c2 < 0 || c3 < 0) return 0;
  return (static_cast<uint32_t>(c0) << 24) | (static_cast<uint32_t>(c1) << 16) | (static_cast<uint32_t>(c2) << 8) |
         static_cast<uint32_t>(c3);
}

bool isValidPngHeader(HalFile& file) {
  static constexpr uint8_t PNG_SIGNATURE[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  static constexpr uint32_t MAX_SOURCE_PIXELS = 2048u * 1536u;
  uint8_t signature[8];
  if (!file.seek(0) || file.read(signature, sizeof(signature)) != static_cast<int>(sizeof(signature)) ||
      !std::equal(std::begin(signature), std::end(signature), std::begin(PNG_SIGNATURE))) {
    return false;
  }

  const uint32_t ihdrLength = readBE32(file);
  char chunkType[4];
  if (file.read(reinterpret_cast<uint8_t*>(chunkType), sizeof(chunkType)) != static_cast<int>(sizeof(chunkType)) ||
      ihdrLength != 13 || !std::equal(std::begin(chunkType), std::end(chunkType), "IHDR")) {
    return false;
  }

  const uint32_t width = readBE32(file);
  const uint32_t height = readBE32(file);
  const int bitDepth = file.read();
  const int colorType = file.read();
  const int compression = file.read();
  const int filter = file.read();
  const int interlace = file.read();

  const bool supportedBitDepth =
      bitDepth == 8 || ((colorType == PNG_PIXEL_GRAYSCALE || colorType == PNG_PIXEL_INDEXED) &&
                        (bitDepth == 1 || bitDepth == 2 || bitDepth == 4));
  const bool supportedColorType = colorType == PNG_PIXEL_GRAYSCALE || colorType == PNG_PIXEL_TRUECOLOR ||
                                  colorType == PNG_PIXEL_INDEXED || colorType == PNG_PIXEL_GRAY_ALPHA ||
                                  colorType == PNG_PIXEL_TRUECOLOR_ALPHA;
  return width > 0 && height > 0 && width <= 2048 && height <= 3072 && width * height <= MAX_SOURCE_PIXELS &&
         supportedBitDepth && supportedColorType && compression == 0 && filter == 0 && interlace == 0;
}

BitmapPlacement calculateBitmapPlacement(const int bitmapWidth, const int bitmapHeight, const GfxRenderer& renderer) {
  BitmapPlacement placement;
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();

  if (bitmapWidth > pageWidth || bitmapHeight > pageHeight) {
    float ratio = static_cast<float>(bitmapWidth) / static_cast<float>(bitmapHeight);
    const float screenRatio = static_cast<float>(pageWidth) / static_cast<float>(pageHeight);

    if (ratio > screenRatio) {
      if (SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::CROP) {
        placement.cropX = 1.0f - (screenRatio / ratio);
        ratio = (1.0f - placement.cropX) * static_cast<float>(bitmapWidth) / static_cast<float>(bitmapHeight);
      }
      placement.x = 0;
      placement.y = std::round((static_cast<float>(pageHeight) - static_cast<float>(pageWidth) / ratio) / 2);
    } else {
      if (SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::CROP) {
        placement.cropY = 1.0f - (ratio / screenRatio);
        ratio = static_cast<float>(bitmapWidth) / ((1.0f - placement.cropY) * static_cast<float>(bitmapHeight));
      }
      placement.x = std::round((static_cast<float>(pageWidth) - static_cast<float>(pageHeight) * ratio) / 2);
      placement.y = 0;
    }
  } else {
    placement.x = (pageWidth - bitmapWidth) / 2;
    placement.y = (pageHeight - bitmapHeight) / 2;
  }

  return placement;
}

bool parseOverlayBmpHeader(HalFile& file, OverlayBmpInfo& info, const bool logErrors) {
  if (!file) return false;
  if (!file.seek(0)) return false;

  if (readLE16(file) != 0x4D42) {
    if (logErrors) LOG_ERR("SLP", "Transparent overlay is not a BMP");
    return false;
  }

  file.seekCur(8);
  info.dataOffset = readLE32(file);

  const uint32_t dibSize = readLE32(file);
  if (dibSize < 40) {
    if (logErrors) LOG_ERR("SLP", "Unsupported BMP DIB header: %u", static_cast<unsigned>(dibSize));
    return false;
  }

  info.width = static_cast<int32_t>(readLE32(file));
  const auto rawHeight = static_cast<int32_t>(readLE32(file));
  if (rawHeight == std::numeric_limits<int32_t>::min()) {
    if (logErrors) LOG_ERR("SLP", "Bad transparent overlay dimensions: %dx%d", info.width, rawHeight);
    return false;
  }
  info.topDown = rawHeight < 0;
  info.height = info.topDown ? -rawHeight : rawHeight;

  const uint16_t planes = readLE16(file);
  const uint16_t bpp = readLE16(file);
  const uint32_t compression = readLE32(file);

  // Match Bitmap::parseHeaders(): accept BI_RGB (0) and 32bpp BI_BITFIELDS (3), but keep the same
  // byte-layout assumption as custom sleep BMPs. The renderer below treats pixels as BGRA and does not parse masks.
  if (planes != 1 || bpp != 32 || !(compression == 0 || compression == 3)) {
    if (logErrors) {
      LOG_ERR("SLP", "Transparent overlay must be 32-bit BGRA BMP (planes=%u bpp=%u comp=%u)", planes, bpp,
              static_cast<unsigned>(compression));
    }
    return false;
  }

  constexpr int MAX_IMAGE_WIDTH = 2048;
  constexpr int MAX_IMAGE_HEIGHT = 3072;
  if (info.width <= 0 || info.height <= 0 || info.width > MAX_IMAGE_WIDTH || info.height > MAX_IMAGE_HEIGHT) {
    if (logErrors) LOG_ERR("SLP", "Bad transparent overlay dimensions: %dx%d", info.width, info.height);
    return false;
  }

  info.rowBytes = static_cast<uint32_t>(info.width) * 4u;
  if (!file.seek(info.dataOffset)) {
    if (logErrors) LOG_ERR("SLP", "Failed to seek transparent overlay pixel data");
    return false;
  }

  return true;
}

uint8_t bayerThreshold4x4(const int x, const int y) {
  static constexpr uint8_t BAYER_4X4[16] = {0, 128, 32, 160, 192, 64, 224, 96, 48, 176, 16, 144, 240, 112, 208, 80};
  return BAYER_4X4[((y & 0x03) << 2) | (x & 0x03)];
}

enum class TransparentOverlayPass : uint8_t { BW, GrayscaleLsb, GrayscaleMsb };

uint8_t quantizeOverlayLum(const uint8_t lum) {
  // Match Bitmap's native-palette path: 0, 85, 170, 255 map directly to levels 0..3.
  return lum >> 6;
}

bool renderTransparentOverlayPass(HalFile& file, const OverlayBmpInfo& info, const BitmapPlacement& placement,
                                  const GfxRenderer& renderer, uint8_t* row, const TransparentOverlayPass pass) {
  if (!file.seek(info.dataOffset)) {
    LOG_ERR("SLP", "Failed to seek transparent overlay pixel data");
    return false;
  }

  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();
  const int cropPixX = std::floor(info.width * placement.cropX / 2.0f);
  const int cropPixY = std::floor(info.height * placement.cropY / 2.0f);
  const float croppedWidth = (1.0f - placement.cropX) * static_cast<float>(info.width);
  const float croppedHeight = (1.0f - placement.cropY) * static_cast<float>(info.height);

  float scale = 1.0f;
  if (croppedWidth > 0.0f && croppedHeight > 0.0f) {
    const float widthScale = static_cast<float>(pageWidth) / croppedWidth;
    const float heightScale = static_cast<float>(pageHeight) / croppedHeight;
    scale = std::min(widthScale, heightScale);
    if (scale > 1.0f) scale = 1.0f;
  }
  const bool isScaled = scale < 1.0f;

  for (int bmpY = 0; bmpY < info.height; bmpY++) {
    if (file.read(row, info.rowBytes) != static_cast<int>(info.rowBytes)) {
      LOG_ERR("SLP", "Short read in transparent overlay row %d", bmpY);
      return false;
    }

    int screenY = -cropPixY + (info.topDown ? bmpY : info.height - 1 - bmpY);
    if (isScaled) screenY = std::floor(screenY * scale);
    screenY += placement.y;

    if (screenY >= pageHeight) {
      if (info.topDown) break;
      continue;
    }
    if (screenY < 0) {
      if (!info.topDown) break;
      continue;
    }

    for (int bmpX = cropPixX; bmpX < info.width - cropPixX; bmpX++) {
      int screenX = bmpX - cropPixX;
      if (isScaled) screenX = std::floor(screenX * scale);
      screenX += placement.x;

      if (screenX >= renderer.getScreenWidth()) break;
      if (screenX < 0) continue;

      const uint8_t* pixel = row + (static_cast<size_t>(bmpX) * 4u);
      const uint8_t alpha = pixel[3];
      if (alpha < MIN_VISIBLE_ALPHA || alpha <= bayerThreshold4x4(screenX, screenY)) continue;

      const uint8_t lum = (77u * pixel[2] + 150u * pixel[1] + 29u * pixel[0]) >> 8;
      const uint8_t level = quantizeOverlayLum(lum);

      switch (pass) {
        case TransparentOverlayPass::BW:
          // Same first pass as custom bitmap sleep: all non-white levels are painted black.
          // Transparent overlay's only difference is that opaque white explicitly erases underlying text.
          renderer.drawPixel(screenX, screenY, level < 3);
          break;
        case TransparentOverlayPass::GrayscaleLsb:
        case TransparentOverlayPass::GrayscaleMsb: {
          const auto planePixel =
              grayPlanePixel(level, pass == TransparentOverlayPass::GrayscaleMsb, renderer.grayPlanesAreAbsolute());
          if (planePixel.write) renderer.drawPixel(screenX, screenY, planePixel.black);
          break;
        }
      }
    }
  }

  return true;
}

// Starts a gray plane under an overlay. Absolute planes keep the B/W base; other gray planes carry only
// the overlay's gray. Cover + Transparent redraws a gray cover (set only for absolute planes) to keep its gray levels.
// Overlay gray leaves a mask plane in the framebuffer, so a later B/W update of
// the retained sleep frame (the Picco USB charge strip) needs the B/W frame back.
// Absolute planes must keep the gray baseline: restoring the B/W frame there
// makes the next fast refresh drop the grays (Picco SSD1677).
class BwFrameKeeper {
 public:
  BwFrameKeeper(GfxRenderer& renderer, const bool keep)
      : renderer(renderer), keep(keep), stored(!keep || renderer.storeBwBuffer()) {}
  ~BwFrameKeeper() {
    if (keep && stored) renderer.restoreBwBuffer();
  }
  // False when the B/W frame could not be kept; callers must skip the gray passes.
  bool ready() const { return stored; }
  BwFrameKeeper(const BwFrameKeeper&) = delete;
  BwFrameKeeper& operator=(const BwFrameKeeper&) = delete;

 private:
  GfxRenderer& renderer;
  const bool keep;
  const bool stored;
};

bool beginOverlayGrayPlane(GfxRenderer& renderer, const Bitmap* grayCover, const GfxRenderer::RenderMode plane,
                           const bool absolute) {
  if (grayCover) {
    if (grayCover->rewindToData() != BmpReaderError::Ok) return false;
    renderer.clearScreen();
  } else if (!absolute) {
    renderer.clearScreen(0x00);
  }
  renderer.setRenderMode(plane);
  if (!grayCover) return true;
  const auto placement = calculateBitmapPlacement(grayCover->getWidth(), grayCover->getHeight(), renderer);
  return renderer.drawBitmap(*grayCover, placement.x, placement.y, renderer.getScreenWidth(),
                             renderer.getScreenHeight(), placement.cropX, placement.cropY);
}

enum class AlphaOverlayResult : uint8_t { Rendered, NotAlphaOverlay, Error };
enum class AlphaScanResult : uint8_t { Useful, NotUseful, Error };

AlphaScanResult scanForUsefulAlpha(HalFile& file, const OverlayBmpInfo& info, uint8_t* row) {
  if (!file.seek(info.dataOffset)) {
    LOG_ERR("SLP", "Failed to seek transparent overlay pixel data");
    return AlphaScanResult::Error;
  }

  bool hasVisiblePixel = false;
  bool hasNonOpaquePixel = false;
  for (int bmpY = 0; bmpY < info.height; bmpY++) {
    if (file.read(row, info.rowBytes) != static_cast<int>(info.rowBytes)) {
      LOG_ERR("SLP", "Short read while checking transparent overlay row %d", bmpY);
      return AlphaScanResult::Error;
    }

    for (int bmpX = 0; bmpX < info.width; bmpX++) {
      const uint8_t alpha = row[static_cast<size_t>(bmpX) * 4u + 3u];
      hasVisiblePixel |= alpha >= MIN_VISIBLE_ALPHA;
      hasNonOpaquePixel |= alpha < 255;
      if (hasVisiblePixel && hasNonOpaquePixel) return AlphaScanResult::Useful;
    }
  }

  return AlphaScanResult::NotUseful;
}

AlphaOverlayResult tryRenderTransparentOverlayBmp(HalFile& file, GfxRenderer& renderer, const char* pathForLog,
                                                  const Bitmap* grayCover) {
  OverlayBmpInfo info;
  if (!parseOverlayBmpHeader(file, info, false)) return AlphaOverlayResult::NotAlphaOverlay;

  const auto placement = calculateBitmapPlacement(info.width, info.height, renderer);
  auto row = makeUniqueNoThrow<uint8_t[]>(info.rowBytes);
  if (!row) {
    LOG_ERR("SLP", "OOM: transparent overlay row (%u bytes)", static_cast<unsigned>(info.rowBytes));
    return AlphaOverlayResult::Error;
  }

  const auto alphaScanResult = scanForUsefulAlpha(file, info, row.get());
  if (alphaScanResult == AlphaScanResult::Error) return AlphaOverlayResult::Error;
  if (alphaScanResult == AlphaScanResult::NotUseful) return AlphaOverlayResult::NotAlphaOverlay;

  LOG_DBG("SLP", "Rendering transparent overlay: %s (%dx%d)", pathForLog, info.width, info.height);

  if (!renderTransparentOverlayPass(file, info, placement, renderer, row.get(), TransparentOverlayPass::BW))
    return AlphaOverlayResult::Error;
  const bool absolute = renderer.grayscaleCapabilities(sleepGrayscaleMode(renderer)).supported();
  const BwFrameKeeper bwFrame(renderer, !absolute);
  if (!bwFrame.ready()) {
    renderer.displayBuffer(sleepCleanMode());
    return AlphaOverlayResult::Rendered;
  }
  if (absolute) {
    cleanBeforeAbsoluteGray(renderer);
    if (!renderer.displayGrayscaleBase(sleepGrayscaleMode(renderer))) return AlphaOverlayResult::Error;
  } else {
    renderer.displayGrayscaleBase(HalDisplay::HALF_REFRESH);
  }

  // Absolute planes retain B/W background bits; each visible overlay pixel is rewritten in both passes.
  if (!beginOverlayGrayPlane(renderer, grayCover, GfxRenderer::GRAYSCALE_LSB, absolute) ||
      !renderTransparentOverlayPass(file, info, placement, renderer, row.get(), TransparentOverlayPass::GrayscaleLsb)) {
    renderer.setRenderMode(GfxRenderer::BW);
    // Keep the current display instead of trying another overlay with a
    // framebuffer that now contains an incomplete gray plane.
    return AlphaOverlayResult::Rendered;
  }
  renderer.copyGrayscaleLsbBuffers();

  if (!beginOverlayGrayPlane(renderer, grayCover, GfxRenderer::GRAYSCALE_MSB, absolute) ||
      !renderTransparentOverlayPass(file, info, placement, renderer, row.get(), TransparentOverlayPass::GrayscaleMsb)) {
    renderer.setRenderMode(GfxRenderer::BW);
    return AlphaOverlayResult::Rendered;
  }
  renderer.copyGrayscaleMsbBuffers();

  renderer.displayGrayBuffer();
  renderer.setRenderMode(GfxRenderer::BW);
  return AlphaOverlayResult::Rendered;
}

enum class SleepRecentKind : uint8_t { Standard, Overlay };

void getLCGState(const SleepRecentKind kind, uint32_t& seed, uint32_t& state, uint16_t& indexesLeft,
                 uint16_t& indexesTotal) {
  switch (kind) {
    case SleepRecentKind::Overlay:
      APP_STATE.getSleepOverlayLCG(seed, state, indexesLeft, indexesTotal);
      break;
    case SleepRecentKind::Standard:
      APP_STATE.getSleepLCG(seed, state, indexesLeft, indexesTotal);
      break;
  }
}

void setLCGState(const SleepRecentKind kind, uint32_t seed, uint32_t state, uint16_t indexesLeft,
                 uint16_t indexesTotal) {
  switch (kind) {
    case SleepRecentKind::Overlay:
      APP_STATE.setSleepOverlayLCG(seed, state, indexesLeft, indexesTotal);
      break;
    case SleepRecentKind::Standard:
      APP_STATE.setSleepLCG(seed, state, indexesLeft, indexesTotal);
      break;
  }
}

HalFile findNextSleepCandidate(HalFile& dir, const SleepRecentKind recentKind, char* name) {
  for (auto dirFile = dir.openNextFile(); dirFile; dirFile = dir.openNextFile()) {
    if (dirFile.isDirectory()) continue;

    dirFile.getName(name, MAX_SLEEP_FILE_NAME_LEN);
    if (name[0] == '\0' || name[0] == '.') continue;

    const bool isBmp = FsHelpers::hasBmpExtension(name);
    const bool isPng = recentKind == SleepRecentKind::Overlay && FsHelpers::hasPngExtension(std::string_view{name});
    if (!isBmp && !isPng) {
      LOG_DBG("SLP", "Skipping unsupported sleep image: %s", name);
      continue;
    }

    return dirFile;
  }
  return {};
}

bool isValidSleepCandidate(HalFile& file, const char* name) {
  if (FsHelpers::hasPngExtension(std::string_view{name})) return isValidPngHeader(file);
  Bitmap bitmap(file);
  return bitmap.parseHeaders() == BmpReaderError::Ok;
}

HalFile openSleepCandidate(const char* dirPath, uint16_t localIndex, SleepRecentKind recentKind, char* name) {
  auto dir = Storage.open(dirPath);
  if (!dir || !dir.isDirectory()) return {};
  for (uint16_t index = 0; index < localIndex; ++index) {
    if (!findNextSleepCandidate(dir, recentKind, name)) return {};
  }
  return findNextSleepCandidate(dir, recentKind, name);
}

bool selectRandomSleepFile(const char* firstDirPath, const char* secondDirPath, const SleepRecentKind recentKind,
                           std::string& selectedPath) {
  selectedPath.clear();
  auto name = makeUniqueNoThrow<char[]>(MAX_SLEEP_FILE_NAME_LEN);
  if (!name) {
    LOG_ERR("SLP", "OOM: sleep filename buffer");
    return false;
  }

  constexpr size_t DIRECTORY_COUNT = 2;
  const char* dirPaths[DIRECTORY_COUNT] = {firstDirPath, secondDirPath};
  uint16_t directoryCounts[DIRECTORY_COUNT] = {};
  uint16_t fileCount = 0;
  for (size_t i = 0; i < DIRECTORY_COUNT; i++) {
    auto dir = Storage.open(dirPaths[i]);
    if (!dir || !dir.isDirectory()) continue;

    const auto remainingCapacity = static_cast<uint16_t>(UINT16_MAX - fileCount);
    while (directoryCounts[i] < remainingCapacity && findNextSleepCandidate(dir, recentKind, name.get())) {
      directoryCounts[i]++;
    }
    fileCount = static_cast<uint16_t>(fileCount + directoryCounts[i]);
  }

  if (fileCount == 0) return false;

  // Hull-Dobell theorem conditions for full period over mod 2^k: odd increment c and multiplier a = 5
  // (a - 1 divisible by 4) give period m for any seed; m = 1 is trivial.
  // https://en.wikipedia.org/wiki/Linear_congruential_generator#Period_length
  // Cycle-walking skips states >= fileCount, visiting every image once per cycle and finding a valid index
  // within at most lcgM steps.
  uint16_t lcgIndexesLeft, lcgIndexesTotal;
  uint32_t lcgSeed, lcgState;
  uint32_t lcgM = 1;

  getLCGState(recentKind, lcgSeed, lcgState, lcgIndexesLeft, lcgIndexesTotal);

  while (lcgM < fileCount) {
    lcgM <<= 1;
  }

  const uint32_t lastShownIndex = lcgIndexesTotal == fileCount ? lcgState : lcgM;
  uint32_t lcgC = (lcgSeed * 2u + 1u) % lcgM;
  const auto advanceIndex = [&]() {
    do {
      lcgState = (5u * lcgState + lcgC) % lcgM;
    } while (lcgState >= fileCount);
  };

  if (lcgIndexesLeft == 0 || lcgIndexesTotal != fileCount || lcgIndexesLeft > fileCount || lcgState >= lcgM) {
    uint16_t previousIndexes[CrossPointState::SLEEP_AVOID_REPEAT_LOOKBACK];
    uint8_t previousCount = 0;
    const uint8_t window =
        static_cast<uint8_t>(std::min<uint16_t>(fileCount / 2, CrossPointState::SLEEP_AVOID_REPEAT_LOOKBACK));
    if (lcgIndexesLeft == 0 && lcgIndexesTotal == fileCount && lcgState < fileCount) {
      // Invert the completed cycle (5 * 0xCCCCCCCD = 1 mod 2^32) to obtain recently visited indexes.
      static constexpr uint32_t LCG_MULTIPLIER_INVERSE = 0xCCCCCCCDu;
      uint32_t previousState = lcgState;
      for (uint32_t step = 0; step < lcgM && previousCount < window; ++step) {
        if (previousState < fileCount) previousIndexes[previousCount++] = static_cast<uint16_t>(previousState);
        previousState = (LCG_MULTIPLIER_INVERSE * (previousState - lcgC)) & (lcgM - 1u);
      }
    }

    lcgIndexesLeft = lcgIndexesTotal = fileCount;
    const auto isPreviousIndex = [&](uint32_t index) {
      return std::find(previousIndexes, previousIndexes + previousCount, index) != previousIndexes + previousCount;
    };

    // Find a new seed that
    // 1. doesn't immediately repeat an image
    // 2. has the fewest overlaps with previousIndexes in the remaining first "window" generations
    // 3. ideally isn't the same seed as the previous one
    uint8_t bestOverlapCount = window + 1;
    const uint32_t prevLcgSeed = lcgSeed;
    static constexpr uint8_t MAX_SEED_ATTEMPTS = 16;
    for (uint8_t attempt = 0; attempt < MAX_SEED_ATTEMPTS; ++attempt) {
      const uint32_t candidateSeed = static_cast<uint32_t>(random(lcgM));
      const uint32_t candidateC = (candidateSeed * 2u + 1u) % lcgM;
      uint32_t candidateState = candidateSeed;
      for (uint32_t step = 0; step < lcgM; ++step) {
        candidateState = (5u * candidateState + candidateC) % lcgM;
        if (candidateState < fileCount && !isPreviousIndex(candidateState)) break;
      }

      const uint32_t firstState = candidateState;
      uint8_t overlapCount = 0;

      if (previousCount > 0 && candidateSeed == prevLcgSeed) {
        // assume some overlaps for the previous seed to penalize it for selection.
        overlapCount = window > 1 ? window / 2 : 1;
      } else {
        uint8_t generatedCount = 1;
        for (uint32_t step = 0; step < lcgM && generatedCount < window && previousCount > 0; ++step) {
          candidateState = (5u * candidateState + candidateC) % lcgM;
          if (candidateState >= fileCount) continue;
          ++generatedCount;
          if (isPreviousIndex(candidateState)) ++overlapCount;
        }
      }

      if (overlapCount < bestOverlapCount) {
        bestOverlapCount = overlapCount;
        lcgSeed = candidateSeed;
        lcgState = firstState;
      }
      if (overlapCount == 0) break;
    }
    lcgC = (lcgSeed * 2u + 1u) % lcgM;
  } else {
    advanceIndex();
  }

  bool wrapped = false;
  std::unique_ptr<uint8_t[]> validCandidates;
  const auto candidateBit = [](uint32_t index) { return 1u << (index % 8); };
  for (uint16_t attempted = 0; attempted < fileCount; ++attempted) {
    if (!validCandidates || (validCandidates[lcgState / 8] & candidateBit(lcgState))) {
      const size_t directoryIndex = lcgState < directoryCounts[0] ? 0 : 1;
      const uint16_t localIndex = directoryIndex == 0 ? lcgState : lcgState - directoryCounts[0];
      const char* dirPath = dirPaths[directoryIndex];
      auto file = openSleepCandidate(dirPath, localIndex, recentKind, name.get());
      if (!file) return !selectedPath.empty();

      if (validCandidates || isValidSleepCandidate(file, name.get())) {
        const bool deferredLast = !selectedPath.empty();
        selectedPath.reserve(strlen(dirPath) + 1 + strlen(name.get()));
        selectedPath = dirPath;
        selectedPath += '/';
        selectedPath += name.get();
        // Repeat the last image only if this search finds no other valid candidate.
        if (lcgState != lastShownIndex) {
          if (wrapped) {
            // Start the next cycle at this pick. Seeds m/2 apart use the same increment.
            if (lcgM > 2) lcgSeed = (lcgSeed + 1u + static_cast<uint32_t>(random(lcgM / 2u - 1u))) % lcgM;
          }
          if (wrapped || deferredLast) {
            // Start at this pick so a deferred image still gets a turn in the cycle.
            lcgIndexesLeft = fileCount;
          }
          setLCGState(recentKind, lcgSeed, lcgState, lcgIndexesLeft - 1, lcgIndexesTotal);
          APP_STATE.saveToFile();
          return true;
        }
      } else {
        // Validate in directory order once, then retry in shuffle order using one bit per candidate.
        file.close();
        const size_t bitmapBytes = (static_cast<size_t>(fileCount) + 7) / 8;
        validCandidates = makeUniqueNoThrow<uint8_t[]>(bitmapBytes);
        if (!validCandidates) {
          LOG_ERR("SLP", "OOM: sleep candidate map (%zu bytes)", bitmapBytes);
          return !selectedPath.empty();
        }
        uint32_t index = 0;
        for (size_t i = 0; i < DIRECTORY_COUNT; ++i) {
          if (directoryCounts[i] == 0) continue;
          auto dir = Storage.open(dirPaths[i]);
          if (!dir || !dir.isDirectory()) return !selectedPath.empty();
          for (uint16_t entry = 0; entry < directoryCounts[i]; ++entry, ++index) {
            auto candidate = findNextSleepCandidate(dir, recentKind, name.get());
            if (!candidate) return !selectedPath.empty();
            if (index != lcgState && isValidSleepCandidate(candidate, name.get())) {
              validCandidates[index / 8] |= candidateBit(index);
            }
          }
        }
      }
    }

    if (attempted + 1 == fileCount) break;
    if (--lcgIndexesLeft == 0) {
      lcgIndexesLeft = fileCount;
      wrapped = true;
    }
    advanceIndex();
  }

  return !selectedPath.empty();
}

bool drawSleepPopupPreservingFrame(GfxRenderer& renderer) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int frameThickness = metrics.popupFrameThickness;
  const int popupY = static_cast<int>(renderer.getScreenHeight() * metrics.popupTopOffsetRatio);
  const int popupHeight = renderer.getLineHeight(UI_12_FONT_ID) + metrics.popupMarginY * 2;
  const int bandTop = std::max(0, popupY - frameThickness);
  const int bandBottom = std::min(renderer.getScreenHeight(), popupY + popupHeight + frameThickness);
  const int bandHeight = bandBottom - bandTop;
  const size_t bandBytes = renderer.getRegionByteSize(0, bandTop, renderer.getScreenWidth(), bandHeight);

  auto savedBand = makeUniqueNoThrow<uint8_t[]>(bandBytes);
  if (!savedBand) {
    LOG_ERR("SLP", "OOM: sleep popup background (%u bytes)", static_cast<unsigned>(bandBytes));
    return false;
  }
  if (!renderer.copyRegionToBuffer(0, bandTop, renderer.getScreenWidth(), bandHeight, savedBand.get(), bandBytes)) {
    LOG_ERR("SLP", "Failed to save sleep popup background");
    return false;
  }

  GUI.drawPopup(renderer, tr(STR_ENTERING_SLEEP));
  if (!renderer.copyBufferToRegion(0, bandTop, renderer.getScreenWidth(), bandHeight, savedBand.get(), bandBytes)) {
    LOG_ERR("SLP", "Failed to restore sleep popup background");
    return false;
  }
  return true;
}

void releaseSdFontCachesForDecode(const GfxRenderer& renderer) {
  if (auto* fcm = renderer.getFontCacheManager()) {
    LOG_DBG("SLP", "Free heap before SD font cache release: %d bytes", ESP.getFreeHeap());
    fcm->releaseSdFontCaches();
    LOG_DBG("SLP", "Free heap before sleep image decode: %d bytes", ESP.getFreeHeap());
  }
}

}  // namespace

void SleepActivity::onEnter() {
  Activity::onEnter();
  RenderLock lock;

  const bool renderQuickResume =
      SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::QUICK_RESUME ||
      (fromTimeout &&
       SETTINGS.quickResumeSleepScreen == CrossPointSettings::QUICK_RESUME_SLEEP_SCREEN::QUICK_RESUME_AFTER_TIMEOUT);

  if (renderQuickResume) {
    // Quick Resume keeps the current frame as-is, so the driver's inversion
    // state stays too: a night-mode page sleeps in night polarity, and the
    // moon icon inverts with it at transfer like any other draw.
    return renderLastScreenSleepScreen();
  }

  const bool frameWasInverted = display.isInverted();

  // The remaining sleep screens draw fresh content in normal polarity. This
  // activity draws directly from onEnter (outside ActivityManager's
  // per-render polarity resolution), so clear any inversion left over from a
  // night-mode reader render.
  display.setInverted(false);

  const uint8_t sleepScreen = SETTINGS.sleepScreen;
  if (sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::TRANSPARENT_CUSTOM ||
      sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::COVER_TRANSPARENT) {
    // Transparent mode retains the current framebuffer. Materialize any
    // output-level inversion first so the retained content keeps its visible
    // polarity after the display driver returns to normal.
    if (frameWasInverted) renderer.invertScreen();
    if (APP_STATE.lastSleepFromReader) {
      ReaderUtils::applyOrientation(renderer, SETTINGS.orientation);
    }
    drawSleepPopupPreservingFrame(renderer);
    if (APP_STATE.lastSleepFromReader) {
      renderer.setOrientation(GfxRenderer::Orientation::Portrait);
    }
    releaseSdFontCachesForDecode(renderer);
    if (sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::COVER_TRANSPARENT) {
      return renderCoverSleepScreen();
    }
    return renderTransparentCustomSleepScreen();
  }

  // Show popup with reader orientation only when going to sleep from reader
  if (APP_STATE.lastSleepFromReader) {
    ReaderUtils::applyOrientation(renderer, SETTINGS.orientation);
    GUI.drawPopup(renderer, tr(STR_ENTERING_SLEEP));
    renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  } else {
    GUI.drawPopup(renderer, tr(STR_ENTERING_SLEEP));
  }

  switch (SETTINGS.sleepScreen) {
    case (CrossPointSettings::SLEEP_SCREEN_MODE::BLANK):
      return renderBlankSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::CUSTOM):
      return renderCustomSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::COVER):
      return renderCoverSleepScreen();
    case (CrossPointSettings::SLEEP_SCREEN_MODE::COVER_CUSTOM):
      if (APP_STATE.lastSleepFromReader) {
        return renderCoverSleepScreen();
      } else {
        return renderCustomSleepScreen();
      }
    case (CrossPointSettings::SLEEP_SCREEN_MODE::DASHBOARD_SLEEP):
      return renderDashboardSleepScreen();
    default:
      return renderDefaultSleepScreen();
  }
}

bool SleepActivity::renderCustomSleepBmp(const std::string& path) const {
  HalFile file;
  if (!Storage.openFileForRead("SLP", path, file)) return false;
  Bitmap source(file);
  if (source.parseHeaders() != BmpReaderError::Ok) return false;
  LOG_DBG("SLP", "Loading: %s", path.c_str());

  const bool thresholds = useOriginalCoverThresholds(renderer);
  const bool screenReady = source.getWidth() == renderer.getScreenWidth() &&
                           source.getHeight() == renderer.getScreenHeight() && source.hasNativePalette();
  if (screenReady) {
    renderBitmapSleepScreen(source);
    return true;
  }

  // Like book covers: scale and dither once into a cached screen-sized BMP, then draw it without dithering.
  const bool crop = SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::CROP;
  // Same-sized BMPs share a byte count, so the key includes mtime; |n avoids reusing old dithered caches.
  const std::string key = path + '|' + std::to_string(file.size()) + '|' + std::to_string(file.modificationTime()) +
                          '|' + std::to_string(renderer.getScreenWidth()) + 'x' +
                          std::to_string(renderer.getScreenHeight()) + (crop ? "|c" : "|f") + (thresholds ? "|t" : "") +
                          (source.hasNativePalette() ? "|n" : "");
  const std::string cachePath = "/.crosspoint/sleep_" + std::to_string(std::hash<std::string>{}(key)) + ".bmp";
  if (!Storage.exists(cachePath.c_str())) {
    const std::string tmpPath = cachePath + ".tmp";
    HalFile out;
    bool ok = Storage.openFileForWrite("SLP", tmpPath, out) &&
              BmpToBmpConverter::bmpFileToBmpStream(file, out, crop, thresholds);
    if (out.isOpen()) ok = out.close() && ok;
    ok = ok && Storage.replaceFile(tmpPath.c_str(), cachePath.c_str());
    if (!ok) {
      Storage.remove(tmpPath.c_str());
    } else {
      // Evict stale converted sleep images so source edits do not accumulate forever.
      constexpr size_t MAX_CACHED_SLEEP_IMAGES = 8;
      auto entries = Storage.listFiles("/.crosspoint", 64);
      std::vector<std::string> staleSleep;
      for (const auto& name : entries) {
        const std::string s(name.c_str());
        if (s.rfind("sleep_", 0) == 0 && s.size() > 10 && s.compare(s.size() - 4, 4, ".bmp") == 0) {
          const std::string full = "/.crosspoint/" + s;
          if (full != cachePath) staleSleep.push_back(full);
        }
      }
      if (staleSleep.size() >= MAX_CACHED_SLEEP_IMAGES) {
        for (const auto& oldPath : staleSleep) {
          Storage.remove(oldPath.c_str());
        }
      }
    }
  }
  HalFile cached;
  if (Storage.openFileForRead("SLP", cachePath, cached)) {
    Bitmap bitmap(cached);
    if (bitmap.parseHeaders() == BmpReaderError::Ok) {
      renderBitmapSleepScreen(bitmap);
      return true;
    }
    cached.close();
    Storage.remove(cachePath.c_str());
  }
  LOG_ERR("SLP", "Sleep image conversion failed; drawing %s directly", path.c_str());

  Bitmap bitmap(file, true, thresholds);
  if (bitmap.parseHeaders() != BmpReaderError::Ok) return false;
  renderBitmapSleepScreen(bitmap);
  return true;
}

void SleepActivity::renderCustomSleepScreen() const {
  // /sleep.bmp on the SD root takes priority over both custom sleep directories.
  // Installs publish it through replaceFile(); restore it if a swap was cut short.
  SleepImageInstaller::recoverInterruptedInstall();
  if (renderCustomSleepBmp(SleepImageInstaller::INSTALLED_IMAGE_PATH)) return;

  std::string selectedPath;
  selectRandomSleepFile("/.sleep", "/sleep", SleepRecentKind::Standard, selectedPath);
  if (!selectedPath.empty()) {
    delay(100);
    if (renderCustomSleepBmp(selectedPath)) return;
  }

  renderDefaultSleepScreen();
}

// Sleep screens paint with sleepCleanMode(): HALF by default, not the
// multi-flash GC waveform (0xF7) that FULL_REFRESH selects (#2471's blinking
// complaint), unless Complete is chosen or the board is Metalio.
void SleepActivity::renderDefaultSleepScreen() const {
  if (SETTINGS.sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::TRANSPARENT_CUSTOM &&
      SETTINGS.sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::COVER_TRANSPARENT) {
    renderBlankSleepScreen();
  }

  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();

  renderer.clearScreen();
  renderer.drawImage(Logo120, (pageWidth - 120) / 2, (pageHeight - 120) / 2, 120, 120);
  renderer.drawCenteredText(UI_10_FONT_ID, pageHeight / 2 + 70, tr(STR_CROSSPOINT), true, EpdFontFamily::BOLD);
  renderer.drawCenteredText(SMALL_FONT_ID, pageHeight / 2 + 95, tr(STR_SLEEPING));

  // Make sleep screen dark unless light is selected in settings
  if (SETTINGS.sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::LIGHT) {
    renderer.invertScreen();
  }

  renderer.displayBuffer(sleepCleanMode());
}

void SleepActivity::renderBitmapSleepScreen(const Bitmap& bitmap, const bool preserveBackground) const {
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();
  const auto placement = calculateBitmapPlacement(bitmap.getWidth(), bitmap.getHeight(), renderer);
  const int x = placement.x;
  const int y = placement.y;
  const float cropX = placement.cropX;
  const float cropY = placement.cropY;

  LOG_DBG("SLP", "bitmap %d x %d, screen %d x %d", bitmap.getWidth(), bitmap.getHeight(), pageWidth, pageHeight);
  LOG_DBG("SLP", "drawing to %d x %d", x, y);
  if (!preserveBackground) {
    // Keep the popup visible through cover generation, then clean to white to prevent ghosting.
    if (SETTINGS.sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::COVER_TRANSPARENT) {
      renderBlankSleepScreen();
    }
    renderer.clearScreen();
  }

  const bool hasGreyscale = (bitmap.hasGreyscale() || (preserveBackground && overlayGrayCover)) &&
                            (preserveBackground || SETTINGS.sleepScreenCoverFilter ==
                                                       CrossPointSettings::SLEEP_SCREEN_COVER_FILTER::NO_FILTER);

  if (!renderer.drawBitmap(bitmap, x, y, pageWidth, pageHeight, cropX, cropY, preserveBackground)) {
    renderer.displayBuffer(sleepCleanMode());
    return;
  }

  if (!preserveBackground &&
      SETTINGS.sleepScreenCoverFilter == CrossPointSettings::SLEEP_SCREEN_COVER_FILTER::INVERTED_BLACK_AND_WHITE) {
    renderer.invertScreen();
  }

  // Cover + Transparent: the B/W cover is the overlay's background; the overlay renderers redraw its gray planes.
  if (overlayCover == &bitmap) {
    if (hasGreyscale && renderer.grayscaleCapabilities(sleepGrayscaleMode(renderer)).supported()) {
      overlayGrayCover = &bitmap;
    }
    renderTransparentCustomSleepScreen();
    overlayGrayCover = nullptr;
    return;
  }

  const bool absolute = hasGreyscale && renderer.grayscaleCapabilities(sleepGrayscaleMode(renderer)).supported();
  const BwFrameKeeper bwFrame(renderer, hasGreyscale && !absolute);
  if (!bwFrame.ready()) {
    renderer.displayBuffer(sleepCleanMode());
    return;
  }
  if (absolute) {
    // Full-screen modes already cleaned to white above; Cover + Transparent
    // skips that clean, so its plain-cover fallback cleans here.
    if (preserveBackground || SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::COVER_TRANSPARENT) {
      cleanBeforeAbsoluteGray(renderer);
    }
    if (!renderer.displayGrayscaleBase(sleepGrayscaleMode(renderer))) return;
  } else if (hasGreyscale) {
    // OEM grayscale pipeline base. Must stay HALF: the gray nudge LUT is
    // calibrated against the pixel state the single-pass HALF waveform leaves
    // behind. A FULL (GC) base parks pixels in a different charge state and
    // the differential nudge then lands unevenly (blotchy noise in gray areas).
    renderer.displayGrayscaleBase(HalDisplay::HALF_REFRESH);
  } else {
    renderer.displayBuffer(sleepCleanMode());
  }

  if (hasGreyscale) {
    bool ready = true;
    for (const auto plane : {GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
      if (bitmap.rewindToData() != BmpReaderError::Ok) {
        ready = false;
        break;
      }
      if (preserveBackground) {
        if (!beginOverlayGrayPlane(renderer, overlayGrayCover, plane, absolute)) {
          ready = false;
          break;
        }
      } else {
        renderer.clearScreen(absolute ? 0xFF : 0x00);
        renderer.setRenderMode(plane);
      }
      if (!renderer.drawBitmap(bitmap, x, y, pageWidth, pageHeight, cropX, cropY, preserveBackground)) {
        ready = false;
        break;
      }
      if (plane == GfxRenderer::GRAYSCALE_LSB)
        renderer.copyGrayscaleLsbBuffers();
      else
        renderer.copyGrayscaleMsbBuffers();
    }
    if (ready)
      renderer.displayGrayBuffer();
    else
      LOG_ERR("SLP", "Incomplete grayscale image; keeping the current display");
    renderer.setRenderMode(GfxRenderer::BW);
  }
}

bool SleepActivity::renderSleepOverlayFile(HalFile& file, const char* pathForLog) const {
  const auto alphaResult = tryRenderTransparentOverlayBmp(file, renderer, pathForLog, overlayGrayCover);
  if (alphaResult == AlphaOverlayResult::Rendered) return true;
  if (alphaResult == AlphaOverlayResult::Error) return false;

  Bitmap bitmap(file);
  const auto parseResult = bitmap.parseHeaders();
  if (parseResult != BmpReaderError::Ok) {
    LOG_ERR("SLP", "Invalid sleep overlay BMP %s: %s", pathForLog, Bitmap::errorToString(parseResult));
    return false;
  }

  LOG_DBG("SLP", "Rendering regular BMP sleep overlay: %s (%dx%d)", pathForLog, bitmap.getWidth(), bitmap.getHeight());
  // drawBitmap leaves white pixels untouched; skipping the initial clear makes
  // them transparent while retaining the existing grayscale pipeline.
  renderBitmapSleepScreen(bitmap, true);
  return true;
}

bool SleepActivity::renderTransparentOverlayPng(const std::string& path) const {
  ImageDimensions dimensions;
  if (!PngToFramebufferConverter::getDimensionsStatic(path, dimensions)) return false;

  const auto placement = calculateBitmapPlacement(dimensions.width, dimensions.height, renderer);
  RenderConfig config;
  config.x = placement.x;
  config.y = placement.y;
  config.maxWidth = renderer.getScreenWidth();
  config.maxHeight = renderer.getScreenHeight();
  config.useDithering = false;
  config.sourceCropX = placement.cropX;
  config.sourceCropY = placement.cropY;
  config.useExactDimensions = placement.cropX > 0.0f || placement.cropY > 0.0f;
  config.preserveAlpha = true;

  PngToFramebufferConverter converter;
  LOG_DBG("SLP", "Rendering transparent PNG overlay: %s (%dx%d)", path.c_str(), dimensions.width, dimensions.height);

  if (!converter.decodeToFramebuffer(path, renderer, config)) return false;
  const bool absolute = renderer.grayscaleCapabilities(sleepGrayscaleMode(renderer)).supported();
  const BwFrameKeeper bwFrame(renderer, !absolute);
  if (!bwFrame.ready()) {
    renderer.displayBuffer(sleepCleanMode());
    return true;
  }
  if (absolute) {
    // The cover replaces the previous screen, so clean it like the BMP paths do.
    if (overlayCover) cleanBeforeAbsoluteGray(renderer);
    if (!renderer.displayGrayscaleBase(sleepGrayscaleMode(renderer))) return false;
  } else {
    renderer.displayGrayscaleBase(HalDisplay::HALF_REFRESH);
  }

  // Absolute planes retain B/W background bits; each visible overlay pixel is rewritten in both passes.
  if (!beginOverlayGrayPlane(renderer, overlayGrayCover, GfxRenderer::GRAYSCALE_LSB, absolute) ||
      !converter.decodeToFramebuffer(path, renderer, config)) {
    renderer.setRenderMode(GfxRenderer::BW);
    return true;
  }
  renderer.copyGrayscaleLsbBuffers();

  if (!beginOverlayGrayPlane(renderer, overlayGrayCover, GfxRenderer::GRAYSCALE_MSB, absolute) ||
      !converter.decodeToFramebuffer(path, renderer, config)) {
    renderer.setRenderMode(GfxRenderer::BW);
    return true;
  }
  renderer.copyGrayscaleMsbBuffers();

  renderer.displayGrayBuffer();
  renderer.setRenderMode(GfxRenderer::BW);
  return true;
}

bool SleepActivity::renderSleepOverlayPath(const std::string& path) const {
  if (FsHelpers::hasPngExtension(path)) {
    return Storage.exists(path.c_str()) && renderTransparentOverlayPng(path);
  }

  HalFile file;
  return Storage.openFileForRead("SLP", path, file) && renderSleepOverlayFile(file, path.c_str());
}

void SleepActivity::renderTransparentCustomSleepScreen() const {
  if (renderSleepOverlayPath(TRANSPARENT_SLEEP_ROOT_BMP)) return;
  if (renderSleepOverlayPath(TRANSPARENT_SLEEP_ROOT_PNG)) return;

  std::string selectedPath;
  selectRandomSleepFile(TRANSPARENT_SLEEP_DIR, TRANSPARENT_SLEEP_LEGACY_DIR, SleepRecentKind::Overlay, selectedPath);

  if (!selectedPath.empty() && renderSleepOverlayPath(selectedPath)) return;

  LOG_ERR("SLP", "No valid transparent sleep overlay found");
  if (overlayCover) {
    // Show the plain cover.
    const Bitmap& cover = *overlayCover;
    overlayCover = nullptr;
    if (cover.rewindToData() == BmpReaderError::Ok) return renderBitmapSleepScreen(cover);
  }
  renderDefaultSleepScreen();
}

void SleepActivity::renderCoverSleepScreen() const {
  void (SleepActivity::*renderNoCoverSleepScreen)() const;
  bool withOverlay = false;
  switch (SETTINGS.sleepScreen) {
    case (CrossPointSettings::SLEEP_SCREEN_MODE::COVER_CUSTOM):
      renderNoCoverSleepScreen = &SleepActivity::renderCustomSleepScreen;
      break;
    case (CrossPointSettings::SLEEP_SCREEN_MODE::COVER_TRANSPARENT):
      renderNoCoverSleepScreen = &SleepActivity::renderTransparentCustomSleepScreen;
      withOverlay = true;
      break;
    default:
      renderNoCoverSleepScreen = &SleepActivity::renderDefaultSleepScreen;
      break;
  }

  if (APP_STATE.openEpubPath.empty()) {
    return (this->*renderNoCoverSleepScreen)();
  }

  const bool originalThresholds = useOriginalCoverThresholds(renderer);
  std::string coverBmpPath;
  bool cropped = SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::CROP;

  // Check if the current book is XTC, TXT, or EPUB
  if (FsHelpers::hasXtcExtension(APP_STATE.openEpubPath)) {
    // Handle XTC file
    Xtc lastXtc(APP_STATE.openEpubPath, "/.crosspoint");
    if (!lastXtc.load()) {
      LOG_ERR("SLP", "Failed to load last XTC");
      return (this->*renderNoCoverSleepScreen)();
    }

    if (!lastXtc.generateCoverBmp()) {
      LOG_ERR("SLP", "Failed to generate XTC cover bmp");
      return (this->*renderNoCoverSleepScreen)();
    }

    coverBmpPath = lastXtc.getCoverBmpPath();
  } else if (FsHelpers::hasReflowableBookExtension(APP_STATE.openEpubPath)) {
    // Handle EPUB, TXT, or Markdown file
    Epub lastEpub(APP_STATE.openEpubPath, "/.crosspoint");
    // Skip loading css since we only need metadata here
    if (!lastEpub.load(true, true)) {
      LOG_ERR("SLP", "Failed to load last book");
      return (this->*renderNoCoverSleepScreen)();
    }

    if (!lastEpub.generateCoverBmp(cropped, originalThresholds)) {
      LOG_ERR("SLP", "Failed to generate cover bmp");
      return (this->*renderNoCoverSleepScreen)();
    }

    coverBmpPath = lastEpub.getCoverBmpPath(cropped, originalThresholds);
  } else {
    return (this->*renderNoCoverSleepScreen)();
  }

  HalFile file;
  if (Storage.openFileForRead("SLP", coverBmpPath, file)) {
    Bitmap bitmap(file);
    if (bitmap.parseHeaders() == BmpReaderError::Ok) {
      LOG_DBG("SLP", "Rendering sleep cover: %s", coverBmpPath.c_str());
      if (withOverlay) overlayCover = &bitmap;
      renderBitmapSleepScreen(bitmap);
      overlayCover = nullptr;
      return;
    }
  }

  return (this->*renderNoCoverSleepScreen)();
}

void SleepActivity::renderLastScreenSleepScreen() const {
  int top, right, bottom, left;
  renderer.getOrientedViewableTRBL(&top, &right, &bottom, &left);
  // Clear the rounded bottom corner too: how far its arc cuts in at the icon's bottom row.
  const int radius = BoardConfig::ACTIVE.bottomCornerRadius != 0 ? BoardConfig::ACTIVE.bottomCornerRadius
                                                                 : BoardConfig::ACTIVE.cornerRadius;
  const int d = std::max(0, radius - bottom);
  const int intrusion =
      radius > 0 ? static_cast<int>(std::ceil(radius - std::sqrt(static_cast<float>(radius * radius - d * d)))) : 0;
  renderer.drawImage(MoonIcon, std::max(left, intrusion), renderer.getScreenHeight() - bottom - MOONICON_HEIGHT,
                     MOONICON_WIDTH, MOONICON_HEIGHT);
  // Only the moon differs from the displayed frame, so a differential FAST
  // update adds it without the flashing clean pass (which sweeps the panel
  // through the inverse — a full white flash on a night-mode page).
  if (gpio.deviceIsX3()) {
    renderer.displayGrayscaleBase(HalDisplay::FAST_REFRESH);
  } else {
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  }
}

void SleepActivity::renderBlankSleepScreen() const {
  renderer.clearScreen();
  renderer.displayBuffer(sleepCleanMode());
}

namespace {
// One line of the daily reading goal, right-aligned between left and right,
// when a goal is set and the clock is known. The log is streamed on the heap.
void drawReadingGoalGlance(const GfxRenderer& renderer, const int left, const int right, const int y) {
  if (SETTINGS.readingGoal == 0) return;
  const auto summary = makeUniqueNoThrow<readingstats::Summary>();
  if (!summary || !readingstats::loadFromSd(*summary) || !summary->clockKnown) return;
  const unsigned today = summary->todaySeconds / 60;
  const unsigned goal = summary->goalMinutes;
  char glance[64];
  snprintf(glance, sizeof(glance), tr(STR_STATS_GLANCE_FORMAT), today, goal,
           static_cast<unsigned>(summary->currentStreak));
  int width = renderer.getTextWidth(SMALL_FONT_ID, glance);
  if (left + width > right) {
    snprintf(glance, sizeof(glance), tr(STR_STATS_GLANCE_SHORT_FORMAT), today, goal);
    width = renderer.getTextWidth(SMALL_FONT_ID, glance);
  }
  if (left + width <= right) renderer.drawText(SMALL_FONT_ID, right - width, y, glance, true);
}

void drawDashboardSleepScreen(GfxRenderer& renderer, const std::string& currentBookPath, const bool isMidnightRefresh) {
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  const bool fg = true;
  const Color bgCol = Color::White;
  const Color fgCol = Color::Black;

  renderer.clearScreen();
  const int mx = 16;
  const int contentW = std::max(160, screenW - mx * 2);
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

  // --- 1. Header Bar (Date, Battery) ---
  int curY = 18;
  char dateBuf[48] = {0};
  struct tm localTm = {};
  if (halClock.isAvailable() && halClock.localTime(localTm) && (localTm.tm_year + 1900) >= 2024 &&
      std::strftime(dateBuf, sizeof(dateBuf), "%B %d, %Y", &localTm) > 0) {
    // formatted
  } else {
    std::snprintf(dateBuf, sizeof(dateBuf), "Daily Dashboard");
  }
  renderer.drawText(UI_12_FONT_ID, mx, curY, dateBuf, fg, EpdFontFamily::BOLD);

  const uint16_t battPct = powerManager.getBatteryPercentage();
  char rightHdr[32] = {0};
  std::snprintf(rightHdr, sizeof(rightHdr), "Battery %u%%", static_cast<unsigned>(battPct));
  const int hdrRightW = renderer.getTextWidth(UI_10_FONT_ID, rightHdr);
  renderer.drawText(UI_10_FONT_ID, mx + contentW - hdrRightW, curY + 3, rightHdr, fg);

  curY += ui12H + 10;
  renderer.drawLine(mx, curY, mx + contentW, curY, fg);
  curY += 12;

  const bool weatherEnabled = SETTINGS.weatherEnabled != 0;

  // --- 2. Weather Card (opt-in via Settings -> Connectivity -> Weather) ---
  if (weatherEnabled) {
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
      weather::drawIcon(renderer, wx + 2, midY, iconS, w.code, false);

      const char unitCh = w.useCelsius ? 'C' : 'F';
      char tempMain[48];
      std::snprintf(tempMain, sizeof(tempMain), "%d°%c  %s", static_cast<int>(w.displayTemp), unitCh,
                    weather::codeLabel(w.code));
      renderer.drawText(UI_12_FONT_ID, wx + iconS + 16, midY + 2, tempMain, fg, EpdFontFamily::BOLD);

      char hiLoBuf[56];
      std::snprintf(hiLoBuf, sizeof(hiLoBuf), "High %d°%c  ·  Low %d°%c  ·  Rain %u%%", static_cast<int>(w.tempHi),
                    unitCh, static_cast<int>(w.tempLo), unitCh, static_cast<unsigned>(w.precipPct));
      renderer.drawText(UI_10_FONT_ID, wx + iconS + 16, midY + ui12H + 4, hiLoBuf, fg);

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
  }

  // --- 3. Currently Reading Card ---
  const int bookH =
      weatherEnabled ? std::clamp((screenH * 22) / 100, 152, 180) : std::clamp((screenH * 28) / 100, 134, 224);
  const Rect bookRect{mx, curY, contentW, bookH};
  renderer.fillRoundedRect(bookRect.x, bookRect.y, bookRect.width, bookRect.height, 12, bgCol);
  renderer.drawRoundedRect(bookRect.x, bookRect.y, bookRect.width, bookRect.height, 1, 12, fg);

  const RecentBook* activeBook = nullptr;
  std::string path = currentBookPath.empty() ? APP_STATE.openEpubPath : currentBookPath;
  for (const auto& b : RECENT_BOOKS.getBooks()) {
    if (!path.empty() && b.path == path) {
      activeBook = &b;
      break;
    }
  }
  if (!activeBook && !RECENT_BOOKS.getBooks().empty()) {
    activeBook = &RECENT_BOOKS.getBooks().front();
    path = activeBook->path;
  }

  const int bx = bookRect.x + 14;
  const int by = bookRect.y + 12;
  const int bw = bookRect.width - 28;
  const int bh = bookRect.height - 24;
  int labelEnd = bx;  // right end of the card label, where the goal glance may start

  if (activeBook) {
    const int covH = bh;
    const int covW = std::min((bw * 28) / 100, (covH * 2) / 3);
    const Rect covRect{bx, by, covW, covH};
    bool covDrawn = false;
    std::string thumbPath = UITheme::getCoverThumbPath(activeBook->coverBmpPath, covRect.height);
    if (thumbPath.empty() || !Storage.exists(thumbPath.c_str())) {
      if (FsHelpers::hasXtcExtension(activeBook->path)) {
        auto xtc = makeUniqueNoThrow<Xtc>(activeBook->path, "/.crosspoint");
        if (xtc) {
          const std::string target = xtc->getThumbBmpPath(covRect.height);
          if (Storage.exists(target.c_str()) || (xtc->load() && xtc->generateThumbBmp(covRect.height))) {
            thumbPath = target;
          }
        }
      } else if (FsHelpers::hasReflowableBookExtension(activeBook->path)) {
        auto epub = makeUniqueNoThrow<Epub>(activeBook->path, "/.crosspoint");
        if (epub) {
          const std::string target = epub->getThumbBmpPath(covRect.height);
          if (Storage.exists(target.c_str())) {
            thumbPath = target;
          } else if (Txt::isTxtOrMd(activeBook->path)) {
            const auto companion = Txt::findCompanionCoverImage(activeBook->path);
            if (!companion.empty()) {
              epub->setupCacheDir();
              if (Txt::convertCoverImageToBmp(companion, target, covRect.height)) {
                thumbPath = target;
              }
            }
          } else if (epub->generateThumbBmpFromSource(covRect.height)) {
            thumbPath = target;
          }
        }
      }
    }
    if (!thumbPath.empty() && Storage.exists(thumbPath.c_str())) {
      HalFile f;
      if (Storage.openFileForRead("SLP", thumbPath.c_str(), f)) {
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
      renderer.fillRoundedRect(covRect.x, covRect.y, covRect.width, covRect.height, 6, Color::LightGray);
      renderer.drawRoundedRect(covRect.x, covRect.y, covRect.width, covRect.height, 1, 6, fg);
    }

    const int tx = covRect.x + covRect.width + 14;
    const int tw = std::max(80, bx + bw - tx);
    int ty = by;
    renderer.drawText(SMALL_FONT_ID, tx, ty, "CURRENTLY READING", fg);
    labelEnd = tx + renderer.getTextWidth(SMALL_FONT_ID, "CURRENTLY READING");
    ty += smallH + 6;

    const auto titleLines = renderer.wrappedText(UI_12_FONT_ID, activeBook->title.c_str(), tw, 2, EpdFontFamily::BOLD);
    for (const auto& line : titleLines) {
      renderer.drawText(UI_12_FONT_ID, tx, ty, line.c_str(), fg, EpdFontFamily::BOLD);
      ty += ui12H + 2;
    }

    if (!activeBook->author.empty() && ty + ui10H < by + bh - 26) {
      const std::string clipped = renderer.truncatedText(UI_10_FONT_ID, activeBook->author.c_str(), tw);
      renderer.drawText(UI_10_FONT_ID, tx, ty + 2, clipped.c_str(), fg);
    }

    const int pctVal = loadBookProgress(activeBook->path);
    const float pct = std::clamp(pctVal >= 0 ? static_cast<float>(pctVal) : 0.0f, 0.0f, 100.0f);
    const int barH = 10;
    const int barY = by + bh - barH - 4;
    char pctBuf[16];
    std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", static_cast<int>(std::lround(pct)));
    const int pctW = renderer.getTextWidth(SMALL_FONT_ID, pctBuf);
    const int barW = std::max(40, tw - pctW - 10);
    renderer.drawRoundedRect(tx, barY, barW, barH, 1, 4, fg);
    const int fillW = static_cast<int>(std::lround((barW - 4) * (pct / 100.0f)));
    if (fillW > 0) renderer.fillRoundedRect(tx + 2, barY + 2, fillW, barH - 4, 2, fgCol);
    renderer.drawText(SMALL_FONT_ID, tx + barW + 8, barY - (smallH - barH) / 2, pctBuf, fg);
  } else {
    renderer.drawText(SMALL_FONT_ID, bx, by, "READING", fg);
    labelEnd = bx + renderer.getTextWidth(SMALL_FONT_ID, "READING");
    renderer.drawText(UI_12_FONT_ID, bx, by + smallH + 14, "No book open yet", fg, EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, bx, by + smallH + ui12H + 26, "Open Library or Hotspot to start reading", fg);
  }

  drawReadingGoalGlance(renderer, labelEnd + 12, bx + bw, by);

  curY = bookRect.y + bookRect.height + 12;

  // --- 4. Anki Progress Card ---
  const int ankiH =
      weatherEnabled ? std::clamp((screenH * 17) / 100, 118, 138) : std::clamp((screenH * 20) / 100, 118, 160);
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

  // --- 5. Daily Quotes / Word / Medical Term Card (or Storage fallback) ---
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
  const bool showDailyQuote =
      dailyCfg.showOnSleepDashboard && daily::resolveCurrentSnippet(!isMidnightRefresh, snippet);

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
                    gpio.deviceIsX3() ? "CrossDeck X3" : "CrossDeck");
    }
    const std::string clippedFoot = renderer.truncatedText(SMALL_FONT_ID, footLine, fw);
    renderer.drawText(SMALL_FONT_ID, fx, footRect.y + footRect.height - smallH - 8, clippedFoot.c_str(), fg);
  } else {
    renderer.drawText(SMALL_FONT_ID, fx, fy, "STORAGE & DEVICE", fg);
    const char* devTag = gpio.deviceIsX3() ? "CrossDeck X3" : "CrossDeck";
    const int dtw = renderer.getTextWidth(SMALL_FONT_ID, devTag);
    renderer.drawText(SMALL_FONT_ID, fx + fw - dtw, fy, devTag, fg);
    fy += smallH + 10;

    const uint64_t sdTotal = Storage.sdTotalBytes();
    uint64_t sdUsed = 0;
    Storage.sdUsedBytes(sdUsed);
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
    std::snprintf(metaFoot, sizeof(metaFoot), "Decks: %u (%u cards)  ·  Hold Power to wake",
                  static_cast<unsigned>(as.deckCount), static_cast<unsigned>(as.totalCards));
    renderer.drawText(SMALL_FONT_ID, fx, footRect.y + footRect.height - smallH - 10, metaFoot, fg);
  }

  renderer.displayBuffer(sleepCleanMode());
}
}  // namespace

void SleepActivity::renderMidnightDashboard(GfxRenderer& renderer) {
  display.setInverted(false);
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  drawDashboardSleepScreen(renderer, APP_STATE.openEpubPath, /*isMidnightRefresh=*/true);
}

void SleepActivity::renderDashboardSleepScreen() const {
  drawDashboardSleepScreen(renderer, APP_STATE.openEpubPath, /*isMidnightRefresh=*/false);
}
