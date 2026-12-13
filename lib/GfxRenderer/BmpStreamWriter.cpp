#include "BmpStreamWriter.h"

#ifdef ARDUINO
#include <Arduino.h>
#endif
#include <Logging.h>
#include <Memory.h>
#include <Print.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <cstring>

#include "BitmapHelpers.h"

namespace {

constexpr uint32_t kFpOne = 1UL << 16;

uint8_t applyMangaLevels(const uint8_t v) {
  if (v <= 24) return 0;
  if (v >= 242) return 255;
  return static_cast<uint8_t>(((static_cast<int>(v) - 24) * 255 + 109) / 218);
}

uint8_t isqrtInk(uint32_t v) {
  if (v == 0) return 0;
  if (v >= 65025u) return 255;
  uint32_t res = 0;
  uint32_t bit = 1u << 14;
  while (bit > v) bit >>= 2;
  while (bit != 0) {
    if (v >= res + bit) {
      v -= res + bit;
      res = (res >> 1) + bit;
    } else {
      res >>= 1;
    }
    bit >>= 2;
  }
  if (v > res) res++;
  return static_cast<uint8_t>(res > 255u ? 255u : res);
}

uint32_t interpStep(const int srcSize, const int outSize) {
  if (srcSize <= 1 || outSize <= 1) return 0;
  return (static_cast<uint32_t>(srcSize - 1) << 16) / static_cast<uint32_t>(outSize - 1);
}

uint32_t interpSourceFp(const int outIdx, const int outSize, const int srcSize, const uint32_t step) {
  if (srcSize <= 1 || outSize <= 1) return 0;
  if (outIdx >= outSize - 1) return static_cast<uint32_t>(srcSize - 1) << 16;
  return static_cast<uint32_t>(outIdx) * step;
}

void putLe16(uint8_t* dst, const uint16_t value) {
  dst[0] = static_cast<uint8_t>(value & 0xFF);
  dst[1] = static_cast<uint8_t>((value >> 8) & 0xFF);
}

void putLe32(uint8_t* dst, const uint32_t value) {
  dst[0] = static_cast<uint8_t>(value & 0xFF);
  dst[1] = static_cast<uint8_t>((value >> 8) & 0xFF);
  dst[2] = static_cast<uint8_t>((value >> 16) & 0xFF);
  dst[3] = static_cast<uint8_t>((value >> 24) & 0xFF);
}

bool writeBmpHeader(Print& bmpOut, const int width, const int height, const bool oneBit) {
  const int bitsPerPixel = oneBit ? 1 : 2;
  const int colors = 1 << bitsPerPixel;
  const int bytesPerRow = (width * bitsPerPixel + 31) / 32 * 4;
  const int imageSize = bytesPerRow * height;
  const uint32_t headerSize = 54 + colors * 4;
  const uint32_t fileSize = headerSize + imageSize;

  uint8_t header[70] = {};
  header[0] = 'B';
  header[1] = 'M';
  putLe32(header + 2, fileSize);
  putLe32(header + 10, headerSize);
  putLe32(header + 14, 40);
  putLe32(header + 18, static_cast<uint32_t>(width));
  putLe32(header + 22, static_cast<uint32_t>(-height));
  putLe16(header + 26, 1);
  putLe16(header + 28, static_cast<uint16_t>(bitsPerPixel));
  putLe32(header + 34, static_cast<uint32_t>(imageSize));
  putLe32(header + 38, 2835);
  putLe32(header + 42, 2835);
  putLe32(header + 46, static_cast<uint32_t>(colors));
  putLe32(header + 50, static_cast<uint32_t>(colors));

  for (int i = 0; i < colors; ++i) {
    const auto gray = static_cast<uint8_t>(i * (oneBit ? 255 : 85));
    const size_t off = 54 + static_cast<size_t>(i) * 4;
    header[off] = gray;
    header[off + 1] = gray;
    header[off + 2] = gray;
    header[off + 3] = 0;
  }
  return bmpOut.write(header, headerSize) == headerSize;
}

}  // namespace

