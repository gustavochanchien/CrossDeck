#include "XtAppActivity.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <Bitmap.h>
#include <FontCacheManager.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <HalTiltSensor.h>
#include <JpegToBmpConverter.h>
#include <Logging.h>
#include <Memory.h>
#include <MemoryManager.h>
#include <PngToBmpConverter.h>
#include <WiFi.h>
#include <qrcode.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "AppRegistry.h"
#include "CrossPointSettings.h"
#include "RecentBooksStore.h"
#include "WifiCredentialStore.h"
#include "activities/util/ConfirmationActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/PluginHttp.h"
#include "util/QrCapacity.h"
#include "util/ReadingStats.h"

namespace apps {
namespace {

constexpr unsigned long HOLD_BACK_EXIT_MS = 1200;
constexpr unsigned long HOLD_CONFIRM_CURSOR_MS = 500;
constexpr unsigned long TOAST_DURATION_MS = 2200;
constexpr int CURSOR_TAP_STEP_PX = 14;
constexpr unsigned long CURSOR_HOLD_INITIAL_DELAY_MS = 150;
constexpr unsigned long CURSOR_HOLD_REPEAT_MS = 95;
constexpr int CURSOR_PATCH_HALF_PX = 13;  // 27x27 px patch around cursor crosshair
constexpr size_t MAX_STORAGE_READ_BYTES = 128 * 1024;
constexpr size_t MAX_SCRIPT_BYTES = 192 * 1024;
constexpr size_t MAX_STATE_BYTES = 32 * 1024;
#ifdef BOARD_HAS_PSRAM
constexpr size_t XTAPP_LUA_MEM_LIMIT = 768 * 1024;
constexpr size_t XTAPP_HTTP_MAX_BYTES = 128 * 1024;
#else
constexpr size_t XTAPP_LUA_MEM_LIMIT_MAX = 180 * 1024;
constexpr size_t XTAPP_LUA_SYSTEM_RESERVE = 12 * 1024;
constexpr size_t XTAPP_HTTP_MAX_BYTES = 32 * 1024;
#endif

size_t computeXtAppLuaMemLimit() {
#ifdef BOARD_HAS_PSRAM
  return XTAPP_LUA_MEM_LIMIT;
#else
  const size_t freeHeap = ESP.getFreeHeap();
  if (freeHeap <= XTAPP_LUA_SYSTEM_RESERVE + 32 * 1024) {
    return 48 * 1024;
  }
  return std::min<size_t>(XTAPP_LUA_MEM_LIMIT_MAX, freeHeap - XTAPP_LUA_SYSTEM_RESERVE);
#endif
}

std::string appendXtHeapDiag(const std::string& msg, const xtapp::XtAppHost* host) {
  char buf[96];
  if (host) {
    std::snprintf(buf, sizeof(buf), " [Lua %u/%u/%uKB, Free %uKB]",
                  static_cast<unsigned>(host->memoryUsed() / 1024),
                  static_cast<unsigned>(host->memoryPeak() / 1024),
                  static_cast<unsigned>(host->memoryLimit() / 1024),
                  static_cast<unsigned>(ESP.getFreeHeap() / 1024));
  } else {
    std::snprintf(buf, sizeof(buf), " [Free %uKB, max %uKB]",
                  static_cast<unsigned>(ESP.getFreeHeap() / 1024),
                  static_cast<unsigned>(ESP.getMaxAllocHeap() / 1024));
  }
  return msg + buf;
}

int fontIdForSlot(const xtapp::XtFontSlot slot) {
  switch (slot) {
    case xtapp::XtFontSlot::Small:
      return SMALL_FONT_ID;
    case xtapp::XtFontSlot::Large:
      return UI_12_FONT_ID;
    case xtapp::XtFontSlot::Medium:
    default:
      return UI_10_FONT_ID;
  }
}

bool writeAtomicFile(const std::string& dstPath, const std::string& content) {
  const std::string tmpPath = dstPath + ".tmp";
  HalFile f;
  if (!Storage.openFileForWrite("XTAPP", tmpPath, f)) return false;
  const size_t written = f.write(reinterpret_cast<const uint8_t*>(content.data()), content.size());
  f.flush();
  const bool closed = f.close();
  if (written != content.size() || !closed) {
    Storage.remove(tmpPath.c_str());
    return false;
  }
  if (!Storage.replaceFile(tmpPath.c_str(), dstPath.c_str())) {
    Storage.remove(tmpPath.c_str());
    return false;
  }
  return true;
}

class SharedEsp32Platform : public xtapp::XtAppPlatform {
 public:
  SharedEsp32Platform(GfxRenderer& renderer, const xtapp::XtAppManifest& manifest, int viewW, int viewH, int offsetX,
                      int offsetY, bool pointerCap, bool disconnectWifiOnDestroy = false)
      : renderer_(renderer),
        manifest_(manifest),
        viewW_(viewW),
        viewH_(viewH),
        offsetX_(offsetX),
        offsetY_(offsetY),
        pointerCap_(pointerCap),
        disconnectWifiOnDestroy_(disconnectWifiOnDestroy) {}

  int screenWidth() const override { return viewW_; }
  int screenHeight() const override { return viewH_; }

  void clear(const bool black) override { renderer_.fillRect(offsetX_, offsetY_, viewW_, viewH_, black); }

  void drawRect(const int x, const int y, const int w, const int h, const bool fill, const int thickness,
                const bool black) override {
    if (w <= 0 || h <= 0) return;
    if (fill) {
      renderer_.fillRect(offsetX_ + x, offsetY_ + y, w, h, black);
    } else {
      renderer_.drawRect(offsetX_ + x, offsetY_ + y, w, h, thickness, black);
    }
  }

  void drawRoundRect(const int x, const int y, const int w, const int h, const int r, const bool fill,
                     const int thickness, const bool black) override {
    if (w <= 0 || h <= 0) return;
    const int radius = std::max(0, std::min(r, std::min(w, h) / 2));
    if (fill) {
      renderer_.fillRoundedRect(offsetX_ + x, offsetY_ + y, w, h, radius, black ? Color::Black : Color::White);
    } else {
      renderer_.drawRoundedRect(offsetX_ + x, offsetY_ + y, w, h, thickness, radius, black);
    }
  }

  void drawLine(const int x1, const int y1, const int x2, const int y2, const int thickness,
                const bool black) override {
    renderer_.drawLine(offsetX_ + x1, offsetY_ + y1, offsetX_ + x2, offsetY_ + y2, thickness, black);
  }

  void drawPolyline(const int* xs, const int* ys, const int count, const int thickness, const bool black) override {
    for (int i = 0; i + 1 < count; ++i) {
      renderer_.drawLine(offsetX_ + xs[i], offsetY_ + ys[i], offsetX_ + xs[i + 1], offsetY_ + ys[i + 1], thickness,
                         black);
    }
  }

  void drawPolygon(const int* xs, const int* ys, const int count, const bool fill, const int thickness,
                   const bool black) override {
    if (count < 3) return;
    if (fill && count <= 64) {
      int tx[64];
      int ty[64];
      for (int i = 0; i < count; ++i) {
        tx[i] = offsetX_ + xs[i];
        ty[i] = offsetY_ + ys[i];
      }
      renderer_.fillPolygon(tx, ty, count, black);
      return;
    }
    drawPolyline(xs, ys, count, thickness, black);
    renderer_.drawLine(offsetX_ + xs[count - 1], offsetY_ + ys[count - 1], offsetX_ + xs[0], offsetY_ + ys[0],
                       thickness, black);
  }

  void drawCircle(const int cx, const int cy, const int r, const bool fill, const int thickness,
                  const bool black) override {
    if (r <= 0) {
      renderer_.drawPixel(offsetX_ + cx, offsetY_ + cy, black);
      return;
    }
    const int ox = offsetX_ + cx;
    const int oy = offsetY_ + cy;
    if (fill) {
      int x = r;
      int y = 0;
      int err = 1 - r;
      while (x >= y) {
        renderer_.drawLine(ox - x, oy + y, ox + x, oy + y, black);
        renderer_.drawLine(ox - x, oy - y, ox + x, oy - y, black);
        renderer_.drawLine(ox - y, oy + x, ox + y, oy + x, black);
        renderer_.drawLine(ox - y, oy - x, ox + y, oy - x, black);
        ++y;
        if (err < 0) {
          err += 2 * y + 1;
        } else {
          --x;
          err += 2 * (y - x) + 1;
        }
      }
      return;
    }
    const int rings = std::max(1, std::min(thickness, r));
    for (int t = 0; t < rings; ++t) {
      int x = r - t;
      int y = 0;
      int err = 1 - x;
      while (x >= y) {
        renderer_.drawPixel(ox + x, oy + y, black);
        renderer_.drawPixel(ox + y, oy + x, black);
        renderer_.drawPixel(ox - y, oy + x, black);
        renderer_.drawPixel(ox - x, oy + y, black);
        renderer_.drawPixel(ox - x, oy - y, black);
        renderer_.drawPixel(ox - y, oy - x, black);
        renderer_.drawPixel(ox + y, oy - x, black);
        renderer_.drawPixel(ox + x, oy - y, black);
        ++y;
        if (err < 0) {
          err += 2 * y + 1;
        } else {
          --x;
          err += 2 * (y - x) + 1;
        }
      }
    }
  }

  // Integer square root (floor(sqrt(x))) and Q14 quarter-wave sine LUT (0..90 deg)
  // to avoid expensive soft-float math on FPU-less ESP32-C3 hot drawing loops.
  static uint32_t isqrt32(uint32_t x) {
    uint32_t res = 0;
    uint32_t bit = 1u << 30;
    while (bit > x) bit >>= 2;
    while (bit != 0) {
      if (x >= res + bit) {
        x -= res + bit;
        res = (res >> 1) + bit;
      } else {
        res >>= 1;
      }
      bit >>= 2;
    }
    return res;
  }

  static int32_t sinQ14Deg10(int32_t deg10) {
    static constexpr int16_t kSinQ14[91] = {
        0,     286,   572,   857,   1143,  1428,  1713,  1997,  2280,  2563,  2845,  3126,  3406,  3686,  3964,  4240,
        4516,  4790,  5063,  5334,  5604,  5872,  6138,  6402,  6664,  6924,  7182,  7438,  7692,  7943,  8192,  8438,
        8682,  8923,  9162,  9397,  9630,  9860,  10087, 10311, 10531, 10749, 10963, 11174, 11381, 11585, 11786, 11982,
        12176, 12365, 12551, 12733, 12911, 13085, 13255, 13421, 13583, 13741, 13894, 14044, 14189, 14330, 14466, 14598,
        14726, 14849, 14968, 15082, 15191, 15296, 15396, 15491, 15582, 15668, 15749, 15826, 15897, 15964, 16026, 16083,
        16135, 16182, 16225, 16262, 16294, 16322, 16344, 16362, 16374, 16382, 16384,
    };
    deg10 %= 3600;
    if (deg10 < 0) deg10 += 3600;
    int32_t sign = 1;
    if (deg10 >= 1800) {
      deg10 -= 1800;
      sign = -1;
    }
    if (deg10 > 900) {
      deg10 = 1800 - deg10;
    }
    const int32_t idx = deg10 / 10;
    const int32_t frac = deg10 - idx * 10;
    const int32_t a = kSinQ14[idx];
    const int32_t b = (idx < 90) ? kSinQ14[idx + 1] : a;
    return sign * (a + ((b - a) * frac) / 10);
  }

