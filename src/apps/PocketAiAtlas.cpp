#include "PocketAiAtlas.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace pocketai {
namespace {

inline bool isWordChar(const unsigned char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

inline char toLowerAscii(const unsigned char c) {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : static_cast<char>(c);
}

inline uint32_t readU32Le(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

inline uint16_t readU16Le(const uint8_t* p) {
  return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

// Compact stopword list to keep query term slots focused on informative words.
constexpr const char* kStopWords[] = {
    "a",   "an",  "and", "are", "as",  "at",  "be",   "by",  "do",   "for", "from", "how",  "in",   "is",
    "it",  "me",  "my",  "of",  "on",  "or",  "that", "the", "this", "to",  "was",  "what", "when", "where",
    "who", "why", "with",
};

}  // namespace

uint32_t PocketAiAtlas::hashWord(const char* s, const size_t len) {
  // FNV-1a 32-bit over lowercased ASCII token.
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < len; ++i) {
    h ^= static_cast<uint8_t>(toLowerAscii(static_cast<unsigned char>(s[i])));
    h *= 16777619u;
  }
  return h;
}

uint32_t PocketAiAtlas::hashPair(const uint32_t a, const uint32_t b) {
  uint32_t h = a ^ 0x9E3779B9u;
  h = (h * 16777619u) ^ b;
  return h;
}

uint32_t PocketAiAtlas::hashTriple(const uint32_t a, const uint32_t b, const uint32_t c) {
  return hashPair(hashPair(a, b), c);
}

bool PocketAiAtlas::isStopWord(const char* lower, const size_t len) {
  if (len == 0u) return true;
  if (len == 1u && !(lower[0] >= '0' && lower[0] <= '9')) return true;
  for (const char* sw : kStopWords) {
    if (std::strlen(sw) == len && std::memcmp(lower, sw, len) == 0) return true;
  }
  return false;
}

size_t PocketAiAtlas::beginQuery(const char* query, const size_t queryLen) {
  nUni_ = 0;
  nBi_ = 0;
  nTri_ = 0;
  totalChunks_ = 0;
  docsScanned_ = 0;
  std::memset(dfUni_, 0, sizeof(dfUni_));
  std::memset(dfBi_, 0, sizeof(dfBi_));
  std::memset(dfTri_, 0, sizeof(dfTri_));
  for (size_t i = 0; i < kAtlasTopK; ++i) {
    top_[i] = AtlasPassage{};
  }
  if (!query || queryLen == 0u) return 0;

  // Extract ordered query tokens (up to 32 tokens, 128 B on stack).
  uint32_t seq[32];
  size_t seqLen = 0;
  char wordBuf[32];

  const auto extractWithStopFilter = [&](const bool dropStops) {
    seqLen = 0;
    size_t i = 0;
    while (i < queryLen && seqLen < 32u) {
      while (i < queryLen && !isWordChar(static_cast<unsigned char>(query[i]))) ++i;
      const size_t start = i;
      while (i < queryLen && isWordChar(static_cast<unsigned char>(query[i]))) ++i;
      const size_t wLen = std::min<size_t>(i - start, sizeof(wordBuf) - 1u);
      if (wLen == 0u) continue;
      for (size_t k = 0; k < wLen; ++k) {
        wordBuf[k] = toLowerAscii(static_cast<unsigned char>(query[start + k]));
      }
      wordBuf[wLen] = '\0';
      if (dropStops && isStopWord(wordBuf, wLen)) continue;
      seq[seqLen++] = hashWord(wordBuf, wLen);
    }
  };

  extractWithStopFilter(true);
  if (seqLen == 0u) {
    extractWithStopFilter(false);
  }

  for (size_t i = 0; i < seqLen; ++i) {
    const uint32_t u = seq[i];
    bool dup = false;
    for (uint8_t k = 0; k < nUni_; ++k) {
      if (qUni_[k] == u) {
        dup = true;
        break;
      }
    }
    if (!dup && nUni_ < kAtlasMaxQueryUnigrams) {
      qUni_[nUni_++] = u;
    }

    if (i + 1u < seqLen) {
      const uint32_t bi = hashPair(seq[i], seq[i + 1u]);
      bool dupB = false;
      for (uint8_t k = 0; k < nBi_; ++k) {
        if (qBi_[k] == bi) {
          dupB = true;
          break;
        }
      }
      if (!dupB && nBi_ < kAtlasMaxQueryBigrams) {
        qBi_[nBi_++] = bi;
      }
    }

    if (i + 2u < seqLen) {
      const uint32_t tri = hashTriple(seq[i], seq[i + 1u], seq[i + 2u]);
      bool dupT = false;
      for (uint8_t k = 0; k < nTri_; ++k) {
        if (qTri_[k] == tri) {
          dupT = true;
          break;
        }
      }
      if (!dupT && nTri_ < kAtlasMaxQueryTrigrams) {
        qTri_[nTri_++] = tri;
      }
    }
  }
  return nUni_;
}

float PocketAiAtlas::bm25Idf(const uint16_t df) const {
  const float n = static_cast<float>(std::max<uint32_t>(1u, totalChunks_));
  const float d = static_cast<float>(df);
  return std::log(((n - d + 0.5f) / (d + 0.5f)) + 1.0f);
}

void PocketAiAtlas::observeChunkPass1(const char* chunk, const size_t len) {
  if (!chunk || len == 0u || nUni_ == 0u) return;
  ++totalChunks_;

  uint32_t seenU = 0;
  uint32_t seenB = 0;
  uint32_t seenT = 0;

  uint32_t prev1 = 0;
  uint32_t prev2 = 0;
  uint32_t wordCount = 0;
  size_t i = 0;
  while (i < len) {
    while (i < len && !isWordChar(static_cast<unsigned char>(chunk[i]))) ++i;
    const size_t start = i;
    while (i < len && isWordChar(static_cast<unsigned char>(chunk[i]))) ++i;
    const size_t wLen = i - start;
    if (wLen == 0u) continue;

    const uint32_t h = hashWord(chunk + start, wLen);
    for (uint8_t q = 0; q < nUni_; ++q) {
      if (qUni_[q] == h) {
        seenU |= (uint32_t{1} << q);
        break;
      }
    }
    if (wordCount >= 1u) {
      const uint32_t bi = hashPair(prev1, h);
      for (uint8_t q = 0; q < nBi_; ++q) {
        if (qBi_[q] == bi) {
          seenB |= (uint32_t{1} << q);
          break;
        }
      }
    }
    if (wordCount >= 2u) {
      const uint32_t tri = hashTriple(prev2, prev1, h);
      for (uint8_t q = 0; q < nTri_; ++q) {
        if (qTri_[q] == tri) {
          seenT |= (uint32_t{1} << q);
          break;
        }
      }
    }
    prev2 = prev1;
    prev1 = h;
    ++wordCount;
  }

  for (uint8_t q = 0; q < nUni_; ++q) {
    if ((seenU >> q) & 1u) ++dfUni_[q];
  }
  for (uint8_t q = 0; q < nBi_; ++q) {
    if ((seenB >> q) & 1u) ++dfBi_[q];
  }
  for (uint8_t q = 0; q < nTri_; ++q) {
    if ((seenT >> q) & 1u) ++dfTri_[q];
  }
}

void PocketAiAtlas::beginScorePass() {
  for (size_t i = 0; i < kAtlasTopK; ++i) {
    top_[i] = AtlasPassage{};
  }
}

void PocketAiAtlas::extractCenteredSnippet(const char* chunk, const size_t len, const size_t peakByteOff, char* dst,
                                           const size_t dstCap) const {
  if (!dst || dstCap == 0u) return;
  dst[0] = '\0';
  if (!chunk || len == 0u) return;

  const size_t target = std::min(len, dstCap - 1u);
  size_t start = 0;
  if (len > target) {
    // Peak-centered window [peak - target/4 .. peak + 3*target/4] prevents slicing facts from answers.
    const size_t lead = target / 4u;
    start = (peakByteOff > lead) ? (peakByteOff - lead) : 0u;
    if (start + target > len) start = len - target;
    // Snap forward to a word boundary if we landed mid-word.
    if (start > 0u && isWordChar(static_cast<unsigned char>(chunk[start - 1u]))) {
      size_t s = start;
      while (s < len && s < start + 18u && isWordChar(static_cast<unsigned char>(chunk[s]))) ++s;
      while (s < len && s < start + 24u && !isWordChar(static_cast<unsigned char>(chunk[s]))) ++s;
      if (s < len) start = s;
    }
  }

  size_t outLen = 0;
  bool prevSpace = true;
  for (size_t i = start; i < len && outLen + 1u < dstCap; ++i) {
    unsigned char c = static_cast<unsigned char>(chunk[i]);
    if (c == '\r' || c == '\n' || c == '\t') c = ' ';
    if (c < 0x20u || c > 0x7Eu) continue;
    if (c == ' ') {
      if (prevSpace) continue;
      prevSpace = true;
    } else {
      prevSpace = false;
    }
    dst[outLen++] = static_cast<char>(c);
  }
  while (outLen > 0u && dst[outLen - 1u] == ' ') --outLen;
  dst[outLen] = '\0';
}

void PocketAiAtlas::considerCandidate(const char* sourceName, const char* chunk, const size_t len,
                                      const size_t peakByteOff, const float totalScore, const float bm25Score,
                                      const uint32_t chunkIdx) {
  if (totalScore <= 0.0f) return;

  // Deduplicate overlapping adjacent windows from the same source.
  for (size_t i = 0; i < kAtlasTopK; ++i) {
    if (!top_[i].valid) continue;
    if (std::strcmp(top_[i].source, sourceName ? sourceName : "") == 0 &&
        (chunkIdx == top_[i].chunkIdx || chunkIdx == top_[i].chunkIdx + 1u || top_[i].chunkIdx == chunkIdx + 1u)) {
      if (totalScore > top_[i].score) {
        top_[i].score = totalScore;
        top_[i].bm25Score = bm25Score;
        top_[i].chunkIdx = chunkIdx;
        extractCenteredSnippet(chunk, len, peakByteOff, top_[i].snippet, sizeof(top_[i].snippet));
        if (i == 1u && top_[1].score > top_[0].score) {
          std::swap(top_[0], top_[1]);
        }
      }
      return;
    }
  }

  size_t insertPos = kAtlasTopK;
  for (size_t i = 0; i < kAtlasTopK; ++i) {
    if (!top_[i].valid || totalScore > top_[i].score) {
      insertPos = i;
      break;
    }
  }
  if (insertPos >= kAtlasTopK) return;

  for (size_t j = kAtlasTopK - 1u; j > insertPos; --j) {
    top_[j] = top_[j - 1u];
  }
  AtlasPassage& slot = top_[insertPos];
  slot = AtlasPassage{};
  slot.valid = true;
  slot.score = totalScore;
  slot.bm25Score = bm25Score;
  slot.chunkIdx = chunkIdx;
  std::snprintf(slot.source, sizeof(slot.source), "%s", sourceName ? sourceName : "note");
  extractCenteredSnippet(chunk, len, peakByteOff, slot.snippet, sizeof(slot.snippet));
}

float PocketAiAtlas::scoreChunkPass2(const char* sourceName, const char* chunk, const size_t len,
                                     const uint32_t chunkIdx, const float tfa1Cos) {
  if (!chunk || len == 0u || nUni_ == 0u) return 0.0f;

  // Compact per-chunk term frequency counters on stack (< 140 bytes total!).
  uint8_t tfU[kAtlasMaxQueryUnigrams]{};
  uint8_t tfB[kAtlasMaxQueryBigrams]{};
  uint8_t tfT[kAtlasMaxQueryTrigrams]{};
  uint16_t posU[kAtlasMaxQueryUnigrams]{};
  uint16_t posB[kAtlasMaxQueryBigrams]{};

  uint32_t prev1 = 0;
  uint32_t prev2 = 0;
  uint16_t prevStart = 0;
  uint32_t wordCount = 0;
  size_t i = 0;

  while (i < len) {
    while (i < len && !isWordChar(static_cast<unsigned char>(chunk[i]))) ++i;
    const size_t start = i;
    while (i < len && isWordChar(static_cast<unsigned char>(chunk[i]))) ++i;
    const size_t wLen = i - start;
    if (wLen == 0u) continue;

    const uint32_t h = hashWord(chunk + start, wLen);
    for (uint8_t q = 0; q < nUni_; ++q) {
      if (qUni_[q] == h) {
        if (tfU[q] == 0u) posU[q] = static_cast<uint16_t>(std::min<size_t>(start, 65535u));
        if (tfU[q] < 255u) ++tfU[q];
        break;
      }
    }
    if (wordCount >= 1u) {
      const uint32_t bi = hashPair(prev1, h);
      for (uint8_t q = 0; q < nBi_; ++q) {
        if (qBi_[q] == bi) {
          if (tfB[q] == 0u) posB[q] = prevStart;
          if (tfB[q] < 255u) ++tfB[q];
          break;
        }
      }
    }
    if (wordCount >= 2u) {
      const uint32_t tri = hashTriple(prev2, prev1, h);
      for (uint8_t q = 0; q < nTri_; ++q) {
        if (qTri_[q] == tri) {
          if (tfT[q] < 255u) ++tfT[q];
          break;
        }
      }
    }
    prev2 = prev1;
    prev1 = h;
    prevStart = static_cast<uint16_t>(std::min<size_t>(start, 65535u));
    ++wordCount;
  }

  constexpr float k1 = 1.2f;
  float bm25 = 0.0f;
  float bestW = -1.0f;
  size_t peakOff = len / 4u;

  for (uint8_t q = 0; q < nUni_; ++q) {
    if (tfU[q] == 0u) continue;
    const float tf = static_cast<float>(tfU[q]);
    const float w = bm25Idf(dfUni_[q]) * ((tf * (k1 + 1.0f)) / (tf + k1));
    bm25 += w;
    if (w > bestW) {
      bestW = w;
      peakOff = posU[q];
    }
  }
  for (uint8_t q = 0; q < nBi_; ++q) {
    if (tfB[q] == 0u) continue;
    const float tf = static_cast<float>(tfB[q]);
    const float w = 2.5f * bm25Idf(dfBi_[q]) * ((tf * (k1 + 1.0f)) / (tf + k1));
    bm25 += w;
    if (w > bestW) {
      bestW = w;
      peakOff = posB[q];
    }
  }
  for (uint8_t q = 0; q < nTri_; ++q) {
    if (tfT[q] == 0u) continue;
    const float tf = static_cast<float>(tfT[q]);
    bm25 += 4.0f * bm25Idf(dfTri_[q]) * ((tf * (k1 + 1.0f)) / (tf + k1));
  }

  // Exact Atlas hybrid fusion: tfa1_cos + log1p(bm25) (pure bm25 when tfa1Cos == 0).
  const float totalScore = (bm25 > 0.0f || tfa1Cos > 0.0f) ? (tfa1Cos + std::log1p(bm25)) : 0.0f;
  if (totalScore > 0.0f) {
    considerCandidate(sourceName, chunk, len, peakOff, totalScore, bm25, chunkIdx);
  }
  return totalScore;
}

void PocketAiAtlas::processChunkForPass(const bool pass2, const char* sourceName, const char* chunk, const size_t len,
                                        const uint32_t chunkIdx) {
  if (!pass2) {
    observeChunkPass1(chunk, len);
  } else {
    (void)scoreChunkPass2(sourceName, chunk, len, chunkIdx, 0.0f);
  }
}

void PocketAiAtlas::observeStreamPass1(const TextStreamReader& reader, const bool isClippingsFormat) {
  if (!reader.readNext) return;
  ++docsScanned_;
  uint32_t dummyIdx = 0;

  size_t fill = 0;
  constexpr size_t kStep = 280u;
  constexpr size_t kOverlap = 64u;
  while (true) {
    const size_t got = reader.readNext(reader.ctx, streamWindow_ + fill, kAtlasWindowBytes - fill);
    fill += got;
    if (fill == 0u) break;

    if (isClippingsFormat) {
      // Split Kindle/CrossDeck My Clippings entries on "==========" delimiter.
      const char* sep = nullptr;
      for (size_t i = 0; i + 6u <= fill; ++i) {
        if (std::memcmp(streamWindow_ + i, "======", 6u) == 0) {
          sep = streamWindow_ + i;
          break;
        }
      }
      if (sep) {
        const size_t segLen = static_cast<size_t>(sep - streamWindow_);
        if (segLen > 8u) processChunkForPass(false, nullptr, streamWindow_, segLen, dummyIdx++);
        size_t nextPos = segLen + 6u;
        while (nextPos < fill && (streamWindow_[nextPos] == '=' || streamWindow_[nextPos] == '\r' ||
                                  streamWindow_[nextPos] == '\n')) {
          ++nextPos;
        }
        const size_t rem = fill - nextPos;
        if (rem > 0u) std::memmove(streamWindow_, streamWindow_ + nextPos, rem);
        fill = rem;
        continue;
      }
    }

    if (fill >= kStep || got == 0u) {
      const size_t chunkLen = std::min(fill, kAtlasWindowBytes);
      processChunkForPass(false, nullptr, streamWindow_, chunkLen, dummyIdx++);
      if (got == 0u) break;
      const size_t keep = std::min(fill, kOverlap);
      std::memmove(streamWindow_, streamWindow_ + (fill - keep), keep);
      fill = keep;
    }
  }
}

void PocketAiAtlas::scoreStreamPass2(const char* sourceName, const TextStreamReader& reader, uint32_t& ioChunkIdx,
                                     const bool isClippingsFormat) {
  if (!reader.readNext) return;
  size_t fill = 0;
  constexpr size_t kStep = 280u;
  constexpr size_t kOverlap = 64u;
  while (true) {
    const size_t got = reader.readNext(reader.ctx, streamWindow_ + fill, kAtlasWindowBytes - fill);
    fill += got;
    if (fill == 0u) break;

    if (isClippingsFormat) {
      const char* sep = nullptr;
      for (size_t i = 0; i + 6u <= fill; ++i) {
        if (std::memcmp(streamWindow_ + i, "======", 6u) == 0) {
          sep = streamWindow_ + i;
          break;
        }
      }
      if (sep) {
        const size_t segLen = static_cast<size_t>(sep - streamWindow_);
        if (segLen > 8u) processChunkForPass(true, sourceName, streamWindow_, segLen, ioChunkIdx++);
        size_t nextPos = segLen + 6u;
        while (nextPos < fill && (streamWindow_[nextPos] == '=' || streamWindow_[nextPos] == '\r' ||
                                  streamWindow_[nextPos] == '\n')) {
          ++nextPos;
        }
        const size_t rem = fill - nextPos;
        if (rem > 0u) std::memmove(streamWindow_, streamWindow_ + nextPos, rem);
        fill = rem;
        continue;
      }
    }

    if (fill >= kStep || got == 0u) {
      const size_t chunkLen = std::min(fill, kAtlasWindowBytes);
      processChunkForPass(true, sourceName, streamWindow_, chunkLen, ioChunkIdx++);
      if (got == 0u) break;
      const size_t keep = std::min(fill, kOverlap);
      std::memmove(streamWindow_, streamWindow_ + (fill - keep), keep);
      fill = keep;
    }
  }
}

size_t PocketAiAtlas::matchCount() const {
  size_t c = 0;
  for (size_t i = 0; i < kAtlasTopK; ++i) {
    if (top_[i].valid) ++c;
  }
  return c;
}

AtlasStats PocketAiAtlas::stats() const {
  AtlasStats s;
  s.docsScanned = docsScanned_;
  s.chunksScanned = totalChunks_;
  s.matchesFound = static_cast<uint32_t>(matchCount());
  s.ramFootprintBytes = sizeof(PocketAiAtlas);
  return s;
}

size_t PocketAiAtlas::formatContextPrompt(const char* userPrompt, char* outBuf, const size_t outCap) const {
  if (!outBuf || outCap == 0u) return 0;
  outBuf[0] = '\0';
  const char* q = userPrompt ? userPrompt : "";

  if (!top_[0].valid) {
    const int n = std::snprintf(outBuf, outCap, "%s\n", q);
    return (n > 0) ? std::min<size_t>(static_cast<size_t>(n), outCap - 1u) : 0u;
  }

  // Keep grounded context concise (~48-64 tokens total) for C3's 96-token KV window.
  size_t pos = 0;
  auto appendFmt = [&](const char* prefix, const char* body, const size_t maxBody) {
    if (pos + 2u >= outCap) return;
    int w = std::snprintf(outBuf + pos, outCap - pos, "%s", prefix);
    if (w > 0) pos += std::min<size_t>(static_cast<size_t>(w), outCap - 1u - pos);
    const size_t copyLen = std::min({std::strlen(body), maxBody, outCap - 1u - pos});
    if (copyLen > 0u) {
      std::memcpy(outBuf + pos, body, copyLen);
      pos += copyLen;
      outBuf[pos] = '\0';
    }
  };

  if (top_[1].valid) {
    // Order [#2, #1] so the top match sits closest to the user query (matching Atlas research!).
    appendFmt("Notes: ", top_[1].snippet, 96u);
    appendFmt(" | ", top_[0].snippet, 120u);
  } else {
    appendFmt("Notes: ", top_[0].snippet, 180u);
  }
  appendFmt("\nQ: ", q, 120u);
  appendFmt("\nA: ", "", 0u);
  return pos;
}

bool PocketAiAtlas::parseTfa1Header(const uint8_t raw[16], TFA1Header& outHeader) {
  if (!raw) return false;
  TFA1Header h;
  h.magic = readU32Le(raw + 0);
  h.version = readU32Le(raw + 4);
  h.n_protos = readU32Le(raw + 8);
  h.dim = readU32Le(raw + 12);
  if (h.magic != kTfa1Magic || h.version != kTfa1Version || h.dim != kTfa1Dim) return false;
  outHeader = h;
  return true;
}

float PocketAiAtlas::scoreTfa1Record(const int8_t queryQ8[kTfa1Dim], const float queryScale,
                                     const uint8_t record[kTfa1RecordBytes], uint16_t* outChunkId) {
  int32_t dot = 0;
  for (uint32_t i = 0; i < kTfa1Dim; ++i) {
    dot += static_cast<int32_t>(queryQ8[i]) * static_cast<int32_t>(static_cast<int8_t>(record[i]));
  }
  if (outChunkId) {
    *outChunkId = readU16Le(record + kTfa1Dim);
  }
  return static_cast<float>(dot) * (queryScale / 127.0f);
}

}  // namespace pocketai