bool calculateBmpOutputSize(const int sourceWidth, const int sourceHeight, const int targetWidth,
                            const int targetHeight, const bool crop, int& outputWidth, int& outputHeight) {
  // Match Bitmap::parseHeaders max dimension (3072) and cap total output pixels (~1 MB at 2-bit)
  // so extreme-aspect covers (e.g. 1x3072 or 2048x1) in Crop mode never blow up into 100+ MB BMPs.
  constexpr int kMaxBmpOutputDim = 3072;
  constexpr int64_t kMaxBmpOutputPixels = 4LL * 1024LL * 1024LL;

  if (sourceWidth <= 0 || sourceHeight <= 0) return false;

  outputWidth = sourceWidth;
  outputHeight = sourceHeight;
  if (targetWidth > 0 && targetHeight > 0 && (sourceWidth != targetWidth || sourceHeight != targetHeight)) {
    const float scaleToFitWidth = static_cast<float>(targetWidth) / sourceWidth;
    const float scaleToFitHeight = static_cast<float>(targetHeight) / sourceHeight;
    const float fitScale = std::min(scaleToFitWidth, scaleToFitHeight);
    float scale = crop ? std::max(scaleToFitWidth, scaleToFitHeight) : fitScale;

    int w = std::max(1, static_cast<int>(sourceWidth * scale));
    int h = std::max(1, static_cast<int>(sourceHeight * scale));
    if (crop && (w > kMaxBmpOutputDim || h > kMaxBmpOutputDim ||
                 static_cast<int64_t>(w) * static_cast<int64_t>(h) > kMaxBmpOutputPixels)) {
      // Extreme aspect ratio in crop mode: fall back to fit scale so output stays bounded and displayable.
      scale = fitScale;
      w = std::max(1, static_cast<int>(sourceWidth * scale));
      h = std::max(1, static_cast<int>(sourceHeight * scale));
    }
    outputWidth = w;
    outputHeight = h;
  }

  // Final hard ceiling (covers targetWidth/targetHeight == 0 pass-through too)
  if (outputWidth > kMaxBmpOutputDim || outputHeight > kMaxBmpOutputDim) {
    const float capScale = std::min(static_cast<float>(kMaxBmpOutputDim) / outputWidth,
                                    static_cast<float>(kMaxBmpOutputDim) / outputHeight);
    outputWidth = std::max(1, static_cast<int>(outputWidth * capScale));
    outputHeight = std::max(1, static_cast<int>(outputHeight * capScale));
  }
  return outputWidth > 0 && outputHeight > 0 &&
         static_cast<int64_t>(outputWidth) * static_cast<int64_t>(outputHeight) <= kMaxBmpOutputPixels;
}

BmpStreamWriter::BmpStreamWriter() = default;
BmpStreamWriter::~BmpStreamWriter() {
  if (!writeFailed) flush();
}

bool BmpStreamWriter::flush() {
  if (!output || outBufUsed == 0) return true;
  const size_t n = outBufUsed;
  outBufUsed = 0;
  if (output->write(outBuf.get(), n) != n) {
    writeFailed = true;
    return false;
  }
  return true;
}