  static int32_t cosQ14Deg10(int32_t deg10) { return sinQ14Deg10(deg10 + 900); }

  void drawArc(const int cx, const int cy, const int r, const float a0Deg, const float a1Deg, const int thickness,
               const bool black) override {
    if (r <= 0) return;
    const int32_t a0 = static_cast<int32_t>(std::lround(a0Deg * 10.0f));
    const int32_t a1 = static_cast<int32_t>(std::lround(a1Deg * 10.0f));
    const int32_t span = a1 - a0;
    const int32_t absSpan = (span < 0) ? -span : span;
    const int steps = std::max(4, std::min(64, static_cast<int>((absSpan + 59) / 60)));
    auto roundQ14 = [](int32_t v) -> int { return (v >= 0) ? ((v + 8192) >> 14) : -(((-v) + 8192) >> 14); };
    int prevX = offsetX_ + cx + roundQ14(r * cosQ14Deg10(a0));
    int prevY = offsetY_ + cy + roundQ14(r * sinQ14Deg10(a0));
    for (int i = 1; i <= steps; ++i) {
      const int32_t deg10 = a0 + (span * i) / steps;
      const int nx = offsetX_ + cx + roundQ14(r * cosQ14Deg10(deg10));
      const int ny = offsetY_ + cy + roundQ14(r * sinQ14Deg10(deg10));
      renderer_.drawLine(prevX, prevY, nx, ny, thickness, black);
      prevX = nx;
      prevY = ny;
    }
  }

  void drawPatternRect(const int x, const int y, const int w, const int h, const int pattern,
                       const bool black) override {
    if (w <= 0 || h <= 0) return;
    const Color c = !black ? Color::White : ((pattern <= 1) ? Color::LightGray : Color::DarkGray);
    renderer_.fillRectDither(offsetX_ + x, offsetY_ + y, w, h, c);
  }

