#include "AppIcon.h"

#include "CuratedAppIcons.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

#if defined(ESP_PLATFORM)
#include <HalStorage.h>
#include <Memory.h>
#endif

#if __has_include(<PNGdec.h>)
#include <PNGdec.h>
#define APP_ICON_HAS_PNGDEC 1
#else
#define APP_ICON_HAS_PNGDEC 0
#endif

namespace apps {
namespace {

constexpr size_t kMaxIconFileBytes = 32 * 1024;

// 4x4 Bayer ordered dithering thresholds [0..15]
constexpr uint8_t kBayer4[4][4] = {
    {0, 8, 2, 10},
    {12, 4, 14, 6},
    {3, 11, 1, 9},
    {15, 7, 13, 5},
};

uint16_t readLE16(const uint8_t* p) { return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8); }

uint32_t readLE32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

int32_t readLE32S(const uint8_t* p) { return static_cast<int32_t>(readLE32(p)); }

// Crisp 5x7 uppercase A-Z, 0-9, and '?' bitmap glyphs (each row uses top 5 bits: 0x10..0x01).
const uint8_t* glyph5x7(const char c) {
  static constexpr uint8_t kLetters[26][7] = {
      {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11},  // A
      {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E},  // B
      {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E},  // C
      {0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C},  // D
      {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F},  // E
      {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10},  // F
      {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0E},  // G
      {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11},  // H
      {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E},  // I
      {0x07, 0x02, 0x02, 0x02, 0x12, 0x12, 0x0C},  // J
      {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11},  // K
      {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F},  // L
      {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11},  // M
      {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11},  // N
      {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E},  // O
      {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10},  // P
      {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D},  // Q
      {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11},  // R
      {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E},  // S
      {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04},  // T
      {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E},  // U
      {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04},  // V
      {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11},  // W
      {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11},  // X
      {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04},  // Y
      {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F},  // Z
  };
  static constexpr uint8_t kDigits[10][7] = {
      {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E},  // 0
      {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E},  // 1
      {0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F},  // 2
      {0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E},  // 3
      {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02},  // 4
      {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E},  // 5
      {0x0E, 0x10, 0x1E, 0x11, 0x11, 0x11, 0x0E},  // 6
      {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},  // 7
      {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E},  // 8
      {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C},  // 9
  };
  static constexpr uint8_t kQuestion[7] = {0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04};
  if (c >= 'A' && c <= 'Z') return kLetters[c - 'A'];
  if (c >= '0' && c <= '9') return kDigits[c - '0'];
  return kQuestion;
}

char firstMonogramChar(const std::string& title) {
  for (const unsigned char ch : title) {
    if (std::isalnum(ch)) {
      return static_cast<char>(std::toupper(ch));
    }
  }
  return '?';
}

bool lumaToInk(const uint8_t luma, const int dx, const int dy) {
  // Ordered 4x4 Bayer dithering on luminance [0..255]: darker -> ink (true).
  const uint8_t threshold = static_cast<uint8_t>((kBayer4[dy & 3][dx & 3] * 16) + 8);
  return luma < threshold;
}

// Decodes a raw DIB (BITMAPINFOHEADER + optional palette + XOR pixels + optional ICO AND mask).
bool decodeDibToIcon(const uint8_t* dib, const size_t dibLen, const bool isIcoFrame, AppIconBitmap& out) {
  if (!dib || dibLen < 40) return false;
  const uint32_t headerSize = readLE32(dib);
  if (headerSize < 40 || headerSize > dibLen) return false;

  const int32_t rawW = readLE32S(dib + 4);
  const int32_t rawH = readLE32S(dib + 8);
  const uint16_t planes = readLE16(dib + 12);
  const uint16_t bpp = readLE16(dib + 14);
  const uint32_t compression = readLE32(dib + 16);
  const uint32_t colorsUsed = readLE32(dib + 32);

  if (planes != 1 || rawW <= 0 || rawW > 256) return false;
  if (compression != 0 && compression != 3) return false;  // BI_RGB or BI_BITFIELDS
  if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 24 && bpp != 32) return false;

  const bool topDown = (rawH < 0);
  int32_t h = topDown ? -rawH : rawH;
  if (isIcoFrame && h >= 2 && (h % 2) == 0) {
    // ICO DIB headers double biHeight to account for the trailing 1-bit AND mask.
    h /= 2;
  }
  if (h <= 0 || h > 256) return false;

