#pragma once

#include <cstddef>
#include <cstdint>

namespace pocketai {

constexpr uint32_t kTfa1Magic = 0x31414654u;  // "TFA1"
constexpr uint32_t kTfa1Version = 1u;
constexpr uint32_t kTfa1Dim = 64u;
constexpr size_t kTfa1RecordBytes = kTfa1Dim + 2u;  // int8[64] + uint16 chunk_id

constexpr size_t kAtlasMaxQueryUnigrams = 24u;
constexpr size_t kAtlasMaxQueryBigrams = 23u;
constexpr size_t kAtlasMaxQueryTrigrams = 22u;
constexpr size_t kAtlasTopK = 2u;
constexpr size_t kAtlasSourceCap = 40u;
constexpr size_t kAtlasSnippetCap = 224u;
constexpr size_t kAtlasWindowBytes = 384u;
constexpr size_t kAtlasMaxRamBudget = 4096u;

struct TFA1Header {
  uint32_t magic = 0;
  uint32_t version = 0;
  uint32_t n_protos = 0;
  uint32_t dim = 0;
};

struct AtlasPassage {
  char source[kAtlasSourceCap]{};
  char snippet[kAtlasSnippetCap]{};
  float score = 0.0f;
  float bm25Score = 0.0f;
  uint32_t chunkIdx = 0;
  bool valid = false;
};

struct AtlasStats {
  uint32_t docsScanned = 0;
  uint32_t chunksScanned = 0;
  uint32_t matchesFound = 0;
  size_t ramFootprintBytes = 0;
};

// Callback that reads up to `cap` bytes sequentially from a document stream.
// Returns bytes read (0 on EOF).
struct TextStreamReader {
  size_t (*readNext)(void* ctx, char* dst, size_t cap) = nullptr;
  void* ctx = nullptr;
};

// 0-Byte-per-chunk Dynamic Okapi BM25+ (unigram + bigram + trigram) + TFA1 Scorer.
// Entire state fits strictly inside < 2 KB RAM with zero per-chunk heap storage.
class PocketAiAtlas final {
 public:
  PocketAiAtlas() = default;

  // Reset and extract normalized query unigrams, bigrams, and trigrams.
  // Returns number of unique query terms extracted.
  size_t beginQuery(const char* query, size_t queryLen);

  // Pass 1: Observe each chunk to accumulate dynamic corpus DF counts (0 B/chunk stored).
  void observeChunkPass1(const char* chunk, size_t len);
  void observeStreamPass1(const TextStreamReader& reader, bool isClippingsFormat = false);

  // Transition from Pass 1 (DF counting) to Pass 2 (BM25+ scoring + Top-2 extraction).
  void beginScorePass();

  // Pass 2: Score each chunk with exact Okapi BM25+ (optional TFA1 cosine fusion) and update Top-2.
  float scoreChunkPass2(const char* sourceName, const char* chunk, size_t len, uint32_t chunkIdx,
                        float tfa1Cos = 0.0f);
  void scoreStreamPass2(const char* sourceName, const TextStreamReader& reader, uint32_t& ioChunkIdx,
                        bool isClippingsFormat = false);

  // Format Top-2 retrieved passages into a compact grounded context prefix (~48-64 tokens).
  size_t formatContextPrompt(const char* userPrompt, char* outBuf, size_t outCap) const;

  // Parse a 16-byte TFA1 header (little-endian, alignment-safe).
  static bool parseTfa1Header(const uint8_t raw[16], TFA1Header& outHeader);

  // Pure-integer INT8 dot product for TFA1 64D prototype vs quantized query vector.
  static float scoreTfa1Record(const int8_t queryQ8[kTfa1Dim], float queryScale, const uint8_t record[kTfa1RecordBytes],
                               uint16_t* outChunkId = nullptr);

  const AtlasPassage& topPassage(size_t idx) const { return top_[idx < kAtlasTopK ? idx : 0]; }
  size_t matchCount() const;
  AtlasStats stats() const;
  static constexpr size_t staticRamBytes() { return sizeof(PocketAiAtlas); }

 private:
  static uint32_t hashWord(const char* s, size_t len);
  static uint32_t hashPair(uint32_t a, uint32_t b);
  static uint32_t hashTriple(uint32_t a, uint32_t b, uint32_t c);
  static bool isStopWord(const char* lower, size_t len);

  void processChunkForPass(bool pass2, const char* sourceName, const char* chunk, size_t len, uint32_t chunkIdx);
  float bm25Idf(uint16_t df) const;
  void extractCenteredSnippet(const char* chunk, size_t len, size_t peakByteOff, char* dst, size_t dstCap) const;
  void considerCandidate(const char* sourceName, const char* chunk, size_t len, size_t peakByteOff, float totalScore,
                         float bm25Score, uint32_t chunkIdx);

  uint32_t qUni_[kAtlasMaxQueryUnigrams]{};
  uint32_t qBi_[kAtlasMaxQueryBigrams]{};
  uint32_t qTri_[kAtlasMaxQueryTrigrams]{};
  uint16_t dfUni_[kAtlasMaxQueryUnigrams]{};
  uint16_t dfBi_[kAtlasMaxQueryBigrams]{};
  uint16_t dfTri_[kAtlasMaxQueryTrigrams]{};
  uint8_t nUni_ = 0;
  uint8_t nBi_ = 0;
  uint8_t nTri_ = 0;

  uint32_t totalChunks_ = 0;
  uint32_t docsScanned_ = 0;
  AtlasPassage top_[kAtlasTopK]{};
  char streamWindow_[kAtlasWindowBytes]{};
};

static_assert(sizeof(PocketAiAtlas) < kAtlasMaxRamBudget, "PocketAiAtlas must stay strictly under 4 KB RAM");

}  // namespace pocketai
