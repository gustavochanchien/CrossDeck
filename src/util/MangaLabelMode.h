#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <string>

#include "StatusBarButtonHints.h"

#ifndef NEKO_HOST_TEST
#include <GfxRenderer.h>
#include <HalStorage.h>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "components/themes/BaseTheme.h"
#endif

namespace neko {

// Reading control label modes for Neko-Lite (streamed manga) and downloaded XTC manga.
// Mirrors the regular reader's Button Guides options (Off / Compact / Bottom Row)
// plus Full boxed text labels + side pills.
enum class MangaLabelMode : uint8_t {
  OFF = 0,          // Labels completely off (unobstructed full-screen art)
  COMPACT = 1,      // Regular reader's Compact mode: tiny rounded bottom icon pill
  BOTTOM_ROW = 2,   // Regular reader's Bottom Row mode: icons + ticks aligned over front keys
  FULL_LABELS = 3,  // Full boxed text labels + side-edge < / > pills
  COUNT = 4,
};

enum class MangaConfirmIcon : uint8_t {
  MENU = 0,      // ≡ (Chapters TOC)
  ZOOM_IN = 1,   // + (Enter 2x zoom)
  ZOOM_OUT = 2,  // − (Exit 2x zoom back to 1x)
};

// Crisp 9x9 1-bit pixel icons matching StatusBarButtonHints.h stroke weight.
inline constexpr uint16_t kMangaZoomInIcon[statusBarHints::kHintIconSize] = {
    0x010, 0x010, 0x010, 0x010, 0x1FF, 0x010, 0x010, 0x010, 0x010,
};
inline constexpr uint16_t kMangaZoomOutIcon[statusBarHints::kHintIconSize] = {
    0x000, 0x000, 0x000, 0x000, 0x1FF, 0x000, 0x000, 0x000, 0x000,
};

inline constexpr const char* kMangaLabelModeDir = "/.crossink/neko";
inline constexpr const char* kMangaLabelModePath = "/.crossink/neko/reading_labels.json";
inline constexpr const char* kMangaLabelModeTmpPath = "/.crossink/neko/reading_labels.json.tmp";

constexpr MangaLabelMode clampMangaLabelMode(const uint8_t raw, const MangaLabelMode fallback = MangaLabelMode::FULL_LABELS) {
  return raw < static_cast<uint8_t>(MangaLabelMode::COUNT) ? static_cast<MangaLabelMode>(raw) : fallback;
}

constexpr MangaLabelMode legacyDefaultMangaLabelMode(const uint8_t legacyBool) {
  return legacyBool != 0 ? MangaLabelMode::FULL_LABELS : MangaLabelMode::OFF;
}

constexpr MangaLabelMode cycleMangaLabelMode(const MangaLabelMode current, const int delta = 1) {
  constexpr int kCount = static_cast<int>(MangaLabelMode::COUNT);
  const int next = ((static_cast<int>(current) + delta) % kCount + kCount) % kCount;
  return static_cast<MangaLabelMode>(next);
}

inline const char* mangaLabelModeName(const MangaLabelMode mode) {
  switch (mode) {
    case MangaLabelMode::OFF:
      return "Off";
    case MangaLabelMode::COMPACT:
      return "Compact";
    case MangaLabelMode::BOTTOM_ROW:
      return "Bottom Row";
    case MangaLabelMode::FULL_LABELS:
    default:
      return "Full";
  }
}

inline const char* mangaLabelModeSubtitle(const MangaLabelMode mode) {
  switch (mode) {
    case MangaLabelMode::OFF:
      return "Hide all control labels (hold Select to cycle)";
    case MangaLabelMode::COMPACT:
      return "Compact bottom icon pill (hold Select to cycle)";
    case MangaLabelMode::BOTTOM_ROW:
      return "Icons aligned over front buttons (hold Select)";
    case MangaLabelMode::FULL_LABELS:
    default:
      return "Full text labels + side pills (hold Select)";
  }
}

// Vertical clearance needed above reading labels when an optional bottom status bar is shown.
constexpr int mangaLabelLiftPx(const MangaLabelMode mode, const int fullButtonHintsHeight) {
  switch (mode) {
    case MangaLabelMode::OFF:
      return 0;
    case MangaLabelMode::COMPACT:
      return 22;  // 17px rounded pill + 3px bottom gap + 2px breathing room
    case MangaLabelMode::BOTTOM_ROW:
      return statusBarHints::kAlignedRowHeight + 4;
    case MangaLabelMode::FULL_LABELS:
    default:
      return fullButtonHintsHeight + 4;
  }
}

inline std::string serializeMangaLabelModeJson(const MangaLabelMode mode) {
  char buf[32];
  snprintf(buf, sizeof(buf), "{\"mode\":%u}\n", static_cast<unsigned>(static_cast<uint8_t>(mode)));
  return std::string(buf);
}

inline bool parseMangaLabelModeJson(const std::string& raw, MangaLabelMode& outMode) {
  const size_t pos = raw.find("\"mode\"");
  if (pos == std::string::npos) return false;
  const size_t colon = raw.find(':', pos + 6);
  if (colon == std::string::npos) return false;
  size_t i = colon + 1;
  while (i < raw.size() && (raw[i] == ' ' || raw[i] == '\t' || raw[i] == '\r' || raw[i] == '\n')) {
    ++i;
  }
  if (i >= raw.size() || raw[i] < '0' || raw[i] > '9') return false;
  uint32_t val = 0;
  while (i < raw.size() && raw[i] >= '0' && raw[i] <= '9') {
    val = val * 10u + static_cast<uint32_t>(raw[i] - '0');
    if (val >= static_cast<uint32_t>(MangaLabelMode::COUNT)) return false;
    ++i;
  }
  outMode = static_cast<MangaLabelMode>(val);
  return true;
}

inline const uint16_t* mangaButtonIconRows(const statusBarHints::ReaderButtonRole role,
                                           const MangaConfirmIcon confirmIcon) {
  switch (role) {
    case statusBarHints::ReaderButtonRole::Prev:
      return statusBarHints::kIconRows[0];
    case statusBarHints::ReaderButtonRole::Next:
      return statusBarHints::kIconRows[1];
    case statusBarHints::ReaderButtonRole::Back:
      return statusBarHints::kIconRows[3];
    case statusBarHints::ReaderButtonRole::Menu:
      switch (confirmIcon) {
        case MangaConfirmIcon::ZOOM_IN:
          return kMangaZoomInIcon;
        case MangaConfirmIcon::ZOOM_OUT:
          return kMangaZoomOutIcon;
        case MangaConfirmIcon::MENU:
        default:
          return statusBarHints::kIconRows[2];
      }
    case statusBarHints::ReaderButtonRole::None:
    default:
      return nullptr;
  }
}

#ifndef NEKO_HOST_TEST

namespace detail {
inline bool& labelModeLoaded() {
  static bool loaded = false;
  return loaded;
}
inline MangaLabelMode& labelModeCache() {
  static MangaLabelMode cached = MangaLabelMode::FULL_LABELS;
  return cached;
}
}  // namespace detail

inline MangaLabelMode getMangaLabelMode() {
  if (!detail::labelModeLoaded()) {
    detail::labelModeLoaded() = true;
    MangaLabelMode parsed = legacyDefaultMangaLabelMode(SETTINGS.mangaReadingLabels);
    std::string raw;
    if (Storage.readFileToString("NEKO", kMangaLabelModePath, 256, raw)) {
      MangaLabelMode fromDisk = parsed;
      if (parseMangaLabelModeJson(raw, fromDisk)) {
        parsed = fromDisk;
      }
    }
    detail::labelModeCache() = parsed;
  }
  return detail::labelModeCache();
}

inline void saveMangaLabelMode(const MangaLabelMode mode) {
  const MangaLabelMode clamped = clampMangaLabelMode(static_cast<uint8_t>(mode));
  detail::labelModeLoaded() = true;
  detail::labelModeCache() = clamped;

  // Keep legacy boolean in sync so older checks remain consistent.
  const uint8_t legacyFlag = (clamped != MangaLabelMode::OFF) ? 1 : 0;
  if (SETTINGS.mangaReadingLabels != legacyFlag) {
    SETTINGS.mangaReadingLabels = legacyFlag;
    SETTINGS.saveToFile();
  }

  Storage.ensureDirectoryExists("/.crossink");
  Storage.ensureDirectoryExists(kMangaLabelModeDir);
  const std::string json = serializeMangaLabelModeJson(clamped);
  HalFile f;
  if (Storage.openFileForWrite("NEKO", kMangaLabelModeTmpPath, f)) {
    const size_t written = f.write(reinterpret_cast<const uint8_t*>(json.data()), json.size());
    f.flush();
    f.close();
    if (written == json.size()) {
      if (!Storage.replaceFile(kMangaLabelModeTmpPath, kMangaLabelModePath)) {
        Storage.remove(kMangaLabelModeTmpPath);
      }
    } else {
      Storage.remove(kMangaLabelModeTmpPath);
    }
  }
}

inline MangaLabelMode cycleAndSaveMangaLabelMode(const int delta = 1) {
  const MangaLabelMode next = cycleMangaLabelMode(getMangaLabelMode(), delta);
  saveMangaLabelMode(next);
  return next;
}

inline void drawMangaIconSprite(const GfxRenderer& renderer, const uint16_t* rows, const int centerX, const int topY) {
  if (!rows) return;
  const int x0 = centerX - statusBarHints::kHintIconSize / 2;
  for (int row = 0; row < statusBarHints::kHintIconSize; ++row) {
    const uint16_t bits = rows[row];
    for (int col = 0; col < statusBarHints::kHintIconSize; ++col) {
      if ((bits & (1u << (statusBarHints::kHintIconSize - 1 - col))) != 0) {
        renderer.drawPixel(x0 + col, topY + row, true);
      }
    }
  }
}

// Draws Compact or Bottom Row reading control guides matching the regular reader's
// Button Guides styles, honoring per-app & global front-button remapping.
inline void drawCompactOrAlignedMangaGuides(const GfxRenderer& renderer, const MappedInputManager& mappedInput,
                                            const MangaLabelMode mode, const MangaConfirmIcon confirmIcon,
                                            const bool isGrayDifferentialPass) {
  if (BaseTheme::buttonHintsHidden()) return;
  if (mode != MangaLabelMode::COMPACT && mode != MangaLabelMode::BOTTOM_ROW) return;

  uint8_t frontBack = 0;
  uint8_t frontConfirm = 0;
  uint8_t frontLeft = 0;
  uint8_t frontRight = 0;
  mappedInput.effectiveFrontButtons(frontBack, frontConfirm, frontLeft, frontRight);

  const auto orientation = renderer.getOrientation();
  const bool navSwapped = mappedInput.isNavDirectionSwapped();
  const bool reverseDisplay = (orientation == GfxRenderer::PortraitInverted);
  const auto roles = statusBarHints::resolveReaderButtonRoles(MappedInputManager::frontButtonsInPhysicalOrder(),
                                                              frontBack, frontConfirm, frontLeft, frontRight,
                                                              navSwapped, reverseDisplay);

  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();

  if (mode == MangaLabelMode::COMPACT) {
    constexpr int pillPadY = 3;
    const int pillW = statusBarHints::kPillWidth;
    const int pillH = statusBarHints::kHintIconSize + pillPadY * 2;  // 15px
    const int pillX = std::max(0, (screenW - pillW) / 2);
    const int pillY = std::max(0, screenH - pillH - 4);

    if (isGrayDifferentialPass) {
      renderer.fillRect(pillX - 2, pillY - 2, pillW + 4, pillH + 4, true);
      return;
    }
    renderer.fillRect(pillX - 2, pillY - 2, pillW + 4, pillH + 4, false);
    renderer.drawRoundedRect(pillX, pillY, pillW, pillH, 1, 3, true);
    const int iconTopY = pillY + pillPadY;
    for (int i = 0; i < 4; ++i) {
      const int cx =
          pillX + statusBarHints::kClusterPadX + i * (statusBarHints::kHintIconSize + statusBarHints::kClusterIconGap) +
          statusBarHints::kHintIconSize / 2;
      drawMangaIconSprite(renderer, mangaButtonIconRows(roles[i], confirmIcon), cx, iconTopY);
    }
    return;
  }

  // BOTTOM_ROW: slim white-backed strip aligned directly above the 4 physical front buttons.
  const int bandH = statusBarHints::kAlignedRowHeight + 2;
  const int bandTop = std::max(0, screenH - bandH);
  if (isGrayDifferentialPass) {
    renderer.fillRect(0, bandTop, screenW, bandH, true);
    return;
  }
  renderer.fillRect(0, bandTop, screenW, bandH, false);
  const int iconTopY = bandTop + 3;
  const int tickY = screenH - 3;
  const auto centers = statusBarHints::computeAlignedHintsCenters(screenW, static_cast<uint8_t>(orientation));
  for (int i = 0; i < 4; ++i) {
    drawMangaIconSprite(renderer, mangaButtonIconRows(roles[i], confirmIcon), centers[i], iconTopY);
    renderer.drawLine(centers[i] - statusBarHints::kAlignedTickHalfWidth, tickY,
                      centers[i] + statusBarHints::kAlignedTickHalfWidth, tickY, true);
  }
}

#endif  // !NEKO_HOST_TEST

}  // namespace neko
