#include "BmpStreamWriter.h"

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

bool writeByte(Print& out, const uint8_t value) { return out.write(value) == 1; }

bool write16(Print& out, const uint16_t value) {
  return writeByte(out, static_cast<uint8_t>(value & 0xFF)) &&
         writeByte(out, static_cast<uint8_t>((value >> 8) & 0xFF));
}

bool write32(Print& out, const uint32_t value) {
  return writeByte(out, static_cast<uint8_t>(value & 0xFF)) &&
         writeByte(out, static_cast<uint8_t>((value >> 8) & 0xFF)) &&
         writeByte(out, static_cast<uint8_t>((value >> 16) & 0xFF)) &&
         writeByte(out, static_cast<uint8_t>((value >> 24) & 0xFF));
}

bool write32Signed(Print& out, const int32_t value) { return write32(out, static_cast<uint32_t>(value)); }

bool writeBmpHeader(Print& bmpOut, const int width, const int height, const bool oneBit) {
  const int bitsPerPixel = oneBit ? 1 : 2;
  const int colors = 1 << bitsPerPixel;
  const int bytesPerRow = (width * bitsPerPixel + 31) / 32 * 4;
  const int imageSize = bytesPerRow * height;
  const uint32_t headerSize = 54 + colors * 4;
  const uint32_t fileSize = headerSize + imageSize;

  if (!writeByte(bmpOut, 'B') || !writeByte(bmpOut, 'M') || !write32(bmpOut, fileSize) || !write32(bmpOut, 0) ||
      !write32(bmpOut, headerSize) || !write32(bmpOut, 40) || !write32Signed(bmpOut, width) ||
      !write32Signed(bmpOut, -height) || !write16(bmpOut, 1) || !write16(bmpOut, bitsPerPixel) || !write32(bmpOut, 0) ||
      !write32(bmpOut, imageSize) || !write32(bmpOut, 2835) || !write32(bmpOut, 2835) || !write32(bmpOut, colors) ||
      !write32(bmpOut, colors)) {
    return false;
  }

  for (int i = 0; i < colors; ++i) {
    const auto gray = static_cast<uint8_t>(i * (oneBit ? 255 : 85));
    if (!writeByte(bmpOut, gray) || !writeByte(bmpOut, gray) || !writeByte(bmpOut, gray) || !writeByte(bmpOut, 0))
      return false;
  }
  return true;
}

}  // namespace

bool calculateBmpOutputSize(const int sourceWidth, const int sourceHeight, const int targetWidth,
                            const int targetHeight, const bool crop, int& outputWidth, int& outputHeight) {
  if (sourceWidth <= 0 || sourceHeight <= 0) return false;

  outputWidth = sourceWidth;
  outputHeight = sourceHeight;
  if (targetWidth <= 0 || targetHeight <= 0 || (sourceWidth == targetWidth && sourceHeight == targetHeight)) {
    return true;
  }

  const float scaleToFitWidth = static_cast<float>(targetWidth) / sourceWidth;
  const float scaleToFitHeight = static_cast<float>(targetHeight) / sourceHeight;
  const float scale = crop ? std::max(scaleToFitWidth, scaleToFitHeight) : std::min(scaleToFitWidth, scaleToFitHeight);
  outputWidth = std::max(1, static_cast<int>(sourceWidth * scale));
  outputHeight = std::max(1, static_cast<int>(sourceHeight * scale));
  return true;
}

BmpStreamWriter::BmpStreamWriter() = default;
BmpStreamWriter::~BmpStreamWriter() = default;

bool BmpStreamWriter::begin(Print& output, const int width, const int height, const bool oneBit,
                            const bool originalThresholds, const BmpProcessMode mode) {
  if (width <= 0 || height <= 0) return false;

  this->output = &output;
  this->width = width;
  this->height = height;
  this->oneBit = oneBit;
  this->mode = mode;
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

  if (!writeBmpHeader(output, width, height, oneBit)) {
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

  if (output->write(packedRow.get(), bytesPerRow) != static_cast<size_t>(bytesPerRow)) {
    LOG_ERR("BMP", "Failed to write row %d", y);
    (void)y;
    return false;
  }
  if (++rowsSinceYield >= 8) {
    rowsSinceYield = 0;
    vTaskDelay(1);
  }
  return true;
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

  if (output->write(packedRow.get(), bytesPerRow) != static_cast<size_t>(bytesPerRow)) {
    LOG_ERR("BMP", "Failed to write row %d", y);
    (void)y;
    return false;
  }
  if (++rowsSinceYield >= 8) {
    rowsSinceYield = 0;
    vTaskDelay(1);
  }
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
  for (int outputX = 0; outputX < outputWidth; outputX++) {
    const int sourceStart = (static_cast<uint32_t>(outputX) * scaleX) >> 16;
    int sourceEnd = (static_cast<uint32_t>(outputX + 1) * scaleX) >> 16;
    if (sourceEnd > sourceWidth) sourceEnd = sourceWidth;
    if (sourceEnd <= sourceStart) sourceEnd = sourceStart + 1;
    if (rmsInk) {
      for (int sourceX = sourceStart; sourceX < sourceEnd; sourceX++) {
        const uint32_t ink = 255u - sourceRow[sourceX];
        rowSums[outputX] += ink * ink;
      }
    } else {
      for (int sourceX = sourceStart; sourceX < sourceEnd; sourceX++) rowSums[outputX] += sourceRow[sourceX];
    }
  }
  accumulatedSourceRows++;

  const uint32_t sourceBoundary = static_cast<uint32_t>(sourceY + 1) << 16;
  while (sourceBoundary >= nextOutputBoundary && currentOutputY < outputHeight) {
    uint8_t* outputRow = output->getScratchRow();
    for (int outputX = 0; outputX < outputWidth; outputX++) {
      const int sourceStart = (static_cast<uint32_t>(outputX) * scaleX) >> 16;
      int sourceEnd = (static_cast<uint32_t>(outputX + 1) * scaleX) >> 16;
      if (sourceEnd > sourceWidth) sourceEnd = sourceWidth;
      if (sourceEnd <= sourceStart) sourceEnd = sourceStart + 1;
      const uint32_t count = static_cast<uint32_t>(sourceEnd - sourceStart) * static_cast<uint32_t>(accumulatedSourceRows);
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
