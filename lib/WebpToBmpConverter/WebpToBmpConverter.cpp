#include "WebpToBmpConverter.h"

#include <HalDisplay.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cstring>
#include <memory>

#include "BmpStreamWriter.h"
#include "Vp8Tables.h"

namespace {

constexpr int kMaxWebpWidth = 2048;
constexpr int kMaxWebpHeight = 4096;
constexpr size_t kReaderBufSize = 512;

uint32_t readLE32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

uint32_t readLE24(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16);
}

uint16_t readLE16(const uint8_t* p) { return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8); }

inline int clampInt(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline uint8_t clampByte(int v) { return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v)); }
inline uint8_t avg2(uint8_t a, uint8_t b) { return static_cast<uint8_t>((static_cast<int>(a) + b + 1) >> 1); }
inline uint8_t avg3(uint8_t a, uint8_t b, uint8_t c) {
  return static_cast<uint8_t>((static_cast<int>(a) + 2 * b + c + 2) >> 2);
}

struct Vp8ContainerInfo {
  uint32_t vp8Offset = 0;
  uint32_t vp8Size = 0;
  uint32_t firstPartSize = 0;
  int width = 0;
  int height = 0;
  uint8_t version = 0;
};

// Parse RIFF/WEBP container and VP8 uncompressed keyframe header.
bool parseWebpContainer(HalFile& file, Vp8ContainerInfo& info) {
  const size_t fileSize = file.size();
  if (fileSize < 20 || !file.seek(0)) {
    LOG_ERR("WEBP", "File too small or unseekable (%u bytes)", static_cast<unsigned>(fileSize));
    return false;
  }

  uint8_t riffHdr[12];
  if (file.read(riffHdr, 12) != 12) return false;
  if (memcmp(riffHdr, "RIFF", 4) != 0 || memcmp(riffHdr + 8, "WEBP", 4) != 0) {
    LOG_ERR("WEBP", "Not a RIFF/WEBP file");
    return false;
  }

  const uint32_t riffPayload = readLE32(riffHdr + 4);
  const uint64_t riffEnd = std::min<uint64_t>(static_cast<uint64_t>(fileSize), 8ULL + riffPayload);

  uint64_t pos = 12;
  bool foundVp8 = false;
  while (pos + 8 <= riffEnd) {
    if (!file.seek(static_cast<size_t>(pos))) return false;
    uint8_t chunkHdr[8];
    if (file.read(chunkHdr, 8) != 8) return false;
    const uint32_t chunkSize = readLE32(chunkHdr + 4);
    const uint64_t dataPos = pos + 8;
    if (dataPos + chunkSize > riffEnd) {
      LOG_ERR("WEBP", "Truncated RIFF chunk (size=%u)", chunkSize);
      return false;
    }

    if (memcmp(chunkHdr, "VP8 ", 4) == 0) {
      info.vp8Offset = static_cast<uint32_t>(dataPos);
      info.vp8Size = chunkSize;
      foundVp8 = true;
      break;
    }
    if (memcmp(chunkHdr, "VP8L", 4) == 0) {
      LOG_ERR("WEBP", "VP8L lossless WebP is not supported");
      return false;
    }
    if (memcmp(chunkHdr, "ANIM", 4) == 0 || memcmp(chunkHdr, "ANMF", 4) == 0) {
      LOG_ERR("WEBP", "Animated WebP is not supported");
      return false;
    }
    if (memcmp(chunkHdr, "VP8X", 4) == 0) {
      if (chunkSize < 10) return false;
      uint8_t vp8xFlags = 0;
      if (file.read(&vp8xFlags, 1) != 1) return false;
      if ((vp8xFlags & 0x02) != 0) {
        LOG_ERR("WEBP", "Animated WebP (VP8X) is not supported");
        return false;
      }
    }

    const uint64_t paddedSize = static_cast<uint64_t>(chunkSize) + (chunkSize & 1U);
    if (paddedSize > riffEnd - dataPos) break;
    pos = dataPos + paddedSize;
  }

  if (!foundVp8 || info.vp8Size < 10) {
    LOG_ERR("WEBP", "No valid VP8 chunk found");
    return false;
  }

  if (!file.seek(info.vp8Offset)) return false;
  uint8_t frameHdr[10];
  if (file.read(frameHdr, 10) != 10) return false;

  const uint32_t tag = readLE24(frameHdr);
  const uint8_t frameType = tag & 1U;
  if (frameType != 0) {
    LOG_ERR("WEBP", "VP8 interframes are not supported");
    return false;
  }
  info.version = static_cast<uint8_t>((tag >> 1) & 7U);
  info.firstPartSize = (tag >> 5) & 0x7FFFFU;

  if (frameHdr[3] != 0x9D || frameHdr[4] != 0x01 || frameHdr[5] != 0x2A) {
    LOG_ERR("WEBP", "Invalid VP8 keyframe start code");
    return false;
  }

  info.width = static_cast<int>(readLE16(frameHdr + 6) & 0x3FFFU);
  info.height = static_cast<int>(readLE16(frameHdr + 8) & 0x3FFFU);
  if (info.width <= 0 || info.height <= 0 || info.width > kMaxWebpWidth || info.height > kMaxWebpHeight) {
    LOG_ERR("WEBP", "Unsupported WebP dimensions: %dx%d", info.width, info.height);
    return false;
  }
  if (10U + info.firstPartSize > info.vp8Size) {
    LOG_ERR("WEBP", "VP8 Partition 0 exceeds chunk size (%u > %u)", 10U + info.firstPartSize, info.vp8Size);
    return false;
  }
  return true;
}

// Buffered sub-range reader multiplexed over a single HalFile (seeks only on buffer refill).
struct Vp8SliceReader {
  HalFile* file = nullptr;
  uint32_t curOffset = 0;
  uint32_t endOffset = 0;
  uint16_t bufPos = 0;
  uint16_t bufLen = 0;
  uint16_t overrunBytes = 0;
  uint8_t buf[kReaderBufSize];

