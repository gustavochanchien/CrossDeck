#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace apps {

// Fixed 32x32 1-bit row-major MSB-first icon (set bit = ink, FreeInkUI BitmapFormat::BW1).
// 128 bytes per icon — tiny enough to hold dozens of row icons in RAM without heap pressure.
struct AppIconBitmap {
  static constexpr uint16_t kSize = 32;
  static constexpr size_t kRowBytes = kSize / 8;
  static constexpr size_t kByteSize = kSize * kRowBytes;  // 128 bytes

  uint8_t bits[kByteSize] = {};

  void clear() {
    for (size_t i = 0; i < kByteSize; ++i) bits[i] = 0;
  }

  void setPixel(const int x, const int y, const bool ink) {
    if (x < 0 || x >= kSize || y < 0 || y >= kSize) return;
    const size_t idx = static_cast<size_t>(y) * kRowBytes + static_cast<size_t>(x >> 3);
    const uint8_t mask = static_cast<uint8_t>(0x80u >> (x & 7));
    if (ink) {
      bits[idx] |= mask;
    } else {
      bits[idx] &= static_cast<uint8_t>(~mask);
    }
  }

  bool getPixel(const int x, const int y) const {
    if (x < 0 || x >= kSize || y < 0 || y >= kSize) return false;
    const size_t idx = static_cast<size_t>(y) * kRowBytes + static_cast<size_t>(x >> 3);
    const uint8_t mask = static_cast<uint8_t>(0x80u >> (x & 7));
    return (bits[idx] & mask) != 0;
  }
};

// Renders a crisp 32x32 circular badge containing the first letter/digit of `title`.
void renderMonogramIcon(const std::string& title, AppIconBitmap& out);

// Copies an embedded 32x32 icon for known curated CrossDeck apps and built-in tools.
// Returns false if `appId` has no embedded icon.
bool renderBuiltinAppIcon(const std::string& appId, AppIconBitmap& out);

// Decodes a Windows .ico payload (supports both embedded BMP/DIB and embedded PNG frames)
// into a 32x32 1-bit dithered AppIconBitmap.
bool decodeIcoToIcon(const uint8_t* data, size_t len, AppIconBitmap& out);

// Decodes a standard .bmp file payload into a 32x32 1-bit dithered AppIconBitmap.
bool decodeBmpToIcon(const uint8_t* data, size_t len, AppIconBitmap& out);

// Decodes a .png file payload into a 32x32 1-bit dithered AppIconBitmap (when PNGdec is linked).
bool decodePngToIcon(const uint8_t* data, size_t len, AppIconBitmap& out);

// Loads an app or plugin's favicon/icon file from `dir` on SD (checking favicon.ico,
// icon.ico, icon.bmp, favicon.bmp, icon.png, favicon.png). Returns false if none exists
// or decoding fails.
bool loadAppIconFromDir(const std::string& dir, AppIconBitmap& out);

// Convenience: loads icon from `dir` if available, otherwise renders the monogram circle for `title`.
void loadOrRenderAppIcon(const std::string& dir, const std::string& title, AppIconBitmap& out);

}  // namespace apps
