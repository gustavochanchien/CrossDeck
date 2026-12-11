#pragma once

#include <HalStorage.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace neko {

enum class MangaImageFormat : uint8_t {
  UNKNOWN = 0,
  JPEG,
  PNG,
  WEBP,
};

// Detect JPEG, PNG, or WebP from file magic bytes (rewinds file to offset 0).
MangaImageFormat detectImageFormat(HalFile& file);

// Decode any supported manga page image (JPEG, PNG, or lossy VP8 WebP) into a
// 1-bit Atkinson-dithered BMP fitted inside maxWidth x maxHeight without cropping.
bool convertImageTo1BitBmp(const std::string& srcPath, const std::string& bmpPath, int maxWidth, int maxHeight);

// Convert a list of downloaded manga page images (JPEG/PNG/WebP) into a single
// native 1-bit XTC ebook at outXtcPath via crash-safe atomic temp swap.
// Only one temp 1-bit BMP exists at a time (< 60 KB SD scratch, < 35 KB RAM).
bool buildChapterXtc(const std::vector<std::string>& imagePaths, const std::string& tempBmpPath,
                     const std::string& outXtcPath, const std::string& title, const std::string& author,
                     uint16_t pageWidth, uint16_t pageHeight,
                     const std::function<void(size_t done, size_t total)>& onProgress = nullptr,
                     const bool* cancelFlag = nullptr, size_t* outPackedPages = nullptr);

}  // namespace neko