  void init(HalFile* f, uint32_t startOff, uint32_t endOff) {
    file = f;
    curOffset = startOff;
    endOffset = endOff;
    bufPos = 0;
    bufLen = 0;
    overrunBytes = 0;
  }

  uint8_t readByte() {
    if (bufPos < bufLen) {
      return buf[bufPos++];
    }
    if (!file || curOffset >= endOffset) {
      if (overrunBytes < 0xFFFF) overrunBytes++;
      return 0;
    }
    const uint32_t remaining = endOffset - curOffset;
    const size_t toRead = remaining < kReaderBufSize ? static_cast<size_t>(remaining) : kReaderBufSize;
    if (!file->seek(curOffset)) {
      curOffset = endOffset;
      overrunBytes = 0xFFFF;
      return 0;
    }
    const int n = file->read(buf, toRead);
    if (n <= 0) {
      curOffset = endOffset;
      overrunBytes = 0xFFFF;
      return 0;
    }
    curOffset += static_cast<uint32_t>(n);
    bufLen = static_cast<uint16_t>(n);
    bufPos = 1;
    return buf[0];
  }
};

// RFC 6386 Section 7.3 Boolean Entropy Decoder.
struct Vp8BoolDecoder {
  Vp8SliceReader reader;
  uint32_t value = 0;
  uint32_t range = 255;
  int bitCount = 0;

  bool init(HalFile* file, uint32_t startOff, uint32_t endOff) {
    if (startOff > endOff) return false;
    reader.init(file, startOff, endOff);
    const uint8_t b0 = reader.readByte();
    const uint8_t b1 = reader.readByte();
    value = (static_cast<uint32_t>(b0) << 8) | static_cast<uint32_t>(b1);
    range = 255;
    bitCount = 0;
    return true;
  }

  bool hasError() const { return reader.overrunBytes > 32; }

  int readBool(uint8_t prob) {
    const uint32_t split = 1U + (((range - 1U) * prob) >> 8);
    const uint32_t splitShifted = split << 8;
    int bit;
    if (value >= splitShifted) {
      bit = 1;
      range -= split;
      value -= splitShifted;
    } else {
      bit = 0;
      range = split;
    }
    while (range < 128U) {
      value <<= 1;
      range <<= 1;
      if (++bitCount == 8) {
        bitCount = 0;
        value |= reader.readByte();
      }
    }
    return bit;
  }

  bool readFlag() { return readBool(128) != 0; }

  uint32_t readLiteral(int bits) {
    uint32_t v = 0;
    for (int i = 0; i < bits; ++i) {
      v = (v << 1) | static_cast<uint32_t>(readBool(128));
    }
    return v;
  }

  int readSignedLiteral(int bits) {
    const int v = static_cast<int>(readLiteral(bits));
    return readBool(128) ? -v : v;
  }

  int readTree(const int8_t* tree, const uint8_t* probs) {
    int8_t i = 0;
    while ((i = tree[i + readBool(probs[i >> 1])]) > 0) {
    }
    return -i;
  }
};

struct SegmentQuant {
  int16_t yDcQ = 4;
  int16_t yAcQ = 4;
  int16_t y2DcQ = 8;
  int16_t y2AcQ = 8;
};

struct Vp8DecoderState {
  Vp8BoolDecoder part0;
  std::unique_ptr<Vp8BoolDecoder[]> tokenParts;
  int numTokenParts = 1;

  bool segmentationEnabled = false;
  bool updateMbSegMap = false;
  uint8_t segTreeProbs[3] = {255, 255, 255};
  SegmentQuant segQuant[4];

  bool mbNoSkipCoeff = false;
  uint8_t probSkipFalse = 0;

  uint8_t coeffProbs[4][8][3][11];
};

int readCatExtra(Vp8BoolDecoder& bd, const uint8_t* probs, int count) {
  int extra = 0;
  for (int i = 0; i < count; ++i) {
    extra = (extra << 1) | bd.readBool(probs[i]);
  }
  return extra;
}

// Decode a single 4x4 residual block (RFC 6386 Section 13.2).
// If coeffsOut == nullptr (used for U/V blocks), tokens are still decoded to keep bitstream & context in sync.
// Returns true if at least one decoded token (starting at firstCoeff) was nonzero.
bool decodeCoeffBlock(Vp8BoolDecoder& bd, const uint8_t coeffProbs[4][8][3][11], int planeType, int firstCoeff,
                      int initialCtx, int16_t dcQ, int16_t acQ, int16_t* coeffsOut, bool& hasAcOut) {
  int ctx = initialCtx;
  int n = firstCoeff;
  bool skipEob = false;
  bool hasNonZero = false;
  hasAcOut = false;

  while (n < 16) {
    const uint8_t* p = coeffProbs[planeType][vp8::kCoeffBands[n]][ctx];
    if (!skipEob) {
      if (!bd.readBool(p[0])) break;  // EOB
    }
    if (!bd.readBool(p[1])) {
      // Zero coefficient
      ctx = 0;
      skipEob = true;
      n++;
      continue;
    }

    skipEob = false;
    int val;
    if (!bd.readBool(p[2])) {
      val = 1;
      ctx = 1;
    } else {
      if (!bd.readBool(p[3])) {
        if (!bd.readBool(p[4])) {
          val = 2;
        } else if (!bd.readBool(p[5])) {
          val = 3;
        } else {
          val = 4;
        }
      } else {
        if (!bd.readBool(p[6])) {
          if (!bd.readBool(p[7])) {
            val = 5 + bd.readBool(vp8::kCat1Prob[0]);
          } else {
            val = 7 + readCatExtra(bd, vp8::kCat2Prob, 2);
          }
        } else {
          if (!bd.readBool(p[8])) {
            if (!bd.readBool(p[9])) {
              val = 11 + readCatExtra(bd, vp8::kCat3Prob, 3);
            } else {
              val = 19 + readCatExtra(bd, vp8::kCat4Prob, 4);
            }
          } else {
            if (!bd.readBool(p[10])) {
              val = 35 + readCatExtra(bd, vp8::kCat5Prob, 5);
            } else {
              val = 67 + readCatExtra(bd, vp8::kCat6Prob, 11);
            }
          }
        }
      }
      ctx = 2;
    }

    if (bd.readBool(128)) val = -val;
    if (coeffsOut) {
      coeffsOut[vp8::kZigzag[n]] = static_cast<int16_t>(val * (n == 0 ? dcQ : acQ));
    }
    if (n > 0) hasAcOut = true;
    hasNonZero = true;
    n++;
  }
  return hasNonZero;
}