  void drawText(const int x, const int y, const char* text, const xtapp::XtFontSlot font, const bool black,
                const bool bold) override {
    if (!text || !text[0]) return;
    renderer_.drawText(fontIdForSlot(font), offsetX_ + x, offsetY_ + y, text, black,
                       bold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
  }

  int measureTextWidth(const char* text, const xtapp::XtFontSlot font, const bool bold) const override {
    if (!text || !text[0]) return 0;
    return renderer_.getTextWidth(fontIdForSlot(font), text, bold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);
  }

  xtapp::XtFontMetrics fontMetrics(const xtapp::XtFontSlot font) const override {
    const int fid = fontIdForSlot(font);
    const char* name =
        (font == xtapp::XtFontSlot::Small) ? "small" : ((font == xtapp::XtFontSlot::Large) ? "large" : "medium");
    return {renderer_.getLineHeight(fid), renderer_.getFontAscenderSize(fid), name};
  }

  void drawMonoImage(const int x, const int y, const int dstW, const int dstH, const int srcW, const int srcH,
                     const uint8_t* pixels) override {
    if (!pixels || dstW <= 0 || dstH <= 0 || srcW <= 0 || srcH <= 0) return;
    renderer_.fillRect(offsetX_ + x, offsetY_ + y, dstW, dstH, false);
    if (dstW >= srcW && dstH >= srcH && (dstW % srcW) == 0 && (dstH % srcH) == 0) {
      const int sx = dstW / srcW;
      const int sy = dstH / srcH;
      for (int py = 0; py < srcH; ++py) {
        const uint8_t* row = pixels + static_cast<size_t>(py) * static_cast<size_t>(srcW);
        for (int px = 0; px < srcW; ++px) {
          if (row[px]) {
            renderer_.fillRect(offsetX_ + x + px * sx, offsetY_ + y + py * sy, sx, sy, true);
          }
        }
      }
      return;
    }
    const uint32_t sxStep = (static_cast<uint32_t>(srcW) << 16) / static_cast<uint32_t>(dstW);
    const uint32_t syStep = (static_cast<uint32_t>(srcH) << 16) / static_cast<uint32_t>(dstH);
    uint32_t syAcc = 0;
    for (int dy = 0; dy < dstH; ++dy, syAcc += syStep) {
      const int sy = std::min(srcH - 1, static_cast<int>(syAcc >> 16));
      const uint8_t* row = pixels + static_cast<size_t>(sy) * static_cast<size_t>(srcW);
      uint32_t sxAcc = 0;
      for (int dx = 0; dx < dstW; ++dx, sxAcc += sxStep) {
        const int sx = std::min(srcW - 1, static_cast<int>(sxAcc >> 16));
        if (row[sx]) {
          renderer_.drawPixel(offsetX_ + x + dx, offsetY_ + y + dy, true);
        }
      }
    }
  }

  void drawMoon(const int cx, const int cy, const int r, const float phase) override {
    if (r < 6) return;
    // 4x4 Bayer ordered dithering thresholds normalized to [0..15]/16 in Q12 (4096 = 1.0).
    static constexpr uint8_t kBayer4[4][4] = {
        {0, 8, 2, 10},
        {12, 4, 14, 6},
        {3, 11, 1, 9},
        {15, 7, 13, 5},
    };
    // Key lunar maria & bright highland centers in Q12 normalized disc coordinates:
    // fx/fy/delta in Q12 (4096 = 1.0), r2Q24 = (rad*4096)^2, invR2Scaled = (4096*256)/(r2Q24>>8).
    struct FeatureQ12 {
      int16_t fx;
      int16_t fy;
      int32_t r2Q24;
      int32_t invR2Scaled;
      int16_t delta;
    };
    auto makeFeat = [](int16_t fx, int16_t fy, int32_t radQ12, int16_t delta) constexpr -> FeatureQ12 {
      const int32_t r2 = radQ12 * radQ12;
      return {fx, fy, r2, (4096 * 256) / (r2 >> 8), delta};
    };
    static constexpr FeatureQ12 kFeatures[] = {
        makeFeat(-1229, -1147, 1393, -1393),  // Mare Imbrium
        makeFeat(-2130, 164, 1475, -1229),    // Oceanus Procellarum
        makeFeat(655, -1229, 983, -1229),     // Mare Serenitatis
        makeFeat(1393, -164, 1065, -1393),    // Mare Tranquillitatis
        makeFeat(2294, -737, 655, -1475),     // Mare Crisium
        makeFeat(1802, 901, 901, -1147),      // Mare Fecunditatis
        makeFeat(-737, 1229, 983, -983),      // Mare Nubium
        makeFeat(-1884, 1393, 737, -1065),    // Mare Humorum
        makeFeat(-410, 2540, 573, +819),      // Tycho bright ejecta
        makeFeat(-1065, 246, 410, +655),      // Copernicus bright highland
    };

    const int32_t deg10 = static_cast<int32_t>(std::lround(phase * 3600.0f));
    // phase 0.0 = New (sun behind, sz=-1), 0.25 = First Quarter (sun right, sx=+1),
    // 0.5 = Full (sun front, sz=+1), 0.75 = Last Quarter (sun left, sx=-1).
    const int32_t sunX = sinQ14Deg10(deg10) >> 2;
    const int32_t sunZ = -(cosQ14Deg10(deg10) >> 2);

    const int ox = offsetX_ + cx;
    const int oy = offsetY_ + cy;
    const int32_t r2Px = r * r;
    const int32_t limbEdge = (r * 10 > 14) ? (r * 10 - 14) : 0;
    const int32_t limbThresh100 = limbEdge * limbEdge;
    const int32_t invRQ16 = (65536 + r / 2) / r;

    for (int dy = -r; dy <= r; ++dy) {
      const int32_t dy2Px = dy * dy;
      const int32_t ny = (dy * invRQ16) >> 4;
      const int32_t y2Q24 = ny * ny;
      for (int dx = -r; dx <= r; ++dx) {
        const int32_t d2Px = dx * dx + dy2Px;
        if (d2Px > r2Px) continue;

        // Razor-sharp ~1.35px outer limb ring (zero sqrt)
        if (d2Px * 100 >= limbThresh100) {
          renderer_.drawPixel(ox + dx, oy + dy, true);
          continue;
        }

        const int32_t nx = (dx * invRQ16) >> 4;
        const int32_t d2Q24 = nx * nx + y2Q24;
        const int32_t rem = (1 << 24) - d2Q24;
        const int32_t nz = (rem > 0) ? static_cast<int32_t>(isqrt32(static_cast<uint32_t>(rem))) : 0;
        const int32_t ndotl = (nx * sunX + nz * sunZ) >> 12;

        // Procedural maria & crater texture in Q12 integer math (zero float/trig)
        int32_t albedo = 3604;  // 0.88 * 4096
        for (const auto& f : kFeatures) {
          const int32_t gx = nx - f.fx;
          const int32_t gy = ny - f.fy;
          const int32_t q = gx * gx + gy * gy;
          if (q < f.r2Q24) {
            const int32_t frac = ((q >> 8) * f.invR2Scaled) >> 8;
            const int32_t falloff = (frac < 4096) ? (4096 - frac) : 0;
            albedo += (f.delta * ((falloff * falloff) >> 12)) >> 12;
          }
        }
        // Fine micro-crater interference via Q14 LUT
        const int32_t a1 = (nx * 10886 + ny * 6303) >> 12;
        const int32_t a2 = (ny * 13178 - nx * 4011) >> 12;
        const int32_t micro = (225 * ((sinQ14Deg10(a1) * cosQ14Deg10(a2)) >> 14)) >> 14;
        albedo = std::clamp<int32_t>(albedo + micro, 1024, 4096);

        int32_t lum = 0;
        if (ndotl > 0) {
          // sqrt(ndotl) matches pow(ndotl, 0.48) within ~1% for 1-bit dithering, with zero powf()
          const int32_t lit = static_cast<int32_t>(isqrt32(static_cast<uint32_t>(ndotl) << 12));
          lum = std::clamp<int32_t>(655 + ((3441 * ((lit * albedo) >> 12)) >> 12), 0, 4096);
        } else {
          lum = (246 * albedo) >> 12;
        }

        const int32_t threshold = (static_cast<int32_t>(kBayer4[(oy + dy) & 3][(ox + dx) & 3]) << 8) + 128;
        renderer_.drawPixel(ox + dx, oy + dy, lum < threshold);
      }
    }
  }

  static bool isAllowedPhotoPath(const std::string& p) {
    if (p.empty() || p[0] != '/' || p.find("..") != std::string::npos) return false;
    auto startsWith = [&](const char* prefix) { return p.rfind(prefix, 0) == 0; };
    if (startsWith("/sleep/") || startsWith("/photos/") || startsWith("/wallpapers/") || startsWith("/images/") ||
        p == "/sleep.bmp" || p == "/sleep.png" || p == "/sleep.jpg" || p == "/sleep.jpeg") {
      return FsHelpers::hasBmpExtension(p) || FsHelpers::hasJpgExtension(p) || FsHelpers::hasPngExtension(p);
    }
    return false;
  }

  std::vector<std::string> listPhotos() const override {
    std::vector<std::string> out;
    auto scanDir = [&](const char* dirPath) {
      if (!Storage.exists(dirPath)) return;
      HalFile dir = Storage.open(dirPath, O_RDONLY);
      if (!dir || !dir.isDirectory()) return;
      for (int guard = 0; guard < 128 && out.size() < 32; ++guard) {
        HalFile entry = dir.openNextFile();
        if (!entry) break;
        const bool isDir = entry.isDirectory();
        char nameBuf[128] = {};
        entry.getName(nameBuf, sizeof(nameBuf));
        entry.close();
        if (isDir || !nameBuf[0] || nameBuf[0] == '.') continue;
        std::string full = std::string(dirPath) + "/" + nameBuf;
        if (isAllowedPhotoPath(full)) {
          out.push_back(std::move(full));
        }
      }
      dir.close();
    };
    const char* rootDefaults[] = {"/sleep.bmp", "/sleep.png", "/sleep.jpg", "/sleep.jpeg"};
    for (const char* rp : rootDefaults) {
      if (Storage.exists(rp) && out.size() < 32) out.emplace_back(rp);
    }
    scanDir("/photos");
    scanDir("/sleep");
    scanDir("/wallpapers");
    scanDir("/images");
    std::sort(out.begin(), out.end());
    return out;
  }

  bool drawImageFile(const std::string& path, const int x, const int y, const int w, const int h) override {
    if (!isAllowedPhotoPath(path) || w < 16 || h < 16 || !Storage.exists(path.c_str())) return false;
    std::string bmpPath = path;
    if (!FsHelpers::hasBmpExtension(path)) {
      // Convert JPG/PNG once into a 1-bit dithered cache BMP sized to (w, h).
      uint32_t hash = 2166136261u;
      for (char c : path) {
        hash ^= static_cast<uint8_t>(c);
        hash *= 16777619u;
      }
      char cacheBuf[96];
      std::snprintf(cacheBuf, sizeof(cacheBuf), "/.crosspoint/cache/ls_%08lx_%dx%d.bmp",
                    static_cast<unsigned long>(hash), w, h);
      bmpPath = cacheBuf;
      if (!Storage.exists(bmpPath.c_str())) {
        Storage.ensureDirectoryExists("/.crosspoint/cache");
        HalFile src;
        HalFile dst;
        const std::string tmpPath = bmpPath + ".tmp";
        if (!Storage.openFileForRead("XTAPP", path, src)) return false;
        if (!Storage.openFileForWrite("XTAPP", tmpPath, dst)) {
          src.close();
          return false;
        }
        bool ok = false;
        if (FsHelpers::hasJpgExtension(path)) {
          ok = JpegToBmpConverter::jpegFileTo1BitBmpStreamWithSize(src, dst, w, h, true);
        } else if (FsHelpers::hasPngExtension(path)) {
          ok = PngToBmpConverter::pngFileTo1BitBmpStreamWithSize(src, dst, w, h, true);
        }
        src.close();
        dst.flush();
        dst.close();
        if (!ok || !Storage.replaceFile(tmpPath.c_str(), bmpPath.c_str())) {
          Storage.remove(tmpPath.c_str());
          return false;
        }
      }
    }
    HalFile bmpFile;
    if (!Storage.openFileForRead("XTAPP", bmpPath, bmpFile)) return false;
    Bitmap bmp(bmpFile, true);
    if (bmp.parseHeaders() != BmpReaderError::Ok) {
      bmpFile.close();
      return false;
    }
    const int bw = bmp.getWidth();
    const int bh = bmp.getHeight();
    const int drawX = offsetX_ + x + std::max(0, (w - std::min(w, bw)) / 2);
    const int drawY = offsetY_ + y + std::max(0, (h - std::min(h, bh)) / 2);
    renderer_.setClipRect(offsetX_ + x, offsetY_ + y, w, h);
    const bool drawn = renderer_.drawBitmap(bmp, drawX, drawY, w, h, 0.0f, 0.0f, false);
    renderer_.setClipRect(offsetX_, offsetY_, viewW_, viewH_);
    bmpFile.close();
    return drawn;
  }

  std::vector<xtapp::XtExternalNote> readExternalNotes(bool& outInstalled) const override {
    std::vector<xtapp::XtExternalNote> out;
    outInstalled = false;
    const char* candidateDirs[] = {"/apps/notes", "/.crosspoint/apps/notes"};
    std::string notesRoot;
    for (const char* dir : candidateDirs) {
      if (Storage.exists(dir)) {
        notesRoot = dir;
        outInstalled = true;
        break;
      }
    }
    if (notesRoot.empty()) return out;

    // 1) Parse Licorice Notes app state.json if present.
    std::string stateRaw;
    if (Storage.readFileToString("XTAPP", notesRoot + "/state.json", 24 * 1024, stateRaw) && !stateRaw.empty()) {
      JsonDocument doc;
      if (deserializeJson(doc, stateRaw) == DeserializationError::Ok) {
        auto pushObj = [&](JsonVariantConst v) {
          if (out.size() >= 8) return;
          if (v.is<JsonObjectConst>()) {
            const char* t = v["title"] | "";
            const char* body = v["text"] | (v["body"] | (v["content"] | ""));
            if (t[0] || body[0]) {
              xtapp::XtExternalNote n;
              n.title = t;
              n.text = body;
              if (n.text.size() > 240) n.text.resize(240);
              out.push_back(std::move(n));
            }
          } else if (v.is<const char*>()) {
            const char* s = v.as<const char*>();
            if (s && s[0]) {
              xtapp::XtExternalNote n;
              n.text = s;
              if (n.text.size() > 240) n.text.resize(240);
              out.push_back(std::move(n));
            }
          }
        };
        if (doc["notes"].is<JsonArrayConst>()) {
          for (JsonVariantConst item : doc["notes"].as<JsonArrayConst>()) pushObj(item);
        } else if (doc["items"].is<JsonArrayConst>()) {
          for (JsonVariantConst item : doc["items"].as<JsonArrayConst>()) pushObj(item);
        } else if (doc["text"].is<const char*>() || doc["note"].is<const char*>()) {
          const char* s = doc["text"] | (doc["note"] | "");
          if (s[0]) out.push_back({"Note", s});
        }
      }
    }

    // 2) Fallback: scan plain text / markdown files in <notesRoot>/files/
    if (out.empty()) {
      const std::string filesPath = notesRoot + "/files";
      if (Storage.exists(filesPath.c_str())) {
        HalFile dir = Storage.open(filesPath.c_str(), O_RDONLY);
        if (dir && dir.isDirectory()) {
          for (int guard = 0; guard < 32 && out.size() < 8; ++guard) {
            HalFile entry = dir.openNextFile();
            if (!entry) break;
            const bool isDir = entry.isDirectory();
            char nameBuf[96] = {};
            entry.getName(nameBuf, sizeof(nameBuf));
            entry.close();
            if (isDir || !nameBuf[0] || nameBuf[0] == '.') continue;
            std::string body;
            if (Storage.readFileToString("XTAPP", filesPath + "/" + nameBuf, 1024, body) && !body.empty()) {
              if (body.size() > 240) body.resize(240);
              out.push_back({nameBuf, std::move(body)});
            }
          }
          dir.close();
        }
      }
    }
    return out;
  }

  xtapp::XtClockNow clockNow() const override {
    xtapp::XtClockNow out;
    struct tm localTm = {};
    time_t utcEpoch = 0;
    bool ok = false;
    if (halClock.isAvailable() && halClock.localTime(localTm) && (localTm.tm_year + 1900) >= 2024) {
      halClock.utcNow(utcEpoch);
      ok = true;
    } else {
      utcEpoch = std::time(nullptr);
      if (utcEpoch >= 1700000000 && localtime_r(&utcEpoch, &localTm) != nullptr) {
        ok = true;
      }
    }
    if (ok) {
      out.valid = true;
      out.year = localTm.tm_year + 1900;
      out.month = localTm.tm_mon + 1;
      out.day = localTm.tm_mday;
      out.weekday = localTm.tm_wday;
      out.hour = localTm.tm_hour;
      out.minute = localTm.tm_min;
      out.second = localTm.tm_sec;
      out.epochSec = static_cast<int64_t>(utcEpoch);
      out.localSec = static_cast<int64_t>(utcEpoch);
    }
    out.hour12 = false;
    return out;
  }

  uint32_t millis() const override { return static_cast<uint32_t>(::millis()); }

  xtapp::XtBatteryInfo battery() const override {
    xtapp::XtBatteryInfo b;
    b.percent = static_cast<int>(powerManager.getBatteryPercentage());
    b.charging = gpio.isUsbConnectedCached();
    b.voltageMv = 3700 + (b.percent * 5);
    b.temperatureC = 25;
    return b;
  }

  std::string deviceModel() const override { return gpio.deviceIsX3() ? "CrossDeck X3" : "CrossDeck"; }
  bool hasPointer() const override { return pointerCap_; }

  bool storageRead(const std::string& name, std::string& out) override {
    const std::string path = filesDir() + "/" + name;
    return Storage.readFileToString("XTAPP", path, MAX_STORAGE_READ_BYTES, out);
  }

  bool storageWrite(const std::string& name, const std::string& data) override {
    if (data.size() > MAX_STORAGE_READ_BYTES) return false;
    Storage.ensureDirectoryExists(filesDir().c_str());
    return writeAtomicFile(filesDir() + "/" + name, data);
  }

  bool storageExists(const std::string& name) override {
    const std::string path = filesDir() + "/" + name;
    return Storage.exists(path.c_str());
  }

  size_t storageSize(const std::string& name) override {
    HalFile f;
    if (!Storage.openFileForRead("XTAPP", filesDir() + "/" + name, f)) return 0;
    const size_t sz = f.fileSize();
    f.close();
    return sz;
  }

  bool storageRemove(const std::string& name) override {
    const std::string path = filesDir() + "/" + name;
    return Storage.remove(path.c_str());
  }

  std::vector<std::string> storageList() override {
    std::vector<std::string> out;
    const std::string dirPath = filesDir();
    if (!Storage.exists(dirPath.c_str())) return out;
    HalFile dir = Storage.open(dirPath.c_str(), O_RDONLY);
    if (!dir || !dir.isDirectory()) return out;
    for (int guard = 0; guard < 256; ++guard) {
      HalFile entry = dir.openNextFile();
      if (!entry) break;
      const bool isDir = entry.isDirectory();
      char nameBuf[96] = {};
      entry.getName(nameBuf, sizeof(nameBuf));
      entry.close();
      if (!isDir && nameBuf[0] && nameBuf[0] != '.') {
        out.emplace_back(nameBuf);
      }
    }
    dir.close();
    return out;
  }

  bool packageExists(const std::string& name) override {
    const std::string path = dataDir() + "/" + name;
    return Storage.exists(path.c_str());
  }

  size_t packageSize(const std::string& name) override {
    HalFile f;
    if (!Storage.openFileForRead("XTAPP", dataDir() + "/" + name, f)) return 0;
    const size_t sz = f.fileSize();
    f.close();
    return sz;
  }

  bool packageRead(const std::string& name, std::string& out) override {
    return Storage.readFileToString("XTAPP", dataDir() + "/" + name, MAX_STORAGE_READ_BYTES, out);
  }

  bool packageReadChunk(const std::string& name, const size_t offset, const size_t maxBytes,
                        std::string& out) override {
    HalFile f;
    if (!Storage.openFileForRead("XTAPP", dataDir() + "/" + name, f)) return false;
    if (offset > 0 && !f.seekSet(offset)) {
      f.close();
      return false;
    }
    out.resize(maxBytes);
    const int n = f.read(out.data(), maxBytes);
    f.close();
    if (n <= 0) {
      out.clear();
      return false;
    }
    out.resize(static_cast<size_t>(n));
    return true;
  }

  bool loadAppScript(const std::string& relPath, std::string& out) override {
    const std::string resolved = xtapp::resolveScriptPath(manifest_.rootDir, relPath);
    if (resolved.empty()) return false;
    return Storage.readFileToString("XTAPP", resolved, MAX_SCRIPT_BYTES, out);
  }

  struct HalFileScriptStream final : xtapp::XtScriptStream {
    HalFile file;
    char buf[512] = {};
    ~HalFileScriptStream() override {
      if (file) file.close();
    }
    const char* read(size_t& outLen) override {
      if (!file) {
        outLen = 0;
        return nullptr;
      }
      const int n = file.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf));
      if (n <= 0) {
        file.close();
        outLen = 0;
        return nullptr;
      }
      outLen = static_cast<size_t>(n);
      return buf;
    }
  };

