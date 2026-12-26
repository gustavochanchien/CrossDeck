#include <Print.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "BmpStreamWriter.h"

int adjustPixel(const int gray) { return gray; }

namespace {

class VectorPrint final : public Print {
 public:
  size_t write(const uint8_t value) override {
    bytes.push_back(value);
    writeCalls++;
    return 1;
  }

  size_t write(const uint8_t* buffer, const size_t size) override {
    bytes.insert(bytes.end(), buffer, buffer + size);
    writeCalls++;
    return size;
  }

  std::vector<uint8_t> bytes;
  size_t writeCalls = 0;
};

uint32_t read32(const std::vector<uint8_t>& bytes, const size_t offset) {
  return bytes[offset] | static_cast<uint32_t>(bytes[offset + 1]) << 8 |
         static_cast<uint32_t>(bytes[offset + 2]) << 16 | static_cast<uint32_t>(bytes[offset + 3]) << 24;
}

TEST(BmpStreamWriter, WritesTwoBitTopDownBitmap) {
  VectorPrint output;
  BmpStreamWriter writer;
  ASSERT_TRUE(writer.begin(output, 2, 1, false));

  ASSERT_EQ(output.bytes.size(), 70);
  EXPECT_EQ(read32(output.bytes, 2), 74);
  EXPECT_EQ(read32(output.bytes, 10), 70);
  EXPECT_EQ(read32(output.bytes, 18), 2);
  EXPECT_EQ(read32(output.bytes, 22), UINT32_MAX);
  EXPECT_EQ(output.bytes[28], 2);
  EXPECT_EQ(output.bytes[58], 0x55);
  EXPECT_EQ(output.bytes[62], 0xAA);

  const uint8_t row[] = {0, 255};
  ASSERT_TRUE(writer.writeRow(row, 0));
  ASSERT_EQ(output.bytes.size(), 74);
  EXPECT_EQ(output.bytes[70], 0x30);
}

TEST(BmpStreamWriter, WritesOneBitTopDownBitmap) {
  VectorPrint output;
  BmpStreamWriter writer;
  ASSERT_TRUE(writer.begin(output, 2, 1, true));

  ASSERT_EQ(output.bytes.size(), 62);
  EXPECT_EQ(read32(output.bytes, 2), 66);
  EXPECT_EQ(read32(output.bytes, 10), 62);
  EXPECT_EQ(output.bytes[28], 1);

  const uint8_t row[] = {0, 255};
  ASSERT_TRUE(writer.writeRow(row, 0));
  ASSERT_EQ(output.bytes.size(), 66);
  EXPECT_EQ(output.bytes[62], 0x40);
}

TEST(BmpStreamWriter, AreaAveragesRowsBeforePacking) {
  VectorPrint output;
  BmpStreamWriter writer;
  ASSERT_TRUE(writer.begin(output, 2, 1, false));

  GrayRowScaler scaler;
  ASSERT_TRUE(scaler.begin(4, 2, writer));
  const uint8_t first[] = {0, 10, 20, 30};
  const uint8_t second[] = {40, 50, 60, 70};
  ASSERT_TRUE(scaler.writeRow(first, 0));
  EXPECT_EQ(output.bytes.size(), 70);
  ASSERT_TRUE(scaler.writeRow(second, 1));
  ASSERT_EQ(output.bytes.size(), 74);
  EXPECT_EQ(output.bytes[70], 0x10);
}

TEST(BmpStreamWriter, CalculatesFitAndCropDimensions) {
  int width;
  int height;
  ASSERT_TRUE(calculateBmpOutputSize(600, 900, 480, 800, false, width, height));
  EXPECT_EQ(width, 480);
  EXPECT_EQ(height, 720);
  ASSERT_TRUE(calculateBmpOutputSize(600, 900, 480, 800, true, width, height));
  EXPECT_EQ(width, 533);
  EXPECT_EQ(height, 800);
}

TEST(BmpStreamWriter, CapsExtremeAspectCropOutputs) {
  int width = 0;
  int height = 0;
  // IMG-04: 1x3072 cover in crop mode must NOT blow up to 480x1474560 (169 MB BMP)
  ASSERT_TRUE(calculateBmpOutputSize(1, 3072, 480, 800, true, width, height));
  EXPECT_LE(width, 3072);
  EXPECT_LE(height, 3072);
  EXPECT_LE(static_cast<int64_t>(width) * height, 4LL * 1024LL * 1024LL);

  // IMG-04: 2048x1 divider in crop mode must stay bounded too
  ASSERT_TRUE(calculateBmpOutputSize(2048, 1, 480, 800, true, width, height));
  EXPECT_LE(width, 3072);
  EXPECT_LE(height, 3072);
  EXPECT_LE(static_cast<int64_t>(width) * height, 4LL * 1024LL * 1024LL);

  // BmpStreamWriter::begin refuses oversized dimensions directly as defense in depth
  VectorPrint output;
  BmpStreamWriter writer;
  EXPECT_FALSE(writer.begin(output, 480, 1474560, false));
}

TEST(BmpStreamWriter, BatchesRowWritesIntoCoalescedChunks) {
  VectorPrint output;
  {
    BmpStreamWriter writer;
    ASSERT_TRUE(writer.begin(output, 128, 64, false));
    std::vector<uint8_t> row(128, 0);
    for (int y = 0; y < 64; ++y) {
      for (int x = 0; x < 128; ++x) row[x] = static_cast<uint8_t>((x + y * 3) & 0xFF);
      ASSERT_TRUE(writer.writeRow(row.data(), y));
    }
  }
  // 70-byte 2-bit header + 64 rows * 32 bytes/row = 2118 bytes total, written in <= 3 coalesced calls.
  EXPECT_EQ(output.bytes.size(), 70u + 64u * 32u);
  EXPECT_LE(output.writeCalls, 3u);
}

}  // namespace