// RFC 6386 Section 14.4 Inverse Walsh-Hadamard Transform (Y2 DC block)
void iht4x4(const int16_t in[16], int16_t out[16]) {
  int32_t tmp[16];
  for (int i = 0; i < 4; ++i) {
    const int32_t a = in[i * 4 + 0] + in[i * 4 + 3];
    const int32_t b = in[i * 4 + 1] + in[i * 4 + 2];
    const int32_t c = in[i * 4 + 1] - in[i * 4 + 2];
    const int32_t d = in[i * 4 + 0] - in[i * 4 + 3];
    tmp[i * 4 + 0] = a + b;
    tmp[i * 4 + 1] = c + d;
    tmp[i * 4 + 2] = a - b;
    tmp[i * 4 + 3] = d - c;
  }
  for (int i = 0; i < 4; ++i) {
    const int32_t a = tmp[0 + i] + tmp[12 + i];
    const int32_t b = tmp[4 + i] + tmp[8 + i];
    const int32_t c = tmp[4 + i] - tmp[8 + i];
    const int32_t d = tmp[0 + i] - tmp[12 + i];
    out[0 + i] = static_cast<int16_t>((a + b + 3) >> 3);
    out[4 + i] = static_cast<int16_t>((c + d + 3) >> 3);
    out[8 + i] = static_cast<int16_t>((a - b + 3) >> 3);
    out[12 + i] = static_cast<int16_t>((d - c + 3) >> 3);
  }
}

// RFC 6386 Section 14.3 Inverse 4x4 DCT added directly onto predicted block
void addIdct4x4(const int16_t in[16], bool hasAc, uint8_t* dst, int stride) {
  if (!hasAc) {
    const int32_t dc = (static_cast<int32_t>(in[0]) + 4) >> 3;
    if (dc == 0) return;
    for (int r = 0; r < 4; ++r) {
      uint8_t* row = dst + r * stride;
      row[0] = clampByte(row[0] + dc);
      row[1] = clampByte(row[1] + dc);
      row[2] = clampByte(row[2] + dc);
      row[3] = clampByte(row[3] + dc);
    }
    return;
  }

  constexpr int32_t kCosPi8Sqrt2Minus1 = 20091;
  constexpr int32_t kSinPi8Sqrt2 = 35468;

  int32_t tmp[16];
  for (int i = 0; i < 4; ++i) {
    const int32_t p0 = in[i * 4 + 0];
    const int32_t p1 = in[i * 4 + 1];
    const int32_t p2 = in[i * 4 + 2];
    const int32_t p3 = in[i * 4 + 3];
    const int32_t a1 = p0 + p2;
    const int32_t b1 = p0 - p2;
    const int32_t c1 = ((p1 * kSinPi8Sqrt2) >> 16) - (p3 + ((p3 * kCosPi8Sqrt2Minus1) >> 16));
    const int32_t d1 = (p1 + ((p1 * kCosPi8Sqrt2Minus1) >> 16)) + ((p3 * kSinPi8Sqrt2) >> 16);
    tmp[i * 4 + 0] = a1 + d1;
    tmp[i * 4 + 3] = a1 - d1;
    tmp[i * 4 + 1] = b1 + c1;
    tmp[i * 4 + 2] = b1 - c1;
  }

  for (int i = 0; i < 4; ++i) {
    const int32_t p0 = tmp[0 + i];
    const int32_t p1 = tmp[4 + i];
    const int32_t p2 = tmp[8 + i];
    const int32_t p3 = tmp[12 + i];
    const int32_t a1 = p0 + p2;
    const int32_t b1 = p0 - p2;
    const int32_t c1 = ((p1 * kSinPi8Sqrt2) >> 16) - (p3 + ((p3 * kCosPi8Sqrt2Minus1) >> 16));
    const int32_t d1 = (p1 + ((p1 * kCosPi8Sqrt2Minus1) >> 16)) + ((p3 * kSinPi8Sqrt2) >> 16);
    dst[0 * stride + i] = clampByte(dst[0 * stride + i] + ((a1 + d1 + 4) >> 3));
    dst[3 * stride + i] = clampByte(dst[3 * stride + i] + ((a1 - d1 + 4) >> 3));
    dst[1 * stride + i] = clampByte(dst[1 * stride + i] + ((b1 + c1 + 4) >> 3));
    dst[2 * stride + i] = clampByte(dst[2 * stride + i] + ((b1 - c1 + 4) >> 3));
  }
}