bool BmpStreamWriter::begin(Print& output, const int width, const int height, const bool oneBit,
                            const bool originalThresholds, const BmpProcessMode mode, const bool deferHeader) {
  constexpr int kMaxBmpDim = 3072;
  constexpr uint64_t kMaxBmpPixels = 4ULL * 1024ULL * 1024ULL;
  if (width <= 0 || height <= 0 || width > kMaxBmpDim || height > kMaxBmpDim ||
      static_cast<uint64_t>(width) * static_cast<uint64_t>(height) > kMaxBmpPixels) {
    LOG_ERR("BMP", "Rejecting out-of-bounds BMP output size: %dx%d", width, height);
    return false;
  }

  this->output = &output;
  this->width = width;
  this->height = height;
  this->oneBit = oneBit;
  this->mode = mode;
  outBufUsed = 0;
  outBufAttempted = false;
  writeFailed = false;
  outBuf.reset();
#ifdef ARDUINO
  lastYieldMs = millis();
#endif
  bytesPerRow = (width * (oneBit ? 1 : 2) + 31) / 32 * 4;

  atkinsonDitherer.reset();
  atkinson1BitDitherer.reset();
  fs1BitDitherer.reset();
  sharpRows.reset();
  sharpPrevRow = sharpCurrRow = sharpNextRow = sharpOutRow = nullptr;

  packedRow = makeUniqueNoThrow<uint8_t[]>(bytesPerRow);
  if (!packedRow) {
    LOG_ERR("BMP", "OOM: BMP row buffer (%d bytes)", bytesPerRow);
    return false;
  }

  if (oneBit && mode == BmpProcessMode::MangaSharp) {
    fs1BitDitherer = makeUniqueNoThrow<FloydSteinberg1BitDitherer>(width);
    if (!fs1BitDitherer || !fs1BitDitherer->isValid()) {
      LOG_ERR("BMP", "OOM: manga 1-bit ditherer");
      return false;
    }
    sharpRows = makeUniqueNoThrow<uint8_t[]>(static_cast<size_t>(width) * 4);
    if (!sharpRows) {
      LOG_ERR("BMP", "OOM: manga sharpen buffers (%d bytes)", width * 4);
      return false;
    }
    sharpPrevRow = sharpRows.get();
    sharpCurrRow = sharpPrevRow + width;
    sharpNextRow = sharpCurrRow + width;
    sharpOutRow = sharpNextRow + width;
  } else if (oneBit) {
    atkinson1BitDitherer = makeUniqueNoThrow<Atkinson1BitDitherer>(width);
    if (!atkinson1BitDitherer || !atkinson1BitDitherer->isValid()) {
      LOG_ERR("BMP", "OOM: 1-bit ditherer");
      return false;
    }
  } else {
    atkinsonDitherer = makeUniqueNoThrow<AtkinsonDitherer>(width, originalThresholds);
    if (!atkinsonDitherer || !atkinsonDitherer->isValid()) {
      LOG_ERR("BMP", "OOM: 2-bit ditherer");
      return false;
    }
  }

  if (!deferHeader && !writeHeader()) {
    return false;
  }
  return true;
}

bool BmpStreamWriter::writeHeader() {
  if (!output || width <= 0 || height <= 0) return false;
  if (!writeBmpHeader(*output, width, height, oneBit)) {
    LOG_ERR("BMP", "Failed to write BMP header");
    return false;
  }
  return true;
}

bool BmpStreamWriter::emitMangaSharpenedRow(const uint8_t* prevRow, const uint8_t* currRow, const uint8_t* nextRow,
                                            const int y) {
  memset(packedRow.get(), 0, bytesPerRow);

  for (int x = 0; x < width; ++x) {
    const int c = currRow[x];
    const int l = (x > 0) ? currRow[x - 1] : c;
    const int r = (x + 1 < width) ? currRow[x + 1] : c;
    const int u = prevRow[x];
    const int d = nextRow[x];
    const int avg4 = (l + r + u + d + 2) >> 2;
    int sharp = c + (c - avg4) / 2;
    if (sharp < 0) sharp = 0;
    if (sharp > 255) sharp = 255;
    sharpOutRow[x] = static_cast<uint8_t>(sharp);
  }

  if (!fs1BitDitherer->isReverseRow()) {
    for (int x = 0; x < width; ++x) {
      packedRow[x / 8] |= fs1BitDitherer->processPixel(sharpOutRow[x], x) << (7 - x % 8);
    }
  } else {
    for (int x = width - 1; x >= 0; --x) {
      packedRow[x / 8] |= fs1BitDitherer->processPixel(sharpOutRow[x], x) << (7 - x % 8);
    }
  }
  fs1BitDitherer->nextRow();

  return emitPackedRow(y);
}

