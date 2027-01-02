#include "PocketAiEngine.h"

#include <Memory.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#if defined(ESP_PLATFORM) && defined(BOARD_HAS_PSRAM)
#include <esp_heap_caps.h>
#endif

namespace pocketai {
namespace {

// Exact 256-entry token-ID -> raw-byte mapping from TinyTools-2 V2ByteBPETokenizer.
// Stored in flash (`static constexpr`), 0 bytes of DRAM.
static constexpr uint8_t kDefaultIdToByte[256] = {
    0x2f, 0x9d, 0x78, 0x20, 0x3f, 0x35, 0xd7, 0xd2, 0xcc, 0xbb, 0xa5, 0x40, 0x89, 0xdf, 0xbd, 0x1c,
    0xb1, 0xa3, 0x3b, 0x73, 0x71, 0xae, 0x98, 0xf5, 0x51, 0xca, 0x26, 0xa6, 0xd8, 0xe4, 0xf6, 0x53,
    0x06, 0x88, 0x30, 0x1b, 0x3d, 0x6e, 0x6c, 0xec, 0xc8, 0x82, 0x52, 0xb3, 0x5e, 0x37, 0x9e, 0x6a,
    0x58, 0x99, 0xfc, 0x6d, 0x43, 0x28, 0xcb, 0x15, 0xa8, 0x5a, 0x9a, 0xaa, 0xe9, 0x41, 0x80, 0xc4,
    0xed, 0xe2, 0xcd, 0x92, 0xe1, 0xda, 0xe0, 0x76, 0x47, 0x0c, 0x9b, 0x44, 0x45, 0x7f, 0x49, 0xbe,
    0xe5, 0x7d, 0xef, 0xc1, 0x33, 0xb4, 0xab, 0x54, 0x69, 0x94, 0xbf, 0xd4, 0x29, 0xd6, 0x1a, 0x57,
    0xd9, 0x1f, 0x83, 0xb2, 0x12, 0xa9, 0x68, 0x6b, 0x5c, 0xc9, 0xd3, 0xc2, 0xa4, 0xc6, 0x62, 0xeb,
    0xfb, 0xea, 0x74, 0x85, 0x96, 0x9c, 0x7b, 0x97, 0xe6, 0xb8, 0x16, 0x25, 0x31, 0x8a, 0x39, 0x01,
    0xf9, 0x10, 0xde, 0xf2, 0x22, 0x93, 0xa2, 0x6f, 0x42, 0x46, 0xd1, 0xfd, 0xe8, 0xf4, 0x8c, 0x04,
    0xe3, 0x02, 0x4a, 0x2b, 0x81, 0x72, 0xac, 0x65, 0x7c, 0x4c, 0x3a, 0x0b, 0x0a, 0xad, 0xf1, 0x8e,
    0x36, 0xb9, 0x32, 0xf0, 0x8d, 0xa1, 0x38, 0xa0, 0x61, 0xfa, 0x95, 0x13, 0x07, 0xd0, 0xb7, 0x18,
    0xb5, 0xc3, 0x19, 0x5d, 0x7e, 0xa7, 0xf7, 0xc7, 0x2e, 0x0e, 0xba, 0xdd, 0xaf, 0xc0, 0xce, 0x64,
    0xdb, 0x63, 0xf8, 0x86, 0x5b, 0x4b, 0x2d, 0x8f, 0xdc, 0x09, 0x56, 0x75, 0x84, 0xb6, 0x03, 0x70,
    0x1e, 0x0d, 0x21, 0x50, 0xcf, 0x11, 0x3e, 0x8b, 0x66, 0x17, 0x5f, 0x23, 0xbc, 0xfe, 0x1d, 0x2a,
    0x05, 0x3c, 0x27, 0x4d, 0xb0, 0x00, 0x2c, 0xee, 0x67, 0x4f, 0x79, 0xff, 0x14, 0x90, 0x91, 0x4e,
    0xe7, 0x0f, 0x9f, 0xf3, 0x7a, 0x48, 0xc5, 0x55, 0x87, 0x08, 0x60, 0xd5, 0x24, 0x34, 0x59, 0x77,
};

inline uint16_t readU16Le(const uint8_t* p) {
  return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t readU32Le(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

inline float readF32Le(const uint8_t* p) {
  const uint32_t u = readU32Le(p);
  float f = 0.0f;
  std::memcpy(&f, &u, sizeof(float));
  return f;
}

inline size_t q4Bytes(const size_t rows, const size_t cols) {
  return (rows * cols / kTt2Group) * kTt2Q4BlockBytes;
}

inline size_t q4BytesAligned(const size_t rows, const size_t cols) {
  const size_t n = q4Bytes(rows, cols);
  return (n + 3u) & ~static_cast<size_t>(3u);
}

inline size_t blockBytes(const uint32_t d, const uint32_t dh, const uint32_t dKv, const uint32_t dFf,
                         const uint32_t flags) {
  size_t sz = 2u * static_cast<size_t>(d) * sizeof(float) + q4BytesAligned(d, d) + q4BytesAligned(dKv, d) +
              q4BytesAligned(dKv, d) + q4BytesAligned(d, d) + q4BytesAligned(dFf, d) + q4BytesAligned(dFf, d) +
              q4BytesAligned(d, dFf);
  if (flags & kTt2FlagQkNorm) {
    sz += 2u * static_cast<size_t>(dh) * sizeof(float);
  }
  if (flags & kTt2FlagSubLn) {
    sz += (static_cast<size_t>(d) + static_cast<size_t>(dFf)) * sizeof(float);
  }
  return sz;
}

inline bool isAsciiAlpha(const unsigned char c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

inline bool isAsciiDigit(const unsigned char c) { return c >= '0' && c <= '9'; }

inline bool isAsciiSpace(const unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

inline void rmsNormInPlaceOrOut(float* out, const float* x, const float* w, const uint32_t n, const float eps) {
  float ss = 0.0f;
  for (uint32_t i = 0; i < n; ++i) {
    ss += x[i] * x[i];
  }
  const float inv = 1.0f / std::sqrt(ss / static_cast<float>(n) + eps);
  for (uint32_t i = 0; i < n; ++i) {
    out[i] = x[i] * inv * w[i];
  }
}

inline float silu(const float x) { return x / (1.0f + std::exp(-x)); }

inline void applyRope(float* vec, const uint32_t nHeads, const uint32_t headDim, const float* cosP,
                      const float* sinP) {
  const uint32_t half = headDim >> 1;
  for (uint32_t h = 0; h < nHeads; ++h) {
    float* vh = vec + static_cast<size_t>(h) * headDim;
    for (uint32_t i = 0; i < half; ++i) {
      const float x1 = vh[i];
      const float x2 = vh[i + half];
      const float c = cosP[i];
      const float s = sinP[i];
      vh[i] = x1 * c - x2 * s;
      vh[i + half] = x2 * c + x1 * s;
    }
  }
}

inline void quantizeKvGroup(int8_t* dstQ8, uint16_t* dstScaleF16, const float* src, const uint32_t groupSize,
                            const uint32_t numGroups) {
  for (uint32_t g = 0; g < numGroups; ++g) {
    const float* xg = src + static_cast<size_t>(g) * groupSize;
    int8_t* qg = dstQ8 + static_cast<size_t>(g) * groupSize;
    float amax = 1e-8f;
    for (uint32_t i = 0; i < groupSize; ++i) {
      const float a = std::fabs(xg[i]);
      if (a > amax) amax = a;
    }
    const float scale = amax * (1.0f / 127.0f);
    const float inv = 127.0f / amax;
    dstScaleF16[g] = PocketAiEngine::fp32ToFp16(scale);
    for (uint32_t i = 0; i < groupSize; ++i) {
      const float scaled = xg[i] * inv;
      int v = static_cast<int>(scaled >= 0.0f ? (scaled + 0.5f) : (scaled - 0.5f));
      if (v > 127) {
        v = 127;
      } else if (v < -127) {
        v = -127;
      }
      qg[i] = static_cast<int8_t>(v);
    }
  }
}

inline bool shouldCancel(const YieldHook* hook) {
  if (!hook || !hook->yieldAndCheckCancel) return false;
  return hook->yieldAndCheckCancel(hook->ctx);
}

inline void bloomSet(uint64_t bloom[4], const uint16_t id) {
  const uint32_t h = id & 255u;
  bloom[h >> 6] |= (uint64_t{1} << (h & 63u));
}

inline bool bloomHas(const uint64_t bloom[4], const uint16_t id) {
  const uint32_t h = id & 255u;
  return ((bloom[h >> 6] >> (h & 63u)) & 1u) != 0u;
}

}  // namespace

// ==================== PocketAiTokenizer ====================

PocketAiTokenizer::PocketAiTokenizer() { resetToDefault(); }

void PocketAiTokenizer::resetToDefault() {
  mergeLeft_.reset();
  mergeRight_.reset();
  numMerges_ = 0;
  vocabSize_ = 4096;
  mergeBaseId_ = 384;
  allocatedBytes_ = 0;
  std::memcpy(idToByte_, kDefaultIdToByte, 256);
  for (uint32_t i = 0; i < 256; ++i) {
    byteToId_[idToByte_[i]] = static_cast<uint8_t>(i);
  }
}

bool PocketAiTokenizer::loadTtk1(const Reader& reader) {
  resetToDefault();
  if (!reader.readAt || reader.fileSize < 20u + 256u) {
    return false;
  }

  uint8_t hdrBytes[20];
  if (reader.readAt(reader.ctx, 0, hdrBytes, sizeof(hdrBytes)) != sizeof(hdrBytes)) {
    return false;
  }

  TTK1Header hdr;
  hdr.magic = readU32Le(hdrBytes + 0);
  hdr.version = readU32Le(hdrBytes + 4);
  hdr.vocab_size = readU32Le(hdrBytes + 8);
  hdr.num_merges = readU32Le(hdrBytes + 12);
  hdr.merge_base_id = readU32Le(hdrBytes + 16);

  if (hdr.magic != kTtk1Magic || hdr.version != kTtk1Version || hdr.vocab_size > kMaxSupportedVocab ||
      hdr.num_merges > 8192u) {
    return false;
  }

  const size_t expectedSize = 20u + 256u + static_cast<size_t>(hdr.num_merges) * 4u;
  if (reader.fileSize < expectedSize) {
    return false;
  }

  if (reader.readAt(reader.ctx, 20u, idToByte_, 256u) != 256u) {
    resetToDefault();
    return false;
  }

  std::unique_ptr<uint16_t[]> left;
  std::unique_ptr<uint16_t[]> right;
  if (hdr.num_merges > 0u) {
    left = makeUniqueNoThrow<uint16_t[]>(hdr.num_merges);
    right = makeUniqueNoThrow<uint16_t[]>(hdr.num_merges);
    if (!left || !right) {
      resetToDefault();
      return false;
    }

    // Stream merge table in tiny 128-byte stack chunks (32 merges per read).
    uint8_t chunk[128];
    size_t fileOff = 20u + 256u;
    uint32_t idx = 0;
    while (idx < hdr.num_merges) {
      const uint32_t batch = std::min<uint32_t>(32u, hdr.num_merges - idx);
      const size_t bytes = static_cast<size_t>(batch) * 4u;
      if (reader.readAt(reader.ctx, fileOff, chunk, bytes) != bytes) {
        resetToDefault();
        return false;
      }
      for (uint32_t i = 0; i < batch; ++i) {
        left[idx + i] = readU16Le(chunk + i * 4u);
        right[idx + i] = readU16Le(chunk + i * 4u + 2u);
      }
      fileOff += bytes;
      idx += batch;
    }
  }

  for (uint32_t i = 0; i < 256u; ++i) {
    byteToId_[idToByte_[i]] = static_cast<uint8_t>(i);
  }
  mergeLeft_ = std::move(left);
  mergeRight_ = std::move(right);
  vocabSize_ = hdr.vocab_size;
  numMerges_ = hdr.num_merges;
  mergeBaseId_ = hdr.merge_base_id;
  allocatedBytes_ = static_cast<size_t>(numMerges_) * 4u;
  return true;
}

size_t PocketAiTokenizer::encode(const char* text, const size_t textLen, uint16_t* outIds, const size_t maxIds) const {
  if (!text || textLen == 0 || !outIds || maxIds == 0) return 0;

  // Byte-only fallback if no BPE merges loaded.
  if (numMerges_ == 0 || !mergeLeft_ || !mergeRight_) {
    const size_t n = std::min(textLen, maxIds);
    for (size_t i = 0; i < n; ++i) {
      outIds[i] = byteToId_[static_cast<unsigned char>(text[i])];
    }
    return n;
  }

  // GPT-2 style lightweight pre-tokenization (space attaches to start of word, single digits isolated),
  // then single-pass topological BPE merge on each chunk (0 heap, tiny stack).
  size_t outCount = 0;
  size_t pos = 0;
  uint16_t chunkIds[64];

  while (pos < textLen && outCount < maxIds) {
    const size_t start = pos;
    const unsigned char c0 = static_cast<unsigned char>(text[pos]);

    if (c0 == '\r' || c0 == '\n') {
      ++pos;
      while (pos < textLen && (text[pos] == '\r' || text[pos] == '\n') && (pos - start) < 32u) ++pos;
    } else if (isAsciiDigit(c0)) {
      ++pos;  // V2ByteBPETokenizer splits digits individually (\p{N}).
    } else if (c0 == ' ' && pos + 1 < textLen && isAsciiAlpha(static_cast<unsigned char>(text[pos + 1]))) {
      pos += 2;
      while (pos < textLen && isAsciiAlpha(static_cast<unsigned char>(text[pos])) && (pos - start) < 48u) ++pos;
    } else if (isAsciiAlpha(c0)) {
      ++pos;
      while (pos < textLen && isAsciiAlpha(static_cast<unsigned char>(text[pos])) && (pos - start) < 48u) ++pos;
    } else if (c0 == ' ' && pos + 1 < textLen && !isAsciiSpace(static_cast<unsigned char>(text[pos + 1])) &&
               !isAsciiDigit(static_cast<unsigned char>(text[pos + 1]))) {
      pos += 2;
      while (pos < textLen && !isAsciiSpace(static_cast<unsigned char>(text[pos])) &&
             !isAsciiAlpha(static_cast<unsigned char>(text[pos])) &&
             !isAsciiDigit(static_cast<unsigned char>(text[pos])) && (pos - start) < 32u) {
        ++pos;
      }
    } else if (isAsciiSpace(c0)) {
      ++pos;
      while (pos < textLen && text[pos] == ' ' && (pos - start) < 16u) {
        if (pos + 1 < textLen && !isAsciiSpace(static_cast<unsigned char>(text[pos + 1]))) break;
        ++pos;
      }
    } else {
      ++pos;
      while (pos < textLen && !isAsciiSpace(static_cast<unsigned char>(text[pos])) &&
             !isAsciiAlpha(static_cast<unsigned char>(text[pos])) &&
             !isAsciiDigit(static_cast<unsigned char>(text[pos])) && (pos - start) < 32u) {
        ++pos;
      }
    }

    size_t cLen = pos - start;
    if (cLen > 64u) cLen = 64u;
    uint64_t bloom[4] = {0, 0, 0, 0};
    for (size_t i = 0; i < cLen; ++i) {
      const uint16_t tid = byteToId_[static_cast<unsigned char>(text[start + i])];
      chunkIds[i] = tid;
      bloomSet(bloom, tid);
    }

    if (cLen >= 2u) {
      // Single topological forward pass over BPE merge ranks.
      for (uint32_t r = 0; r < numMerges_ && cLen >= 2u; ++r) {
        const uint16_t a = mergeLeft_[r];
        const uint16_t b = mergeRight_[r];
        if (!bloomHas(bloom, a) || !bloomHas(bloom, b)) continue;

        bool mergedAny = false;
        const uint16_t mergedId = static_cast<uint16_t>(mergeBaseId_ + r);
        size_t dst = 0;
        for (size_t i = 0; i < cLen;) {
          if (i + 1 < cLen && chunkIds[i] == a && chunkIds[i + 1] == b) {
            chunkIds[dst++] = mergedId;
            i += 2;
            mergedAny = true;
          } else {
            chunkIds[dst++] = chunkIds[i++];
          }
        }
        if (mergedAny) {
          cLen = dst;
          bloomSet(bloom, mergedId);
        }
      }
    }

    for (size_t i = 0; i < cLen && outCount < maxIds; ++i) {
      outIds[outCount++] = chunkIds[i];
    }
  }
  return outCount;
}

size_t PocketAiTokenizer::decodeToken(const uint16_t tokenId, char* outBuf, const size_t outCap) const {
  if (!outBuf || outCap == 0) return 0;
  if (tokenId < 256u) {
    outBuf[0] = static_cast<char>(idToByte_[tokenId]);
    return 1u;
  }
  if (tokenId < mergeBaseId_) {
    return 0;  // Special token (<|endoftext|>, <BOS>, <PAD>, etc.)
  }
  const uint32_t idx = static_cast<uint32_t>(tokenId) - mergeBaseId_;
  if (idx >= numMerges_ || !mergeLeft_ || !mergeRight_) {
    return 0;
  }

  // Iterative tree expansion using a small 32-entry stack (64 B on stack).
  uint16_t stack[32];
  size_t sp = 0;
  stack[sp++] = tokenId;
  size_t written = 0;

  while (sp > 0 && written < outCap) {
    const uint16_t cur = stack[--sp];
    if (cur < 256u) {
      outBuf[written++] = static_cast<char>(idToByte_[cur]);
    } else if (cur >= mergeBaseId_) {
      const uint32_t m = static_cast<uint32_t>(cur) - mergeBaseId_;
      if (m < numMerges_ && sp + 2u <= 32u) {
        stack[sp++] = mergeRight_[m];
        stack[sp++] = mergeLeft_[m];
      }
    }
  }
  return written;
}

// ==================== PocketAiEngine ====================

float PocketAiEngine::fp16ToFp32(const uint16_t h) {
  const uint32_t exp = (static_cast<uint32_t>(h) >> 10) & 0x1Fu;
  const uint32_t sign = (static_cast<uint32_t>(h) & 0x8000u) << 16;
  uint32_t mant = static_cast<uint32_t>(h) & 0x03FFu;
  uint32_t f = 0;

  if (exp > 0u && exp < 31u) {
    f = sign | ((exp + 112u) << 23) | (mant << 13);
  } else if (exp == 0u) {
    if (mant == 0u) {
      f = sign;
    } else {
      uint32_t e = 127u - 14u;
      while ((mant & 0x0400u) == 0u) {
        mant <<= 1;
        --e;
      }
      mant &= 0x03FFu;
      f = sign | (e << 23) | (mant << 13);
    }
  } else {
    f = sign | 0x7F800000u | (mant << 13);
  }

  float out = 0.0f;
  std::memcpy(&out, &f, sizeof(float));
  return out;
}

uint16_t PocketAiEngine::fp32ToFp16(const float f) {
  uint32_t u = 0;
  std::memcpy(&u, &f, sizeof(uint32_t));
  const uint16_t sign = static_cast<uint16_t>((u >> 16) & 0x8000u);
  const int32_t exp = static_cast<int32_t>((u >> 23) & 0xFFu) - 127 + 15;
  const uint32_t mant = u & 0x007FFFFFu;

  if (exp <= 0) {
    if (exp < -10) return sign;
    const uint32_t m = (mant | 0x00800000u) >> static_cast<uint32_t>(14 - exp);
    return static_cast<uint16_t>(sign | (m & 0x03FFu));
  }
  if (exp >= 31) {
    return static_cast<uint16_t>(sign | 0x7BFFu);  // Clamp to max finite FP16
  }
  return static_cast<uint16_t>(sign | (static_cast<uint32_t>(exp) << 10) | ((mant + 0x1000u) >> 13));
}

size_t PocketAiEngine::expectedModelBytes(const TT2Header& h) {
  if (h.n_heads == 0u || (h.d_model % h.n_heads) != 0u) return 0;
  const uint32_t v = h.vocab_size;
  const uint32_t d = h.d_model;
  const uint32_t dh = d / h.n_heads;
  const uint32_t dKv = h.n_kv_heads * dh;
  const uint32_t dFf = h.d_ff;
  const uint32_t nBlocksPhys = h.n_prelude + h.n_core + h.n_coda;
  const uint32_t flags = h.reserved0;

  size_t sz = 80u;  // TT2Header
  sz += q4BytesAligned(v, d);
  sz += static_cast<size_t>(nBlocksPhys) * blockBytes(d, dh, dKv, dFf, flags);
  sz += static_cast<size_t>(h.n_loop_params) * 3u * static_cast<size_t>(d) * sizeof(float);
  sz += static_cast<size_t>(d) * sizeof(float);  // ln_f
  if (h.num_mtp_heads > 0u) {
    const uint32_t mtpFf = h.mtp_d_ff;
    const size_t mtpSz = 4u * static_cast<size_t>(d) * sizeof(float) + q4BytesAligned(d, 2u * d) +
                         q4BytesAligned(mtpFf, d) + q4BytesAligned(mtpFf, d) + q4BytesAligned(d, mtpFf);
    sz += static_cast<size_t>(h.num_mtp_heads) * mtpSz;
  }
  return sz;
}

bool PocketAiEngine::parseHeader(const Reader& reader, TT2Header& outHeader, size_t* outExpectedBytes) {
  if (!reader.readAt || reader.fileSize < 80u) return false;
  uint8_t raw[80];
  if (reader.readAt(reader.ctx, 0, raw, sizeof(raw)) != sizeof(raw)) return false;

  TT2Header h;
  h.magic = readU32Le(raw + 0);
  h.version = readU32Le(raw + 4);
  h.vocab_size = readU32Le(raw + 8);
  h.d_model = readU32Le(raw + 12);
  h.n_heads = readU32Le(raw + 16);
  h.n_kv_heads = readU32Le(raw + 20);
  h.d_ff = readU32Le(raw + 24);
  h.n_prelude = readU32Le(raw + 28);
  h.n_core = readU32Le(raw + 32);
  h.n_coda = readU32Le(raw + 36);
  h.default_k_loops = readU32Le(raw + 40);
  h.max_k_loops = readU32Le(raw + 44);
  h.n_loop_params = readU32Le(raw + 48);
  h.rope_theta = readF32Le(raw + 52);
  h.rms_eps = readF32Le(raw + 56);
  h.num_mtp_heads = readU32Le(raw + 60);
  h.mtp_d_ff = readU32Le(raw + 64);
  h.eos_id = readU32Le(raw + 68);
  h.end_id = readU32Le(raw + 72);
  h.reserved0 = readU32Le(raw + 76);

  if (h.magic != kTt2Magic || h.version != kTt2Version) return false;
  if (h.vocab_size == 0u || h.vocab_size > kMaxSupportedVocab) return false;
  if (h.d_model == 0u || h.d_model > kMaxSupportedDim || (h.d_model % kTt2Group) != 0u) return false;
  if (h.d_ff == 0u || h.d_ff > kMaxSupportedDff || (h.d_ff % kTt2Group) != 0u) return false;
  if (h.n_heads == 0u || h.n_kv_heads == 0u || (h.d_model % h.n_heads) != 0u || (h.n_heads % h.n_kv_heads) != 0u) {
    return false;
  }
  if (h.n_prelude > 4u || h.n_core > 8u || h.n_coda > 4u) return false;
  if (h.max_k_loops == 0u || h.n_loop_params == 0u || h.n_loop_params > kMaxSupportedLoopParams) return false;

  const uint32_t dh = h.d_model / h.n_heads;
  if ((dh & 1u) != 0u || (dh >> 1) > kMaxSupportedHeadHalf) return false;
  if (h.num_mtp_heads > 0u && (h.mtp_d_ff == 0u || (h.mtp_d_ff % kTt2Group) != 0u)) return false;

  const size_t expected = expectedModelBytes(h);
  if (expected == 0u || expected != reader.fileSize) return false;

  outHeader = h;
  if (outExpectedBytes) *outExpectedBytes = expected;
  return true;
}

void PocketAiEngine::freePsramCache() {
#if defined(ESP_PLATFORM) && defined(BOARD_HAS_PSRAM)
  if (psramModel_) {
    heap_caps_free(psramModel_);
    psramModel_ = nullptr;
  }
#else
  psramModel_ = nullptr;
#endif
  psramCacheBytes_ = 0;
}

void PocketAiEngine::close() {
  isOpen_ = false;
  freePsramCache();
  kCacheQ8_.reset();
  vCacheQ8_.reset();
  kCacheScaleF16_.reset();
  vCacheScaleF16_.reset();
  attScores_.reset();
  q8Scales_.reset();
  q8Buf_.reset();
  normBuf_.reset();
  mlpUp_.reset();
  mlpGate_.reset();
  attOut_.reset();
  v_.reset();
  k_.reset();
  q_.reset();
  hBlk_.reset();
  hIn_.reset();
  xb_.reset();
  x_.reset();
  streamBuf_.reset();
  tokenizer_.resetToDefault();

  reader_ = Reader{};
  h_ = TT2Header{};
  headDim_ = 0;
  dKv_ = 0;
  nRep_ = 1;
  activeKLoops_ = 1;
  effectiveLayers_ = 0;
  maxSeq_ = 0;
  streamBufBytes_ = 0;
  scratchHeapBytes_ = 0;
  kvHeapBytes_ = 0;
  engineHeapBytes_ = 0;
}

bool PocketAiEngine::open(const Reader& modelReader, const EngineConfig& cfg, const Reader* tokenizerReader) {
  close();
  lastError_ = "";
  cfg_ = cfg;
  reader_ = modelReader;

  size_t expectedBytes = 0;
  if (!parseHeader(modelReader, h_, &expectedBytes)) {
    lastError_ = "Invalid TTB2 header or size";
    return false;
  }

  // Load optional compact TTK1 tokenizer (gracefully falls back to 256-byte default).
  if (tokenizerReader && tokenizerReader->readAt && tokenizerReader->fileSize > 0) {
    (void)tokenizer_.loadTtk1(*tokenizerReader);
  }

  const uint32_t d = h_.d_model;
  const uint32_t dFf = h_.d_ff;
  headDim_ = d / h_.n_heads;
  dKv_ = h_.n_kv_heads * headDim_;
  nRep_ = h_.n_heads / h_.n_kv_heads;
  kvGroupSize_ = (dKv_ < kTt2Group) ? dKv_ : kTt2Group;
  kvNumGroups_ = (dKv_ + kvGroupSize_ - 1u) / kvGroupSize_;
  maxScratchDim_ = std::max(d, dFf);

  // Compute exact byte offsets for every tensor in the TTB2 payload.
  size_t off = 80u;
  wteOffset_ = off;
  off += q4BytesAligned(h_.vocab_size, d);

  const auto parseBlockOff = [&](BlockOffsets& bo) {
    bo.ln1W = off;
    off += static_cast<size_t>(d) * sizeof(float);
    bo.qProj = off;
    off += q4BytesAligned(d, d);
    bo.kProj = off;
    off += q4BytesAligned(dKv_, d);
    bo.vProj = off;
    off += q4BytesAligned(dKv_, d);
    if (h_.reserved0 & kTt2FlagQkNorm) {
      bo.qNormW = off;
      off += static_cast<size_t>(headDim_) * sizeof(float);
      bo.kNormW = off;
      off += static_cast<size_t>(headDim_) * sizeof(float);
    }
    if (h_.reserved0 & kTt2FlagSubLn) {
      bo.attnSubLnW = off;
      off += static_cast<size_t>(d) * sizeof(float);
    }
    bo.oProj = off;
    off += q4BytesAligned(d, d);
    bo.ln2W = off;
    off += static_cast<size_t>(d) * sizeof(float);
    bo.gateProj = off;
    off += q4BytesAligned(dFf, d);
    bo.upProj = off;
    off += q4BytesAligned(dFf, d);
    if (h_.reserved0 & kTt2FlagSubLn) {
      bo.mlpSubLnW = off;
      off += static_cast<size_t>(dFf) * sizeof(float);
    }
    bo.downProj = off;
    off += q4BytesAligned(d, dFf);
  };

  for (uint32_t i = 0; i < h_.n_prelude; ++i) parseBlockOff(preludeOff_[i]);
  for (uint32_t i = 0; i < h_.n_core; ++i) parseBlockOff(coreOff_[i]);
  for (uint32_t i = 0; i < h_.n_coda; ++i) parseBlockOff(codaOff_[i]);

  for (uint32_t k = 0; k < h_.n_loop_params; ++k) {
    loopOff_[k].normW = off;
    off += static_cast<size_t>(d) * sizeof(float);
    loopOff_[k].emb = off;
    off += static_cast<size_t>(d) * sizeof(float);
    loopOff_[k].alpha = off;
    off += static_cast<size_t>(d) * sizeof(float);
  }
  lnFOffset_ = off;

  // Precompute RoPE inverse frequencies (16-64 floats, no huge cos/sin table!).
  const uint32_t half = headDim_ >> 1;
  for (uint32_t i = 0; i < half; ++i) {
    invFreq_[i] = 1.0f / std::pow(h_.rope_theta, static_cast<float>(2u * i) / static_cast<float>(headDim_));
  }

  // Optional PSRAM whole-model cache on PSRAM-equipped ESP32-S3 boards.
#if defined(ESP_PLATFORM) && defined(BOARD_HAS_PSRAM)
  if (cfg_.allowPsramCache) {
    const size_t freePsram = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (freePsram >= expectedBytes + 65536u) {
      // Raw heap_caps_malloc explicitly targets external SPIRAM; freed in freePsramCache().
      uint8_t* pBuf = static_cast<uint8_t*>(heap_caps_malloc(expectedBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
      if (pBuf) {
        bool ok = true;
        size_t pos = 0;
        while (pos < expectedBytes) {
          const size_t chunk = std::min<size_t>(16384u, expectedBytes - pos);
          if (modelReader.readAt(modelReader.ctx, pos, pBuf + pos, chunk) != chunk) {
            ok = false;
            break;
          }
          pos += chunk;
        }
        if (ok) {
          psramModel_ = pBuf;
          psramCacheBytes_ = expectedBytes;
        } else {
          heap_caps_free(pBuf);
        }
      }
    }
  }
#endif

  // Size row-streaming buffer (minimum 1 full row of the widest Q4 matrix).
  const size_t minRowBytes = (static_cast<size_t>(maxScratchDim_) / kTt2Group) * kTt2Q4BlockBytes;
  streamBufBytes_ = std::max(cfg_.streamBufBytes, minRowBytes);
  if (psramModel_) {
    // Still keep a tiny 1 KB staging buffer for uniform dequant/norm reads.
    streamBufBytes_ = std::max<size_t>(1024u, minRowBytes);
  }

  const uint32_t q8Blocks = maxScratchDim_ / kTt2Group;
  streamBuf_ = makeUniqueNoThrow<uint8_t[]>(streamBufBytes_);
  x_ = makeUniqueNoThrow<float[]>(d);
  xb_ = makeUniqueNoThrow<float[]>(d);
  hIn_ = makeUniqueNoThrow<float[]>(d);
  hBlk_ = makeUniqueNoThrow<float[]>(d);
  q_ = makeUniqueNoThrow<float[]>(d);
  k_ = makeUniqueNoThrow<float[]>(dKv_);
  v_ = makeUniqueNoThrow<float[]>(dKv_);
  attOut_ = makeUniqueNoThrow<float[]>(d);
  mlpGate_ = makeUniqueNoThrow<float[]>(dFf);
  mlpUp_ = makeUniqueNoThrow<float[]>(dFf);
  normBuf_ = makeUniqueNoThrow<float[]>(maxScratchDim_);
  q8Buf_ = makeUniqueNoThrow<int8_t[]>(maxScratchDim_);
  q8Scales_ = makeUniqueNoThrow<float[]>(q8Blocks);

  if (!streamBuf_ || !x_ || !xb_ || !hIn_ || !hBlk_ || !q_ || !k_ || !v_ || !attOut_ || !mlpGate_ || !mlpUp_ ||
      !normBuf_ || !q8Buf_ || !q8Scales_) {
    lastError_ = "Out of SRAM allocating scratch";
    close();
    return false;
  }

  scratchHeapBytes_ = streamBufBytes_ + (6u * d + 2u * dKv_ + 2u * dFf + maxScratchDim_ + q8Blocks) * sizeof(float) +
                      maxScratchDim_ * sizeof(int8_t);

  uint32_t kLoops = cfg_.kLoops;
  if (kLoops == 0u) kLoops = 1u;
  if (kLoops > h_.max_k_loops) kLoops = h_.max_k_loops;

  if (!allocateKvCache(kLoops)) {
    close();
    return false;
  }

  isOpen_ = true;
  return true;
}

bool PocketAiEngine::allocateKvCache(uint32_t kLoops) {
  if (kLoops < 1u) kLoops = 1u;
  if (kLoops > h_.max_k_loops) kLoops = h_.max_k_loops;

  const uint32_t effLayers = h_.n_prelude + kLoops * h_.n_core + h_.n_coda;
  if (effLayers == 0u || effLayers > kMaxSupportedBlocks) {
    lastError_ = "Unsupported layer count";
    return false;
  }

  // Free previous KV before reallocating to avoid peak-memory doubling.
  kCacheQ8_.reset();
  vCacheQ8_.reset();
  kCacheScaleF16_.reset();
  vCacheScaleF16_.reset();
  attScores_.reset();
  kvHeapBytes_ = 0;

  const size_t fixedBytes = scratchHeapBytes_ + tokenizer_.allocatedBytes();
  if (fixedBytes >= cfg_.heapBudgetBytes) {
    lastError_ = "Heap budget too small for model";
    return false;
  }

  const size_t availForKv = cfg_.heapBudgetBytes - fixedBytes;
  // Per sequence step: 2 * effLayers * (dKv_ * 1B + kvNumGroups_ * 2B) + 4B attScores
  const size_t bytesPerStep =
      2u * static_cast<size_t>(effLayers) * (static_cast<size_t>(dKv_) + static_cast<size_t>(kvNumGroups_) * 2u) +
      sizeof(float);

  uint32_t maxSeq = static_cast<uint32_t>(availForKv / bytesPerStep);
  if (maxSeq > cfg_.maxSeq) maxSeq = cfg_.maxSeq;
  if (maxSeq < 16u) {
    lastError_ = "Insufficient SRAM for KV cache";
    return false;
  }

  const size_t kvElemCount = static_cast<size_t>(effLayers) * maxSeq * dKv_;
  const size_t scaleCount = static_cast<size_t>(effLayers) * maxSeq * kvNumGroups_;

  kCacheQ8_ = makeUniqueNoThrow<int8_t[]>(kvElemCount);
  vCacheQ8_ = makeUniqueNoThrow<int8_t[]>(kvElemCount);
  kCacheScaleF16_ = makeUniqueNoThrow<uint16_t[]>(scaleCount);
  vCacheScaleF16_ = makeUniqueNoThrow<uint16_t[]>(scaleCount);
  attScores_ = makeUniqueNoThrow<float[]>(maxSeq);

  if (!kCacheQ8_ || !vCacheQ8_ || !kCacheScaleF16_ || !vCacheScaleF16_ || !attScores_) {
    kCacheQ8_.reset();
    vCacheQ8_.reset();
    kCacheScaleF16_.reset();
    vCacheScaleF16_.reset();
    attScores_.reset();
    lastError_ = "Out of SRAM allocating KV cache";
    return false;
  }

  activeKLoops_ = kLoops;
  effectiveLayers_ = effLayers;
  maxSeq_ = maxSeq;
  kvHeapBytes_ = 2u * kvElemCount * sizeof(int8_t) + 2u * scaleCount * sizeof(uint16_t) + maxSeq * sizeof(float);
  engineHeapBytes_ = scratchHeapBytes_ + kvHeapBytes_;
  return true;
}

bool PocketAiEngine::reconfigureKLoops(const uint32_t kLoops) {
  if (!isOpen_) return false;
  return allocateKvCache(kLoops);
}

bool PocketAiEngine::readExact(const size_t offset, uint8_t* dst, const size_t len) const {
  if (len == 0u) return true;
  if (psramModel_) {
    if (offset + len > psramCacheBytes_) return false;
    std::memcpy(dst, psramModel_ + offset, len);
    return true;
  }
  return reader_.readAt && reader_.readAt(reader_.ctx, offset, dst, len) == len;
}

bool PocketAiEngine::readFloats(const size_t offset, float* dst, const uint32_t count) const {
  const size_t byteCount = static_cast<size_t>(count) * sizeof(float);
  if (psramModel_) {
    if (offset + byteCount > psramCacheBytes_) return false;
    std::memcpy(dst, psramModel_ + offset, byteCount);
    return true;
  }
  return readExact(offset, reinterpret_cast<uint8_t*>(dst), byteCount);
}

bool PocketAiEngine::dequantRowQ4(const size_t matrixOffset, const uint32_t row, const uint32_t cols,
                                  float* out) const {
  const uint32_t nBlocks = cols / kTt2Group;
  const size_t rowBytes = static_cast<size_t>(nBlocks) * kTt2Q4BlockBytes;
  const size_t rowOff = matrixOffset + static_cast<size_t>(row) * rowBytes;

  const uint8_t* p = nullptr;
  if (psramModel_) {
    if (rowOff + rowBytes > psramCacheBytes_) return false;
    p = psramModel_ + rowOff;
  } else {
    if (rowBytes > streamBufBytes_) return false;
    if (!readExact(rowOff, streamBuf_.get(), rowBytes)) return false;
    p = streamBuf_.get();
  }

  for (uint32_t b = 0; b < nBlocks; ++b, p += kTt2Q4BlockBytes) {
    const float s = fp16ToFp32(readU16Le(p));
    const uint8_t* qs = p + 2;
    float* o = out + static_cast<size_t>(b) * kTt2Group;
    for (int i = 0; i < 32; ++i) {
      const uint8_t byte = qs[i];
      o[2 * i] = static_cast<float>(static_cast<int>(byte & 0x0Fu) - 8) * s;
      o[2 * i + 1] = static_cast<float>(static_cast<int>(byte >> 4) - 8) * s;
    }
  }
  return true;
}

void PocketAiEngine::quantizeXToQ8(const float* x, const uint32_t inDim) {
  const uint32_t nBlocks = inDim / kTt2Group;
  for (uint32_t b = 0; b < nBlocks; ++b) {
    const float* xb = x + static_cast<size_t>(b) * kTt2Group;
    float amax = 1e-8f;
    for (uint32_t i = 0; i < kTt2Group; ++i) {
      const float a = std::fabs(xb[i]);
      if (a > amax) amax = a;
    }
    const float xs = amax * (1.0f / 127.0f);
    const float inv = 127.0f / amax;
    q8Scales_[b] = xs;
    int8_t* qb = q8Buf_.get() + static_cast<size_t>(b) * kTt2Group;
    for (uint32_t i = 0; i < kTt2Group; ++i) {
      const float scaled = xb[i] * inv;
      int v = static_cast<int>(scaled >= 0.0f ? (scaled + 0.5f) : (scaled - 0.5f));
      if (v > 127) {
        v = 127;
      } else if (v < -127) {
        v = -127;
      }
      qb[i] = static_cast<int8_t>(v);
    }
  }
}

bool PocketAiEngine::matvecQ4Streamed(float* y, const size_t matrixOffset, const float* x, const uint32_t outDim,
                                       const uint32_t inDim, const bool xAlreadyQ8, const YieldHook* yieldHook) {
  if (!xAlreadyQ8) {
    quantizeXToQ8(x, inDim);
  }
  const uint32_t nBlocks = inDim / kTt2Group;
  const size_t rowBytes = static_cast<size_t>(nBlocks) * kTt2Q4BlockBytes;
  const int8_t* q8x = q8Buf_.get();
  const float* xScales = q8Scales_.get();

  if (psramModel_) {
    if (matrixOffset + static_cast<size_t>(outDim) * rowBytes > psramCacheBytes_) return false;
    const uint8_t* base = psramModel_ + matrixOffset;
    for (uint32_t r = 0; r < outDim; ++r) {
      const uint8_t* p = base + static_cast<size_t>(r) * rowBytes;
      float sum = 0.0f;
      for (uint32_t b = 0; b < nBlocks; ++b, p += kTt2Q4BlockBytes) {
        const float ws = fp16ToFp32(readU16Le(p));
        const uint8_t* qs = p + 2;
        const int8_t* qb = q8x + static_cast<size_t>(b) * kTt2Group;
        int32_t acc = 0;
        for (int i = 0; i < 32; ++i) {
          const uint8_t byte = qs[i];
          const int32_t w0 = static_cast<int32_t>(byte & 0x0Fu) - 8;
          const int32_t w1 = static_cast<int32_t>(byte >> 4) - 8;
          acc += static_cast<int32_t>(qb[2 * i]) * w0 + static_cast<int32_t>(qb[2 * i + 1]) * w1;
        }
        sum += static_cast<float>(acc) * (ws * xScales[b]);
      }
      y[r] = sum;
    }
    return !shouldCancel(yieldHook);
  }

  const uint32_t rowsPerChunk = std::max<uint32_t>(1u, static_cast<uint32_t>(streamBufBytes_ / rowBytes));
  uint32_t row = 0;
  uint32_t chunkIdx = 0;
  while (row < outDim) {
    const uint32_t batch = std::min(rowsPerChunk, outDim - row);
    const size_t bytes = static_cast<size_t>(batch) * rowBytes;
    const size_t off = matrixOffset + static_cast<size_t>(row) * rowBytes;
    if (!readExact(off, streamBuf_.get(), bytes)) {
      lastError_ = "SD weight read failed";
      return false;
    }

    const uint8_t* base = streamBuf_.get();
    for (uint32_t ri = 0; ri < batch; ++ri) {
      const uint8_t* p = base + static_cast<size_t>(ri) * rowBytes;
      float sum = 0.0f;
      for (uint32_t b = 0; b < nBlocks; ++b, p += kTt2Q4BlockBytes) {
        const float ws = fp16ToFp32(readU16Le(p));
        const uint8_t* qs = p + 2;
        const int8_t* qb = q8x + static_cast<size_t>(b) * kTt2Group;
        int32_t acc = 0;
        for (int i = 0; i < 32; ++i) {
          const uint8_t byte = qs[i];
          const int32_t w0 = static_cast<int32_t>(byte & 0x0Fu) - 8;
          const int32_t w1 = static_cast<int32_t>(byte >> 4) - 8;
          acc += static_cast<int32_t>(qb[2 * i]) * w0 + static_cast<int32_t>(qb[2 * i + 1]) * w1;
        }
        sum += static_cast<float>(acc) * (ws * xScales[b]);
      }
      y[row + ri] = sum;
    }

    row += batch;
    ++chunkIdx;
    if ((chunkIdx & 3u) == 0u && shouldCancel(yieldHook)) {
      lastError_ = "Cancelled";
      return false;
    }
  }
  return true;
}

bool PocketAiEngine::lmHeadArgmaxStreamed(const size_t matrixOffset, const float* x, const uint32_t vocabSize,
                                          const uint32_t inDim, uint32_t& outBestToken, float* outFullLogits,
                                          const uint16_t* recentTokens, const size_t recentCount,
                                          const YieldHook* yieldHook) {
  quantizeXToQ8(x, inDim);
  const uint32_t nBlocks = inDim / kTt2Group;
  const size_t rowBytes = static_cast<size_t>(nBlocks) * kTt2Q4BlockBytes;
  const int8_t* q8x = q8Buf_.get();
  const float* xScales = q8Scales_.get();
  const float repPen = (cfg_.repetitionPenalty > 1.0f) ? cfg_.repetitionPenalty : 1.0f;

  uint32_t bestTok = 0;
  float bestScore = -1e30f;

  const auto evalRow = [&](const uint32_t r, const uint8_t* p) {
    float sum = 0.0f;
    for (uint32_t b = 0; b < nBlocks; ++b, p += kTt2Q4BlockBytes) {
      const float ws = fp16ToFp32(readU16Le(p));
      const uint8_t* qs = p + 2;
      const int8_t* qb = q8x + static_cast<size_t>(b) * kTt2Group;
      int32_t acc = 0;
      for (int i = 0; i < 32; ++i) {
        const uint8_t byte = qs[i];
        const int32_t w0 = static_cast<int32_t>(byte & 0x0Fu) - 8;
        const int32_t w1 = static_cast<int32_t>(byte >> 4) - 8;
        acc += static_cast<int32_t>(qb[2 * i]) * w0 + static_cast<int32_t>(qb[2 * i + 1]) * w1;
      }
      sum += static_cast<float>(acc) * (ws * xScales[b]);
    }

    if (outFullLogits) {
      outFullLogits[r] = sum;
    }

    float adj = sum;
    if (repPen > 1.0f && recentTokens && recentCount > 0) {
      for (size_t i = 0; i < recentCount; ++i) {
        if (recentTokens[i] == r) {
          adj = (adj > 0.0f) ? (adj / repPen) : (adj * repPen);
          break;
        }
      }
    }
    if (adj > bestScore) {
      bestScore = adj;
      bestTok = r;
    }
  };

  if (psramModel_) {
    if (matrixOffset + static_cast<size_t>(vocabSize) * rowBytes > psramCacheBytes_) return false;
    const uint8_t* base = psramModel_ + matrixOffset;
    for (uint32_t r = 0; r < vocabSize; ++r) {
      evalRow(r, base + static_cast<size_t>(r) * rowBytes);
      if ((r & 511u) == 511u && shouldCancel(yieldHook)) {
        lastError_ = "Cancelled";
        return false;
      }
    }
    outBestToken = bestTok;
    return true;
  }

  const uint32_t rowsPerChunk = std::max<uint32_t>(1u, static_cast<uint32_t>(streamBufBytes_ / rowBytes));
  uint32_t row = 0;
  uint32_t chunkIdx = 0;
  while (row < vocabSize) {
    const uint32_t batch = std::min(rowsPerChunk, vocabSize - row);
    const size_t bytes = static_cast<size_t>(batch) * rowBytes;
    const size_t off = matrixOffset + static_cast<size_t>(row) * rowBytes;
    if (!readExact(off, streamBuf_.get(), bytes)) {
      lastError_ = "SD lm_head read failed";
      return false;
    }
    const uint8_t* base = streamBuf_.get();
    for (uint32_t ri = 0; ri < batch; ++ri) {
      evalRow(row + ri, base + static_cast<size_t>(ri) * rowBytes);
    }
    row += batch;
    ++chunkIdx;
    if ((chunkIdx & 3u) == 0u && shouldCancel(yieldHook)) {
      lastError_ = "Cancelled";
      return false;
    }
  }
  outBestToken = bestTok;
  return true;
}

bool PocketAiEngine::forwardBlock(const BlockOffsets& blk, float* state, const uint32_t pos, const uint32_t kvIdx,
                                  const YieldHook* yieldHook) {
  const uint32_t d = h_.d_model;
  const uint32_t h = h_.n_heads;
  const uint32_t hKv = h_.n_kv_heads;
  const uint32_t dh = headDim_;
  const uint32_t dKv = dKv_;
  const uint32_t dFf = h_.d_ff;
  const float eps = h_.rms_eps;
  const float invSqrtDh = 1.0f / std::sqrt(static_cast<float>(dh));

  // 1. Pre-RMSNorm + Q/K/V projections (xb quantized once and shared across Q, K, V).
  if (!readFloats(blk.ln1W, normBuf_.get(), d)) return false;
  rmsNormInPlaceOrOut(xb_.get(), state, normBuf_.get(), d, eps);

  if (!matvecQ4Streamed(q_.get(), blk.qProj, xb_.get(), d, d, false, yieldHook)) return false;
  if (!matvecQ4Streamed(k_.get(), blk.kProj, xb_.get(), dKv, d, true, yieldHook)) return false;
  if (!matvecQ4Streamed(v_.get(), blk.vProj, xb_.get(), dKv, d, true, yieldHook)) return false;

  // 2. Optional per-head QK-Norm.
  if (blk.qNormW != 0u) {
    if (!readFloats(blk.qNormW, normBuf_.get(), dh)) return false;
    for (uint32_t hi = 0; hi < h; ++hi) {
      float* qh = q_.get() + static_cast<size_t>(hi) * dh;
      rmsNormInPlaceOrOut(qh, qh, normBuf_.get(), dh, eps);
    }
  }
  if (blk.kNormW != 0u) {
    if (!readFloats(blk.kNormW, normBuf_.get(), dh)) return false;
    for (uint32_t hi = 0; hi < hKv; ++hi) {
      float* kh = k_.get() + static_cast<size_t>(hi) * dh;
      rmsNormInPlaceOrOut(kh, kh, normBuf_.get(), dh, eps);
    }
  }

  // 3. On-the-fly half-split RoPE (zero 12 KB cos/sin table, zero large stack arrays).
  const uint32_t half = dh >> 1;
  for (uint32_t i = 0; i < half; ++i) {
    const float ang = static_cast<float>(pos) * invFreq_[i];
    ropeCos_[i] = std::cos(ang);
    ropeSin_[i] = std::sin(ang);
  }
  applyRope(q_.get(), h, dh, ropeCos_, ropeSin_);
  applyRope(k_.get(), hKv, dh, ropeCos_, ropeSin_);

  // 4. Write INT8 K/V cache slot [kvIdx, pos].
  const size_t lOff = static_cast<size_t>(kvIdx) * maxSeq_ * dKv;
  const size_t sOff = static_cast<size_t>(kvIdx) * maxSeq_ * kvNumGroups_;
  quantizeKvGroup(kCacheQ8_.get() + lOff + static_cast<size_t>(pos) * dKv,
                  kCacheScaleF16_.get() + sOff + static_cast<size_t>(pos) * kvNumGroups_, k_.get(), kvGroupSize_,
                  kvNumGroups_);
  quantizeKvGroup(vCacheQ8_.get() + lOff + static_cast<size_t>(pos) * dKv,
                  vCacheScaleF16_.get() + sOff + static_cast<size_t>(pos) * kvNumGroups_, v_.get(), kvGroupSize_,
                  kvNumGroups_);

  // 5. Pure-integer Q8 x K8 causal GQA attention (fast on RV32IMC without FPU).
  const int8_t* kc8 = kCacheQ8_.get() + lOff;
  const int8_t* vc8 = vCacheQ8_.get() + lOff;
  const uint16_t* kcs = kCacheScaleF16_.get() + sOff;
  const uint16_t* vcs = vCacheScaleF16_.get() + sOff;

  for (uint32_t hi = 0; hi < h; ++hi) {
    const uint32_t kvh = hi / nRep_;
    const uint32_t kvOff = kvh * dh;
    const uint32_t grp = kvOff / kvGroupSize_;
    const float* qh = q_.get() + static_cast<size_t>(hi) * dh;

    float qMax = 1e-8f;
    for (uint32_t i = 0; i < dh; ++i) {
      const float a = std::fabs(qh[i]);
      if (a > qMax) qMax = a;
    }
    const float qScale = (qMax * (1.0f / 127.0f)) * invSqrtDh;
    const float qInv = 127.0f / qMax;
    for (uint32_t i = 0; i < dh; ++i) {
      const float sv = qh[i] * qInv;
      int iv = static_cast<int>(sv >= 0.0f ? (sv + 0.5f) : (sv - 0.5f));
      if (iv > 127) iv = 127;
      else if (iv < -127) iv = -127;
      qHeadQ8_[i] = static_cast<int8_t>(iv);
    }

    float maxScore = -1e30f;
    for (uint32_t t = 0; t <= pos; ++t) {
      const int8_t* kh8 = kc8 + static_cast<size_t>(t) * dKv + kvOff;
      int32_t idot = 0;
      for (uint32_t i = 0; i < dh; ++i) {
        idot += static_cast<int32_t>(qHeadQ8_[i]) * static_cast<int32_t>(kh8[i]);
      }
      const float kScale = fp16ToFp32(kcs[static_cast<size_t>(t) * kvNumGroups_ + grp]);
      const float sc = static_cast<float>(idot) * (qScale * kScale);
      attScores_[t] = sc;
      if (sc > maxScore) maxScore = sc;
    }

    float sumExp = 0.0f;
    for (uint32_t t = 0; t <= pos; ++t) {
      const float e = std::exp(attScores_[t] - maxScore);
      attScores_[t] = e;
      sumExp += e;
    }
    const float invExp = (sumExp > 0.0f) ? (1.0f / sumExp) : 0.0f;

    float* oh = attOut_.get() + static_cast<size_t>(hi) * dh;
    std::memset(oh, 0, static_cast<size_t>(dh) * sizeof(float));
    for (uint32_t t = 0; t <= pos; ++t) {
      const float vScale = fp16ToFp32(vcs[static_cast<size_t>(t) * kvNumGroups_ + grp]);
      const float aVs = (attScores_[t] * invExp) * vScale;
      const int8_t* vh8 = vc8 + static_cast<size_t>(t) * dKv + kvOff;
      for (uint32_t i = 0; i < dh; ++i) {
        oh[i] += aVs * static_cast<float>(vh8[i]);
      }
    }
  }

  // Optional attention SubLN + o_proj + residual.
  if (blk.attnSubLnW != 0u) {
    if (!readFloats(blk.attnSubLnW, normBuf_.get(), d)) return false;
    rmsNormInPlaceOrOut(attOut_.get(), attOut_.get(), normBuf_.get(), d, eps);
  }
  if (!matvecQ4Streamed(xb_.get(), blk.oProj, attOut_.get(), d, d, false, yieldHook)) return false;
  for (uint32_t i = 0; i < d; ++i) state[i] += xb_[i];

  // 6. Pre-RMSNorm + SwiGLU MLP + residual (xb shared by gate & up).
  if (!readFloats(blk.ln2W, normBuf_.get(), d)) return false;
  rmsNormInPlaceOrOut(xb_.get(), state, normBuf_.get(), d, eps);

  if (!matvecQ4Streamed(mlpGate_.get(), blk.gateProj, xb_.get(), dFf, d, false, yieldHook)) return false;
  if (!matvecQ4Streamed(mlpUp_.get(), blk.upProj, xb_.get(), dFf, d, true, yieldHook)) return false;
  for (uint32_t i = 0; i < dFf; ++i) {
    mlpGate_[i] = silu(mlpGate_[i]) * mlpUp_[i];
  }
  if (blk.mlpSubLnW != 0u) {
    if (!readFloats(blk.mlpSubLnW, normBuf_.get(), dFf)) return false;
    rmsNormInPlaceOrOut(mlpGate_.get(), mlpGate_.get(), normBuf_.get(), dFf, eps);
  }
  if (!matvecQ4Streamed(xb_.get(), blk.downProj, mlpGate_.get(), d, dFf, false, yieldHook)) return false;
  for (uint32_t i = 0; i < d; ++i) state[i] += xb_[i];

  if (shouldCancel(yieldHook)) {
    lastError_ = "Cancelled";
    return false;
  }
  return true;
}

bool PocketAiEngine::forwardToken(const uint32_t tokenId, const uint32_t pos, const bool computeLogits,
                                  uint32_t* outBestToken, float* outFullLogits, const uint16_t* recentTokens,
                                  const size_t recentCount, const YieldHook* yieldHook) {
  if (!isOpen_) {
    lastError_ = "Engine not open";
    return false;
  }
  if (tokenId >= h_.vocab_size || pos >= maxSeq_) {
    lastError_ = "Token or position out of range";
    return false;
  }

  const uint32_t d = h_.d_model;
  const float eps = h_.rms_eps;

  // 1. Token embedding lookup (dequantized Q4_0 row).
  if (!dequantRowQ4(wteOffset_, tokenId, d, x_.get())) {
    lastError_ = "Embedding read failed";
    return false;
  }

  uint32_t kvIdx = 0;
  // 2. Prelude blocks.
  for (uint32_t i = 0; i < h_.n_prelude; ++i) {
    if (!forwardBlock(preludeOff_[i], x_.get(), pos, kvIdx++, yieldHook)) return false;
  }

  // 3. Elastic Looped Core (K = activeKLoops_).
  for (uint32_t k = 0; k < activeKLoops_; ++k) {
    const uint32_t pIdx = (k < h_.n_loop_params) ? k : (h_.n_loop_params - 1u);
    const LoopOffsets& lp = loopOff_[pIdx];

    if (h_.reserved0 & kTt2FlagLoopAddFirst) {
      // V2FoundationLM: h_in = x + emb; h_blk = loop_norm(h_in); core(h_blk); x += tanh(alpha) * (h_blk - x)
      if (!readFloats(lp.emb, normBuf_.get(), d)) return false;
      for (uint32_t i = 0; i < d; ++i) hIn_[i] = x_[i] + normBuf_[i];
      if (!readFloats(lp.normW, normBuf_.get(), d)) return false;
      rmsNormInPlaceOrOut(hBlk_.get(), hIn_.get(), normBuf_.get(), d, eps);

      for (uint32_t c = 0; c < h_.n_core; ++c) {
        if (!forwardBlock(coreOff_[c], hBlk_.get(), pos, kvIdx++, yieldHook)) return false;
      }

      if (!readFloats(lp.alpha, normBuf_.get(), d)) return false;
      for (uint32_t i = 0; i < d; ++i) {
        x_[i] += std::tanh(normBuf_[i]) * (hBlk_[i] - x_[i]);
      }
    } else {
      if (!readFloats(lp.normW, normBuf_.get(), d)) return false;
      rmsNormInPlaceOrOut(hIn_.get(), x_.get(), normBuf_.get(), d, eps);
      if (!readFloats(lp.emb, normBuf_.get(), d)) return false;
      for (uint32_t i = 0; i < d; ++i) {
        hIn_[i] += normBuf_[i];
        hBlk_[i] = hIn_[i];
      }
      for (uint32_t c = 0; c < h_.n_core; ++c) {
        if (!forwardBlock(coreOff_[c], hBlk_.get(), pos, kvIdx++, yieldHook)) return false;
      }
      if (!readFloats(lp.alpha, normBuf_.get(), d)) return false;
      for (uint32_t i = 0; i < d; ++i) {
        x_[i] += std::tanh(normBuf_[i]) * (hBlk_[i] - hIn_[i]);
      }
    }
  }

  // 4. Coda blocks.
  for (uint32_t i = 0; i < h_.n_coda; ++i) {
    if (!forwardBlock(codaOff_[i], x_.get(), pos, kvIdx++, yieldHook)) return false;
  }

  // 5. Final RMSNorm.
  if (!readFloats(lnFOffset_, normBuf_.get(), d)) return false;
  rmsNormInPlaceOrOut(xb_.get(), x_.get(), normBuf_.get(), d, eps);
  std::memcpy(x_.get(), xb_.get(), static_cast<size_t>(d) * sizeof(float));

  // 6. Optional tied lm_head argmax (0-byte logits buffer when outFullLogits == nullptr).
  if (computeLogits) {
    uint32_t best = 0;
    if (!lmHeadArgmaxStreamed(wteOffset_, x_.get(), h_.vocab_size, d, best, outFullLogits, recentTokens, recentCount,
                              yieldHook)) {
      return false;
    }
    if (outBestToken) *outBestToken = best;
  }

  return true;
}

bool PocketAiEngine::generate(const uint16_t* promptIds, const uint32_t promptLen, const uint32_t maxNewTokens,
                              const TokenCallback& onToken, const YieldHook& yieldHook, GenStats& stats) {
  stats = GenStats{};
  stats.effectiveLayers = effectiveLayers_;
  stats.maxSeqCapacity = maxSeq_;
  stats.engineHeapBytes = allocatedHeapBytes();
  stats.psramCacheBytes = psramCacheBytes_;
  stats.usingPsramCache = usingPsramCache();

  if (!isOpen_ || !promptIds || promptLen == 0u || maxNewTokens == 0u) {
    lastError_ = "Invalid generation inputs";
    return false;
  }

  // Keep room for at least 1 generated token inside maxSeq_.
  const uint32_t maxPrompt = (maxSeq_ > 2u) ? (maxSeq_ - 2u) : 1u;
  const uint32_t effPrompt = std::min(promptLen, maxPrompt);
  stats.promptTokens = effPrompt;

  // Rolling 16-token repetition window on stack (32 bytes).
  uint16_t recent[16]{};
  size_t recentCount = 0;
  const auto pushRecent = [&](const uint16_t tok) {
    if (recentCount < 16u) {
      recent[recentCount++] = tok;
    } else {
      std::memmove(recent, recent + 1, 15u * sizeof(uint16_t));
      recent[15] = tok;
    }
  };

  uint32_t pos = 0;
  uint32_t nextTok = 0;
  for (uint32_t i = 0; i < effPrompt; ++i) {
    const bool isLast = (i + 1u == effPrompt);
    pushRecent(promptIds[i]);
    if (!forwardToken(promptIds[i], pos++, isLast, isLast ? &nextTok : nullptr, nullptr, recent, recentCount,
                      &yieldHook)) {
      stats.cancelled = (std::strcmp(lastError_, "Cancelled") == 0);
      return stats.cancelled;
    }
  }

  char tokBuf[32];
  for (uint32_t step = 0; step < maxNewTokens; ++step) {
    if (nextTok == h_.eos_id || nextTok == h_.end_id) {
      break;
    }
    const size_t nChars = tokenizer_.decodeToken(static_cast<uint16_t>(nextTok), tokBuf, sizeof(tokBuf) - 1u);
    tokBuf[nChars] = '\0';
    ++stats.generatedTokens;
    pushRecent(static_cast<uint16_t>(nextTok));

    if (onToken.onToken && !onToken.onToken(onToken.ctx, static_cast<uint16_t>(nextTok), tokBuf, nChars, step)) {
      stats.cancelled = true;
      break;
    }

    if (step + 1u >= maxNewTokens || pos >= maxSeq_) {
      break;
    }

    uint32_t curTok = nextTok;
    if (!forwardToken(curTok, pos++, true, &nextTok, nullptr, recent, recentCount, &yieldHook)) {
      stats.cancelled = (std::strcmp(lastError_, "Cancelled") == 0);
      return stats.cancelled;
    }
  }
  return true;
}

bool PocketAiEngine::generateText(const char* prompt, const size_t promptLen, const uint32_t maxNewTokens,
                                  const TokenCallback& onToken, const YieldHook& yieldHook, GenStats& stats) {
  if (!isOpen_ || !prompt || promptLen == 0u) return false;
  const size_t cap = std::min<size_t>(128u, (maxSeq_ > 4u) ? (maxSeq_ - 4u) : 1u);
  size_t n = 0;
  // Prepend <BOS> (257) if within vocab.
  if (257u < h_.vocab_size && cap > 1u) {
    promptIdsBuf_[n++] = 257u;
  }
  n += tokenizer_.encode(prompt, promptLen, promptIdsBuf_ + n, cap - n);
  if (n == 0u) return false;
  return generate(promptIdsBuf_, static_cast<uint32_t>(n), maxNewTokens, onToken, yieldHook, stats);
}

}  // namespace pocketai