// 16x16 Luma Intra Prediction (RFC 6386 Section 12.2)
void predictY16x16(int mode, uint8_t* dst, int stride, const uint8_t* above, const uint8_t* left, uint8_t topLeft,
                   bool hasAbove, bool hasLeft) {
  switch (mode) {
    case vp8::DC_PRED: {
      uint8_t dc = 128;
      if (hasAbove && hasLeft) {
        int sum = 16;
        for (int i = 0; i < 16; ++i) sum += above[i] + left[i];
        dc = static_cast<uint8_t>(sum >> 5);
      } else if (hasAbove) {
        int sum = 8;
        for (int i = 0; i < 16; ++i) sum += above[i];
        dc = static_cast<uint8_t>(sum >> 4);
      } else if (hasLeft) {
        int sum = 8;
        for (int i = 0; i < 16; ++i) sum += left[i];
        dc = static_cast<uint8_t>(sum >> 4);
      }
      for (int r = 0; r < 16; ++r) memset(dst + r * stride, dc, 16);
      break;
    }
    case vp8::V_PRED:
      for (int r = 0; r < 16; ++r) memcpy(dst + r * stride, above, 16);
      break;
    case vp8::H_PRED:
      for (int r = 0; r < 16; ++r) memset(dst + r * stride, left[r], 16);
      break;
    case vp8::TM_PRED:
    default:
      for (int r = 0; r < 16; ++r) {
        const int base = static_cast<int>(left[r]) - topLeft;
        uint8_t* row = dst + r * stride;
        for (int c = 0; c < 16; ++c) row[c] = clampByte(base + above[c]);
      }
      break;
  }
}

// 4x4 Subblock Intra Prediction (RFC 6386 Section 12.3)
// A[0..7] holds above (0..3) + above-right (4..7); L[0..3] holds left; topLeft = A[-1] = L[-1].
void predictB4x4(int mode, uint8_t* dst, int stride, const uint8_t A[8], const uint8_t L[4], uint8_t topLeft) {
  auto setPx = [&](int r, int c, uint8_t v) { dst[r * stride + c] = v; };
  switch (mode) {
    case vp8::B_DC_PRED: {
      const uint8_t dc = static_cast<uint8_t>((A[0] + A[1] + A[2] + A[3] + L[0] + L[1] + L[2] + L[3] + 4) >> 3);
      for (int r = 0; r < 4; ++r) memset(dst + r * stride, dc, 4);
      break;
    }
    case vp8::B_TM_PRED:
      for (int r = 0; r < 4; ++r) {
        const int base = static_cast<int>(L[r]) - topLeft;
        for (int c = 0; c < 4; ++c) setPx(r, c, clampByte(base + A[c]));
      }
      break;
    case vp8::B_VE_PRED: {
      const uint8_t v[4] = {avg3(topLeft, A[0], A[1]), avg3(A[0], A[1], A[2]), avg3(A[1], A[2], A[3]),
                            avg3(A[2], A[3], A[4])};
      for (int r = 0; r < 4; ++r) memcpy(dst + r * stride, v, 4);
      break;
    }
    case vp8::B_HE_PRED: {
      const uint8_t h[4] = {avg3(topLeft, L[0], L[1]), avg3(L[0], L[1], L[2]), avg3(L[1], L[2], L[3]),
                            avg3(L[2], L[3], L[3])};
      for (int r = 0; r < 4; ++r) memset(dst + r * stride, h[r], 4);
      break;
    }
    case vp8::B_LD_PRED: {
      const uint8_t d[7] = {avg3(A[0], A[1], A[2]), avg3(A[1], A[2], A[3]), avg3(A[2], A[3], A[4]),
                            avg3(A[3], A[4], A[5]), avg3(A[4], A[5], A[6]), avg3(A[5], A[6], A[7]),
                            avg3(A[6], A[7], A[7])};
      for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) setPx(r, c, d[r + c]);
      }
      break;
    }
    case vp8::B_RD_PRED: {
      const uint8_t E[9] = {L[3], L[2], L[1], L[0], topLeft, A[0], A[1], A[2], A[3]};
      for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
          const int idx = 4 + c - r;
          setPx(r, c, avg3(E[idx - 1], E[idx], E[idx + 1]));
        }
      }
      break;
    }
    case vp8::B_VR_PRED: {
      const uint8_t v00 = avg2(topLeft, A[0]);
      const uint8_t v01 = avg2(A[0], A[1]);
      const uint8_t v02 = avg2(A[1], A[2]);
      const uint8_t v03 = avg2(A[2], A[3]);
      const uint8_t v10 = avg3(L[0], topLeft, A[0]);
      const uint8_t v11 = avg3(topLeft, A[0], A[1]);
      const uint8_t v12 = avg3(A[0], A[1], A[2]);
      const uint8_t v13 = avg3(A[1], A[2], A[3]);
      setPx(0, 0, v00);
      setPx(2, 1, v00);
      setPx(0, 1, v01);
      setPx(2, 2, v01);
      setPx(0, 2, v02);
      setPx(2, 3, v02);
      setPx(0, 3, v03);
      setPx(1, 0, v10);
      setPx(3, 1, v10);
      setPx(1, 1, v11);
      setPx(3, 2, v11);
      setPx(1, 2, v12);
      setPx(3, 3, v12);
      setPx(1, 3, v13);
      setPx(2, 0, avg3(L[1], L[0], topLeft));
      setPx(3, 0, avg3(L[2], L[1], L[0]));
      break;
    }
    case vp8::B_VL_PRED: {
      const uint8_t v01 = avg2(A[1], A[2]);
      const uint8_t v02 = avg2(A[2], A[3]);
      const uint8_t v03 = avg2(A[3], A[4]);
      const uint8_t v11 = avg3(A[1], A[2], A[3]);
      const uint8_t v12 = avg3(A[2], A[3], A[4]);
      const uint8_t v13 = avg3(A[3], A[4], A[5]);
      setPx(0, 0, avg2(A[0], A[1]));
      setPx(0, 1, v01);
      setPx(2, 0, v01);
      setPx(0, 2, v02);
      setPx(2, 1, v02);
      setPx(0, 3, v03);
      setPx(2, 2, v03);
      setPx(2, 3, avg3(A[4], A[5], A[6]));
      setPx(1, 0, avg3(A[0], A[1], A[2]));
      setPx(1, 1, v11);
      setPx(3, 0, v11);
      setPx(1, 2, v12);
      setPx(3, 1, v12);
      setPx(1, 3, v13);
      setPx(3, 2, v13);
      setPx(3, 3, avg3(A[5], A[6], A[7]));
      break;
    }
    case vp8::B_HD_PRED: {
      const uint8_t v00 = avg2(topLeft, L[0]);
      const uint8_t v10 = avg2(L[0], L[1]);
      const uint8_t v20 = avg2(L[1], L[2]);
      const uint8_t v01 = avg3(L[0], topLeft, A[0]);
      const uint8_t v11 = avg3(L[1], L[0], topLeft);
      const uint8_t v21 = avg3(L[2], L[1], L[0]);
      setPx(0, 0, v00);
      setPx(1, 2, v00);
      setPx(1, 0, v10);
      setPx(2, 2, v10);
      setPx(2, 0, v20);
      setPx(3, 2, v20);
      setPx(3, 0, avg2(L[2], L[3]));
      setPx(0, 1, v01);
      setPx(1, 3, v01);
      setPx(1, 1, v11);
      setPx(2, 3, v11);
      setPx(2, 1, v21);
      setPx(3, 3, v21);
      setPx(3, 1, avg3(L[3], L[2], L[1]));
      setPx(0, 2, avg3(topLeft, A[0], A[1]));
      setPx(0, 3, avg3(A[0], A[1], A[2]));
      break;
    }
    case vp8::B_HU_PRED:
    default: {
      const uint8_t v02 = avg2(L[1], L[2]);
      const uint8_t v03 = avg3(L[1], L[2], L[3]);
      const uint8_t v12 = avg2(L[2], L[3]);
      const uint8_t v13 = avg3(L[2], L[3], L[3]);
      setPx(0, 0, avg2(L[0], L[1]));
      setPx(0, 1, avg3(L[0], L[1], L[2]));
      setPx(0, 2, v02);
      setPx(1, 0, v02);
      setPx(0, 3, v03);
      setPx(1, 1, v03);
      setPx(1, 2, v12);
      setPx(2, 0, v12);
      setPx(1, 3, v13);
      setPx(2, 1, v13);
      setPx(2, 2, L[3]);
      setPx(2, 3, L[3]);
      setPx(3, 0, L[3]);
      setPx(3, 1, L[3]);
      setPx(3, 2, L[3]);
      setPx(3, 3, L[3]);
      break;
    }
  }
}

