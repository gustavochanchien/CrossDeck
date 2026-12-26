#pragma once

#include <HalStorage.h>

class Print;

enum class ProgressiveDecodeResult : uint8_t {
  // Decoded cleanly at full (or 1/2 for >2048px) resolution into bmpOut.
  Decoded = 0,
  // Not a progressive JPEG, unsupported progressive variant, or OOM before writing
  // to bmpOut. File position is rewound to 0 so the caller can fall back to JPEGDEC.
  Fallback,
  // Cancelled or failed after writing to bmpOut; caller must fail the conversion.
  Failed,
};

// Streaming concurrent-scan-cursor progressive JPEG luma decoder.
// Decodes SOF2 progressive JPEGs at full native resolution (<= 2048x3072 via 8x8 IDCT)
// or crisp 1/2 resolution (when > 2048x3072 up to 4096x6144, or when target <= 1/2
// source dimensions, via 4x4 IDCT) using <= 8 KB heap chunks, avoiding JPEGDEC's 1/8
// DC-only downscale on both ESP32-C3 (no PSRAM) and ESP32-S3.
class ProgressiveJpegDecoder {
 public:
  static ProgressiveDecodeResult tryDecodeToBmpStream(HalFile& jpegFile, Print& bmpOut, int targetWidth,
                                                      int targetHeight, bool oneBit, bool crop = true,
                                                      bool originalThresholds = false, bool mangaMode = false,
                                                      bool (*shouldCancel)(void*) = nullptr,
                                                      void* cancelCtx = nullptr);
};
