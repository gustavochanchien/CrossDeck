#pragma once

#include <cstdint>
#include <memory>

class Atkinson1BitDitherer;
class AtkinsonDitherer;
class FloydSteinberg1BitDitherer;
class Print;

enum class BmpProcessMode : uint8_t {
  Standard = 0,    // Standard box-average scaling + Atkinson dithering (covers/thumbnails)
  MangaSharp = 1,  // Ink-preserving RMS downscale / bilinear upscale + level stretch + unsharp + serpentine FS
};

bool calculateBmpOutputSize(int sourceWidth, int sourceHeight, int targetWidth, int targetHeight, bool crop,
                            int& outputWidth, int& outputHeight);

class BmpStreamWriter {
 public:
  BmpStreamWriter();
  ~BmpStreamWriter();

  BmpStreamWriter(const BmpStreamWriter&) = delete;
  BmpStreamWriter& operator=(const BmpStreamWriter&) = delete;

  bool begin(Print& output, int width, int height, bool oneBit, bool originalThresholds = false,
             BmpProcessMode mode = BmpProcessMode::Standard, bool deferHeader = false);
  bool writeHeader();
  bool writeRow(const uint8_t* grayRow, int y);
  bool flush();

  int getWidth() const { return width; }
  int getHeight() const { return height; }
  uint8_t* getScratchRow();

 private:
  static constexpr size_t OUTPUT_BUFFER_SIZE = 2048;
  bool emitMangaSharpenedRow(const uint8_t* prevRow, const uint8_t* currRow, const uint8_t* nextRow, int y);
  // Queues packedRow (output row y) into the batch buffer, or writes it
  // straight through when the buffer could not be allocated.
  bool emitPackedRow(int y);

  Print* output{nullptr};
  int width{0};
  int height{0};
  int bytesPerRow{0};
  bool oneBit{false};
  BmpProcessMode mode{BmpProcessMode::Standard};
  bool outBufAttempted{false};
  bool writeFailed{false};
#ifdef ARDUINO
  uint32_t lastYieldMs{0};
#endif
  size_t outBufUsed{0};
  std::unique_ptr<uint8_t[]> outBuf;
  std::unique_ptr<uint8_t[]> packedRow;
  std::unique_ptr<uint8_t[]> scratchRow;
  std::unique_ptr<uint8_t[]> sharpRows;
  uint8_t* sharpPrevRow{nullptr};
  uint8_t* sharpCurrRow{nullptr};
  uint8_t* sharpNextRow{nullptr};
  uint8_t* sharpOutRow{nullptr};
  std::unique_ptr<AtkinsonDitherer> atkinsonDitherer;
  std::unique_ptr<Atkinson1BitDitherer> atkinson1BitDitherer;
  std::unique_ptr<FloydSteinberg1BitDitherer> fs1BitDitherer;
};

class GrayRowScaler {
 public:
  bool begin(int sourceWidth, int sourceHeight, BmpStreamWriter& output,
             BmpProcessMode mode = BmpProcessMode::Standard);
  bool writeRow(const uint8_t* sourceRow, int sourceY);

 private:
  void scaleRowBilinearX(const uint8_t* srcRow, uint8_t* dstRow) const;

  int sourceWidth{0};
  int sourceHeight{0};
  int outputWidth{0};
  int outputHeight{0};
  BmpProcessMode mode{BmpProcessMode::Standard};
  bool bilinearUpscale{false};
  uint32_t scaleX{0};
  uint32_t scaleY{0};
  uint32_t nextOutputBoundary{0};
  int currentOutputY{0};
  int accumulatedSourceRows{0};
  int bilinearPrevY{-1};
  BmpStreamWriter* output{nullptr};
  std::unique_ptr<uint32_t[]> rowSums;
  std::unique_ptr<uint8_t[]> bilinearBuf;
  uint8_t* bilinearPrevRow{nullptr};
  uint8_t* bilinearCurrRow{nullptr};
};