  struct LuacCacheHeader {
    uint32_t magic;
    uint32_t abiTag;
    uint32_t srcSize;
    uint32_t srcMtime;
  };
  static constexpr uint32_t kLuacCacheMagic = 0x424C5458u;  // "XTLB"

  static bool endsWithLuaSource(const std::string& p) {
    return p.size() > 4 && p.compare(p.size() - 4, 4, ".lua") == 0;
  }

  std::string scriptCachePathFor(const std::string& relPath) const {
    if (!xtapp::isSafeRelativeName(relPath, true)) return "";
    std::string flat;
    flat.reserve(relPath.size() + 8);
    for (const char ch : relPath) {
      if (ch == '/') {
        flat += "__";
      } else {
        flat.push_back(ch);
      }
    }
    flat += ".luac";
    return manifest_.rootDir + "/.cache/" + flat;
  }

  bool statSourceLua(const std::string& relPath, uint32_t& outSize, uint32_t& outMtime) const {
    const std::string resolved = xtapp::resolveScriptPath(manifest_.rootDir, relPath);
    if (!endsWithLuaSource(resolved)) return false;
    HalFile src;
    if (!Storage.openFileForRead("XTAPP", resolved, src)) return false;
    outSize = static_cast<uint32_t>(src.fileSize());
    outMtime = src.modificationTime();
    src.close();
    return outSize > 0;
  }

  std::unique_ptr<xtapp::XtScriptStream> openAppScriptStream(const std::string& relPath) override {
    const std::string resolved = xtapp::resolveScriptPath(manifest_.rootDir, relPath);
    if (resolved.empty()) return nullptr;
    auto stream = makeUniqueNoThrow<HalFileScriptStream>();
    if (!stream) return nullptr;
    if (!Storage.openFileForRead("XTAPP", resolved, stream->file)) return nullptr;
    return stream;
  }

  std::unique_ptr<xtapp::XtScriptStream> openAppScriptCacheStream(const std::string& relPath,
                                                                  const uint32_t abiTag) override {
    uint32_t srcSize = 0;
    uint32_t srcMtime = 0;
    if (!statSourceLua(relPath, srcSize, srcMtime)) return nullptr;
    const std::string cachePath = scriptCachePathFor(relPath);
    if (cachePath.empty() || !Storage.exists(cachePath.c_str())) return nullptr;
    auto stream = makeUniqueNoThrow<HalFileScriptStream>();
    if (!stream) return nullptr;
    if (!Storage.openFileForRead("XTAPP", cachePath, stream->file)) return nullptr;
    LuacCacheHeader hdr{};
    if (stream->file.read(reinterpret_cast<uint8_t*>(&hdr), sizeof(hdr)) != static_cast<int>(sizeof(hdr)) ||
        hdr.magic != kLuacCacheMagic || hdr.abiTag != abiTag || hdr.srcSize != srcSize || hdr.srcMtime != srcMtime) {
      stream->file.close();
      return nullptr;
    }
    return stream;
  }

  void invalidateAppScriptCache(const std::string& relPath) override {
    const std::string cachePath = scriptCachePathFor(relPath);
    if (!cachePath.empty() && Storage.exists(cachePath.c_str())) {
      Storage.remove(cachePath.c_str());
    }
  }

  std::unique_ptr<xtapp::XtScriptCacheWriter> createAppScriptCacheWriter(const std::string& relPath,
                                                                         const uint32_t abiTag) override {
    struct HalFileCacheWriter final : xtapp::XtScriptCacheWriter {
      HalFile file;
      std::string tmpPath;
      std::string dstPath;
      uint8_t buf[512] = {};
      size_t used = 0;
      bool failed = false;
      bool committed = false;

      ~HalFileCacheWriter() override {
        if (file) file.close();
        if (!committed && !tmpPath.empty()) {
          Storage.remove(tmpPath.c_str());
        }
      }

      bool flushBuf() {
        if (used == 0) return true;
        const size_t written = file.write(buf, used);
        if (written != used) {
          failed = true;
          return false;
        }
        used = 0;
        return true;
      }

      bool write(const void* data, size_t len) override {
        if (failed || !file) return false;
        const auto* p = static_cast<const uint8_t*>(data);
        while (len > 0) {
          const size_t space = sizeof(buf) - used;
          const size_t take = std::min(space, len);
          std::memcpy(buf + used, p, take);
          used += take;
          p += take;
          len -= take;
          if (used == sizeof(buf) && !flushBuf()) return false;
        }
        return true;
      }

      bool commit() override {
        if (failed || !file) return false;
        if (!flushBuf()) return false;
        file.flush();
        const bool closed = file.close();
        if (!closed) {
          failed = true;
          return false;
        }
        if (!Storage.replaceFile(tmpPath.c_str(), dstPath.c_str())) {
          failed = true;
          return false;
        }
        committed = true;
        return true;
      }
    };

    uint32_t srcSize = 0;
    uint32_t srcMtime = 0;
    if (!statSourceLua(relPath, srcSize, srcMtime)) return nullptr;
    const std::string cachePath = scriptCachePathFor(relPath);
    if (cachePath.empty()) return nullptr;
    const std::string cacheDir = manifest_.rootDir + "/.cache";
    if (!Storage.ensureDirectoryExists(cacheDir.c_str())) return nullptr;

    auto writer = makeUniqueNoThrow<HalFileCacheWriter>();
    if (!writer) return nullptr;
    writer->dstPath = cachePath;
    writer->tmpPath = cachePath + ".tmp";
    if (!Storage.openFileForWrite("XTAPP", writer->tmpPath, writer->file)) return nullptr;
    const LuacCacheHeader hdr{kLuacCacheMagic, abiTag, srcSize, srcMtime};
    if (!writer->write(&hdr, sizeof(hdr))) return nullptr;
    return writer;
  }

  bool loadStateJson(std::string& out) override {
    const std::string p = manifest_.rootDir + "/state.json";
    if (Storage.readFileToString("XTAPP", p, MAX_STATE_BYTES, out)) return true;
    return Storage.readFileToString("XTAPP", p + ".bak", MAX_STATE_BYTES, out);
  }

  bool saveStateJson(const std::string& json) override {
    if (json.size() > MAX_STATE_BYTES) return false;
    return writeAtomicFile(manifest_.rootDir + "/state.json", json);
  }

  bool encodeQr(const std::string& text, xtapp::XtQrBitmap& out) override {
    const uint8_t version = QrUtils::selectVersionForBytes(text.size());
    if (version == 0) return false;
    const uint32_t bufSize = qrcode_getBufferSize(version);
    auto buf = makeUniqueNoThrow<uint8_t[]>(bufSize);
    if (!buf) return false;
    QRCode qr;
    if (qrcode_initBytes(&qr, buf.get(), version, ECC_LOW,
                         const_cast<uint8_t*>(reinterpret_cast<const uint8_t*>(text.data())),
                         static_cast<uint16_t>(text.size())) != 0) {
      return false;
    }
    out.width = qr.size;
    out.height = qr.size;
    out.modules.assign(static_cast<size_t>(qr.size) * static_cast<size_t>(qr.size), 0);
    for (uint8_t cy = 0; cy < qr.size; ++cy) {
      for (uint8_t cx = 0; cx < qr.size; ++cx) {
        if (qrcode_getModule(&qr, cx, cy)) {
          out.modules[static_cast<size_t>(cy) * qr.size + cx] = 1;
        }
      }
    }
    return true;
  }