bool parseVp8FrameHeader(HalFile& file, const Vp8ContainerInfo& info, Vp8DecoderState& st) {
  const uint32_t part0Start = info.vp8Offset + 10U;
  const uint32_t part0End = part0Start + info.firstPartSize;
  if (!st.part0.init(&file, part0Start, part0End)) return false;

  // Keyframe color space & clamping (Section 9.2)
  (void)st.part0.readFlag();  // color_space
  (void)st.part0.readFlag();  // clamping_type

  // Segmentation (Section 9.3)
  int segQuantRaw[4] = {0, 0, 0, 0};
  bool segAbsDelta = false;
  st.segmentationEnabled = st.part0.readFlag();
  if (st.segmentationEnabled) {
    st.updateMbSegMap = st.part0.readFlag();
    const bool updateFeatureData = st.part0.readFlag();
    if (updateFeatureData) {
      segAbsDelta = st.part0.readFlag();
      for (int i = 0; i < 4; ++i) {
        if (st.part0.readFlag()) segQuantRaw[i] = st.part0.readSignedLiteral(7);
      }
      for (int i = 0; i < 4; ++i) {
        if (st.part0.readFlag()) (void)st.part0.readSignedLiteral(6);  // loop filter level
      }
    }
    if (st.updateMbSegMap) {
      for (int i = 0; i < 3; ++i) {
        st.segTreeProbs[i] = st.part0.readFlag() ? static_cast<uint8_t>(st.part0.readLiteral(8)) : 255;
      }
    }
  }

  // Loop filter header (Section 9.4)
  (void)st.part0.readFlag();        // filter_type
  (void)st.part0.readLiteral(6);    // filter_level
  (void)st.part0.readLiteral(3);    // sharpness_level
  if (st.part0.readFlag()) {        // mb_lf_delta_enabled
    if (st.part0.readFlag()) {      // mb_lf_delta_update
      for (int i = 0; i < 4; ++i) {
        if (st.part0.readFlag()) (void)st.part0.readSignedLiteral(6);
      }
      for (int i = 0; i < 4; ++i) {
        if (st.part0.readFlag()) (void)st.part0.readSignedLiteral(6);
      }
    }
  }

  // Token partitions (Section 9.5)
  const uint32_t log2Parts = st.part0.readLiteral(2);
  st.numTokenParts = 1 << log2Parts;
  st.tokenParts = makeUniqueNoThrow<Vp8BoolDecoder[]>(st.numTokenParts);
  if (!st.tokenParts) {
    LOG_ERR("WEBP", "OOM: token partition decoders");
    return false;
  }

  const uint32_t vp8End = info.vp8Offset + info.vp8Size;
  const uint32_t sizeTableBytes = static_cast<uint32_t>(st.numTokenParts - 1) * 3U;
  if (part0End + sizeTableBytes > vp8End) {
    LOG_ERR("WEBP", "Truncated VP8 token partition table");
    return false;
  }

  uint32_t partSizes[8] = {};
  if (sizeTableBytes > 0) {
    uint8_t rawSizes[21];
    if (!file.seek(part0End) || file.read(rawSizes, sizeTableBytes) != static_cast<int>(sizeTableBytes)) {
      LOG_ERR("WEBP", "Failed reading VP8 token partition sizes");
      return false;
    }
    for (int i = 0; i < st.numTokenParts - 1; ++i) {
      partSizes[i] = readLE24(rawSizes + i * 3);
    }
  }

  uint32_t curPartOff = part0End + sizeTableBytes;
  for (int i = 0; i < st.numTokenParts; ++i) {
    uint32_t nextOff;
    if (i < st.numTokenParts - 1) {
      if (partSizes[i] > vp8End - curPartOff) {
        LOG_ERR("WEBP", "Token partition %d exceeds VP8 chunk", i);
        return false;
      }
      nextOff = curPartOff + partSizes[i];
    } else {
      nextOff = vp8End;
    }
    if (!st.tokenParts[i].init(&file, curPartOff, nextOff)) return false;
    curPartOff = nextOff;
  }

  // Quantization indices (Section 9.6 & 14.1)
  const int yAcQi = static_cast<int>(st.part0.readLiteral(7));
  const int yDcDelta = st.part0.readFlag() ? st.part0.readSignedLiteral(4) : 0;
  const int y2DcDelta = st.part0.readFlag() ? st.part0.readSignedLiteral(4) : 0;
  const int y2AcDelta = st.part0.readFlag() ? st.part0.readSignedLiteral(4) : 0;
  if (st.part0.readFlag()) (void)st.part0.readSignedLiteral(4);  // uv_dc_delta
  if (st.part0.readFlag()) (void)st.part0.readSignedLiteral(4);  // uv_ac_delta

  for (int s = 0; s < 4; ++s) {
    int baseQ = yAcQi;
    if (st.segmentationEnabled) {
      baseQ = segAbsDelta ? segQuantRaw[s] : (yAcQi + segQuantRaw[s]);
    }
    st.segQuant[s].yDcQ = vp8::kDcQLookup[clampInt(baseQ + yDcDelta, 0, 127)];
    st.segQuant[s].yAcQ = vp8::kAcQLookup[clampInt(baseQ, 0, 127)];
    st.segQuant[s].y2DcQ = static_cast<int16_t>(vp8::kDcQLookup[clampInt(baseQ + y2DcDelta, 0, 127)] * 2);
    int y2Ac = (static_cast<int>(vp8::kAcQLookup[clampInt(baseQ + y2AcDelta, 0, 127)]) * 155) / 100;
    if (y2Ac < 8) y2Ac = 8;
    st.segQuant[s].y2AcQ = static_cast<int16_t>(y2Ac);
  }

  // Refresh entropy probs (Section 9.7)
  (void)st.part0.readFlag();

  // Coefficient probability updates (Section 9.9 / 13.4)
  memcpy(st.coeffProbs, vp8::kDefaultCoeffProbs, sizeof(st.coeffProbs));
  for (int i = 0; i < 4; ++i) {
    for (int j = 0; j < 8; ++j) {
      for (int k = 0; k < 3; ++k) {
        for (int l = 0; l < 11; ++l) {
          if (st.part0.readBool(vp8::kCoeffUpdateProbs[i][j][k][l])) {
            st.coeffProbs[i][j][k][l] = static_cast<uint8_t>(st.part0.readLiteral(8));
          }
        }
      }
    }
  }

  // MB no-skip flag (Section 9.10)
  st.mbNoSkipCoeff = st.part0.readFlag();
  if (st.mbNoSkipCoeff) {
    st.probSkipFalse = static_cast<uint8_t>(st.part0.readLiteral(8));
  }

  if (st.part0.hasError()) {
    LOG_ERR("WEBP", "Partition 0 bitstream error in frame header");
    return false;
  }
  return true;
}

}  // namespace