  const uint32_t paletteEntries =
      (bpp <= 8) ? (colorsUsed > 0 ? std::min<uint32_t>(colorsUsed, 256u) : (1u << bpp)) : 0u;
  const size_t paletteOffset = headerSize;
  const size_t paletteBytes = static_cast<size_t>(paletteEntries) * 4u;
  if (paletteOffset + paletteBytes > dibLen) return false;

  const size_t xorRowBytes = ((static_cast<size_t>(rawW) * bpp + 31u) / 32u) * 4u;
  const size_t xorOffset = paletteOffset + paletteBytes;
  const size_t xorBytes = xorRowBytes * static_cast<size_t>(h);
  if (xorOffset + xorBytes > dibLen) return false;

  const size_t andRowBytes = ((static_cast<size_t>(rawW) + 31u) / 32u) * 4u;
  const size_t andOffset = xorOffset + xorBytes;
  const bool hasAndMask = isIcoFrame && (andOffset + andRowBytes * static_cast<size_t>(h) <= dibLen);

  // Sample into a 32x32 luminance grid (alpha composited onto white 255).
  uint8_t luma[AppIconBitmap::kSize][AppIconBitmap::kSize];
  bool anyVisible = false;
  for (int dy = 0; dy < AppIconBitmap::kSize; ++dy) {
    const int sy = (dy * h) / AppIconBitmap::kSize;
    const int storedY = topDown ? sy : (h - 1 - sy);
    const uint8_t* xorRow = dib + xorOffset + static_cast<size_t>(storedY) * xorRowBytes;
    const uint8_t* andRow = hasAndMask ? (dib + andOffset + static_cast<size_t>(storedY) * andRowBytes) : nullptr;

    for (int dx = 0; dx < AppIconBitmap::kSize; ++dx) {
      const int sx = (dx * rawW) / AppIconBitmap::kSize;
      bool transparent = false;
      if (andRow) {
        const uint8_t maskBit = (andRow[sx >> 3] >> (7 - (sx & 7))) & 1u;
        if (maskBit) transparent = true;
      }

      uint8_t r = 255, g = 255, b = 255, a = 255;
      if (bpp == 32) {
        const uint8_t* px = xorRow + static_cast<size_t>(sx) * 4u;
        b = px[0];
        g = px[1];
        r = px[2];
        a = px[3];
        if (a < 32) transparent = true;
      } else if (bpp == 24) {
        const uint8_t* px = xorRow + static_cast<size_t>(sx) * 3u;
        b = px[0];
        g = px[1];
        r = px[2];
      } else {
        uint8_t idx = 0;
        if (bpp == 8) {
          idx = xorRow[sx];
        } else if (bpp == 4) {
          idx = (sx & 1) ? (xorRow[sx >> 1] & 0x0Fu) : (xorRow[sx >> 1] >> 4);
        } else {
          idx = (xorRow[sx >> 3] >> (7 - (sx & 7))) & 1u;
        }
        if (idx < paletteEntries) {
          const uint8_t* pal = dib + paletteOffset + static_cast<size_t>(idx) * 4u;
          b = pal[0];
          g = pal[1];
          r = pal[2];
        }
      }

      if (transparent) {
        luma[dy][dx] = 255;
      } else {
        // Alpha-blend over white paper
        const uint32_t rawY = (static_cast<uint32_t>(r) * 77u + static_cast<uint32_t>(g) * 150u +
                               static_cast<uint32_t>(b) * 29u) >>
                              8;
        const uint32_t comp = (rawY * a + 255u * (255u - a)) / 255u;
        luma[dy][dx] = static_cast<uint8_t>(std::min<uint32_t>(255u, comp));
        if (luma[dy][dx] < 240) anyVisible = true;
      }
    }
  }

  out.clear();
  for (int dy = 0; dy < AppIconBitmap::kSize; ++dy) {
    for (int dx = 0; dx < AppIconBitmap::kSize; ++dx) {
      out.setPixel(dx, dy, lumaToInk(luma[dy][dx], dx, dy));
    }
  }
  return anyVisible;
}

#if APP_ICON_HAS_PNGDEC
struct PngIconDecodeCtx {
  PNG* png = nullptr;
  int srcW = 0;
  int srcH = 0;
  uint32_t sumLuma[AppIconBitmap::kSize][AppIconBitmap::kSize] = {};
  uint16_t count[AppIconBitmap::kSize][AppIconBitmap::kSize] = {};
  uint16_t line565[256] = {};
};

