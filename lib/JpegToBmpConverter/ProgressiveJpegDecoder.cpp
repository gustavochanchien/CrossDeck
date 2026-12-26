#include "ProgressiveJpegDecoder.h"

#include <Logging.h>
#include <Memory.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>

#include "BmpStreamWriter.h"

namespace {

constexpr int kMaxFullWidth = 2048;
constexpr int kMaxFullHeight = 3072;
constexpr int kMaxScaledWidth = 4096;
constexpr int kMaxScaledHeight = 6144;
constexpr size_t kMaxLumaScans = 16;
constexpr size_t kMaxHuffPool = 24;
constexpr size_t kScanBufBytes = 512;
constexpr size_t kParseBufBytes = 1024;
constexpr int kBlocksPerChunk = 64;  // 64 * 128 B = 8 KB max contiguous coeff chunk
constexpr int kMaxCoeffChunks = (kMaxScaledWidth / 8 + kBlocksPerChunk - 1) / kBlocksPerChunk;

// Zigzag scan order -> natural 8x8 index (row * 8 + col).
constexpr uint8_t kZigZag[64] = {
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
    41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
    30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

// Zigzag scan order -> top-left 4x4 index (row * 4 + col), or 0xFF if outside 4x4.
constexpr std::array<uint8_t, 64> buildZigZagTo4x4() {
  std::array<uint8_t, 64> out{};
  for (int k = 0; k < 64; ++k) {
    const uint8_t nat = kZigZag[k];
    const uint8_t row = nat >> 3;
    const uint8_t col = nat & 7;
    out[k] = (row < 4 && col < 4) ? static_cast<uint8_t>((row << 2) | col) : 0xFF;
  }
  return out;
}

constexpr auto kZigZagTo4x4 = buildZigZagTo4x4();
static_assert(kZigZagTo4x4[0] == 0 && kZigZagTo4x4[24] == 15 && kZigZagTo4x4[25] == 0xFF,
              "kZigZagTo4x4 must match top-left 4x4 positions of kZigZag");

inline uint16_t readBE16(const uint8_t* p) {
  return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

inline uint8_t clampByte(int32_t v) {
  if (v <= 0) return 0;
  if (v >= 255) return 255;
  return static_cast<uint8_t>(v);
}

inline int32_t clampRange(int32_t v, int32_t lo, int32_t hi) {
  if (v < lo) return lo;
  if (v > hi) return hi;
  return v;
}

inline int huffExtend(uint32_t v, int bits) {
  if (bits <= 0) return 0;
  const uint32_t vt = 1u << (bits - 1);
  return (v < vt) ? static_cast<int>(v) - static_cast<int>((1u << bits) - 1u) : static_cast<int>(v);
}

struct RawDht {
  bool valid = false;
  uint8_t bits[16] = {};
  uint8_t vals[256] = {};
  uint16_t count = 0;
};

struct HuffTable {
  uint16_t fastLut[256] = {};  // (codeLen << 8) | symbol; 0 means length > 8
  int32_t maxCode[17] = {};
  int32_t valOffset[17] = {};
  uint8_t bits[16] = {};
  uint8_t vals[256] = {};
  uint16_t count = 0;

  bool matches(const RawDht& raw) const {
    return raw.valid && count == raw.count && memcmp(bits, raw.bits, 16) == 0 &&
           (count == 0 || memcmp(vals, raw.vals, count) == 0);
  }

  bool build(const RawDht& raw) {
    if (!raw.valid || raw.count > 256) return false;
    memset(fastLut, 0, sizeof(fastLut));
    for (int i = 0; i < 17; ++i) {
      maxCode[i] = -1;
      valOffset[i] = 0;
    }
    memcpy(bits, raw.bits, 16);
    count = raw.count;
    if (count > 0) memcpy(vals, raw.vals, count);

    int32_t code = 0;
    int symIdx = 0;
    for (int len = 1; len <= 16; ++len) {
      const int cnt = raw.bits[len - 1];
      if (cnt > 0) {
        if (symIdx + cnt > 256) return false;
        valOffset[len] = symIdx - code;
        for (int j = 0; j < cnt; ++j) {
          if (len <= 8) {
            const int fillBits = 8 - len;
            const int base = code << fillBits;
            const int span = 1 << fillBits;
            const uint16_t entry = static_cast<uint16_t>((len << 8) | vals[symIdx]);
            for (int k = 0; k < span; ++k) {
              if (base + k < 256) fastLut[base + k] = entry;
            }
          }
          ++code;
          ++symIdx;
        }
        maxCode[len] = code - 1;
      }
      code <<= 1;
    }
    return true;
  }
};

struct CompInfo {
  uint8_t id = 0;
  uint8_t hSamp = 1;
  uint8_t vSamp = 1;
  uint8_t quantId = 0;
};

struct ScanCompRef {
  uint8_t compIdx = 0;
  uint8_t hSamp = 1;
  uint8_t vSamp = 1;
  int8_t dcHuffIdx = -1;
};

struct ScanSpec {
  uint32_t entropyStart = 0;
  uint32_t entropyEnd = 0;
  uint16_t restartInterval = 0;
  uint8_t ss = 0;
  uint8_t se = 0;
  uint8_t ah = 0;
  uint8_t al = 0;
  uint8_t ns = 0;
  bool interleaved = false;
  int8_t acHuffIdx = -1;
  ScanCompRef comps[4] = {};
};

struct HalfBlock {
  uint64_t nzMask = 0;
  int16_t c[16] = {};
};

struct ScanCursor {
  ScanSpec spec;
  uint32_t filePos = 0;
  uint32_t fileEnd = 0;
  uint32_t bitBuf = 0;
  int bitCount = 0;
  uint16_t bufPos = 0;
  uint16_t bufLen = 0;
  int16_t dcPred = 0;
  uint16_t eobRun = 0;
  uint32_t mcuUntilRestart = 0;
  bool hitMarker = false;
  uint8_t markerByte = 0;
  uint8_t buf[kScanBufBytes] = {};

  void init(const ScanSpec& s) {
    spec = s;
    filePos = s.entropyStart;
    fileEnd = s.entropyEnd;
    bitBuf = 0;
    bitCount = 0;
    bufPos = 0;
    bufLen = 0;
    dcPred = 0;
    eobRun = 0;
    mcuUntilRestart = s.restartInterval;
    hitMarker = false;
    markerByte = 0;
  }

  bool nextRawByte(HalFile& file, uint8_t& out) {
    if (bufPos < bufLen) {
      out = buf[bufPos++];
      return true;
    }
    if (filePos >= fileEnd) return false;
    const uint32_t rem = fileEnd - filePos;
    // Align the first refill to a 512-byte SD sector boundary so every subsequent
    // 512-byte refill reads a single SD sector instead of straddling two sectors.
    const size_t sectorRem = kScanBufBytes - static_cast<size_t>(filePos & (kScanBufBytes - 1u));
    const size_t want = rem < sectorRem ? static_cast<size_t>(rem) : sectorRem;
    if (!file.seek(filePos)) {
      filePos = fileEnd;
      return false;
    }
    const int n = file.read(buf, want);
    if (n <= 0) {
      filePos = fileEnd;
      return false;
    }
    filePos += static_cast<uint32_t>(n);
    bufLen = static_cast<uint16_t>(n);
    bufPos = 1;
    out = buf[0];
    return true;
  }

  void fillBits(HalFile& file) {
    while (bitCount <= 24) {
      uint8_t b = 0;
      if (!hitMarker) {
        if (!nextRawByte(file, b)) {
          hitMarker = true;
          b = 0;
        } else if (b == 0xFF) {
          uint8_t b2 = 0;
          while (true) {
            if (!nextRawByte(file, b2)) {
              hitMarker = true;
              b = 0;
              break;
            }
            if (b2 != 0xFF) break;
          }
          if (!hitMarker) {
            if (b2 == 0x00) {
              b = 0xFF;
            } else {
              hitMarker = true;
              markerByte = b2;
              b = 0;
            }
          }
        }
      }
      bitBuf |= static_cast<uint32_t>(b) << (24 - bitCount);
      bitCount += 8;
    }
  }

  uint32_t readBits(HalFile& file, int n) {
    if (n <= 0) return 0;
    if (bitCount < n) fillBits(file);
    const uint32_t v = bitBuf >> (32 - n);
    bitBuf <<= n;
    bitCount -= n;
    return v;
  }

  int readBit(HalFile& file) {
    if (bitCount < 1) fillBits(file);
    const int b = static_cast<int>(bitBuf >> 31);
    bitBuf <<= 1;
    bitCount -= 1;
    return b;
  }

  int decodeSymbol(HalFile& file, const HuffTable& ht) {
    if (bitCount < 16) fillBits(file);
    const uint8_t idx = static_cast<uint8_t>(bitBuf >> 24);
    const uint16_t fast = ht.fastLut[idx];
    const int fastLen = fast >> 8;
    if (fastLen != 0) {
      bitBuf <<= fastLen;
      bitCount -= fastLen;
      return static_cast<int>(fast & 0xFF);
    }
    for (int len = 9; len <= 16; ++len) {
      const int32_t code = static_cast<int32_t>(bitBuf >> (32 - len));
      if (ht.maxCode[len] >= 0 && code <= ht.maxCode[len]) {
        bitBuf <<= len;
        bitCount -= len;
        const int symIdx = code + ht.valOffset[len];
        if (symIdx >= 0 && symIdx < static_cast<int>(ht.count)) {
          return static_cast<int>(ht.vals[symIdx]);
        }
        return -1;
      }
    }
    return -1;
  }

  void handleRestart(HalFile& file) {
    if (spec.restartInterval == 0) return;
    if (mcuUntilRestart > 0) {
      --mcuUntilRestart;
      return;
    }
    // Synchronize to RST0..RST7 marker between restart intervals.
    bitBuf = 0;
    bitCount = 0;
    if (hitMarker && markerByte >= 0xD0 && markerByte <= 0xD7) {
      hitMarker = false;
      markerByte = 0;
    } else if (!hitMarker) {
      uint8_t b = 0;
      while (nextRawByte(file, b)) {
        if (b != 0xFF) continue;
        while (b == 0xFF && nextRawByte(file, b)) {
        }
        if (b >= 0xD0 && b <= 0xD7) break;
        if (b != 0x00) {
          hitMarker = true;
          markerByte = b;
          break;
        }
      }
    }
    dcPred = 0;
    eobRun = 0;
    mcuUntilRestart = spec.restartInterval - 1;
  }
};

// Buffered sequential reader used only during initial header & scan-offset parsing.
struct ParseReader {
  HalFile* file = nullptr;
  uint32_t fileSize = 0;
  uint32_t filePos = 0;
  uint16_t bufPos = 0;
  uint16_t bufLen = 0;
  uint8_t buf[kParseBufBytes] = {};

  void init(HalFile& f, uint32_t sz) {
    file = &f;
    fileSize = sz;
    filePos = 0;
    bufPos = 0;
    bufLen = 0;
  }

  uint32_t tell() const { return filePos - (bufLen - bufPos); }

  bool seek(uint32_t pos) {
    if (pos > fileSize) return false;
    const uint32_t bufStart = filePos - bufLen;
    if (pos >= bufStart && pos <= filePos) {
      bufPos = static_cast<uint16_t>(pos - bufStart);
      return true;
    }
    if (!file->seek(pos)) return false;
    filePos = pos;
    bufPos = 0;
    bufLen = 0;
    return true;
  }

  bool readByte(uint8_t& out) {
    if (bufPos < bufLen) {
      out = buf[bufPos++];
      return true;
    }
    if (filePos >= fileSize) return false;
    const uint32_t rem = fileSize - filePos;
    const size_t want = rem < kParseBufBytes ? static_cast<size_t>(rem) : kParseBufBytes;
    if (!file->seek(filePos)) return false;
    const int n = file->read(buf, want);
    if (n <= 0) return false;
    filePos += static_cast<uint32_t>(n);
    bufLen = static_cast<uint16_t>(n);
    bufPos = 1;
    out = buf[0];
    return true;
  }

  bool readBytes(uint8_t* dst, size_t len) {
    size_t got = 0;
    while (got < len) {
      if (bufPos < bufLen) {
        const size_t avail = bufLen - bufPos;
        const size_t take = (len - got) < avail ? (len - got) : avail;
        memcpy(dst + got, buf + bufPos, take);
        bufPos = static_cast<uint16_t>(bufPos + take);
        got += take;
      } else {
        uint8_t b = 0;
        if (!readByte(b)) return false;
        dst[got++] = b;
      }
    }
    return true;
  }
};

struct ParseScratch {
  ParseReader reader;
  RawDht dcDht[4];
  RawDht acDht[4];
};

struct ParsedImage {
  int width = 0;
  int height = 0;
  int numComps = 0;
  int maxH = 1;
  int maxV = 1;
  CompInfo comps[4] = {};
  uint16_t dqt[4][64] = {};
  bool dqtValid[4] = {};
  int8_t adobeTransform = -1;
  bool hasSof2 = false;
  bool hasDcScan = false;
  ScanSpec lumaScans[kMaxLumaScans] = {};
  size_t numLumaScans = 0;
  std::unique_ptr<HuffTable> huffPool[kMaxHuffPool];
  size_t numHuffTables = 0;
};

int8_t attachHuffTable(const RawDht& raw, ParsedImage& img) {
  if (!raw.valid) return -1;
  for (size_t i = 0; i < img.numHuffTables; ++i) {
    if (img.huffPool[i]->matches(raw)) {
      return static_cast<int8_t>(i);
    }
  }
  if (img.numHuffTables >= kMaxHuffPool) return -1;
  auto ht = makeUniqueNoThrow<HuffTable>();
  if (!ht || !ht->build(raw)) return -1;
  const size_t idx = img.numHuffTables++;
  img.huffPool[idx] = std::move(ht);
  return static_cast<int8_t>(idx);
}

bool parseProgressiveStructure(HalFile& file, ParsedImage& img, bool (*shouldCancel)(void*), void* cancelCtx,
                               bool& outCancelled) {
  outCancelled = false;
  const size_t fileSize = file.size();
  if (fileSize < 16 || fileSize > 0x7FFFFFFFu) return false;
  if (!file.seek(0)) return false;

  auto scratch = makeUniqueNoThrow<ParseScratch>();
  if (!scratch) return false;
  scratch->reader.init(file, static_cast<uint32_t>(fileSize));

  uint8_t soi[2] = {};
  if (!scratch->reader.readBytes(soi, 2) || soi[0] != 0xFF || soi[1] != 0xD8) {
    return false;
  }

  uint16_t restartInterval = 0;
  uint8_t pendingMarker = 0;
  uint32_t markersSeen = 0;

  while (markersSeen < 1024) {
    if ((markersSeen & 15u) == 0 && shouldCancel && shouldCancel(cancelCtx)) {
      outCancelled = true;
      return false;
    }
    ++markersSeen;

    uint8_t marker = 0;
    if (pendingMarker != 0) {
      marker = pendingMarker;
      pendingMarker = 0;
    } else {
      uint8_t b = 0;
      do {
        if (!scratch->reader.readByte(b)) return false;
      } while (b != 0xFF);
      do {
        if (!scratch->reader.readByte(b)) return false;
      } while (b == 0xFF);
      marker = b;
    }

    if (marker == 0xD9) break;  // EOI
    if (marker == 0x00 || marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) continue;

    // Immediately reject baseline / extended sequential / arithmetic / lossless frames.
    if (marker == 0xC0 || marker == 0xC1 || (marker >= 0xC3 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 &&
                                             marker != 0xCC)) {
      return false;
    }
    if (marker == 0xCC) return false;  // DAC (arithmetic coding)

    uint8_t lenBuf[2] = {};
    if (!scratch->reader.readBytes(lenBuf, 2)) return false;
    const uint16_t segLen = readBE16(lenBuf);
    if (segLen < 2) return false;
    const uint32_t segStart = scratch->reader.tell();
    const uint32_t segEnd = segStart + (segLen - 2u);
    if (segEnd > fileSize) return false;

    if (marker == 0xC2) {
      // SOF2: Progressive DCT frame header
      if (img.hasSof2 || segLen < 11) return false;
      uint8_t hdr[6] = {};
      if (!scratch->reader.readBytes(hdr, 6)) return false;
      const uint8_t prec = hdr[0];
      img.height = static_cast<int>(readBE16(hdr + 1));
      img.width = static_cast<int>(readBE16(hdr + 3));
      img.numComps = hdr[5];
      if (prec != 8 || img.width <= 0 || img.height <= 0 || img.width > kMaxScaledWidth ||
          img.height > kMaxScaledHeight) {
        return false;
      }
      if (img.numComps != 1 && img.numComps != 3) return false;
      if (segLen != 8 + img.numComps * 3) return false;

      img.maxH = 1;
      img.maxV = 1;
      for (int i = 0; i < img.numComps; ++i) {
        uint8_t c[3] = {};
        if (!scratch->reader.readBytes(c, 3)) return false;
        img.comps[i].id = c[0];
        img.comps[i].hSamp = static_cast<uint8_t>(c[1] >> 4);
        img.comps[i].vSamp = static_cast<uint8_t>(c[1] & 0x0F);
        img.comps[i].quantId = c[2];
        if (img.comps[i].hSamp < 1 || img.comps[i].hSamp > 4 || img.comps[i].vSamp < 1 || img.comps[i].vSamp > 4 ||
            img.comps[i].quantId >= 4) {
          return false;
        }
        if (img.comps[i].hSamp > img.maxH) img.maxH = img.comps[i].hSamp;
        if (img.comps[i].vSamp > img.maxV) img.maxV = img.comps[i].vSamp;
      }
      // Require luma (component 0) at full sampling resolution (standard 4:4:4, 4:2:2, 4:2:0, gray).
      if (img.comps[0].hSamp != img.maxH || img.comps[0].vSamp != img.maxV) return false;
      // Reject raw RGB component IDs ('R','G','B') where component 0 is not luma.
      if (img.numComps == 3 && img.comps[0].id == 'R' && img.comps[1].id == 'G' && img.comps[2].id == 'B') {
        return false;
      }
      img.hasSof2 = true;
    } else if (marker == 0xEE) {
      // APP14 Adobe color transform marker
      if (segLen >= 14) {
        uint8_t adobe[12] = {};
        if (!scratch->reader.readBytes(adobe, 12)) return false;
        if (memcmp(adobe, "Adobe", 5) == 0) {
          img.adobeTransform = static_cast<int8_t>(adobe[11]);
        }
      }
      if (!scratch->reader.seek(segEnd)) return false;
    } else if (marker == 0xDB) {
      // DQT: Quantization table(s)
      while (scratch->reader.tell() < segEnd) {
        uint8_t pqTq = 0;
        if (!scratch->reader.readByte(pqTq)) return false;
        const uint8_t pq = pqTq >> 4;
        const uint8_t tq = pqTq & 0x0F;
        if (pq > 1 || tq >= 4) return false;
        if (pq == 0) {
          uint8_t q[64];
          if (!scratch->reader.readBytes(q, 64)) return false;
          for (int k = 0; k < 64; ++k) img.dqt[tq][k] = q[k];
        } else {
          uint8_t q[128];
          if (!scratch->reader.readBytes(q, 128)) return false;
          for (int k = 0; k < 64; ++k) img.dqt[tq][k] = readBE16(q + k * 2);
        }
        img.dqtValid[tq] = true;
      }
      if (scratch->reader.tell() != segEnd) return false;
    } else if (marker == 0xDD) {
      // DRI: Define Restart Interval
      if (segLen != 4) return false;
      uint8_t dri[2] = {};
      if (!scratch->reader.readBytes(dri, 2)) return false;
      restartInterval = readBE16(dri);
    } else if (marker == 0xC4) {
      // DHT: Define Huffman Table(s)
      while (scratch->reader.tell() < segEnd) {
        uint8_t tcTh = 0;
        if (!scratch->reader.readByte(tcTh)) return false;
        const uint8_t tc = tcTh >> 4;
        const uint8_t th = tcTh & 0x0F;
        if (tc > 1 || th >= 4) return false;
        RawDht& dst = (tc == 0) ? scratch->dcDht[th] : scratch->acDht[th];
        dst.valid = false;
        if (!scratch->reader.readBytes(dst.bits, 16)) return false;
        uint16_t total = 0;
        for (int i = 0; i < 16; ++i) total = static_cast<uint16_t>(total + dst.bits[i]);
        if (total > 256 || scratch->reader.tell() + total > segEnd) return false;
        dst.count = total;
        if (total > 0 && !scratch->reader.readBytes(dst.vals, total)) return false;
        dst.valid = true;
      }
      if (scratch->reader.tell() != segEnd) return false;
    } else if (marker == 0xDA) {
      // SOS: Start of Scan
      if (!img.hasSof2) return false;
      uint8_t ns = 0;
      if (!scratch->reader.readByte(ns) || ns < 1 || ns > img.numComps || segLen != 6 + ns * 2) {
        return false;
      }
      ScanSpec spec{};
      spec.ns = ns;
      spec.interleaved = (ns > 1);
      spec.restartInterval = restartInterval;

      bool hasLuma = false;
      uint8_t compTd[4] = {};
      uint8_t lumaTa = 0;
      for (int i = 0; i < ns; ++i) {
        uint8_t sc[2] = {};
        if (!scratch->reader.readBytes(sc, 2)) return false;
        int found = -1;
        for (int c = 0; c < img.numComps; ++c) {
          if (img.comps[c].id == sc[0]) {
            found = c;
            break;
          }
        }
        if (found < 0) return false;
        const uint8_t td = sc[1] >> 4;
        const uint8_t ta = sc[1] & 0x0F;
        if (td >= 4 || ta >= 4) return false;
        spec.comps[i].compIdx = static_cast<uint8_t>(found);
        spec.comps[i].hSamp = img.comps[found].hSamp;
        spec.comps[i].vSamp = img.comps[found].vSamp;
        compTd[i] = td;
        if (found == 0) {
          hasLuma = true;
          lumaTa = ta;
        }
      }
      uint8_t ssSeAhl[3] = {};
      if (!scratch->reader.readBytes(ssSeAhl, 3)) return false;
      spec.ss = ssSeAhl[0];
      spec.se = ssSeAhl[1];
      spec.ah = ssSeAhl[2] >> 4;
      spec.al = ssSeAhl[2] & 0x0F;
      if (spec.ss > spec.se || spec.se >= 64 || spec.ah > 13 || spec.al > 13) return false;
      if (spec.ss == 0 && spec.se != 0) return false;  // Progressive forbids mixed DC+AC scan
      if (spec.ss > 0 && spec.interleaved) return false;

      spec.entropyStart = scratch->reader.tell();

      // Scan forward over entropy-coded data to locate the next non-RST marker.
      uint8_t nextMarker = 0xD9;
      uint32_t entropyEnd = static_cast<uint32_t>(fileSize);
      uint32_t bytesScanned = 0;
      while (true) {
        uint8_t b = 0;
        if (!scratch->reader.readByte(b)) {
          entropyEnd = static_cast<uint32_t>(fileSize);
          nextMarker = 0xD9;
          break;
        }
        if ((++bytesScanned & 32767u) == 0) {
          if (shouldCancel && shouldCancel(cancelCtx)) {
            outCancelled = true;
            return false;
          }
          vTaskDelay(1);
        }
        if (b != 0xFF) continue;
        const uint32_t markerStart = scratch->reader.tell() - 1;
        uint8_t b2 = 0;
        while (true) {
          if (!scratch->reader.readByte(b2)) {
            entropyEnd = markerStart;
            nextMarker = 0xD9;
            goto scan_done;
          }
          if (b2 != 0xFF) break;
        }
        if (b2 == 0x00 || (b2 >= 0xD0 && b2 <= 0xD7)) {
          continue;  // Byte stuffing or restart marker inside entropy data
        }
        entropyEnd = markerStart;
        nextMarker = b2;
        break;
      }
    scan_done:
      spec.entropyEnd = entropyEnd;
      pendingMarker = nextMarker;

      if (hasLuma) {
        if (img.numLumaScans >= kMaxLumaScans) return false;
        if (spec.ss == 0) {
          img.hasDcScan = true;
          if (spec.ah == 0) {
            for (int i = 0; i < spec.ns; ++i) {
              spec.comps[i].dcHuffIdx = attachHuffTable(scratch->dcDht[compTd[i]], img);
              if (spec.comps[i].dcHuffIdx < 0) return false;
            }
          }
        } else {
          spec.acHuffIdx = attachHuffTable(scratch->acDht[lumaTa], img);
          if (spec.acHuffIdx < 0) return false;
        }
        img.lumaScans[img.numLumaScans++] = spec;
      }
    } else {
      // Skip APPn / COM / unknown markers.
      if (!scratch->reader.seek(segEnd)) return false;
    }
  }

  if (!img.hasSof2 || !img.hasDcScan || img.numLumaScans == 0) return false;
  if (!img.dqtValid[img.comps[0].quantId]) return false;
  // Adobe APP14 transform == 0 for 3-component JPEG means RGB (component 0 is R, not Y).
  if (img.numComps == 3 && img.adobeTransform == 0) return false;
  return true;
}

// Decode a single non-interleaved AC scan block.
// Full 1:1 mode (halfBlock == nullptr): writes all 64 zigzag coefficients into fullBlock[0..63].
// 1/2-scale 4x4 mode (halfBlock != nullptr): tracks all 64 nonzero positions in halfBlock->nzMask
// so refinement bits stay bitstream-exact while storing only the top-left 4x4 coefficients.
bool decodeAcBlock(ScanCursor& cur, HalFile& file, const HuffTable& ht, int16_t* fullBlock, HalfBlock* halfBlock) {
  const int ss = cur.spec.ss;
  const int se = cur.spec.se;
  const int al = cur.spec.al;

  auto setCoeff = [&](int k, int16_t val) {
    if (halfBlock == nullptr) {
      fullBlock[k] = val;
    } else if (val != 0) {
      halfBlock->nzMask |= (1ULL << k);
      const uint8_t slot = kZigZagTo4x4[k];
      if (slot != 0xFF) halfBlock->c[slot] = val;
    }
  };

  auto isNonZero = [&](int k) -> bool {
    return (halfBlock == nullptr) ? (fullBlock[k] != 0) : (((halfBlock->nzMask >> k) & 1ULL) != 0);
  };

  auto refineCoeff = [&](int k, int16_t p1, int16_t m1) {
    int16_t* target = nullptr;
    if (halfBlock == nullptr) {
      target = &fullBlock[k];
    } else {
      const uint8_t slot = kZigZagTo4x4[k];
      if (slot != 0xFF) target = &halfBlock->c[slot];
    }
    if (!target) return;
    int16_t& c = *target;
    const uint16_t absC = c < 0 ? static_cast<uint16_t>(0u - static_cast<uint16_t>(c)) : static_cast<uint16_t>(c);
    if ((absC & static_cast<uint16_t>(p1)) == 0) {
      c = static_cast<int16_t>(c + (c > 0 ? p1 : m1));
    }
  };

  if (cur.spec.ah == 0) {
    if (cur.eobRun > 0) {
      --cur.eobRun;
      return true;
    }
    for (int k = ss; k <= se; ++k) {
      const int rs = cur.decodeSymbol(file, ht);
      if (rs < 0) return false;
      const int r = rs >> 4;
      const int s = rs & 0x0F;
      if (s == 0) {
        if (r == 15) {
          k += 15;
        } else {
          cur.eobRun = static_cast<uint16_t>((1u << r) + cur.readBits(file, r) - 1u);
          break;
        }
      } else {
        k += r;
        if (k > se) break;
        const int v = huffExtend(cur.readBits(file, s), s);
        setCoeff(k, static_cast<int16_t>(static_cast<uint16_t>(v) << al));
      }
    }
    return true;
  }

  // AC successive approximation refinement scan (Ah > 0).
  const int16_t p1 = static_cast<int16_t>(1 << al);
  const int16_t m1 = static_cast<int16_t>(-(1 << al));
  int k = ss;

  if (cur.eobRun == 0) {
    for (; k <= se; ++k) {
      const int rs = cur.decodeSymbol(file, ht);
      if (rs < 0) return false;
      int r = rs >> 4;
      const int s = rs & 0x0F;
      int16_t newVal = 0;
      if (s != 0) {
        if (s != 1) return false;
        newVal = cur.readBit(file) ? p1 : m1;
      } else if (r != 15) {
        cur.eobRun = static_cast<uint16_t>((1u << r) + cur.readBits(file, r));
        break;
      }

      while (k <= se) {
        if (isNonZero(k)) {
          if (cur.readBit(file)) refineCoeff(k, p1, m1);
        } else {
          if (r == 0) break;
          --r;
        }
        ++k;
      }
      if (s != 0 && k <= se) {
        setCoeff(k, newVal);
      }
    }
  }

  if (cur.eobRun > 0) {
    for (; k <= se; ++k) {
      if (isNonZero(k) && cur.readBit(file)) {
        refineCoeff(k, p1, m1);
      }
    }
    --cur.eobRun;
  }
  return true;
}

// Standard 12-bit fixed-point separable 8x8 integer IDCT (Loeffler/AAN, matches libjpeg +-1 LSB).
// Operates in-place on d[64] (256 B stack) and clamps dequantized/intermediate values so
// corrupted bitstreams or 16-bit DQTs can never trigger signed int32_t overflow UB.
void idct8x8(const int16_t* zzCoeffs, const uint16_t* dqt, uint8_t* const rows[8], int outX, int maxW) {
  int32_t d[64];
  for (int k = 0; k < 64; ++k) {
    d[kZigZag[k]] = clampRange(static_cast<int32_t>(zzCoeffs[k]) * static_cast<int32_t>(dqt[k]), -2048, 2048);
  }

  for (int r = 0; r < 8; ++r) {
    int32_t* row = d + r * 8;
    if ((row[1] | row[2] | row[3] | row[4] | row[5] | row[6] | row[7]) == 0) {
      const int32_t dc = row[0] * 4;
      row[0] = row[1] = row[2] = row[3] = row[4] = row[5] = row[6] = row[7] = dc;
      continue;
    }

    const int32_t p2 = row[2];
    const int32_t p3 = row[6];
    const int32_t p1 = (p2 + p3) * 2217;  // f2f(0.541196100)
    const int32_t t2 = p1 + p3 * -7568;   // f2f(-1.847759065)
    const int32_t t3 = p1 + p2 * 3135;    // f2f(0.765366865)

    const int32_t p0 = row[0];
    const int32_t p4 = row[4];
    const int32_t t0 = (p0 + p4) * 4096;
    const int32_t t1 = (p0 - p4) * 4096;

    const int32_t x0 = t0 + t3 + 512;
    const int32_t x3 = t0 - t3 + 512;
    const int32_t x1 = t1 + t2 + 512;
    const int32_t x2 = t1 - t2 + 512;

    int32_t o0 = row[7];
    int32_t o1 = row[5];
    int32_t o2 = row[3];
    int32_t o3 = row[1];

    const int32_t q3 = o0 + o2;
    const int32_t q4 = o1 + o3;
    const int32_t q1 = o0 + o3;
    const int32_t q2 = o1 + o2;
    const int32_t q5 = (q3 + q4) * 4816;  // f2f(1.175875602)

    o0 *= 1223;  // f2f(0.298631336)
    o1 *= 8410;  // f2f(2.053119869)
    o2 *= 12586; // f2f(3.072711026)
    o3 *= 6149;  // f2f(1.501321110)

    const int32_t k1 = q5 + q1 * -3686;   // f2f(-0.899976223)
    const int32_t k2 = q5 + q2 * -10498;  // f2f(-2.562915447)
    const int32_t k3 = q3 * -8035;        // f2f(-1.961570560)
    const int32_t k4 = q4 * -1598;        // f2f(-0.390180644)

    o0 += k1 + k3;
    o1 += k2 + k4;
    o2 += k2 + k3;
    o3 += k1 + k4;

    row[0] = clampRange((x0 + o3) >> 10, -16384, 16384);
    row[7] = clampRange((x0 - o3) >> 10, -16384, 16384);
    row[1] = clampRange((x1 + o2) >> 10, -16384, 16384);
    row[6] = clampRange((x1 - o2) >> 10, -16384, 16384);
    row[2] = clampRange((x2 + o1) >> 10, -16384, 16384);
    row[5] = clampRange((x2 - o1) >> 10, -16384, 16384);
    row[3] = clampRange((x3 + o0) >> 10, -16384, 16384);
    row[4] = clampRange((x3 - o0) >> 10, -16384, 16384);
  }

  const int cols = std::min(8, maxW - outX);
  for (int c = 0; c < cols; ++c) {
    const int32_t* v = d + c;
    const int32_t p2 = v[16];
    const int32_t p3 = v[48];
    const int32_t p1 = (p2 + p3) * 2217;
    const int32_t t2 = p1 + p3 * -7568;
    const int32_t t3 = p1 + p2 * 3135;

    const int32_t t0 = (v[0] + v[32]) * 4096;
    const int32_t t1 = (v[0] - v[32]) * 4096;

    constexpr int32_t kBias = 65536 + (128 << 17);
    const int32_t x0 = t0 + t3 + kBias;
    const int32_t x3 = t0 - t3 + kBias;
    const int32_t x1 = t1 + t2 + kBias;
    const int32_t x2 = t1 - t2 + kBias;

    int32_t o0 = v[56];
    int32_t o1 = v[40];
    int32_t o2 = v[24];
    int32_t o3 = v[8];

    const int32_t q3 = o0 + o2;
    const int32_t q4 = o1 + o3;
    const int32_t q1 = o0 + o3;
    const int32_t q2 = o1 + o2;
    const int32_t q5 = (q3 + q4) * 4816;

    o0 *= 1223;
    o1 *= 8410;
    o2 *= 12586;
    o3 *= 6149;

    const int32_t k1 = q5 + q1 * -3686;
    const int32_t k2 = q5 + q2 * -10498;
    const int32_t k3 = q3 * -8035;
    const int32_t k4 = q4 * -1598;

    o0 += k1 + k3;
    o1 += k2 + k4;
    o2 += k2 + k3;
    o3 += k1 + k4;

    const int dx = outX + c;
    rows[0][dx] = clampByte((x0 + o3) >> 17);
    rows[7][dx] = clampByte((x0 - o3) >> 17);
    rows[1][dx] = clampByte((x1 + o2) >> 17);
    rows[6][dx] = clampByte((x1 - o2) >> 17);
    rows[2][dx] = clampByte((x2 + o1) >> 17);
    rows[5][dx] = clampByte((x2 - o1) >> 17);
    rows[3][dx] = clampByte((x3 + o0) >> 17);
    rows[4][dx] = clampByte((x3 - o0) >> 17);
  }
}

// Band-limited 1/2-scale 4x4 integer IDCT evaluated at pixel-pair midpoints {0.5, 2.5, 4.5, 6.5}.
void idct4x4(const int16_t* c16, const uint16_t* dqt4x4, uint8_t* const rows[4], int outX, int maxW) {
  constexpr int32_t K0 = 2896;  // 4096 / sqrt(2) == 4096 * cos(pi/4)
  constexpr int32_t K1 = 3784;  // 4096 * cos(pi/8)
  constexpr int32_t K3 = 1567;  // 4096 * cos(3*pi/8)

  int32_t tmp[16];
  for (int r = 0; r < 4; ++r) {
    const int base = r * 4;
    const int32_t s0 = clampRange(static_cast<int32_t>(c16[base + 0]) * static_cast<int32_t>(dqt4x4[base + 0]), -2048, 2048);
    const int32_t s1 = clampRange(static_cast<int32_t>(c16[base + 1]) * static_cast<int32_t>(dqt4x4[base + 1]), -2048, 2048);
    const int32_t s2 = clampRange(static_cast<int32_t>(c16[base + 2]) * static_cast<int32_t>(dqt4x4[base + 2]), -2048, 2048);
    const int32_t s3 = clampRange(static_cast<int32_t>(c16[base + 3]) * static_cast<int32_t>(dqt4x4[base + 3]), -2048, 2048);

    const int32_t e0 = (s0 + s2) * K0;
    const int32_t e1 = (s0 - s2) * K0;
    const int32_t o0 = s1 * K1 + s3 * K3;
    const int32_t o1 = s1 * K3 - s3 * K1;

    tmp[base + 0] = (e0 + o0 + 512) >> 10;
    tmp[base + 1] = (e1 + o1 + 512) >> 10;
    tmp[base + 2] = (e1 - o1 + 512) >> 10;
    tmp[base + 3] = (e0 - o0 + 512) >> 10;
  }

  const int cols = std::min(4, maxW - outX);
  constexpr int32_t kBias = 32768 + (128 << 16);
  for (int c = 0; c < cols; ++c) {
    const int32_t s0 = tmp[c + 0];
    const int32_t s1 = tmp[c + 4];
    const int32_t s2 = tmp[c + 8];
    const int32_t s3 = tmp[c + 12];

    const int32_t e0 = (s0 + s2) * K0 + kBias;
    const int32_t e1 = (s0 - s2) * K0 + kBias;
    const int32_t o0 = s1 * K1 + s3 * K3;
    const int32_t o1 = s1 * K3 - s3 * K1;

    const int dx = outX + c;
    rows[0][dx] = clampByte((e0 + o0) >> 16);
    rows[1][dx] = clampByte((e1 + o1) >> 16);
    rows[2][dx] = clampByte((e1 - o1) >> 16);
    rows[3][dx] = clampByte((e0 - o0) >> 16);
  }
}

}  // namespace

ProgressiveDecodeResult ProgressiveJpegDecoder::tryDecodeToBmpStream(
    HalFile& jpegFile, Print& bmpOut, int targetWidth, int targetHeight, bool oneBit, bool crop,
    bool originalThresholds, bool mangaMode, bool (*shouldCancel)(void*), void* cancelCtx) {
  auto img = makeUniqueNoThrow<ParsedImage>();
  if (!img) {
    jpegFile.seek(0);
    return ProgressiveDecodeResult::Fallback;
  }

  bool cancelled = false;
  if (!parseProgressiveStructure(jpegFile, *img, shouldCancel, cancelCtx, cancelled)) {
    jpegFile.seek(0);
    return cancelled ? ProgressiveDecodeResult::Failed : ProgressiveDecodeResult::Fallback;
  }

  int outWidth = 0;
  int outHeight = 0;
  const bool hasTarget = (targetWidth > 0 && targetHeight > 0);
  if (hasTarget) {
    if (!calculateBmpOutputSize(img->width, img->height, targetWidth, targetHeight, crop, outWidth, outHeight)) {
      jpegFile.seek(0);
      return ProgressiveDecodeResult::Fallback;
    }
  }

  // Use band-limited 1/2-scale 4x4 IDCT for oversized frames (> 2048x3072) or when target
  // output is <= 1/2 source dimensions (e.g. book covers / thumbnails), cutting heap & CPU.
  const bool halfScale = (img->width > kMaxFullWidth || img->height > kMaxFullHeight) ||
                         (hasTarget && outWidth * 2 <= img->width && outHeight * 2 <= img->height);
  const int decodedW = halfScale ? ((img->width + 1) >> 1) : img->width;
  const int decodedH = halfScale ? ((img->height + 1) >> 1) : img->height;
  if (!hasTarget) {
    outWidth = decodedW;
    outHeight = decodedH;
  }

  const int yBlocksW = (img->width + 7) >> 3;
  const int yBlocksH = (img->height + 7) >> 3;
  const int hSamp0 = img->comps[0].hSamp;
  const int vSamp0 = img->comps[0].vSamp;
  const int mcuCols = (img->width + hSamp0 * 8 - 1) / (hSamp0 * 8);

  // Allocate ALL working buffers BEFORE writing any bytes to bmpOut so any OOM cleanly falls back.
  std::unique_ptr<ScanCursor> cursors[kMaxLumaScans];
  const size_t numCursors = img->numLumaScans;
  for (size_t i = 0; i < numCursors; ++i) {
    cursors[i] = makeUniqueNoThrow<ScanCursor>();
    if (!cursors[i]) {
      jpegFile.seek(0);
      return ProgressiveDecodeResult::Fallback;
    }
    cursors[i]->init(img->lumaScans[i]);
  }

  // DC strip holds vSamp0 block rows of luma DC values so interleaved + non-interleaved
  // DC scans execute in exact file order regardless of MCU height.
  auto dcStrip = makeUniqueNoThrow<int16_t[]>(static_cast<size_t>(vSamp0) * static_cast<size_t>(yBlocksW));
  if (!dcStrip) {
    jpegFile.seek(0);
    return ProgressiveDecodeResult::Fallback;
  }

  // Chunked row coefficient buffers (<= 8 KB per chunk) avoid fragmented-heap OOM on C3.
  const int numChunks = (yBlocksW + kBlocksPerChunk - 1) / kBlocksPerChunk;
  if (numChunks > kMaxCoeffChunks) {
    jpegFile.seek(0);
    return ProgressiveDecodeResult::Fallback;
  }
  std::unique_ptr<int16_t[]> fullChunks[kMaxCoeffChunks];
  std::unique_ptr<HalfBlock[]> halfChunks[kMaxCoeffChunks];
  for (int ch = 0; ch < numChunks; ++ch) {
    const int blocksInChunk = std::min(kBlocksPerChunk, yBlocksW - ch * kBlocksPerChunk);
    if (!halfScale) {
      fullChunks[ch] = makeUniqueNoThrow<int16_t[]>(static_cast<size_t>(blocksInChunk) * 64u);
      if (!fullChunks[ch]) {
        jpegFile.seek(0);
        return ProgressiveDecodeResult::Fallback;
      }
    } else {
      halfChunks[ch] = makeUniqueNoThrow<HalfBlock[]>(static_cast<size_t>(blocksInChunk));
      if (!halfChunks[ch]) {
        jpegFile.seek(0);
        return ProgressiveDecodeResult::Fallback;
      }
    }
  }

  const int stripRows = halfScale ? 4 : 8;
  std::unique_ptr<uint8_t[]> pixelRowBufs[8];
  uint8_t* pixelRows[8] = {};
  for (int r = 0; r < stripRows; ++r) {
    pixelRowBufs[r] = makeUniqueNoThrow<uint8_t[]>(static_cast<size_t>(decodedW));
    if (!pixelRowBufs[r]) {
      jpegFile.seek(0);
      return ProgressiveDecodeResult::Fallback;
    }
    pixelRows[r] = pixelRowBufs[r].get();
  }

  const BmpProcessMode processMode = (oneBit && mangaMode) ? BmpProcessMode::MangaSharp : BmpProcessMode::Standard;
  BmpStreamWriter output;
  if (!output.begin(bmpOut, outWidth, outHeight, oneBit, originalThresholds, processMode, /*deferHeader=*/true)) {
    jpegFile.seek(0);
    return ProgressiveDecodeResult::Fallback;
  }

  GrayRowScaler scaler;
  if (!scaler.begin(decodedW, decodedH, output, processMode)) {
    jpegFile.seek(0);
    return ProgressiveDecodeResult::Fallback;
  }

  if (!output.writeHeader()) {
    return ProgressiveDecodeResult::Failed;
  }

  const uint16_t* lumaDqt = img->dqt[img->comps[0].quantId];
  uint16_t dqt4x4[16] = {};
  if (halfScale) {
    for (int k = 0; k < 64; ++k) {
      const uint8_t slot = kZigZagTo4x4[k];
      if (slot != 0xFF) dqt4x4[slot] = lumaDqt[k];
    }
  }

  LOG_DBG("JPG", "Progressive streaming decode: %dx%d (%s -> %dx%d, %u luma scans, %u DHTs)", img->width, img->height,
          halfScale ? "1/2 4x4" : "1:1 8x8", outWidth, outHeight, static_cast<unsigned>(numCursors),
          static_cast<unsigned>(img->numHuffTables));

  for (int by = 0; by < yBlocksH; ++by) {
    if (shouldCancel && shouldCancel(cancelCtx)) {
      return ProgressiveDecodeResult::Failed;
    }
    if ((by & 3) == 0) vTaskDelay(1);

    // Step 1: On MCU-row boundaries, advance all DC scans (Ss == 0) in exact file order
    // across the vSamp0 block rows of this MCU strip.
    if ((by % vSamp0) == 0) {
      memset(dcStrip.get(), 0, static_cast<size_t>(vSamp0) * static_cast<size_t>(yBlocksW) * sizeof(int16_t));
      for (size_t ci = 0; ci < numCursors; ++ci) {
        ScanCursor& cur = *cursors[ci];
        if (cur.spec.ss != 0) continue;

        if (cur.spec.interleaved) {
          for (int mx = 0; mx < mcuCols; ++mx) {
            cur.handleRestart(jpegFile);
            for (int sci = 0; sci < cur.spec.ns; ++sci) {
              const ScanCompRef& sc = cur.spec.comps[sci];
              if (sc.compIdx == 0) {
                for (int vy = 0; vy < sc.vSamp; ++vy) {
                  for (int vx = 0; vx < sc.hSamp; ++vx) {
                    const int bx = mx * sc.hSamp + vx;
                    const bool inBounds = (bx < yBlocksW) && (by + vy < yBlocksH);
                    if (cur.spec.ah == 0) {
                      const int s = cur.decodeSymbol(jpegFile, *img->huffPool[sc.dcHuffIdx]);
                      if (s < 0 || s > 15) return ProgressiveDecodeResult::Failed;
                      const int diff = huffExtend(cur.readBits(jpegFile, s), s);
                      cur.dcPred = static_cast<int16_t>(cur.dcPred + diff);
                      if (inBounds) {
                        dcStrip[vy * yBlocksW + bx] = static_cast<int16_t>(static_cast<uint16_t>(cur.dcPred) << cur.spec.al);
                      }
                    } else {
                      const int bit = cur.readBit(jpegFile);
                      if (inBounds && bit) {
                        dcStrip[vy * yBlocksW + bx] |= static_cast<int16_t>(1 << cur.spec.al);
                      }
                    }
                  }
                }
              } else {
                // Skip chroma DC blocks in interleaved scan to keep bitstream aligned.
                const int blocks = sc.hSamp * sc.vSamp;
                if (cur.spec.ah == 0) {
                  const HuffTable& cht = *img->huffPool[sc.dcHuffIdx];
                  for (int b = 0; b < blocks; ++b) {
                    const int s = cur.decodeSymbol(jpegFile, cht);
                    if (s < 0 || s > 15) return ProgressiveDecodeResult::Failed;
                    if (s > 0) (void)cur.readBits(jpegFile, s);
                  }
                } else {
                  for (int b = 0; b < blocks; ++b) (void)cur.readBit(jpegFile);
                }
              }
            }
          }
        } else {
          // Non-interleaved luma DC scan: advance vSamp0 rows (clamped at yBlocksH).
          const int rowsInStrip = std::min(vSamp0, yBlocksH - by);
          for (int vy = 0; vy < rowsInStrip; ++vy) {
            for (int bx = 0; bx < yBlocksW; ++bx) {
              cur.handleRestart(jpegFile);
              if (cur.spec.ah == 0) {
                const int s = cur.decodeSymbol(jpegFile, *img->huffPool[cur.spec.comps[0].dcHuffIdx]);
                if (s < 0 || s > 15) return ProgressiveDecodeResult::Failed;
                const int diff = huffExtend(cur.readBits(jpegFile, s), s);
                cur.dcPred = static_cast<int16_t>(cur.dcPred + diff);
                dcStrip[vy * yBlocksW + bx] = static_cast<int16_t>(static_cast<uint16_t>(cur.dcPred) << cur.spec.al);
              } else {
                if (cur.readBit(jpegFile)) {
                  dcStrip[vy * yBlocksW + bx] |= static_cast<int16_t>(1 << cur.spec.al);
                }
              }
            }
          }
        }
      }
    }

    // Step 2: Zero current block row and populate luma DC from dcStrip.
    const int stripVy = by % vSamp0;
    const int16_t* dcRow = dcStrip.get() + stripVy * yBlocksW;
    for (int ch = 0; ch < numChunks; ++ch) {
      const int blocksInChunk = std::min(kBlocksPerChunk, yBlocksW - ch * kBlocksPerChunk);
      const int baseBx = ch * kBlocksPerChunk;
      if (!halfScale) {
        int16_t* dst = fullChunks[ch].get();
        memset(dst, 0, static_cast<size_t>(blocksInChunk) * 64u * sizeof(int16_t));
        for (int i = 0; i < blocksInChunk; ++i) {
          dst[i * 64] = dcRow[baseBx + i];
        }
      } else {
        HalfBlock* dst = halfChunks[ch].get();
        // HalfBlock has default member initializers, so GCC's -Wclass-memaccess rejects memset.
        std::fill_n(dst, blocksInChunk, HalfBlock{});
        for (int i = 0; i < blocksInChunk; ++i) {
          dst[i].c[0] = dcRow[baseBx + i];
          if (dcRow[baseBx + i] != 0) dst[i].nzMask = 1ULL;
        }
      }
    }

    // Step 3: Advance every luma AC scan across this block row in exact file order.
    for (size_t ci = 0; ci < numCursors; ++ci) {
      ScanCursor& cur = *cursors[ci];
      if (cur.spec.ss == 0) continue;
      const HuffTable& acHt = *img->huffPool[cur.spec.acHuffIdx];
      for (int bx = 0; bx < yBlocksW; ++bx) {
        cur.handleRestart(jpegFile);
        const int ch = bx / kBlocksPerChunk;
        const int off = bx % kBlocksPerChunk;
        int16_t* fullPtr = halfScale ? nullptr : (fullChunks[ch].get() + off * 64);
        HalfBlock* halfPtr = halfScale ? &halfChunks[ch][off] : nullptr;
        if (!decodeAcBlock(cur, jpegFile, acHt, fullPtr, halfPtr)) {
          return ProgressiveDecodeResult::Failed;
        }
      }
    }

    // Step 4: IDCT each block in this row into the grayscale strip and feed GrayRowScaler.
    const int rowBase = by * stripRows;
    const int rowsToEmit = std::min(stripRows, decodedH - rowBase);
    for (int bx = 0; bx < yBlocksW; ++bx) {
      const int ch = bx / kBlocksPerChunk;
      const int off = bx % kBlocksPerChunk;
      if (!halfScale) {
        idct8x8(fullChunks[ch].get() + off * 64, lumaDqt, pixelRows, bx * 8, decodedW);
      } else {
        idct4x4(halfChunks[ch][off].c, dqt4x4, pixelRows, bx * 4, decodedW);
      }
    }
    for (int r = 0; r < rowsToEmit; ++r) {
      if (!scaler.writeRow(pixelRows[r], rowBase + r)) {
        return ProgressiveDecodeResult::Failed;
      }
    }
  }

  LOG_DBG("JPG", "Successfully decoded progressive JPEG at %s resolution", halfScale ? "1/2" : "full");
  return ProgressiveDecodeResult::Decoded;
}