  bool httpRequest(const xtapp::XtHttpRequest& req, xtapp::XtHttpResponse& resp) override {
    if (!manifest_.permNet) {
      resp.error = "permission_denied";
      return false;
    }
    if (WiFi.status() != WL_CONNECTED) {
      resp.error = "no_network";
      return false;
    }
    String bodyOut;
    pluginhttp::Headers respHeaders;
    const int status = pluginhttp::request(nullptr, req.url, req.method, req.body, req.headers, bodyOut,
                                           XTAPP_HTTP_MAX_BYTES, &respHeaders);
    if (status < 0) {
      resp.error = "request_failed";
      return false;
    }
    resp.status = status;
    resp.body.assign(bodyOut.c_str(), bodyOut.length());
    resp.headers = std::move(respHeaders);
    return true;
  }

  xtapp::XtWifiStatus wifiStatus() const override {
    xtapp::XtWifiStatus ws;
    ws.connected = (WiFi.status() == WL_CONNECTED);
    if (ws.connected) {
      ws.ssid = WiFi.SSID().c_str();
      ws.rssi = WiFi.RSSI();
      ws.ip = WiFi.localIP().toString().c_str();
    }
    const auto summaries = WIFI_STORE.getCredentialSummaries();
    ws.savedSsids.reserve(summaries.size());
    for (const auto& s : summaries) {
      if (!s.ssid.empty()) ws.savedSsids.push_back(s.ssid);
    }
    return ws;
  }

  bool connectWifi(const uint32_t timeoutMs) override {
    if (!manifest_.permNet) return false;
    if (WiFi.status() == WL_CONNECTED) return true;
    const size_t count = WIFI_STORE.getCredentialCount();
    if (count == 0) return false;

    std::vector<WifiCredential> ordered;
    const std::string lastSsid = WIFI_STORE.getLastConnectedSsid();
    if (!lastSsid.empty()) {
      if (auto c = WIFI_STORE.findCredential(lastSsid)) ordered.push_back(*c);
    }
    for (size_t i = 0; i < count; ++i) {
      if (auto c = WIFI_STORE.getCredentialAt(i)) {
        if (c->ssid != lastSsid) ordered.push_back(*c);
      }
    }
    if (ordered.empty()) return false;

    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    wifiActivatedByApp_ = true;
    const uint32_t deadline = ::millis() + std::min<uint32_t>(timeoutMs, 12000u);
    for (const auto& cred : ordered) {
      if (static_cast<int32_t>(deadline - ::millis()) <= 0) break;
      if (cred.password.empty()) {
        WiFi.begin(cred.ssid.c_str());
      } else {
        WiFi.begin(cred.ssid.c_str(), cred.password.c_str());
      }
      const uint32_t attemptEnd = std::min<uint32_t>(deadline, ::millis() + 6500u);
      while (WiFi.status() != WL_CONNECTED && static_cast<int32_t>(attemptEnd - ::millis()) > 0) {
        delay(120);
      }
      if (WiFi.status() == WL_CONNECTED) {
        WIFI_STORE.setLastConnectedSsid(cred.ssid);
        return true;
      }
      WiFi.disconnect(false);
    }
    return false;
  }

  xtapp::XtReaderSummary readerSummary() const override {
    xtapp::XtReaderSummary out;
    auto summary = makeUniqueNoThrow<readingstats::Summary>();
    if (summary && readingstats::loadFromSd(*summary)) {
      out.streakDays = summary->currentStreak;
      out.longestStreakDays = summary->longestStreak;
      out.totalSec = summary->totalSeconds;
      out.todaySec = summary->todaySeconds;
      out.weekSec = summary->weekSeconds;
      out.monthSec = summary->monthSeconds;
      out.yearSec = summary->yearSeconds;
      out.pagesRead = summary->pagesRead;
      out.wordsRead = summary->wordsRead;
      out.avgWpm = summary->avgWpm;
      out.pagesPerHour = summary->pagesPerHour;
      out.activeDays = summary->activeDays;
      out.goalMinutes = summary->goalMinutes;
      out.sessions = summary->sessions;
      if (summary->current.title[0]) {
        out.hasCurrent = true;
        out.current.title = summary->current.title;
        out.current.percent = summary->current.progressBp / 100;
        out.current.readSec = summary->current.seconds;
        out.current.avgWpm = summary->current.avgWpm;
        out.current.secondsLeft = summary->current.secondsLeft;
        out.current.format = "epub";
      }
    }
    const auto& recent = RECENT_BOOKS.getBooks();
    out.booksCount = static_cast<uint32_t>(recent.size());
    if (!recent.empty()) {
      out.hasCurrent = true;
      out.current.id = recent[0].path;
      if (out.current.title.empty()) out.current.title = recent[0].title;
      out.current.author = recent[0].author;
      if (out.current.format.empty()) out.current.format = "epub";
    }
    return out;
  }

  std::vector<xtapp::XtReaderBook> readerBooks() const override {
    std::vector<xtapp::XtReaderBook> out;
    auto summary = makeUniqueNoThrow<readingstats::Summary>();
    const bool hasStats = summary && readingstats::loadFromSd(*summary);
    if (hasStats) {
      for (uint8_t i = 0; i < summary->topCount; ++i) {
        const auto& tb = summary->top[i];
        if (!tb.title[0]) continue;
        xtapp::XtReaderBook item;
        item.title = tb.title;
        item.percent = tb.progressBp / 100;
        item.readSec = tb.seconds;
        item.avgWpm = tb.avgWpm;
        item.secondsLeft = tb.secondsLeft;
        item.format = "epub";
        out.push_back(std::move(item));
      }
    }
    const auto& recent = RECENT_BOOKS.getBooks();
    for (const auto& b : recent) {
      bool matched = false;
      for (auto& existing : out) {
        if (existing.title == b.title) {
          if (existing.id.empty()) existing.id = b.path;
          if (existing.author.empty()) existing.author = b.author;
          matched = true;
          break;
        }
      }
      if (!matched && out.size() < 8) {
        xtapp::XtReaderBook item;
        item.id = b.path;
        item.title = b.title;
        item.author = b.author;
        item.format = "epub";
        out.push_back(std::move(item));
      }
    }
    return out;
  }

  bool isDefaultLockscreen(const std::string& appId) const override {
    xtapp::XtLockscreenSelection sel;
    return xtapp::loadLockscreenSelection(sel) && sel.appId == appId;
  }

  bool setDefaultLockscreen(const std::string& appId, const uint32_t intervalSec) override {
    if (!xtapp::saveLockscreenSelection({appId, intervalSec})) return false;
    if (SETTINGS.sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::DASHBOARD_SLEEP) {
      SETTINGS.sleepScreen = CrossPointSettings::SLEEP_SCREEN_MODE::DASHBOARD_SLEEP;
      SETTINGS.saveToFile();
    }
    return true;
  }

  bool clearDefaultLockscreen(const std::string& appId) override {
    xtapp::XtLockscreenSelection sel;
    if (xtapp::loadLockscreenSelection(sel) && sel.appId == appId) {
      return xtapp::clearLockscreenSelection();
    }
    return true;
  }

  bool hasImu() const override {
#ifndef SIMULATOR
    return halTiltSensor.isAvailable();
#else
    return false;
#endif
  }

  bool pollShake(float& ax, float& ay, float& az) override {
    ax = 0.0f;
    ay = 0.0f;
    az = -1.0f;
#ifndef SIMULATOR
    if (!imuAcquired_) {
      imuAcquired_ = halTiltSensor.acquireAppSensor();
      if (!imuAcquired_) return false;
    }
    if (!halTiltSensor.readAccel(ax, ay, az)) return false;
    const float mag = std::sqrt(ax * ax + ay * ay + az * az);
    float delta = 0.0f;
    if (hasPrevAccel_) {
      const float dx = ax - prevAx_;
      const float dy = ay - prevAy_;
      const float dz = az - prevAz_;
      delta = std::sqrt(dx * dx + dy * dy + dz * dz);
    }
    prevAx_ = ax;
    prevAy_ = ay;
    prevAz_ = az;
    hasPrevAccel_ = true;
    const unsigned long now = millis();
    if ((mag > 1.72f || delta > 0.95f) && (now - lastShakeMs_ >= 750u)) {
      lastShakeMs_ = now;
      return true;
    }
#endif
    return false;
  }

  ~SharedEsp32Platform() override {
#ifndef SIMULATOR
    if (imuAcquired_) {
      halTiltSensor.releaseAppSensor();
      imuAcquired_ = false;
    }
    if (disconnectWifiOnDestroy_ && wifiActivatedByApp_) {
      WiFi.disconnect(true);
      WiFi.mode(WIFI_OFF);
      wifiActivatedByApp_ = false;
    }
#endif
  }

  void setOrientation(const std::string& orient) override {
    if (orient == "landscape") {
      renderer_.setOrientation(GfxRenderer::Orientation::LandscapeClockwise);
    } else {
      renderer_.setOrientation(GfxRenderer::Orientation::Portrait);
    }
  }

  void logMessage(const std::string& msg) override { LOG_INF("XTAPP", "[%s] %s", manifest_.id.c_str(), msg.c_str()); }

 protected:
  GfxRenderer& renderer_;
  xtapp::XtAppManifest manifest_;
  int viewW_;
  int viewH_;
  int offsetX_;
  int offsetY_;
  bool pointerCap_;
  bool disconnectWifiOnDestroy_ = false;
  bool wifiActivatedByApp_ = false;
  bool imuAcquired_ = false;
  bool hasPrevAccel_ = false;
  float prevAx_ = 0.0f;
  float prevAy_ = 0.0f;
  float prevAz_ = -1.0f;
  unsigned long lastShakeMs_ = 0;

  std::string filesDir() const { return manifest_.rootDir + "/files"; }
  std::string dataDir() const { return manifest_.rootDir + "/data"; }
};

}  // namespace

class XtAppActivity::Esp32Platform final : public SharedEsp32Platform {
 public:
  Esp32Platform(XtAppActivity& owner, GfxRenderer& renderer, const xtapp::XtAppManifest& manifest, int viewW, int viewH,
                int offsetX, int offsetY, bool pointerCap)
      : SharedEsp32Platform(renderer, manifest, viewW, viewH, offsetX, offsetY, pointerCap), owner_(owner) {}

  void requestTextInput(const std::string& title, const std::string& initialText, const size_t maxBytes,
                        const int token) override {
    owner_.pendingText_ = {true, token, title, initialText, maxBytes};
  }

  void requestConfirm(const std::string& title, const std::string& text, const int token) override {
    owner_.pendingConfirm_ = {true, token, title, text};
  }

  void showToast(const std::string& msg) override {
    owner_.toastMsg_ = msg;
    owner_.toastUntilMs_ = ::millis() + TOAST_DURATION_MS;
  }

 private:
  XtAppActivity& owner_;
};

XtAppActivity::XtAppActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, xtapp::XtAppManifest manifest)
    : Activity("XtApp", renderer, mappedInput), manifest_(std::move(manifest)) {}

XtAppActivity::~XtAppActivity() = default;

