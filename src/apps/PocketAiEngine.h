#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

namespace pocketai {

constexpr uint32_t kTt2Magic = 0x32425454u;   // "TTB2"
constexpr uint32_t kTt2Version = 1u;
constexpr uint32_t kTt2Group = 64u;
constexpr uint32_t kTt2Q4BlockBytes = 34u;    // 2B FP16 scale + 32B packed nibbles

constexpr uint32_t kTt2FlagQkNorm = 1u;
constexpr uint32_t kTt2FlagSubLn = 2u;
constexpr uint32_t kTt2FlagLoopAddFirst = 4u;

constexpr uint32_t kTtk1Magic = 0x314B5454u;  // "TTK1"
constexpr uint32_t kTtk1Version = 1u;
constexpr uint32_t kMaxSupportedDim = 512u;
constexpr uint32_t kMaxSupportedDff = 1536u;
constexpr uint32_t kMaxSupportedHeadHalf = 64u;
constexpr uint32_t kMaxSupportedBlocks = 24u;
constexpr uint32_t kMaxSupportedLoopParams = 8u;
constexpr uint32_t kMaxSupportedVocab = 16384u;
constexpr size_t kDefaultC3HeapBudget = 110u * 1024u;

// 80-byte binary header matching TinyTools-2 `.ttb2` v1 format.
struct TT2Header {
  uint32_t magic = 0;
  uint32_t version = 0;
  uint32_t vocab_size = 0;
  uint32_t d_model = 0;
  uint32_t n_heads = 0;
  uint32_t n_kv_heads = 0;
  uint32_t d_ff = 0;
  uint32_t n_prelude = 0;
  uint32_t n_core = 0;
  uint32_t n_coda = 0;
  uint32_t default_k_loops = 0;
  uint32_t max_k_loops = 0;
  uint32_t n_loop_params = 0;
  float rope_theta = 10000.0f;
  float rms_eps = 1e-6f;
  uint32_t num_mtp_heads = 0;
  uint32_t mtp_d_ff = 0;
  uint32_t eos_id = 256;
  uint32_t end_id = 265;
  uint32_t reserved0 = 0;  // flags bitmask
};

struct TTK1Header {
  uint32_t magic = 0;
  uint32_t version = 0;
  uint32_t vocab_size = 0;
  uint32_t num_merges = 0;
  uint32_t merge_base_id = 384;
};

struct Reader {
  size_t (*readAt)(void* ctx, size_t offset, uint8_t* dst, size_t len) = nullptr;
  void* ctx = nullptr;
  size_t fileSize = 0;
};

struct YieldHook {
  // Cooperative yield + cancel probe. Return true to abort inference cleanly.
  bool (*yieldAndCheckCancel)(void* ctx) = nullptr;
  void* ctx = nullptr;
};

struct TokenCallback {
  // Called for each newly generated token. Return false to stop generation.
  bool (*onToken)(void* ctx, uint16_t tokenId, const char* text, size_t textLen, uint32_t stepIdx) = nullptr;
  void* ctx = nullptr;
};

struct EngineConfig {
  uint32_t kLoops = 1;
  uint32_t maxSeq = 96;
  size_t heapBudgetBytes = kDefaultC3HeapBudget;
  size_t streamBufBytes = 8192;
  bool allowPsramCache = true;
  float repetitionPenalty = 1.15f;
};

struct GenStats {
  uint32_t promptTokens = 0;
  uint32_t generatedTokens = 0;
  uint32_t effectiveLayers = 0;
  uint32_t maxSeqCapacity = 0;
  size_t engineHeapBytes = 0;
  size_t psramCacheBytes = 0;
  bool usingPsramCache = false;
  bool cancelled = false;
};

// Compact BPE tokenizer/detokenizer for TinyTools-2 (`V2ByteBPETokenizer`).
// Supports full `TTK1` binary merge table (~15 KB) with automatic 256-byte fallback.
class PocketAiTokenizer final {
 public:
  PocketAiTokenizer();
  ~PocketAiTokenizer() = default;

  void resetToDefault();
  bool loadTtk1(const Reader& reader);