int pngIconDrawCallback(PNGDRAW* pDraw) {
  auto* ctx = static_cast<PngIconDecodeCtx*>(pDraw->pUser);
  if (!ctx || !ctx->png || ctx->srcW <= 0 || ctx->srcH <= 0 || pDraw->iWidth > 256) return 0;
  ctx->png->getLineAsRGB565(pDraw, ctx->line565, PNG_RGB565_LITTLE_ENDIAN, 0x00FFFFFFu);
  const int dy = (pDraw->y * AppIconBitmap::kSize) / ctx->srcH;
  if (dy < 0 || dy >= AppIconBitmap::kSize) return 1;
  for (int sx = 0; sx < pDraw->iWidth; ++sx) {
    const int dx = (sx * AppIconBitmap::kSize) / ctx->srcW;
    if (dx < 0 || dx >= AppIconBitmap::kSize) continue;
    const uint16_t c = ctx->line565[sx];
    const uint32_t r = ((c >> 11) & 0x1Fu) * 255u / 31u;
    const uint32_t g = ((c >> 5) & 0x3Fu) * 255u / 63u;
    const uint32_t b = (c & 0x1Fu) * 255u / 31u;
    const uint32_t y = (r * 77u + g * 150u + b * 29u) >> 8;
    ctx->sumLuma[dy][dx] += y;
    ctx->count[dy][dx]++;
  }
  return 1;
}
#endif

}  // namespace

void renderMonogramIcon(const std::string& title, AppIconBitmap& out) {
  out.clear();
  // 1) Crisp 2px circular ring centered at (15.5, 15.5), outer r = 14.8, inner r = 12.6
  constexpr float kCenter = 15.5f;
  constexpr float kOuterR2 = 14.8f * 14.8f;
  constexpr float kInnerR2 = 12.6f * 12.6f;
  for (int y = 0; y < AppIconBitmap::kSize; ++y) {
    const float dy = static_cast<float>(y) - kCenter;
    for (int x = 0; x < AppIconBitmap::kSize; ++x) {
      const float dx = static_cast<float>(x) - kCenter;
      const float d2 = dx * dx + dy * dy;
      if (d2 <= kOuterR2 && d2 >= kInnerR2) {
        out.setPixel(x, y, true);
      }
    }
  }

  // 2) Bold 2x-scaled 5x7 glyph (10x14 px) centered inside the circle at (11, 9)
  const uint8_t* rows = glyph5x7(firstMonogramChar(title));
  constexpr int kStartX = 11;
  constexpr int kStartY = 9;
  for (int gy = 0; gy < 7; ++gy) {
    const uint8_t bits = rows[gy];
    for (int gx = 0; gx < 5; ++gx) {
      if ((bits & (0x10u >> gx)) != 0) {
        const int px = kStartX + gx * 2;
        const int py = kStartY + gy * 2;
        out.setPixel(px, py, true);
        out.setPixel(px + 1, py, true);
        out.setPixel(px, py + 1, true);
        out.setPixel(px + 1, py + 1, true);
      }
    }
  }
}

bool decodePngToIcon(const uint8_t* data, const size_t len, AppIconBitmap& out) {
#if APP_ICON_HAS_PNGDEC
  if (!data || len < 24 || len > kMaxIconFileBytes) return false;
  static constexpr uint8_t kPngSig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  if (std::memcmp(data, kPngSig, sizeof(kPngSig)) != 0) return false;

#if defined(ESP_PLATFORM)
  auto png = makeUniqueNoThrow<PNG>();
  auto ctx = makeUniqueNoThrow<PngIconDecodeCtx>();
#else
  auto png = std::make_unique<PNG>();
  auto ctx = std::make_unique<PngIconDecodeCtx>();
#endif
  if (!png || !ctx) return false;

  if (png->openRAM(const_cast<uint8_t*>(data), static_cast<int>(len), pngIconDrawCallback) != PNG_SUCCESS) {
    return false;
  }
  const int w = png->getWidth();
  const int h = png->getHeight();
  if (w <= 0 || h <= 0 || w > 256 || h > 256) {
    png->close();
    return false;
  }
  ctx->png = png.get();
  ctx->srcW = w;
  ctx->srcH = h;
  const int rc = png->decode(ctx.get(), 0);
  png->close();
  if (rc != PNG_SUCCESS) return false;

  out.clear();
  bool anyInk = false;
  for (int dy = 0; dy < AppIconBitmap::kSize; ++dy) {
    for (int dx = 0; dx < AppIconBitmap::kSize; ++dx) {
      const uint16_t cnt = ctx->count[dy][dx];
      const uint8_t y = (cnt > 0) ? static_cast<uint8_t>(ctx->sumLuma[dy][dx] / cnt) : 255u;
      const bool ink = lumaToInk(y, dx, dy);
      out.setPixel(dx, dy, ink);
      if (ink) anyInk = true;
    }
  }
  return anyInk;
#else
  (void)data;
  (void)len;
  (void)out;
  return false;
#endif
}