bool XtAppActivity::supportsVirtualCursor() const {
  if (mappedInput.hasTouch()) return false;
  // Native CrossDeck apps and X3 PORT apps implement direct keypress controls
  // and do not need the virtual cursor toggle or button-hint chrome.
  if (manifest_.author == "CrossDeck" || manifest_.author == "CrossDeck X3 PORT") {
    return false;
  }
  return true;
}

void XtAppActivity::onEnter() {
  Activity::onEnter();
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);

  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  const bool useCursorUi = supportsVirtualCursor();
  const int bottomChrome = useCursorUi ? UITheme::getInstance().getMetrics().buttonHintsHeight : 0;
  viewW_ = std::min(480, screenW);
  viewH_ = std::min(800, std::max(200, screenH - bottomChrome));
  offsetX_ = std::max(0, (screenW - viewW_) / 2);
  offsetY_ = std::max(0, (screenH - bottomChrome - viewH_) / 2);
  cursorX_ = viewW_ / 2;
  cursorY_ = viewH_ / 2;
  drawnCursorX_ = cursorX_;
  drawnCursorY_ = cursorY_;
  cursorMode_ = false;
  heldDir_ = 0;
  dirHoldStartMs_ = 0;
  lastDirStepMs_ = 0;
  cursorOnlyRedraw_ = false;
  cursorPatchValid_ = false;
  cursorPatchBuf_.reset();
  cursorPatchSize_ = 0;
  backHeldSinceMs_ = 0;
  backLongTriggered_ = false;
  confirmPressed_ = false;
  confirmLongHandled_ = false;
  touchActive_ = false;
  fatalError_.clear();
  if (useCursorUi) {
    toastMsg_ = "Power: Cursor / Swipe  ·  Hold Back: Quit";
    toastUntilMs_ = ::millis() + TOAST_DURATION_MS;
  } else {
    toastMsg_.clear();
    toastUntilMs_ = 0;
  }

  // Release rebuildable caches (SD fonts, glyph/shaping caches, XTApp registry)
  // before starting Lua on ESP32-C3 so the app gets maximum contiguous SRAM.
  if (auto* fcm = renderer.getFontCacheManager()) {
    fcm->releaseSdFontCaches();
  }
  freeink::MemoryManager::instance().ensureFree(static_cast<size_t>(-1));
  AppRegistry::instance().clearXtCache();

  platform_ = makeUniqueNoThrow<Esp32Platform>(*this, renderer, manifest_, viewW_, viewH_, offsetX_, offsetY_,
                                               /*pointerCap=*/(mappedInput.hasTouch() || useCursorUi));
  if (!platform_) {
    fatalError_ = appendXtHeapDiag("Out of memory starting XTApp platform", nullptr);
    requestUpdate();
    return;
  }

  xtapp::XtHostLimits limits;
  limits.memoryLimitBytes = computeXtAppLuaMemLimit();
  host_ = makeUniqueNoThrow<xtapp::XtAppHost>(*platform_, manifest_, limits);
  if (!host_) {
    fatalError_ = appendXtHeapDiag("Out of memory starting Lua runtime", nullptr);
    requestUpdate();
    return;
  }

  if (!host_->start()) {
    fatalError_ = appendXtHeapDiag(host_->lastError(), host_.get());
    LOG_ERR("XTAPP", "Failed to start '%s': %s", manifest_.id.c_str(), fatalError_.c_str());
  }
  requestUpdate();
}

void XtAppActivity::onExit() {
  if (host_) {
    host_->stop();
    host_.reset();
  }
  platform_.reset();
  Activity::onExit();
}

void XtAppActivity::launchPendingPrompts() {
  if (pendingText_.active) {
    auto p = std::move(pendingText_);
    pendingText_ = PendingTextPrompt{};
    auto kb = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, p.title, p.initial, p.maxBytes,
                                                       InputType::Text);
    if (!kb) {
      if (host_) host_->deliverTextResult(p.token, false, "");
      requestUpdate();
      return;
    }
    const int token = p.token;
    startActivityForResult(std::move(kb), [this, token](const ActivityResult& res) {
      std::string out;
      if (!res.isCancelled && std::holds_alternative<KeyboardResult>(res.data)) {
        out = std::get<KeyboardResult>(res.data).text;
      }
      if (host_) {
        RenderLock lock(*this);
        host_->deliverTextResult(token, !res.isCancelled, out);
      }
      requestUpdate();
    });
    return;
  }

  if (pendingConfirm_.active) {
    auto p = std::move(pendingConfirm_);
    pendingConfirm_ = PendingConfirmPrompt{};
    auto dlg = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, p.title, p.text);
    if (!dlg) {
      if (host_) host_->deliverConfirmResult(p.token, false);
      requestUpdate();
      return;
    }
    const int token = p.token;
    startActivityForResult(std::move(dlg), [this, token](const ActivityResult& res) {
      if (host_) {
        RenderLock lock(*this);
        host_->deliverConfirmResult(token, !res.isCancelled);
      }
      requestUpdate();
    });
  }
}

bool XtAppActivity::handleTouchInput() {
  if (!mappedInput.hasTouch() || !host_ || !host_->isRunning()) return false;
  bool acted = false;

  int sx = 0, sy = 0;
  const auto swipe = mappedInput.wasSwipe(&sx, &sy);
  if (swipe != MappedInputManager::SwipeDir::None) {
    xtapp::XtInputEvent ev;
    ev.type = xtapp::XtInputEvent::Type::Pointer;
    ev.phase = "up";
    ev.x = std::clamp(sx - offsetX_, 0, viewW_ - 1);
    ev.y = std::clamp(sy - offsetY_, 0, viewH_ - 1);
    ev.downX = ev.x;
    ev.downY = ev.y;
    switch (swipe) {
      case MappedInputManager::SwipeDir::Left:
        ev.gesture = "swipe_left";
        break;
      case MappedInputManager::SwipeDir::Right:
        ev.gesture = "swipe_right";
        break;
      case MappedInputManager::SwipeDir::Up:
        ev.gesture = "swipe_up";
        break;
      case MappedInputManager::SwipeDir::Down:
        ev.gesture = "swipe_down";
        break;
      default:
        break;
    }
    touchActive_ = false;
    host_->handleInput(ev);
    return true;
  }

  if (mappedInput.wasScreenLongPress(sx, sy)) {
    xtapp::XtInputEvent ev;
    ev.type = xtapp::XtInputEvent::Type::Pointer;
    ev.phase = "hold";
    ev.gesture = "long";
    ev.x = std::clamp(sx - offsetX_, 0, viewW_ - 1);
    ev.y = std::clamp(sy - offsetY_, 0, viewH_ - 1);
    ev.downX = touchDownX_;
    ev.downY = touchDownY_;
    host_->handleInput(ev);
    touchActive_ = false;
    return true;
  }

  if (mappedInput.wasScreenTouchPressed(sx, sy)) {
    const int vx = std::clamp(sx - offsetX_, 0, viewW_ - 1);
    const int vy = std::clamp(sy - offsetY_, 0, viewH_ - 1);
    touchDownX_ = vx;
    touchDownY_ = vy;
    lastMoveX_ = vx;
    lastMoveY_ = vy;
    touchActive_ = true;
    xtapp::XtInputEvent ev;
    ev.type = xtapp::XtInputEvent::Type::Pointer;
    ev.phase = "down";
    ev.x = vx;
    ev.y = vy;
    ev.downX = vx;
    ev.downY = vy;
    host_->handleInput(ev);
    acted = true;
  } else if (touchActive_ && mappedInput.isScreenTouchHeld(sx, sy)) {
    const int vx = std::clamp(sx - offsetX_, 0, viewW_ - 1);
    const int vy = std::clamp(sy - offsetY_, 0, viewH_ - 1);
    if (std::abs(vx - lastMoveX_) >= 4 || std::abs(vy - lastMoveY_) >= 4) {
      lastMoveX_ = vx;
      lastMoveY_ = vy;
      xtapp::XtInputEvent ev;
      ev.type = xtapp::XtInputEvent::Type::Pointer;
      ev.phase = "move";
      ev.x = vx;
      ev.y = vy;
      ev.downX = touchDownX_;
      ev.downY = touchDownY_;
      host_->handleInput(ev);
      acted = true;
    }
  }

  if (mappedInput.wasScreenTapped(sx, sy)) {
    const int vx = std::clamp(sx - offsetX_, 0, viewW_ - 1);
    const int vy = std::clamp(sy - offsetY_, 0, viewH_ - 1);
    xtapp::XtInputEvent ev;
    ev.type = xtapp::XtInputEvent::Type::Pointer;
    ev.phase = "up";
    ev.gesture = "tap";
    ev.x = vx;
    ev.y = vy;
    ev.downX = touchDownX_;
    ev.downY = touchDownY_;
    touchActive_ = false;
    host_->handleInput(ev);
    return true;
  }

  if (touchActive_ && mappedInput.wasScreenTouchReleased()) {
    xtapp::XtInputEvent ev;
    ev.type = xtapp::XtInputEvent::Type::Pointer;
    ev.phase = "up";
    ev.x = lastMoveX_;
    ev.y = lastMoveY_;
    ev.downX = touchDownX_;
    ev.downY = touchDownY_;
    touchActive_ = false;
    host_->handleInput(ev);
    acted = true;
  }

  return acted;
}

void XtAppActivity::dispatchDirectionKey(const char* keyName, const char* swipeGesture) {
  if (!host_ || !host_->isRunning()) return;
  host_->clearDirty();

  xtapp::XtInputEvent keyEv;
  keyEv.type = xtapp::XtInputEvent::Type::Key;
  keyEv.phase = "down";
  keyEv.key = keyName;
  const bool handled = host_->handleInput(keyEv);

  // For touch-only Licorice apps, if the app ignored the key (or accepted without updating),
  // synthesize a pointer swipe so swipe-based games play naturally with buttons on X3/X4.
  if (supportsVirtualCursor() && (!handled || !host_->isDirty())) {
    xtapp::XtInputEvent swipeEv;
    swipeEv.type = xtapp::XtInputEvent::Type::Pointer;
    swipeEv.phase = "up";
    swipeEv.gesture = swipeGesture;
    swipeEv.x = viewW_ / 2;
    swipeEv.y = viewH_ / 2;
    swipeEv.downX = swipeEv.x;
    swipeEv.downY = swipeEv.y;
    host_->handleInput(swipeEv);
  }
}

