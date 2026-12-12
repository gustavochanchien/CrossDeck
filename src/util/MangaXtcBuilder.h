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

struct MangaImageProbe {
  MangaImageFormat format = MangaImageFormat::UNKNOWN;
  int width = 0;
  int height = 0;
  bool progressiveJpeg = false;
  // True if our streaming ESP32 decoders can decode this file at full quality
  // (non-interlaced PNG <= 2048x3072, baseline JPEG <= 4096x6144, or lossy VP8 WebP).
  bool fullResDecodable = false;
  // True if decodable at all (including progressive JPEG 1/8 fallback <= 2048x3072).
  bool decodable = false;
};

// Detect JPEG, PNG, or WebP from file magic bytes (rewinds file to offset 0).
MangaImageFormat detectImageFormat(HalFile& file);

// Fast header-only probe to decide whether a downloaded /data/ page can be decoded
// at crisp full resolution or should fall back to /data-saver/ while Wi-Fi is still up.
MangaImageProbe probeImageFile(const std::string& srcPath);

// Decode any supported manga page image (JPEG, PNG, or lossy VP8 WebP) into a
// crisp ink-preserving 1-bit BMP fitted inside maxWidth x maxHeight without cropping.
bool convertImageTo1BitBmp(const std::string& srcPath, const std::string& bmpPath, int maxWidth, int maxHeight,
                           bool (*shouldCancel)(void*) = nullptr, void* cancelCtx = nullptr);

// Read the 56-byte XtcHeader + final PageTableEntry of an existing .xtc file and return
// its packed pageCount (or 0 if missing, corrupt, invalid magic, or truncated).
// Optionally outputs the last page's encoded pixel dimensions via outWidth / outHeight.
uint16_t readXtcPageCount(const std::string& xtcPath, uint16_t* outWidth = nullptr, uint16_t* outHeight = nullptr);

// True when xtcPath is a valid non-truncated XTC on SD whose pageCount satisfies
// chapterDownloadMeetsCompleteness(existingPages, expectedPages) (or >0 when expectedPages == 0)
// and whose page width is at least minWidth (when minWidth > 0, e.g. 2x screen width for HD).
bool isOfflineChapterComplete(const std::string& xtcPath, uint16_t expectedPages, uint16_t minWidth = 0);

// Convert a list of downloaded manga page images (JPEG/PNG/WebP) into a single
// native 1-bit XTC ebook at outXtcPath via crash-safe atomic temp swap.
// Only one temp 1-bit BMP exists at a time (< 60 KB SD scratch, < 35 KB RAM).
bool buildChapterXtc(const std::vector<std::string>& imagePaths, const std::string& tempBmpPath,
                     const std::string& outXtcPath, const std::string& title, const std::string& author,
                     uint16_t pageWidth, uint16_t pageHeight,
                     const std::function<void(size_t done, size_t total)>& onProgress = nullptr,
                     const bool* cancelFlag = nullptr, size_t* outPackedPages = nullptr,
                     bool (*shouldCancel)(void*) = nullptr, void* cancelCtx = nullptr);

}  // namespace neko