bool BmpStreamWriter::writeRow(const uint8_t* grayRow, const int y) {
  if (!output || !grayRow || y < 0 || y >= height) return false;

  if (oneBit && mode == BmpProcessMode::MangaSharp) {
    for (int x = 0; x < width; ++x) {
      sharpNextRow[x] = applyMangaLevels(grayRow[x]);
    }
    if (y == 0) {
      memcpy(sharpCurrRow, sharpNextRow, static_cast<size_t>(width));
      memcpy(sharpPrevRow, sharpNextRow, static_cast<size_t>(width));
      if (height == 1) {
        return emitMangaSharpenedRow(sharpPrevRow, sharpCurrRow, sharpNextRow, 0);
      }
      return true;
    }

    if (!emitMangaSharpenedRow(sharpPrevRow, sharpCurrRow, sharpNextRow, y - 1)) return false;

    uint8_t* oldPrev = sharpPrevRow;
    sharpPrevRow = sharpCurrRow;
    sharpCurrRow = sharpNextRow;
    sharpNextRow = oldPrev;

    if (y == height - 1) {
      return emitMangaSharpenedRow(sharpPrevRow, sharpCurrRow, sharpCurrRow, y);
    }
    return true;
  }

  memset(packedRow.get(), 0, bytesPerRow);

  if (oneBit) {
    for (int x = 0; x < width; x++) {
      packedRow[x / 8] |= atkinson1BitDitherer->processPixel(grayRow[x], x) << (7 - x % 8);
    }
    atkinson1BitDitherer->nextRow();
  } else {
    for (int x = 0; x < width; x++) {
      const uint8_t gray = adjustPixel(grayRow[x]);
      packedRow[(x * 2) / 8] |= atkinsonDitherer->processPixel(gray, x) << (6 - (x * 2) % 8);
    }
    atkinsonDitherer->nextRow();
  }

  return emitPackedRow(y);
}

bool BmpStreamWriter::emitPackedRow(const int y) {
  const size_t rowBytes = static_cast<size_t>(bytesPerRow);
  // Lazily allocate the optional 2 KB batch buffer on first row write, after all required
  // decoder, ditherer, and scaler buffers are already resident.
  if (!outBufAttempted) {
    outBufAttempted = true;
    if (rowBytes <= OUTPUT_BUFFER_SIZE) {
      outBuf = makeUniqueNoThrow<uint8_t[]>(OUTPUT_BUFFER_SIZE);
    }
  }
  if (outBuf) {
    if (outBufUsed + rowBytes > OUTPUT_BUFFER_SIZE && !flush()) {
      LOG_ERR("BMP", "Failed to flush rows before %d", y);
      return false;
    }
    uint8_t* const outPtr = outBuf.get();
    memcpy(outPtr + outBufUsed, packedRow.get(), rowBytes);
    outBufUsed += rowBytes;
    if (y == height - 1 && !flush()) {
      LOG_ERR("BMP", "Failed to flush final row %d", y);
      return false;
    }
  } else if (output->write(packedRow.get(), rowBytes) != rowBytes) {
    writeFailed = true;
    LOG_ERR("BMP", "Failed to write row %d", y);
    (void)y;
    return false;
  }
#ifdef ARDUINO
  const uint32_t now = millis();
  if (now - lastYieldMs >= 250) {
    lastYieldMs = now;
    vTaskDelay(1);
  }
#endif
  return true;
}

uint8_t* BmpStreamWriter::getScratchRow() {
  if (!scratchRow) {
    scratchRow = makeUniqueNoThrow<uint8_t[]>(width);
    if (!scratchRow) LOG_ERR("BMP", "OOM: scaled row buffer (%d bytes)", width);
  }
  return scratchRow.get();
}