bool decodeBmpToIcon(const uint8_t* data, const size_t len, AppIconBitmap& out) {
  if (!data || len < 54) return false;
  if (data[0] != 'B' || data[1] != 'M') return false;
  return decodeDibToIcon(data + 14, len - 14, /*isIcoFrame=*/false, out);
}

bool decodeIcoToIcon(const uint8_t* data, const size_t len, AppIconBitmap& out) {
  if (!data || len < 22) return false;
  const uint16_t reserved = readLE16(data);
  const uint16_t type = readLE16(data + 2);
  const uint16_t count = readLE16(data + 4);
  if (reserved != 0 || type != 1 || count == 0 || count > 32) return false;
  if (6u + static_cast<size_t>(count) * 16u > len) return false;

  // Pick the best icon directory entry closest to 32x32 (preferring >= 16px, higher bpp on ties).
  int bestIdx = -1;
  int bestScore = 1000000;
  for (uint16_t i = 0; i < count; ++i) {
    const uint8_t* e = data + 6u + static_cast<size_t>(i) * 16u;
    const int w = (e[0] == 0) ? 256 : e[0];
    const int h = (e[1] == 0) ? 256 : e[1];
    const int bpp = readLE16(e + 6);
    const uint32_t bytesInRes = readLE32(e + 8);
    const uint32_t imgOffset = readLE32(e + 12);
    if (bytesInRes == 0 || imgOffset > len || bytesInRes > len - imgOffset) continue;
    if (w > 256 || h > 256) continue;
    int score = std::abs(w - 32) * 10 + std::abs(w - h) * 5;
    if (w < 16) score += 200;
    if (w > 64) score += 80;
    if (bpp >= 24) score -= 5;
    if (score < bestScore) {
      bestScore = score;
      bestIdx = static_cast<int>(i);
    }
  }
  if (bestIdx < 0) return false;

  const uint8_t* e = data + 6u + static_cast<size_t>(bestIdx) * 16u;
  const uint32_t bytesInRes = readLE32(e + 8);
  const uint32_t imgOffset = readLE32(e + 12);
  const uint8_t* payload = data + imgOffset;

  static constexpr uint8_t kPngSig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  if (bytesInRes >= 8 && std::memcmp(payload, kPngSig, sizeof(kPngSig)) == 0) {
    return decodePngToIcon(payload, bytesInRes, out);
  }
  return decodeDibToIcon(payload, bytesInRes, /*isIcoFrame=*/true, out);
}

bool loadAppIconFromDir(const std::string& dir, AppIconBitmap& out) {
#if defined(ESP_PLATFORM)
  if (dir.empty()) return false;
  static constexpr const char* kCandidates[] = {
      "favicon.ico", "icon.ico", "icon.bmp", "favicon.bmp", "icon.png", "favicon.png",
  };
  std::string raw;
  for (const char* name : kCandidates) {
    const std::string path = dir + "/" + name;
    if (!Storage.exists(path.c_str())) continue;
    raw.clear();
    if (!Storage.readFileToString("ICON", path, kMaxIconFileBytes, raw) || raw.empty()) continue;
    const auto* bytes = reinterpret_cast<const uint8_t*>(raw.data());
    const size_t n = raw.size();
    bool ok = false;
    if (std::strstr(name, ".ico")) {
      ok = decodeIcoToIcon(bytes, n, out);
    } else if (std::strstr(name, ".bmp")) {
      ok = decodeBmpToIcon(bytes, n, out);
    } else if (std::strstr(name, ".png")) {
      ok = decodePngToIcon(bytes, n, out);
    }
    if (ok) return true;
  }
  return false;
#else
  (void)dir;
  (void)out;
  return false;
#endif
}

bool renderBuiltinAppIcon(const std::string& appId, AppIconBitmap& out) {
  if (appId.empty()) return false;
  for (const auto& entry : kBuiltinAppIcons) {
    if (appId == entry.id) {
      std::memcpy(out.bits, entry.bits, AppIconBitmap::kByteSize);
      return true;
    }
  }
  return false;
}

void loadOrRenderAppIcon(const std::string& dir, const std::string& title, AppIconBitmap& out) {
  if (!dir.empty() && loadAppIconFromDir(dir, out)) return;
  renderMonogramIcon(title, out);
}

}  // namespace apps
