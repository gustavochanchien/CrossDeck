#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

// Bounded, streaming plain-text extractor for EPUB footnote targets.
// Scans XHTML/HTML chunks sequentially with fixed-size internal buffers (no
// full-chapter allocation, no std::regex), locates the target anchor (`id` or
// `name`) or document `<body>` when anchor is empty, decodes HTML entities,
// normalizes whitespace, and caps output at a UTF-8 codepoint boundary.
class FootnotePreviewExtractor {
 public:
  static constexpr size_t DEFAULT_MAX_BYTES = 384;
  static constexpr size_t MAX_SCAN_BYTES = 512 * 1024;

  explicit FootnotePreviewExtractor(std::string targetAnchor, size_t maxBytes = DEFAULT_MAX_BYTES);

  // Feed a chunk of raw XHTML/HTML bytes. Returns true while more input is
  // needed, or false as soon as extraction completes, hits the output cap, or
  // reaches MAX_SCAN_BYTES (allowing early stop on compressed streams).
  bool feed(const uint8_t* data, size_t len);
  bool feed(const char* data, size_t len) { return feed(reinterpret_cast<const uint8_t*>(data), len); }

  // Finalize any pending entity/UTF-8 bytes and strip trailing whitespace or
  // backlink arrows. Safe to call more than once.
  void finish();

  bool found() const { return matched; }
  bool isDone() const { return done; }
  bool isTruncated() const { return truncated; }
  const std::string& text() const { return preview; }

 private:
  enum class ParseState : uint8_t {
    TEXT,
    TAG_OPEN,
    TAG_NAME,
    TAG_SPACE,
    ATTR_NAME,
    ATTR_AFTER_NAME,
    ATTR_BEFORE_VAL,
    ATTR_VAL_QUOTED,
    ATTR_VAL_UNQUOTED,
    COMMENT_START_1,
    COMMENT_START_2,
    COMMENT_BODY,
    DECL_OR_PI,
  };

  enum class CaptureMode : uint8_t {
    SEARCHING,
    CAPTURE_ELEMENT,
    CAPTURE_UNTIL_BLOCK_END,
  };

  static bool isBlockTag(const char* tag);
  static bool isSkipContentTag(const char* tag);
  static char toLowerAscii(char c);

  void resetTagState();
  void finishAttribute();
  void onTagComplete();
  void processTextByte(uint8_t b);
  void flushEntityAsLiteral();
  void resolveEntity();
  void emitUtf8Bytes(const char* data, size_t len);
  void emitCodepointBytes(const char* data, size_t len);
  void appendCodepoint(uint32_t cp);

  std::string targetAnchor;
  size_t maxBytes = DEFAULT_MAX_BYTES;
  size_t bytesScanned = 0;

  ParseState parseState = ParseState::TEXT;
  CaptureMode captureMode = CaptureMode::SEARCHING;

  bool matched = false;
  bool done = false;
  bool truncated = false;
  bool finished = false;

  // Tag parsing scratch (fixed small buffers; zero per-tag heap allocations).
  bool tagClosing = false;
  bool tagSelfClosing = false;
  bool tagMatchedAnchor = false;
  bool tagHasOtherId = false;
  char tagName[24] = {};
  uint8_t tagNameLen = 0;
  char attrName[24] = {};
  uint8_t attrNameLen = 0;
  char attrVal[128] = {};
  uint8_t attrValLen = 0;
  char attrQuote = 0;
  uint8_t commentDashCount = 0;

  // Capture tracking.
  char captureTag[24] = {};
  int elementDepth = 0;
  int skipDepth = 0;
  bool pendingSpace = false;

  // Entity + UTF-8 streaming accumulators.
  bool inEntity = false;
  char entityBuf[16] = {};
  uint8_t entityLen = 0;
  char utf8Buf[4] = {};
  uint8_t utf8Len = 0;
  uint8_t utf8Expected = 0;

  std::string preview;
};