void GrayRowScaler::scaleRowBilinearX(const uint8_t* srcRow, uint8_t* dstRow) const {
  for (int outX = 0; outX < outputWidth; ++outX) {
    const uint32_t srcX_fp = interpSourceFp(outX, outputWidth, sourceWidth, scaleX);
    const int x0 = static_cast<int>(srcX_fp >> 16);
    const int x1 = (x0 + 1 < sourceWidth) ? (x0 + 1) : x0;
    const uint32_t fx = srcX_fp & (kFpOne - 1);
    dstRow[outX] = static_cast<uint8_t>((srcRow[x0] * (kFpOne - fx) + srcRow[x1] * fx + (kFpOne >> 1)) >> 16);
  }
}

bool GrayRowScaler::begin(const int sourceWidth, const int sourceHeight, BmpStreamWriter& output,
                          const BmpProcessMode mode) {
  if (sourceWidth <= 0 || sourceHeight <= 0) return false;

  this->sourceWidth = sourceWidth;
  this->sourceHeight = sourceHeight;
  outputWidth = output.getWidth();
  outputHeight = output.getHeight();
  this->mode = mode;
  this->output = &output;
  bilinearUpscale = false;
  currentOutputY = 0;
  accumulatedSourceRows = 0;
  bilinearPrevY = -1;
  rowSums.reset();
  bilinearBuf.reset();
  bilinearPrevRow = bilinearCurrRow = nullptr;

  if (sourceWidth == outputWidth && sourceHeight == outputHeight) return true;

  if (mode == BmpProcessMode::MangaSharp && sourceWidth <= outputWidth && sourceHeight <= outputHeight) {
    bilinearUpscale = true;
    scaleX = interpStep(sourceWidth, outputWidth);
    scaleY = interpStep(sourceHeight, outputHeight);
    bilinearBuf = makeUniqueNoThrow<uint8_t[]>(static_cast<size_t>(outputWidth) * 2);
    if (!bilinearBuf) {
      LOG_ERR("BMP", "OOM: bilinear upscale buffers (%u bytes)", static_cast<unsigned>(outputWidth * 2));
      return false;
    }
    bilinearPrevRow = bilinearBuf.get();
    bilinearCurrRow = bilinearPrevRow + outputWidth;
    if (!output.getScratchRow()) return false;
    return true;
  }

  scaleX = (static_cast<uint32_t>(sourceWidth) << 16) / outputWidth;
  scaleY = (static_cast<uint32_t>(sourceHeight) << 16) / outputHeight;
  nextOutputBoundary = scaleY;
  rowSums = makeUniqueNoThrow<uint32_t[]>(outputWidth);
  if (!rowSums) {
    LOG_ERR("BMP", "OOM: scaling accumulator (%u bytes)", outputWidth * sizeof(uint32_t));
    return false;
  }
  memset(rowSums.get(), 0, outputWidth * sizeof(uint32_t));
  if (!output.getScratchRow()) return false;
  return true;
}