  size_t encode(const char* text, size_t textLen, uint16_t* outIds, size_t maxIds) const;
  size_t decodeToken(uint16_t tokenId, char* outBuf, size_t outCap) const;

  bool hasBpeMerges() const { return numMerges_ > 0; }
  uint32_t numMerges() const { return numMerges_; }
  uint32_t vocabSize() const { return vocabSize_; }
  size_t allocatedBytes() const { return allocatedBytes_; }

 private:
  uint8_t idToByte_[256]{};
  uint8_t byteToId_[256]{};
  std::unique_ptr<uint16_t[]> mergeLeft_;
  std::unique_ptr<uint16_t[]> mergeRight_;
  uint32_t vocabSize_ = 4096;
  uint32_t numMerges_ = 0;
  uint32_t mergeBaseId_ = 384;
  size_t allocatedBytes_ = 0;
};

// Pure-integer RV32IMC streaming TTB2 inference engine (strictly <= 110 KB SRAM on C3).
class PocketAiEngine final {
 public:
  PocketAiEngine() = default;
  ~PocketAiEngine() { close(); }

  PocketAiEngine(const PocketAiEngine&) = delete;
  PocketAiEngine& operator=(const PocketAiEngine&) = delete;

  // Validate header from a reader without allocating runtime buffers.
  static bool parseHeader(const Reader& reader, TT2Header& outHeader, size_t* outExpectedBytes = nullptr);
  static size_t expectedModelBytes(const TT2Header& h);

  // Open model (and optional TTK1 tokenizer) within cfg.heapBudgetBytes.
  bool open(const Reader& modelReader, const EngineConfig& cfg, const Reader* tokenizerReader = nullptr);
  void close();

  // Switch elastic loop depth (e.g. K=1 or K=2) and resize INT8 KV cache inside heap budget.
  bool reconfigureKLoops(uint32_t kLoops);

  // Run one forward step at sequence position `pos`.
  // If `computeLogits` is true:
  //   - `outBestToken` receives the winning token (with repetition penalty over `recentTokens`).
  //   - `outFullLogits` (optional, caller-owned array of length `vocab_size`) receives all logits.
  bool forwardToken(uint32_t tokenId, uint32_t pos, bool computeLogits, uint32_t* outBestToken = nullptr,
                    float* outFullLogits = nullptr, const uint16_t* recentTokens = nullptr, size_t recentCount = 0,
                    const YieldHook* yieldHook = nullptr);

  bool generate(const uint16_t* promptIds, uint32_t promptLen, uint32_t maxNewTokens, const TokenCallback& onToken,
                const YieldHook& yieldHook, GenStats& stats);

  bool generateText(const char* prompt, size_t promptLen, uint32_t maxNewTokens, const TokenCallback& onToken,
                    const YieldHook& yieldHook, GenStats& stats);

  bool isOpen() const { return isOpen_; }
  const TT2Header& header() const { return h_; }
  const PocketAiTokenizer& tokenizer() const { return tokenizer_; }
  size_t allocatedHeapBytes() const { return engineHeapBytes_ + tokenizer_.allocatedBytes(); }
  size_t psramCacheBytes() const { return psramCacheBytes_; }
  bool usingPsramCache() const { return psramModel_ != nullptr; }
  uint32_t maxSeq() const { return maxSeq_; }
  uint32_t activeKLoops() const { return activeKLoops_; }
  uint32_t effectiveLayers() const { return effectiveLayers_; }
  const char* lastError() const { return lastError_; }

  static float fp16ToFp32(uint16_t h);
  static uint16_t fp32ToFp16(float f);

 private:
  struct BlockOffsets {
    size_t ln1W = 0;
    size_t qProj = 0;
    size_t kProj = 0;
    size_t vProj = 0;
    size_t qNormW = 0;
    size_t kNormW = 0;
    size_t attnSubLnW = 0;
    size_t oProj = 0;
    size_t ln2W = 0;
    size_t gateProj = 0;
    size_t upProj = 0;
    size_t mlpSubLnW = 0;
    size_t downProj = 0;
  };