bool XtAppActivity::handleButtonInput() {
  const unsigned long now = ::millis();

  // Un-overrideable Hold Back (1.2 s) always saves state and exits cleanly.
  if (mappedInput.isPressed(MappedInputManager::Button::Back)) {
    if (backHeldSinceMs_ == 0) backHeldSinceMs_ = now;
    if (!backLongTriggered_ && (now - backHeldSinceMs_) >= HOLD_BACK_EXIT_MS) {
      backLongTriggered_ = true;
      mappedInput.suppressNextBackRelease();
      finish();
      return false;
    }
  } else {
    backHeldSinceMs_ = 0;
  }

  if (!fatalError_.empty()) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back) && !backLongTriggered_) {
      finish();
    }
    return false;
  }

  if (!host_ || !host_->isRunning()) return false;

  // Toggle Virtual Cursor mode via Power short-click or Hold Confirm (0.5 s) on touch-only Licorice apps.
  if (supportsVirtualCursor() && mappedInput.wasPowerSingleClick()) {
    mappedInput.consumePowerGesture();
    cursorMode_ = !cursorMode_;
    heldDir_ = 0;
    cursorOnlyRedraw_ = false;
    cursorPatchValid_ = false;
    toastMsg_ = cursorMode_ ? "Cursor Mode (Tap / Hold arrows)" : "Swipe / D-Pad Mode";
    toastUntilMs_ = now + 1400;
    return true;
  }

  if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
    confirmPressed_ = true;
    confirmLongHandled_ = false;
    confirmDownMs_ = now;
  }
  if (confirmPressed_ && mappedInput.isPressed(MappedInputManager::Button::Confirm)) {
    if (!confirmLongHandled_ && supportsVirtualCursor() && (now - confirmDownMs_) >= HOLD_CONFIRM_CURSOR_MS) {
      confirmLongHandled_ = true;
      cursorMode_ = !cursorMode_;
      heldDir_ = 0;
      cursorOnlyRedraw_ = false;
      cursorPatchValid_ = false;
      toastMsg_ = cursorMode_ ? "Cursor Mode (Tap / Hold arrows)" : "Swipe / D-Pad Mode";
      toastUntilMs_ = now + 1400;
      return true;
    }
  }

  const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
  const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
  const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
  const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);

  if (cursorMode_) {
    auto stepCursor = [&](const int8_t dir, const int stepPx) -> bool {
      const int prevX = cursorX_;
      const int prevY = cursorY_;
      if (dir == 1) cursorY_ = std::max(4, cursorY_ - stepPx);
      else if (dir == 2) cursorY_ = std::min(viewH_ - 4, cursorY_ + stepPx);
      else if (dir == 3) cursorX_ = std::max(4, cursorX_ - stepPx);
      else if (dir == 4) cursorX_ = std::min(viewW_ - 4, cursorX_ + stepPx);
      return cursorX_ != prevX || cursorY_ != prevY;
    };

    // Detect fresh press or active held directional button.
    int8_t pressedDir = 0;
    if (mappedInput.wasPressed(navUp)) pressedDir = 1;
    else if (mappedInput.wasPressed(navDown)) pressedDir = 2;
    else if (mappedInput.wasPressed(navLeft)) pressedDir = 3;
    else if (mappedInput.wasPressed(navRight)) pressedDir = 4;

    if (pressedDir != 0) {
      heldDir_ = pressedDir;
      dirHoldStartMs_ = now;
      lastDirStepMs_ = now;
      if (stepCursor(pressedDir, CURSOR_TAP_STEP_PX)) {
        cursorOnlyRedraw_ = cursorPatchValid_;
        return true;
      }
      return false;
    }

    int8_t activeDir = 0;
    if (mappedInput.isPressed(navUp)) activeDir = 1;
    else if (mappedInput.isPressed(navDown)) activeDir = 2;
    else if (mappedInput.isPressed(navLeft)) activeDir = 3;
    else if (mappedInput.isPressed(navRight)) activeDir = 4;

    if (activeDir != 0) {
      if (activeDir != heldDir_) {
        heldDir_ = activeDir;
        dirHoldStartMs_ = now;
        lastDirStepMs_ = now;
      }
      const unsigned long heldMs = now - dirHoldStartMs_;
      if (heldMs >= CURSOR_HOLD_INITIAL_DELAY_MS && (now - lastDirStepMs_) >= CURSOR_HOLD_REPEAT_MS) {
        // Smooth 3-tier speed ramp synchronized with ~85 ms ultra refresh so every
        // jump is visible live without queuing lag or overshooting on release.
        int stepPx = 22;
        if (heldMs >= 750) stepPx = 64;
        else if (heldMs >= 350) stepPx = 40;
        lastDirStepMs_ = now;
        if (stepCursor(activeDir, stepPx)) {
          cursorOnlyRedraw_ = cursorPatchValid_;
          return true;
        }
      }
    } else {
      heldDir_ = 0;
    }

    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      const bool wasLong = confirmLongHandled_;
      confirmPressed_ = false;
      confirmLongHandled_ = false;
      if (!wasLong) {
        cursorOnlyRedraw_ = false;
        cursorPatchValid_ = false;
        xtapp::XtInputEvent downEv;
        downEv.type = xtapp::XtInputEvent::Type::Pointer;
        downEv.phase = "down";
        downEv.x = cursorX_;
        downEv.y = cursorY_;
        downEv.downX = cursorX_;
        downEv.downY = cursorY_;
        host_->handleInput(downEv);

        xtapp::XtInputEvent upEv = downEv;
        upEv.phase = "up";
        upEv.gesture = "tap";
        host_->handleInput(upEv);
        return true;
      }
    }

    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      if (backLongTriggered_) {
        backLongTriggered_ = false;
        return false;
      }
      cursorMode_ = false;
      heldDir_ = 0;
      cursorOnlyRedraw_ = false;
      cursorPatchValid_ = false;
      return true;
    }
    return false;
  }

  // D-Pad / Swipe Mode
  if (mappedInput.wasPressed(navUp)) {
    dispatchDirectionKey("up", "swipe_up");
    return true;
  }
  if (mappedInput.wasPressed(navDown)) {
    dispatchDirectionKey("down", "swipe_down");
    return true;
  }
  if (mappedInput.wasPressed(navLeft)) {
    dispatchDirectionKey("left", "swipe_left");
    return true;
  }
  if (mappedInput.wasPressed(navRight)) {
    dispatchDirectionKey("right", "swipe_right");
    return true;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    const bool wasLong = confirmLongHandled_;
    confirmPressed_ = false;
    confirmLongHandled_ = false;
    if (!wasLong) {
      xtapp::XtInputEvent ev;
      ev.type = xtapp::XtInputEvent::Type::Key;
      ev.phase = "down";
      ev.key = "ok";
      host_->handleInput(ev);
      return true;
    }
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (backLongTriggered_) {
      backLongTriggered_ = false;
      return false;
    }
    xtapp::XtInputEvent ev;
    ev.type = xtapp::XtInputEvent::Type::Key;
    ev.phase = "up";
    ev.key = "back";
    const bool handled = host_->handleInput(ev);
    if (!handled) {
      finish();
      return false;
    }
    return true;
  }

  return false;
}

void XtAppActivity::loop() {
  if (pendingText_.active || pendingConfirm_.active) {
    launchPendingPrompts();
    return;
  }

  bool needsRender = false;
  {
    RenderLock lock(*this);
    if (handleTouchInput()) {
      cursorOnlyRedraw_ = false;
      needsRender = true;
    }
    if (handleButtonInput()) needsRender = true;
    if (host_ && host_->isRunning()) {
      if (host_->pollTimers()) {
        cursorOnlyRedraw_ = false;
        needsRender = true;
      }
      if (host_->isDirty()) {
        cursorOnlyRedraw_ = false;
        needsRender = true;
      }
      if (host_->quitRequested()) {
        finish();
        return;
      }
    }
    if (!toastMsg_.empty() && ::millis() >= toastUntilMs_) {
      toastMsg_.clear();
      cursorOnlyRedraw_ = false;
      needsRender = true;
    }
  }

  if (pendingText_.active || pendingConfirm_.active) {
    launchPendingPrompts();
    return;
  }

  if (needsRender) {
    // Wait for cursor-only updates synchronously so rapid hold repeats never stack up or lag.
    if (cursorOnlyRedraw_) {
      requestUpdateAndWait();
    } else {
      requestUpdate();
    }
  }
}

void XtAppActivity::saveCursorPatch(const int logicalX, const int logicalY) {
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  const int x0 = std::max(0, logicalX - CURSOR_PATCH_HALF_PX);
  const int y0 = std::max(0, logicalY - CURSOR_PATCH_HALF_PX);
  const int x1 = std::min(screenW, logicalX + CURSOR_PATCH_HALF_PX + 1);
  const int y1 = std::min(screenH, logicalY + CURSOR_PATCH_HALF_PX + 1);
  const int w = x1 - x0;
  const int h = y1 - y0;
  if (w <= 0 || h <= 0) {
    cursorPatchValid_ = false;
    return;
  }
  const size_t needed = renderer.getRegionByteSize(x0, y0, w, h);
  if (needed == 0) {
    cursorPatchValid_ = false;
    return;
  }
  if (!cursorPatchBuf_ || cursorPatchSize_ < needed) {
    cursorPatchBuf_ = makeUniqueNoThrow<uint8_t[]>(needed);
    cursorPatchSize_ = cursorPatchBuf_ ? needed : 0;
  }
  if (!cursorPatchBuf_) {
    cursorPatchValid_ = false;
    return;
  }
  cursorPatchValid_ = renderer.copyRegionToBuffer(x0, y0, w, h, cursorPatchBuf_.get(), cursorPatchSize_);
  cursorPatchX_ = x0;
  cursorPatchY_ = y0;
  cursorPatchW_ = w;
  cursorPatchH_ = h;
}

void XtAppActivity::restoreCursorPatch() {
  if (!cursorPatchValid_ || !cursorPatchBuf_) return;
  renderer.copyBufferToRegion(cursorPatchX_, cursorPatchY_, cursorPatchW_, cursorPatchH_, cursorPatchBuf_.get(),
                              cursorPatchSize_);
}

void XtAppActivity::drawCursorGlyphAt(const int cx, const int cy) const {
  // High-contrast crosshair + pointer tip readable on both white and black backgrounds.
  renderer.fillRect(cx - 10, cy - 2, 21, 5, false);
  renderer.fillRect(cx - 2, cy - 10, 5, 21, false);
  renderer.drawLine(cx - 9, cy, cx + 9, cy, 1, true);
  renderer.drawLine(cx, cy - 9, cx, cy + 9, 1, true);
  renderer.drawRect(cx - 4, cy - 4, 9, 9, 1, true);
}

