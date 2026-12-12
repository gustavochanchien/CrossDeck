#pragma once

#include <HalStorage.h>

class Print;

// File-streaming RFC 6386 VP8 lossy WebP -> Atkinson-dithered BMP converter.
// Streams Partition 0 and DCT token partitions directly from HalFile without loading
// the compressed file or full framebuffer into RAM (< 30 KB working memory on ESP32-C3).
class WebpToBmpConverter {
  static bool webpFileToBmpStreamInternal(HalFile& webpFile, Print& bmpOut, int targetWidth, int targetHeight,
                                          bool oneBit, bool crop = true, bool originalThresholds = false,
                                          bool mangaMode = false, bool (*shouldCancel)(void*) = nullptr,
                                          void* cancelCtx = nullptr);

 public:
  // Inspect RIFF/WEBP header without decoding pixels. Returns false for non-WebP or
  // unsupported variants (e.g. VP8L lossless or animated WebP).
  static bool probeDimensions(HalFile& webpFile, int& outWidth, int& outHeight);

  // Convert to 2-bit grayscale BMP (or 1-bit for crisp e-ink manga / covers).
  static bool webpFileToBmpStream(HalFile& webpFile, Print& bmpOut, bool crop = true, bool originalThresholds = false);
  static bool webpFileTo1BitBmpStreamWithSize(HalFile& webpFile, Print& bmpOut, int targetMaxWidth,
                                              int targetMaxHeight, bool crop = false, bool mangaMode = false,
                                              bool (*shouldCancel)(void*) = nullptr, void* cancelCtx = nullptr);
};