  struct LoopOffsets {
    size_t normW = 0;
    size_t emb = 0;
    size_t alpha = 0;
  };

  bool readExact(size_t offset, uint8_t* dst, size_t len) const;
  bool readFloats(size_t offset, float* dst, uint32_t count) const;
  bool dequantRowQ4(size_t matrixOffset, uint32_t row, uint32_t cols, float* out) const;
  void quantizeXToQ8(const float* x, uint32_t inDim);
  bool matvecQ4Streamed(float* y, size_t matrixOffset, const float* x, uint32_t outDim, uint32_t inDim,
                        bool xAlreadyQ8, const YieldHook* yieldHook);
  bool lmHeadArgmaxStreamed(size_t matrixOffset, const float* x, uint32_t vocabSize, uint32_t inDim,
                            uint32_t& outBestToken, float* outFullLogits, const uint16_t* recentTokens,
                            size_t recentCount, const YieldHook* yieldHook);
  bool forwardBlock(const BlockOffsets& blk, float* state, uint32_t pos, uint32_t kvIdx,
                    const YieldHook* yieldHook);
  bool allocateKvCache(uint32_t kLoops);
  void freePsramCache();

  bool isOpen_ = false;
  Reader reader_{};
  EngineConfig cfg_{};
  TT2Header h_{};
  PocketAiTokenizer tokenizer_;

  uint32_t headDim_ = 0;
  uint32_t dKv_ = 0;
  uint32_t nRep_ = 1;
  uint32_t kvGroupSize_ = 64;
  uint32_t kvNumGroups_ = 1;
  uint32_t activeKLoops_ = 1;
  uint32_t effectiveLayers_ = 0;
  uint32_t maxSeq_ = 0;
  uint32_t maxScratchDim_ = 0;
  size_t streamBufBytes_ = 0;
  size_t scratchHeapBytes_ = 0;
  size_t kvHeapBytes_ = 0;
  size_t engineHeapBytes_ = 0;
  size_t psramCacheBytes_ = 0;
  const char* lastError_ = "";

  // File offsets
  size_t wteOffset_ = 0;
  size_t lnFOffset_ = 0;
  BlockOffsets preludeOff_[4]{};
  BlockOffsets coreOff_[8]{};
  BlockOffsets codaOff_[4]{};
  LoopOffsets loopOff_[kMaxSupportedLoopParams]{};

  // Optional PSRAM whole-model cache (ESP32-S3 boards only; nullptr on C3).
  uint8_t* psramModel_ = nullptr;

  // Compact reusable scratch buffers (internal SRAM, allocated once in open()).
  std::unique_ptr<uint8_t[]> streamBuf_;
  std::unique_ptr<float[]> x_;
  std::unique_ptr<float[]> xb_;
  std::unique_ptr<float[]> hIn_;
  std::unique_ptr<float[]> hBlk_;
  std::unique_ptr<float[]> q_;
  std::unique_ptr<float[]> k_;
  std::unique_ptr<float[]> v_;
  std::unique_ptr<float[]> attOut_;
  std::unique_ptr<float[]> mlpGate_;
  std::unique_ptr<float[]> mlpUp_;
  std::unique_ptr<float[]> normBuf_;
  std::unique_ptr<int8_t[]> q8Buf_;
  std::unique_ptr<float[]> q8Scales_;
  std::unique_ptr<float[]> attScores_;
  float invFreq_[kMaxSupportedHeadHalf]{};
  float ropeCos_[kMaxSupportedHeadHalf]{};
  float ropeSin_[kMaxSupportedHeadHalf]{};
  int8_t qHeadQ8_[kMaxSupportedHeadHalf * 2u]{};
  uint16_t promptIdsBuf_[128]{};

  // Compact INT8 + FP16-scale KV cache sized strictly within heap budget.
  std::unique_ptr<int8_t[]> kCacheQ8_;
  std::unique_ptr<int8_t[]> vCacheQ8_;
  std::unique_ptr<uint16_t[]> kCacheScaleF16_;
  std::unique_ptr<uint16_t[]> vCacheScaleF16_;
};

}  // namespace pocketai