void XtAppActivity::drawPowerModeHint() const {
  if (!supportsVirtualCursor()) return;
  const int screenW = renderer.getScreenWidth();
  // On X3 (528px), sit cleanly in the 24px right margin near the physical Power button
  // above the side button hint (y=155). On narrower 480px screens, hug top-right edge.
  const int pillW = 22;
  const int pillH = 44;
  const int px = screenW - pillW - 1;
  const int py = 46;

  if (cursorMode_) {
    // Solid dark pill with crisp white pointer arrow icon
    renderer.fillRoundedRect(px, py, pillW, pillH, 5, Color::Black);
    renderer.drawText(SMALL_FONT_ID, px + 6, py + 2, "P", false, EpdFontFamily::BOLD);
    // Crisp white cursor pointer arrow centered in lower half
    const int ax = px + 6;
    const int ay = py + 22;
    for (int row = 0; row < 12; ++row) {
      const int span = (row <= 8) ? (row + 1) : (row == 9 ? 4 : 3);
      for (int dx = 0; dx < span; ++dx) {
        renderer.drawPixel(ax + dx, ay + row, false);
      }
    }
    renderer.drawLine(ax + 4, ay + 9, ax + 7, ay + 15, 2, false);
  } else {
    // Crisp white outlined pill with black 4-way swipe arrows icon
    renderer.fillRoundedRect(px, py, pillW, pillH, 5, Color::White);
    renderer.drawRoundedRect(px, py, pillW, pillH, 1, 5, true);
    renderer.drawText(SMALL_FONT_ID, px + 6, py + 2, "P", true, EpdFontFamily::BOLD);
    // 4-way swipe cross with tiny arrowheads centered at (cx, cy)
    const int cx = px + pillW / 2;
    const int cy = py + 31;
    renderer.drawLine(cx, cy - 7, cx, cy + 7, 1, true);
    renderer.drawLine(cx - 7, cy, cx + 7, cy, 1, true);
    // Up / Down / Left / Right tips
    renderer.drawLine(cx - 2, cy - 5, cx, cy - 7, 1, true);
    renderer.drawLine(cx + 2, cy - 5, cx, cy - 7, 1, true);
    renderer.drawLine(cx - 2, cy + 5, cx, cy + 7, 1, true);
    renderer.drawLine(cx + 2, cy + 5, cx, cy + 7, 1, true);
    renderer.drawLine(cx - 5, cy - 2, cx - 7, cy, 1, true);
    renderer.drawLine(cx - 5, cy + 2, cx - 7, cy, 1, true);
    renderer.drawLine(cx + 5, cy - 2, cx + 7, cy, 1, true);
    renderer.drawLine(cx + 5, cy + 2, cx + 7, cy, 1, true);
  }
}

void XtAppActivity::drawControlHints() const {
  if (!supportsVirtualCursor()) return;
  const auto hints = mappedInput.mapDirectionalMenuHints(cursorMode_ ? "Exit" : "Back", cursorMode_ ? "Tap" : "OK",
                                                         "^", "v", "<", ">");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  drawPowerModeHint();
}

void XtAppActivity::drawToastBanner() const {
  if (toastMsg_.empty()) return;
  const int maxW = viewW_ - 32;
  const std::string clipped = renderer.truncatedText(SMALL_FONT_ID, toastMsg_.c_str(), maxW);
  const int tw = renderer.getTextWidth(SMALL_FONT_ID, clipped.c_str());
  const int bw = tw + 24;
  const int bh = renderer.getLineHeight(SMALL_FONT_ID) + 10;
  const int bx = offsetX_ + (viewW_ - bw) / 2;
  const int by = offsetY_ + viewH_ - bh - 8;
  renderer.fillRoundedRect(bx, by, bw, bh, 8, Color::White);
  renderer.drawRoundedRect(bx, by, bw, bh, 2, 8, true);
  renderer.drawText(SMALL_FONT_ID, bx + 12, by + 5, clipped.c_str(), true, EpdFontFamily::BOLD);
}

void XtAppActivity::render(RenderLock&&) {
  // Fast zero-lag cursor-only path: swap only the tiny 27x27 pixel patch under the cursor
  // without re-running Lua on_draw(), letting Adaptive Ultra refresh in ~85 ms!
  if (cursorOnlyRedraw_ && cursorMode_ && cursorPatchValid_ && fatalError_.empty()) {
    cursorOnlyRedraw_ = false;
    restoreCursorPatch();
    const int cx = offsetX_ + cursorX_;
    const int cy = offsetY_ + cursorY_;
    saveCursorPatch(cx, cy);
    drawCursorGlyphAt(cx, cy);
    drawnCursorX_ = cursorX_;
    drawnCursorY_ = cursorY_;
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    return;
  }

  cursorOnlyRedraw_ = false;
  cursorPatchValid_ = false;
  renderer.clearScreen();

  if (!fatalError_.empty()) {
    const int x = offsetX_ + 24;
    const int w = viewW_ - 48;
    renderer.drawRoundedRect(x, 180, w, 240, 2, 10, true);
    renderer.drawText(UI_12_FONT_ID, x + 16, 200, manifest_.displayName.c_str(), true, EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, x + 16, 240, "XTApp failed to run:", true);
    const auto lines = renderer.wrappedText(SMALL_FONT_ID, fatalError_.c_str(), w - 32, 4);
    int y = 272;
    for (const auto& l : lines) {
      renderer.drawText(SMALL_FONT_ID, x + 16, y, l.c_str(), true);
      y += renderer.getLineHeight(SMALL_FONT_ID) + 2;
    }
    renderer.drawText(SMALL_FONT_ID, x + 16, 388, "Press Back to return to Apps", true, EpdFontFamily::BOLD);
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    return;
  }

  bool fullRefresh = false;
  if (host_ && host_->isRunning()) {
    renderer.setClipRect(offsetX_, offsetY_, viewW_, viewH_);
    if (!host_->draw()) {
      fatalError_ = appendXtHeapDiag(host_->lastError(), host_.get());
    }
    renderer.setClipRect(0, 0, renderer.getScreenWidth(), renderer.getScreenHeight());
    fullRefresh = host_->consumeFullRefreshRequest();
  }

  // Crisp subtle viewport frame on wider screens like X3 (528x792)
  if (offsetX_ > 0) {
    renderer.drawLine(offsetX_ - 1, offsetY_, offsetX_ - 1, offsetY_ + viewH_ - 1, true);
    renderer.drawLine(offsetX_ + viewW_, offsetY_, offsetX_ + viewW_, offsetY_ + viewH_ - 1, true);
  }

  drawControlHints();
  drawToastBanner();

  if (cursorMode_) {
    const int cx = offsetX_ + cursorX_;
    const int cy = offsetY_ + cursorY_;
    saveCursorPatch(cx, cy);
    drawCursorGlyphAt(cx, cy);
    drawnCursorX_ = cursorX_;
    drawnCursorY_ = cursorY_;
  }

  renderer.displayBuffer(fullRefresh ? HalDisplay::FULL_REFRESH : HalDisplay::FAST_REFRESH);
}

namespace {
uint32_t g_lastRenderedLockIntervalSec = 0;
}

uint32_t activeXtAppLockscreenIntervalSec() {
  xtapp::XtLockscreenSelection sel;
  if (!xtapp::loadLockscreenSelection(sel) || sel.appId.empty()) {
    g_lastRenderedLockIntervalSec = 0;
    return 0;
  }
  if (g_lastRenderedLockIntervalSec >= 60u) {
    return g_lastRenderedLockIntervalSec;
  }
  xtapp::XtAppManifest manifest;
  if (xtapp::findAppById(sel.appId, manifest) && manifest.lockscreenEnabled) {
    return std::max<uint32_t>(60u, manifest.lockscreenIntervalSec);
  }
  return std::max<uint32_t>(60u, sel.intervalSec);
}

bool renderActiveXtAppLockscreen(GfxRenderer& renderer, const bool isTimerWake, uint32_t* outNextIntervalSec) {
  xtapp::XtLockscreenSelection sel;
  if (!xtapp::loadLockscreenSelection(sel) || sel.appId.empty()) {
    g_lastRenderedLockIntervalSec = 0;
    return false;
  }

  xtapp::XtAppManifest manifest;
  if (!xtapp::findAppById(sel.appId, manifest) || !manifest.lockscreenEnabled) {
    LOG_ERR("XTAPP", "Configured lockscreen app '%s' not found or disabled", sel.appId.c_str());
    g_lastRenderedLockIntervalSec = 0;
    return false;
  }

  if (xtapp::resolveScriptPath(manifest.rootDir, manifest.lockscreenEntry).empty()) {
    LOG_ERR("XTAPP", "Missing lockscreen entry '%s' for '%s'", manifest.lockscreenEntry.c_str(), manifest.id.c_str());
    g_lastRenderedLockIntervalSec = 0;
    return false;
  }

  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();
  const int viewW = std::min(480, screenW);
  const int viewH = std::min(800, screenH);
  const int offsetX = std::max(0, (screenW - viewW) / 2);
  const int offsetY = std::max(0, (screenH - viewH) / 2);

  renderer.clearScreen();

  if (auto* fcm = renderer.getFontCacheManager()) {
    fcm->releaseSdFontCaches();
  }
  freeink::MemoryManager::instance().ensureFree(static_cast<size_t>(-1));
  AppRegistry::instance().clearXtCache();

  // Scoped platform + VM: destroyed immediately after draw() so heap stays spotless during sleep.
  // disconnectWifiOnDestroy=true ensures any midnight background weather fetch tears Wi-Fi back down cleanly.
  SharedEsp32Platform platform(renderer, manifest, viewW, viewH, offsetX, offsetY, /*pointerCap=*/false,
                               /*disconnectWifiOnDestroy=*/true);
  xtapp::XtHostLimits limits;
  limits.memoryLimitBytes = computeXtAppLuaMemLimit();
  xtapp::XtAppHost host(platform, manifest, limits);
  host.setLockscreenContext(isTimerWake ? "timer" : "sleep", /*netAvailable=*/WIFI_STORE.getCredentialCount() > 0);

  if (!host.start(manifest.lockscreenEntry)) {
    LOG_ERR("XTAPP", "Lockscreen start failed (%s): %s", manifest.id.c_str(), host.lastError().c_str());
    return false;
  }

  renderer.setClipRect(offsetX, offsetY, viewW, viewH);
  const bool ok = host.draw();
  renderer.setClipRect(0, 0, screenW, screenH);
  const uint32_t nextInterval =
      host.requestedLockIntervalSec() > 0 ? host.requestedLockIntervalSec() : std::max<uint32_t>(60u, manifest.lockscreenIntervalSec);
  host.stop();

  if (!ok) {
    LOG_ERR("XTAPP", "Lockscreen draw failed (%s): %s", manifest.id.c_str(), host.lastError().c_str());
    return false;
  }
  g_lastRenderedLockIntervalSec = nextInterval;
  if (outNextIntervalSec) *outNextIntervalSec = nextInterval;
  return true;
}

}  // namespace apps