bool GrayRowScaler::writeRow(const uint8_t* sourceRow, const int sourceY) {
  if (!output || !sourceRow) return false;

  if (bilinearUpscale) {
    scaleRowBilinearX(sourceRow, bilinearCurrRow);

    if (bilinearPrevY < 0) {
      uint8_t* tmp = bilinearPrevRow;
      bilinearPrevRow = bilinearCurrRow;
      bilinearCurrRow = tmp;
      bilinearPrevY = sourceY;
      if (sourceHeight <= 1) {
        while (currentOutputY < outputHeight) {
          if (!output->writeRow(bilinearPrevRow, currentOutputY++)) return false;
        }
      }
      return true;
    }

    uint8_t* outRow = output->getScratchRow();
    while (currentOutputY < outputHeight) {
      const uint32_t srcY_fp = interpSourceFp(currentOutputY, outputHeight, sourceHeight, scaleY);
      const int y0 = static_cast<int>(srcY_fp >> 16);
      const int y1 = (y0 + 1 < sourceHeight) ? (y0 + 1) : y0;
      if (y1 > sourceY) break;

      const uint8_t* r0 = (y0 == sourceY) ? bilinearCurrRow : bilinearPrevRow;
      const uint8_t* r1 = (y1 == sourceY) ? bilinearCurrRow : bilinearPrevRow;
      const uint32_t fy = srcY_fp & (kFpOne - 1);
      const uint32_t invFy = kFpOne - fy;
      for (int outX = 0; outX < outputWidth; ++outX) {
        outRow[outX] = static_cast<uint8_t>((r0[outX] * invFy + r1[outX] * fy + (kFpOne >> 1)) >> 16);
      }
      if (!output->writeRow(outRow, currentOutputY++)) return false;
    }

    uint8_t* tmp = bilinearPrevRow;
    bilinearPrevRow = bilinearCurrRow;
    bilinearCurrRow = tmp;
    bilinearPrevY = sourceY;

    if (sourceY == sourceHeight - 1) {
      while (currentOutputY < outputHeight) {
        if (!output->writeRow(bilinearPrevRow, currentOutputY++)) return false;
      }
    }
    return true;
  }

  if (!rowSums) return output->writeRow(sourceRow, sourceY);

  const bool rmsInk = (mode == BmpProcessMode::MangaSharp);
  uint32_t sxFp = 0;
  if (rmsInk) {
    for (int outputX = 0; outputX < outputWidth; outputX++) {
      const int sourceStart = static_cast<int>(sxFp >> 16);
      sxFp += scaleX;
      int sourceEnd = static_cast<int>(sxFp >> 16);
      if (sourceEnd > sourceWidth) sourceEnd = sourceWidth;
      if (sourceEnd <= sourceStart) sourceEnd = sourceStart + 1;
      uint32_t sum = rowSums[outputX];
      for (int sourceX = sourceStart; sourceX < sourceEnd; sourceX++) {
        const uint32_t ink = 255u - sourceRow[sourceX];
        sum += ink * ink;
      }
      rowSums[outputX] = sum;
    }
  } else {
    for (int outputX = 0; outputX < outputWidth; outputX++) {
      const int sourceStart = static_cast<int>(sxFp >> 16);
      sxFp += scaleX;
      int sourceEnd = static_cast<int>(sxFp >> 16);
      if (sourceEnd > sourceWidth) sourceEnd = sourceWidth;
      if (sourceEnd <= sourceStart) sourceEnd = sourceStart + 1;
      uint32_t sum = rowSums[outputX];
      for (int sourceX = sourceStart; sourceX < sourceEnd; sourceX++) sum += sourceRow[sourceX];
      rowSums[outputX] = sum;
    }
  }
  accumulatedSourceRows++;

  const uint32_t sourceBoundary = static_cast<uint32_t>(sourceY + 1) << 16;
  while (sourceBoundary >= nextOutputBoundary && currentOutputY < outputHeight) {
    uint8_t* outputRow = output->getScratchRow();
    uint32_t outSxFp = 0;
    for (int outputX = 0; outputX < outputWidth; outputX++) {
      const int sourceStart = static_cast<int>(outSxFp >> 16);
      outSxFp += scaleX;
      int sourceEnd = static_cast<int>(outSxFp >> 16);
      if (sourceEnd > sourceWidth) sourceEnd = sourceWidth;
      if (sourceEnd <= sourceStart) sourceEnd = sourceStart + 1;
      const uint32_t count =
          static_cast<uint32_t>(sourceEnd - sourceStart) * static_cast<uint32_t>(accumulatedSourceRows);
      if (rmsInk) {
        outputRow[outputX] = static_cast<uint8_t>(255u - isqrtInk(rowSums[outputX] / count));
      } else {
        outputRow[outputX] = static_cast<uint8_t>(rowSums[outputX] / count);
      }
    }
    if (!output->writeRow(outputRow, currentOutputY++)) return false;

    nextOutputBoundary = static_cast<uint32_t>(currentOutputY + 1) * scaleY;
    if (sourceBoundary >= nextOutputBoundary) continue;
    memset(rowSums.get(), 0, outputWidth * sizeof(uint32_t));
    accumulatedSourceRows = 0;
  }
  return true;
}