bool WebpToBmpConverter::probeDimensions(HalFile& webpFile, int& outWidth, int& outHeight) {
  Vp8ContainerInfo info;
  if (!parseWebpContainer(webpFile, info)) return false;
  outWidth = info.width;
  outHeight = info.height;
  return true;
}

bool WebpToBmpConverter::webpFileToBmpStreamInternal(HalFile& webpFile, Print& bmpOut, int targetWidth,
                                                     int targetHeight, bool oneBit, bool crop,
                                                     bool originalThresholds, bool mangaMode,
                                                     bool (*shouldCancel)(void*), void* cancelCtx) {
  Vp8ContainerInfo info;
  if (!parseWebpContainer(webpFile, info)) return false;

  int outWidth = 0;
  int outHeight = 0;
  if (!calculateBmpOutputSize(info.width, info.height, targetWidth, targetHeight, crop, outWidth, outHeight)) {
    return false;
  }
  LOG_DBG("WEBP", "Decoding %dx%d -> %dx%d (%s)", info.width, info.height, outWidth, outHeight,
          oneBit ? "1-bit" : "2-bit");

  auto st = makeUniqueNoThrow<Vp8DecoderState>();
  if (!st) {
    LOG_ERR("WEBP", "OOM: VP8 decoder state");
    return false;
  }
  if (!parseVp8FrameHeader(webpFile, info, *st)) return false;

  const BmpProcessMode processMode = (oneBit && mangaMode) ? BmpProcessMode::MangaSharp : BmpProcessMode::Standard;
  BmpStreamWriter output;
  if (!output.begin(bmpOut, outWidth, outHeight, oneBit, originalThresholds, processMode)) return false;

  GrayRowScaler scaler;
  if (!scaler.begin(info.width, info.height, output, processMode)) return false;

  const int mbW = (info.width + 15) >> 4;
  const int mbH = (info.height + 15) >> 4;
  const int stride = mbW * 16;

  auto yStrip = makeUniqueNoThrow<uint8_t[]>(static_cast<size_t>(stride) * 16);
  auto aboveY = makeUniqueNoThrow<uint8_t[]>(static_cast<size_t>(stride) + 4);
  auto aboveBModes = makeUniqueNoThrow<uint8_t[]>(static_cast<size_t>(mbW) * 4);
  auto aboveNzY = makeUniqueNoThrow<uint8_t[]>(static_cast<size_t>(mbW) * 4);
  auto aboveNzY2 = makeUniqueNoThrow<uint8_t[]>(static_cast<size_t>(mbW));
  auto aboveNzU = makeUniqueNoThrow<uint8_t[]>(static_cast<size_t>(mbW) * 2);
  auto aboveNzV = makeUniqueNoThrow<uint8_t[]>(static_cast<size_t>(mbW) * 2);

  if (!yStrip || !aboveY || !aboveBModes || !aboveNzY || !aboveNzY2 || !aboveNzU || !aboveNzV) {
    LOG_ERR("WEBP", "OOM: VP8 row buffers (%dx%d)", info.width, info.height);
    return false;
  }

  memset(aboveY.get(), 127, static_cast<size_t>(stride) + 4);
  memset(aboveBModes.get(), vp8::B_DC_PRED, static_cast<size_t>(mbW) * 4);
  memset(aboveNzY.get(), 0, static_cast<size_t>(mbW) * 4);
  memset(aboveNzY2.get(), 0, static_cast<size_t>(mbW));
  memset(aboveNzU.get(), 0, static_cast<size_t>(mbW) * 2);
  memset(aboveNzV.get(), 0, static_cast<size_t>(mbW) * 2);

  for (int mbY = 0; mbY < mbH; ++mbY) {
    if (shouldCancel && shouldCancel(cancelCtx)) {
      LOG_DBG("WEBP", "Cancelled WebP decode at macroblock row %d/%d", mbY, mbH);
      return false;
    }
    Vp8BoolDecoder& tok = st->tokenParts[mbY & (st->numTokenParts - 1)];

    uint8_t leftBModes[4] = {vp8::B_DC_PRED, vp8::B_DC_PRED, vp8::B_DC_PRED, vp8::B_DC_PRED};
    uint8_t leftNzY[4] = {0, 0, 0, 0};
    uint8_t leftNzY2 = 0;
    uint8_t leftNzU[2] = {0, 0};
    uint8_t leftNzV[2] = {0, 0};
    uint8_t leftCol[16];
    memset(leftCol, 129, sizeof(leftCol));

    for (int mbX = 0; mbX < mbW; ++mbX) {
      int segId = 0;
      if (st->segmentationEnabled && st->updateMbSegMap) {
        segId = st->part0.readTree(vp8::kMbSegmentTree, st->segTreeProbs);
      }
      const SegmentQuant& q = st->segQuant[segId & 3];
      const bool skipCoeffs = st->mbNoSkipCoeff ? (st->part0.readBool(st->probSkipFalse) != 0) : false;

      const int yMode = st->part0.readTree(vp8::kKfYModeTree, vp8::kKfYModeProbs);
      uint8_t mbBModes[16];
      if (yMode == vp8::B_PRED) {
        for (int r = 0; r < 4; ++r) {
          for (int c = 0; c < 4; ++c) {
            const uint8_t am = (r == 0) ? aboveBModes[mbX * 4 + c] : mbBModes[(r - 1) * 4 + c];
            const uint8_t lm = (c == 0) ? leftBModes[r] : mbBModes[r * 4 + (c - 1)];
            mbBModes[r * 4 + c] =
                static_cast<uint8_t>(st->part0.readTree(vp8::kBModeTree, vp8::kKfBModeProbs[am][lm]));
          }
        }
        for (int i = 0; i < 4; ++i) {
          aboveBModes[mbX * 4 + i] = mbBModes[12 + i];
          leftBModes[i] = mbBModes[i * 4 + 3];
        }
      } else {
        const uint8_t bm = static_cast<uint8_t>(vp8::kYModeToBMode[yMode]);
        for (int i = 0; i < 4; ++i) {
          aboveBModes[mbX * 4 + i] = bm;
          leftBModes[i] = bm;
        }
      }

      // UV intra mode (always present in Partition 0 even though we output Y luminance only)
      (void)st->part0.readTree(vp8::kUvModeTree, vp8::kKfUvModeProbs);

      uint8_t* mbDst = yStrip.get() + mbX * 16;
      const uint8_t* mbAbove = aboveY.get() + mbX * 16;
      const uint8_t mbTopLeft = (mbY == 0) ? 127 : ((mbX == 0) ? 129 : aboveY[mbX * 16 - 1]);

      if (skipCoeffs) {
        // Zero all nonzero contexts for Y/U/V; preserve Y2 context if B_PRED.
        for (int i = 0; i < 4; ++i) {
          aboveNzY[mbX * 4 + i] = 0;
          leftNzY[i] = 0;
        }
        if (yMode != vp8::B_PRED) {
          aboveNzY2[mbX] = 0;
          leftNzY2 = 0;
        }
        for (int i = 0; i < 2; ++i) {
          aboveNzU[mbX * 2 + i] = 0;
          leftNzU[i] = 0;
          aboveNzV[mbX * 2 + i] = 0;
          leftNzV[i] = 0;
        }

        if (yMode != vp8::B_PRED) {
          predictY16x16(yMode, mbDst, stride, mbAbove, leftCol, mbTopLeft, mbY > 0, mbX > 0);
        } else {
          for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
              uint8_t A[8];
              uint8_t L[4];
              uint8_t tl;
              if (r == 0) {
                memcpy(A, mbAbove + c * 4, 8);
                tl = (c == 0) ? mbTopLeft : mbAbove[c * 4 - 1];
              } else {
                const uint8_t* prevRow = mbDst + (r * 4 - 1) * stride;
                memcpy(A, prevRow + c * 4, 4);
                if (c < 3) {
                  memcpy(A + 4, prevRow + c * 4 + 4, 4);
                } else {
                  memcpy(A + 4, mbAbove + 16, 4);
                }
                tl = (c == 0) ? leftCol[r * 4 - 1] : prevRow[c * 4 - 1];
              }
              if (c == 0) {
                memcpy(L, leftCol + r * 4, 4);
              } else {
                for (int k = 0; k < 4; ++k) L[k] = mbDst[(r * 4 + k) * stride + c * 4 - 1];
              }
              predictB4x4(mbBModes[r * 4 + c], mbDst + r * 4 * stride + c * 4, stride, A, L, tl);
            }
          }
        }
      } else {
        const bool hasY2 = (yMode != vp8::B_PRED);
        int16_t y2Dc[16] = {};
        if (hasY2) {
          int16_t y2Coeffs[16] = {};
          bool y2HasAc = false;
          const bool nz = decodeCoeffBlock(tok, st->coeffProbs, 1, 0, aboveNzY2[mbX] + leftNzY2, q.y2DcQ, q.y2AcQ,
                                           y2Coeffs, y2HasAc);
          aboveNzY2[mbX] = nz ? 1 : 0;
          leftNzY2 = nz ? 1 : 0;
          if (nz) iht4x4(y2Coeffs, y2Dc);
          predictY16x16(yMode, mbDst, stride, mbAbove, leftCol, mbTopLeft, mbY > 0, mbX > 0);
        }

        // Decode & reconstruct the 16 Y 4x4 subblocks in raster order
        for (int r = 0; r < 4; ++r) {
          for (int c = 0; c < 4; ++c) {
            int16_t coeffs[16] = {};
            bool hasAc = false;
            const int planeType = hasY2 ? 0 : 3;
            const int firstCoeff = hasY2 ? 1 : 0;
            const int ctx = aboveNzY[mbX * 4 + c] + leftNzY[r];
            const bool nz = decodeCoeffBlock(tok, st->coeffProbs, planeType, firstCoeff, ctx, q.yDcQ, q.yAcQ, coeffs,
                                             hasAc);
            aboveNzY[mbX * 4 + c] = nz ? 1 : 0;
            leftNzY[r] = nz ? 1 : 0;

            uint8_t* blkDst = mbDst + r * 4 * stride + c * 4;
            if (!hasY2) {
              uint8_t A[8];
              uint8_t L[4];
              uint8_t tl;
              if (r == 0) {
                memcpy(A, mbAbove + c * 4, 8);
                tl = (c == 0) ? mbTopLeft : mbAbove[c * 4 - 1];
              } else {
                const uint8_t* prevRow = mbDst + (r * 4 - 1) * stride;
                memcpy(A, prevRow + c * 4, 4);
                if (c < 3) {
                  memcpy(A + 4, prevRow + c * 4 + 4, 4);
                } else {
                  memcpy(A + 4, mbAbove + 16, 4);
                }
                tl = (c == 0) ? leftCol[r * 4 - 1] : prevRow[c * 4 - 1];
              }
              if (c == 0) {
                memcpy(L, leftCol + r * 4, 4);
              } else {
                for (int k = 0; k < 4; ++k) L[k] = mbDst[(r * 4 + k) * stride + c * 4 - 1];
              }
              predictB4x4(mbBModes[r * 4 + c], blkDst, stride, A, L, tl);
            } else {
              coeffs[0] = y2Dc[r * 4 + c];
            }

            if (nz || (hasY2 && coeffs[0] != 0)) {
              addIdct4x4(coeffs, hasAc, blkDst, stride);
            }
          }
        }

        // Advance U and V token streams & nonzero contexts (chroma pixels are not needed for e-ink grayscale)
        for (int r = 0; r < 2; ++r) {
          for (int c = 0; c < 2; ++c) {
            bool dummyAc = false;
            const bool nz =
                decodeCoeffBlock(tok, st->coeffProbs, 2, 0, aboveNzU[mbX * 2 + c] + leftNzU[r], 1, 1, nullptr, dummyAc);
            aboveNzU[mbX * 2 + c] = nz ? 1 : 0;
            leftNzU[r] = nz ? 1 : 0;
          }
        }
        for (int r = 0; r < 2; ++r) {
          for (int c = 0; c < 2; ++c) {
            bool dummyAc = false;
            const bool nz =
                decodeCoeffBlock(tok, st->coeffProbs, 2, 0, aboveNzV[mbX * 2 + c] + leftNzV[r], 1, 1, nullptr, dummyAc);
            aboveNzV[mbX * 2 + c] = nz ? 1 : 0;
            leftNzV[r] = nz ? 1 : 0;
          }
        }
      }

      // Save rightmost column of current MB for the next MB's left boundary
      for (int y = 0; y < 16; ++y) leftCol[y] = mbDst[y * stride + 15];
    }

    if (st->part0.hasError() || tok.hasError()) {
      LOG_ERR("WEBP", "Bitstream error at macroblock row %d", mbY);
      return false;
    }

    // Save bottom row of current MB strip into aboveY (plus 4 replicated rightmost edge pixels)
    const uint8_t* bottomRow = yStrip.get() + 15 * stride;
    memcpy(aboveY.get(), bottomRow, static_cast<size_t>(stride));
    const uint8_t edgePx = bottomRow[stride - 1];
    aboveY[stride + 0] = edgePx;
    aboveY[stride + 1] = edgePx;
    aboveY[stride + 2] = edgePx;
    aboveY[stride + 3] = edgePx;

    // Stream decoded grayscale rows to scaler + Atkinson BMP writer
    const int rowBase = mbY * 16;
    const int rowsToEmit = std::min(16, info.height - rowBase);
    for (int r = 0; r < rowsToEmit; ++r) {
      if (!scaler.writeRow(yStrip.get() + r * stride, rowBase + r)) {
        return false;
      }
    }
  }

  LOG_DBG("WEBP", "Successfully converted WebP to BMP");
  return true;
}

bool WebpToBmpConverter::webpFileToBmpStream(HalFile& webpFile, Print& bmpOut, bool crop, bool originalThresholds) {
  const int targetWidth = display.getDisplayHeight();
  const int targetHeight = display.getDisplayWidth();
  return webpFileToBmpStreamInternal(webpFile, bmpOut, targetWidth, targetHeight, false, crop, originalThresholds);
}

bool WebpToBmpConverter::webpFileTo1BitBmpStreamWithSize(HalFile& webpFile, Print& bmpOut, int targetMaxWidth,
                                                         int targetMaxHeight, bool crop, bool mangaMode,
                                                         bool (*shouldCancel)(void*), void* cancelCtx) {
  return webpFileToBmpStreamInternal(webpFile, bmpOut, targetMaxWidth, targetMaxHeight, true, crop, false, mangaMode,
                                     shouldCancel, cancelCtx);
}
