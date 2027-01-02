#include "LitePdf.h"

#include <HalStorage.h>
#include <InflateStream.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cctype>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string_view>

namespace litepdf {

namespace {

constexpr const char* kLogTag = "PDF";

// Working-memory caps tailored for ESP32-C3 (380 KB SRAM, no PSRAM, < 48 KB peak heap).
// InflateStream streaming mode takes ~40 KB (8 KB state + 32 KB ring); combined with
// kReadChunkBytes (4 KB) + kInflateOutChunkBytes (2 KB) + kWriteBufBytes (1 KB) peak
// working heap stays under 48 KB.
constexpr size_t kReadChunkBytes = 4096;
constexpr size_t kInflateOutChunkBytes = 2048;
constexpr size_t kOneShotFallbackBytes = 16384;
constexpr size_t kWriteBufBytes = 1024;
constexpr size_t kMaxHeaderSearchBytes = 1024;
constexpr size_t kMaxDictBytes = 2048;
constexpr size_t kMaxStringBytes = 4096;
constexpr size_t kMaxArrayTextBytes = 4096;
constexpr size_t kMaxTitleBytes = 128;
constexpr uint32_t kMaxTextStreamBytes = 256u * 1024u;
constexpr size_t kInspectStreamBudgetBytes = 32u * 1024u;
constexpr size_t kInspectEnoughTextChars = 64u;
constexpr uint32_t kMaxImageStreamBytes = 16u * 1024u * 1024u;
constexpr size_t kMaxImagePages = 512;
constexpr uint64_t kMaxEndstreamScanBytes = 4u * 1024u * 1024u;

constexpr const char* kEncryptedMsg = "Encrypted PDF — convert via Web Studio PDF->XTC";
constexpr const char* kUnsupportedMsg = "Complex/scanned PDF — use Web Studio PDF->XTC over USB-C";

// Windows-1252 / PDF WinAnsi mapping for 0x80..0x9F (lives in flash).
static constexpr uint16_t kWin1252Table[32] = {
    0x20AC, 0xFFFD, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
    0x2039, 0x0152, 0xFFFD, 0x017D, 0xFFFD, 0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
    0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0xFFFD, 0x017E, 0x0178,
};

bool isPdfSpace(const char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\0'; }

bool isPdfDelimiter(const char c) {
  return isPdfSpace(c) || c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' || c == '{' ||
         c == '}' || c == '/' || c == '%';
}

bool isHexChar(const char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

uint8_t hexNibble(const char c) {
  if (c >= '0' && c <= '9') return static_cast<uint8_t>(c - '0');
  if (c >= 'a' && c <= 'f') return static_cast<uint8_t>(10 + (c - 'a'));
  return static_cast<uint8_t>(10 + (c - 'A'));
}

void appendUtf8Codepoint(std::string& out, uint32_t cp, const size_t maxBytes) {
  if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu) || cp == 0xFFFEu || cp == 0xFFFFu) {
    cp = 0xFFFDu;
  }
  char tmp[4];
  size_t len = 0;
  if (cp < 0x80u) {
    tmp[0] = static_cast<char>(cp);
    len = 1;
  } else if (cp < 0x800u) {
    tmp[0] = static_cast<char>(0xC0u | (cp >> 6));
    tmp[1] = static_cast<char>(0x80u | (cp & 0x3Fu));
    len = 2;
  } else if (cp < 0x10000u) {
    tmp[0] = static_cast<char>(0xE0u | (cp >> 12));
    tmp[1] = static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu));
    tmp[2] = static_cast<char>(0x80u | (cp & 0x3Fu));
    len = 3;
  } else {
    tmp[0] = static_cast<char>(0xF0u | (cp >> 18));
    tmp[1] = static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu));
    tmp[2] = static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu));
    tmp[3] = static_cast<char>(0x80u | (cp & 0x3Fu));
    len = 4;
  }
  if (out.size() + len <= maxBytes) {
    out.append(tmp, len);
  }
}

bool isValidUtf8WithNonAscii(const std::string_view raw) {
  bool sawHigh = false;
  for (size_t i = 0; i < raw.size();) {
    const uint8_t b = static_cast<uint8_t>(raw[i]);
    if (b < 0x80u) {
      ++i;
      continue;
    }
    sawHigh = true;
    size_t need = 0;
    uint32_t cp = 0;
    if (b >= 0xC2u && b <= 0xDFu) {
      need = 2;
      cp = b & 0x1Fu;
    } else if (b >= 0xE0u && b <= 0xEFu) {
      need = 3;
      cp = b & 0x0Fu;
    } else if (b >= 0xF0u && b <= 0xF4u) {
      need = 4;
      cp = b & 0x07u;
    } else {
      return false;
    }
    if (i + need > raw.size()) return false;
    for (size_t k = 1; k < need; ++k) {
      const uint8_t c = static_cast<uint8_t>(raw[i + k]);
      if ((c & 0xC0u) != 0x80u) return false;
      cp = (cp << 6) | (c & 0x3Fu);
    }
    const uint32_t minCp = (need == 2) ? 0x80u : (need == 3) ? 0x800u : 0x10000u;
    if (cp < minCp || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
      return false;
    }
    i += need;
  }
  return sawHigh;
}

void decodeUtf16BeToUtf8(const std::string_view raw, const size_t startByte, std::string& out, const size_t maxBytes) {
  uint16_t highSurrogate = 0;
  for (size_t i = startByte; i + 1 < raw.size() && out.size() < maxBytes; i += 2) {
    const uint16_t unit = static_cast<uint16_t>((static_cast<uint16_t>(static_cast<uint8_t>(raw[i])) << 8) |
                                                static_cast<uint16_t>(static_cast<uint8_t>(raw[i + 1])));
    if (highSurrogate != 0) {
      if (unit >= 0xDC00u && unit <= 0xDFFFu) {
        const uint32_t cp =
            0x10000u + ((static_cast<uint32_t>(highSurrogate - 0xD800u) << 10) | static_cast<uint32_t>(unit - 0xDC00u));
        highSurrogate = 0;
        appendUtf8Codepoint(out, cp, maxBytes);
        continue;
      }
      highSurrogate = 0;
    }
    if (unit >= 0xD800u && unit <= 0xDBFFu) {
      highSurrogate = unit;
    } else if (unit == 0x0000u) {
      continue;
    } else if (unit < 0x20u && unit != '\t' && unit != '\n' && unit != '\r') {
      continue;
    } else {
      appendUtf8Codepoint(out, unit, maxBytes);
    }
  }
}

void decodePdfStringToUtf8(const std::string_view raw, const bool isHex, std::string& out, const size_t maxBytes) {
  out.clear();
  if (raw.empty()) return;

  // 1. UTF-16BE with BOM (FE FF).
  if (raw.size() >= 2 && static_cast<uint8_t>(raw[0]) == 0xFEu && static_cast<uint8_t>(raw[1]) == 0xFFu) {
    decodeUtf16BeToUtf8(raw, 2, out, maxBytes);
    return;
  }

  // 2. Hex strings encoded as 2-byte UTF-16BE without BOM (e.g. <00480065006C006C006F>).
  if (isHex && raw.size() >= 2 && (raw.size() % 2 == 0)) {
    const size_t pairCount = raw.size() / 2;
    size_t zeroHiPairs = 0;
    bool hasNullPair = false;
    for (size_t i = 0; i < raw.size(); i += 2) {
      const uint8_t hi = static_cast<uint8_t>(raw[i]);
      const uint8_t lo = static_cast<uint8_t>(raw[i + 1]);
      if (hi == 0x00u && lo == 0x00u) {
        hasNullPair = true;
        break;
      }
      if (hi == 0x00u && lo >= 0x09u) {
        ++zeroHiPairs;
      }
    }
    if (!hasNullPair && zeroHiPairs > 0 && zeroHiPairs * 2 >= pairCount) {
      decodeUtf16BeToUtf8(raw, 0, out, maxBytes);
      return;
    }
  }

  // 3. Pass through valid multi-byte UTF-8 directly if present.
  if (isValidUtf8WithNonAscii(raw)) {
    for (const char c : raw) {
      const uint8_t b = static_cast<uint8_t>(c);
      if (b < 0x20u && b != '\t' && b != '\n' && b != '\r') continue;
      if (out.size() < maxBytes) out.push_back(c);
    }
    return;
  }

  // 4. Single-byte WinAnsi / Latin-1 -> UTF-8.
  for (const char c : raw) {
    const uint8_t b = static_cast<uint8_t>(c);
    if (b < 0x20u && b != '\t' && b != '\n' && b != '\r') continue;
    if (b < 0x80u) {
      if (out.size() < maxBytes) out.push_back(c);
    } else if (b < 0xA0u) {
      appendUtf8Codepoint(out, kWin1252Table[b - 0x80u], maxBytes);
    } else {
      appendUtf8Codepoint(out, b, maxBytes);
    }
  }
}

// Finds `key` (e.g. "/Length") in a captured PDF dictionary, skipping literal strings,
// hex strings, and comments. Returns the index immediately after `key`, or npos.
size_t findDictKey(const std::string_view dict, const std::string_view key, const bool topLevelOnly) {
  int depth = 0;
  int parenDepth = 0;
  bool escaped = false;
  bool inHex = false;
  bool inComment = false;

  for (size_t i = 0; i < dict.size(); ++i) {
    const char c = dict[i];
    if (inComment) {
      if (c == '\n' || c == '\r') inComment = false;
      continue;
    }
    if (parenDepth > 0) {
      if (escaped) {
        escaped = false;
      } else if (c == '\\') {
        escaped = true;
      } else if (c == '(') {
        ++parenDepth;
      } else if (c == ')') {
        --parenDepth;
      }
      continue;
    }
    if (inHex) {
      if (c == '>') inHex = false;
      continue;
    }

    if (c == '%') {
      inComment = true;
      continue;
    }
    if (c == '(') {
      parenDepth = 1;
      escaped = false;
      continue;
    }
    if (c == '<') {
      if (i + 1 < dict.size() && dict[i + 1] == '<') {
        ++depth;
        ++i;
      } else {
        inHex = true;
      }
      continue;
    }
    if (c == '>' && i + 1 < dict.size() && dict[i + 1] == '>') {
      if (depth > 0) --depth;
      ++i;
      continue;
    }

    if ((!topLevelOnly || depth == 1) && c == '/' && i + key.size() <= dict.size() &&
        dict.compare(i, key.size(), key) == 0) {
      const size_t after = i + key.size();
      if (after == dict.size() || isPdfDelimiter(dict[after])) {
        return after;
      }
    }
  }
  return std::string_view::npos;
}

size_t skipDictWhitespace(const std::string_view dict, size_t pos) {
  while (pos < dict.size()) {
    if (isPdfSpace(dict[pos])) {
      ++pos;
    } else if (dict[pos] == '%') {
      while (pos < dict.size() && dict[pos] != '\n' && dict[pos] != '\r') ++pos;
    } else {
      break;
    }
  }
  return pos;
}

bool parseDirectUint64(const std::string_view dict, const std::string_view key, uint64_t& outVal,
                       const bool topLevelOnly = true) {
  const size_t keyEnd = findDictKey(dict, key, topLevelOnly);
  if (keyEnd == std::string_view::npos) return false;

  size_t p = skipDictWhitespace(dict, keyEnd);
  if (p >= dict.size() || dict[p] < '0' || dict[p] > '9') return false;

  uint64_t val = 0;
  while (p < dict.size() && dict[p] >= '0' && dict[p] <= '9') {
    const uint64_t digit = static_cast<uint64_t>(dict[p] - '0');
    if (val > (std::numeric_limits<uint64_t>::max() - digit) / 10u) {
      return false;
    }
    val = val * 10u + digit;
    ++p;
  }
  if (p < dict.size() && !isPdfDelimiter(dict[p])) return false;

  // Reject indirect object references like "/Length 15 0 R".
  size_t look = skipDictWhitespace(dict, p);
  if (look < dict.size() && dict[look] >= '0' && dict[look] <= '9') {
    while (look < dict.size() && dict[look] >= '0' && dict[look] <= '9') ++look;
    if (look < dict.size() && isPdfSpace(dict[look])) {
      look = skipDictWhitespace(dict, look);
      if (look < dict.size() && dict[look] == 'R' && (look + 1 == dict.size() || isPdfDelimiter(dict[look + 1]))) {
        return false;
      }
    }
  }

  outVal = val;
  return true;
}

std::string_view parseDictNameValue(const std::string_view dict, const std::string_view key) {
  const size_t keyEnd = findDictKey(dict, key, true);
  if (keyEnd == std::string_view::npos) return {};
  const size_t p = skipDictWhitespace(dict, keyEnd);
  if (p >= dict.size() || dict[p] != '/') return {};
  size_t end = p + 1;
  while (end < dict.size() && !isPdfDelimiter(dict[end])) ++end;
  return dict.substr(p, end - p);
}

enum class StreamFilter : uint8_t {
  None = 0,
  Flate,
  Dct,
  Other,
};

StreamFilter classifyFilterName(const std::string_view name) {
  if (name == "/FlateDecode" || name == "/Fl") return StreamFilter::Flate;
  if (name == "/DCTDecode" || name == "/DCT") return StreamFilter::Dct;
  return StreamFilter::Other;
}

StreamFilter parseStreamFilter(const std::string_view dict) {
  const size_t keyEnd = findDictKey(dict, "/Filter", true);
  if (keyEnd == std::string_view::npos) return StreamFilter::None;

  size_t p = skipDictWhitespace(dict, keyEnd);
  if (p >= dict.size()) return StreamFilter::Other;

  if (dict[p] == '/') {
    size_t end = p + 1;
    while (end < dict.size() && !isPdfDelimiter(dict[end])) ++end;
    return classifyFilterName(dict.substr(p, end - p));
  }

  if (dict[p] == '[') {
    ++p;
    int filterCount = 0;
    StreamFilter single = StreamFilter::None;
    while (p < dict.size()) {
      p = skipDictWhitespace(dict, p);
      if (p >= dict.size() || dict[p] == ']') break;
      if (dict[p] != '/') return StreamFilter::Other;
      size_t end = p + 1;
      while (end < dict.size() && !isPdfDelimiter(dict[end])) ++end;
      ++filterCount;
      single = classifyFilterName(dict.substr(p, end - p));
      p = end;
    }
    if (filterCount == 0) return StreamFilter::None;
    return (filterCount == 1) ? single : StreamFilter::Other;
  }

  return StreamFilter::Other;
}

bool isNonTextStreamDict(const std::string_view dict) {
  const std::string_view type = parseDictNameValue(dict, "/Type");
  if (type == "/XRef" || type == "/ObjStm" || type == "/Metadata" || type == "/Sig" || type == "/EmbeddedFile") {
    return true;
  }
  const std::string_view subtype = parseDictNameValue(dict, "/Subtype");
  if (subtype == "/Image" || subtype == "/Type1C" || subtype == "/CIDFontType0C" || subtype == "/OpenType" ||
      subtype == "/XML") {
    return true;
  }
  // Embedded Type1 / TrueType font streams have /Length1 or /Length2.
  if (findDictKey(dict, "/Length1", true) != std::string_view::npos ||
      findDictKey(dict, "/Length2", true) != std::string_view::npos) {
    return true;
  }
  uint64_t predictor = 1;
  if (parseDirectUint64(dict, "/Predictor", predictor, /*topLevelOnly=*/false) && predictor > 1) {
    return true;
  }
  return false;
}

void tryExtractDictTitle(const std::string_view dict, std::string& outTitle) {
  if (!outTitle.empty()) return;
  // Avoid grabbing outline/bookmark item titles instead of document Info /Title.
  if (findDictKey(dict, "/Parent", true) != std::string_view::npos ||
      findDictKey(dict, "/Dest", true) != std::string_view::npos ||
      findDictKey(dict, "/Next", true) != std::string_view::npos ||
      findDictKey(dict, "/Prev", true) != std::string_view::npos) {
    return;
  }

  const size_t keyEnd = findDictKey(dict, "/Title", true);
  if (keyEnd == std::string_view::npos) return;
  size_t p = skipDictWhitespace(dict, keyEnd);
  if (p >= dict.size()) return;

  std::string raw;
  bool isHex = false;
  if (dict[p] == '(') {
    ++p;
    int depth = 1;
    while (p < dict.size() && depth > 0 && raw.size() < kMaxTitleBytes * 2) {
      const char c = dict[p++];
      if (c == '\\' && p < dict.size()) {
        const char e = dict[p++];
        if (e == 'n') {
          raw.push_back(' ');
        } else if (e == 'r') {
          raw.push_back(' ');
        } else if (e == 't') {
          raw.push_back(' ');
        } else if (e >= '0' && e <= '7') {
          uint16_t oct = static_cast<uint16_t>(e - '0');
          for (int k = 0; k < 2 && p < dict.size() && dict[p] >= '0' && dict[p] <= '7'; ++k) {
            oct = static_cast<uint16_t>((oct << 3) | static_cast<uint16_t>(dict[p++] - '0'));
          }
          raw.push_back(static_cast<char>(oct & 0xFFu));
        } else {
          raw.push_back(e);
        }
      } else if (c == '(') {
        ++depth;
        raw.push_back(c);
      } else if (c == ')') {
        --depth;
        if (depth > 0) raw.push_back(c);
      } else {
        raw.push_back(c);
      }
    }
  } else if (dict[p] == '<' && (p + 1 == dict.size() || dict[p + 1] != '<')) {
    isHex = true;
    ++p;
    bool haveHi = false;
    uint8_t hi = 0;
    while (p < dict.size() && dict[p] != '>' && raw.size() < kMaxTitleBytes * 2) {
      const char c = dict[p++];
      if (isHexChar(c)) {
        if (!haveHi) {
          hi = hexNibble(c);
          haveHi = true;
        } else {
          raw.push_back(static_cast<char>((hi << 4) | hexNibble(c)));
          haveHi = false;
        }
      }
    }
    if (haveHi && raw.size() < kMaxTitleBytes * 2) {
      raw.push_back(static_cast<char>(hi << 4));
    }
  } else {
    return;
  }

  std::string decoded;
  decodePdfStringToUtf8(raw, isHex, decoded, kMaxTitleBytes);
  while (!decoded.empty() && isPdfSpace(decoded.back())) decoded.pop_back();
  size_t lead = 0;
  while (lead < decoded.size() && isPdfSpace(decoded[lead])) ++lead;
  if (lead < decoded.size()) {
    outTitle.assign(decoded.data() + lead, decoded.size() - lead);
  }
}

bool ensureParentDirectoryExists(const std::string& filePath) {
  const size_t lastSlash = filePath.find_last_of('/');
  if (lastSlash == std::string::npos || lastSlash == 0) {
    return true;
  }
  const std::string dir = filePath.substr(0, lastSlash);
  if (Storage.exists(dir.c_str())) {
    return true;
  }
  // Create each prefix component so nested cache paths like /.crosspoint/pdf_cache work
  // regardless of whether ensureDirectoryExists creates intermediate parents.
  size_t pos = 1;
  while (pos <= dir.size()) {
    const size_t next = dir.find('/', pos);
    const std::string sub = (next == std::string::npos) ? dir : dir.substr(0, next);
    if (!sub.empty() && !Storage.exists(sub.c_str()) && !Storage.ensureDirectoryExists(sub.c_str())) {
      LOG_ERR(kLogTag, "Failed to create directory: %s", sub.c_str());
      return false;
    }
    if (next == std::string::npos) break;
    pos = next + 1;
  }
  return true;
}

// Buffered sequential + seekable reader backed by a single 4 KB heap buffer.
class BufferedPdfReader {
 public:
  BufferedPdfReader(HalFile& file, const uint64_t fileSize, uint8_t* buf, const size_t bufSize)
      : file_(file), fileSize_(fileSize), buf_(buf), bufSize_(bufSize) {}

  uint64_t pos() const { return bufOffset_ + bufPos_; }
  uint64_t size() const { return fileSize_; }

  void invalidateBuffer() {
    bufOffset_ = 0;
    bufLen_ = 0;
    bufPos_ = 0;
  }

  bool seekTo(const uint64_t offset) {
    if (offset > fileSize_) return false;
    if (bufLen_ > 0 && offset >= bufOffset_ && offset <= bufOffset_ + bufLen_) {
      bufPos_ = static_cast<size_t>(offset - bufOffset_);
      return true;
    }
    if (!file_.seek64(offset)) return false;
    bufOffset_ = offset;
    bufLen_ = 0;
    bufPos_ = 0;
    return true;
  }

  int peekByte() {
    if (bufPos_ == bufLen_ && !refill()) return -1;
    return static_cast<int>(buf_[bufPos_]);
  }

  int nextByte() {
    if (bufPos_ == bufLen_ && !refill()) return -1;
    return static_cast<int>(buf_[bufPos_++]);
  }

 private:
  bool refill() {
    const uint64_t nextOff = bufOffset_ + bufLen_;
    if (nextOff >= fileSize_) {
      bufOffset_ = nextOff;
      bufLen_ = 0;
      bufPos_ = 0;
      return false;
    }
    bufOffset_ = nextOff;
    bufPos_ = 0;
    const int n = file_.read(buf_, bufSize_);
    if (n <= 0) {
      bufLen_ = 0;
      return false;
    }
    bufLen_ = static_cast<size_t>(n);
    return true;
  }

  HalFile& file_;
  uint64_t fileSize_ = 0;
  uint8_t* buf_ = nullptr;
  size_t bufSize_ = 0;
  uint64_t bufOffset_ = 0;
  size_t bufLen_ = 0;
  size_t bufPos_ = 0;
};

bool hasPdfHeader(HalFile& file, const uint64_t fileSize, uint8_t* buf) {
  if (fileSize < 8) return false;
  if (!file.seek64(0)) return false;
  const size_t want = static_cast<size_t>(std::min<uint64_t>(fileSize, kMaxHeaderSearchBytes));
  const int n = file.read(buf, want);
  if (n < 5) return false;
  const std::string_view head(reinterpret_cast<const char*>(buf), static_cast<size_t>(n));
  return head.find("%PDF-") != std::string_view::npos;
}

// Resolves streamLength and nextScanPos (right after "endstream"). Returns false on
// truncated streams where "endstream" is missing before EOF.
bool resolveStreamBounds(HalFile& file, const uint64_t fileSize, const uint64_t streamOffset,
                         const std::string_view dict, uint8_t* workBuf, const size_t workBufSize,
                         uint64_t& outStreamLen, uint64_t& outNextPos) {
  constexpr const char kEndstream[] = "endstream";
  constexpr size_t kEndstreamLen = sizeof(kEndstream) - 1;

  // Fast path: direct /Length verified against "endstream" right after streamOffset + directLen.
  uint64_t directLen = 0;
  if (parseDirectUint64(dict, "/Length", directLen, true) && streamOffset <= fileSize &&
      directLen <= fileSize - streamOffset) {
    const uint64_t probePos = streamOffset + directLen;
    if (file.seek64(probePos)) {
      char probe[32];
      const size_t want = static_cast<size_t>(std::min<uint64_t>(sizeof(probe), fileSize - probePos));
      const int n = (want > 0) ? file.read(probe, want) : 0;
      if (n >= static_cast<int>(kEndstreamLen)) {
        const std::string_view sv(probe, static_cast<size_t>(n));
        const size_t found = sv.find(kEndstream);
        if (found != std::string_view::npos) {
          bool onlyWs = true;
          for (size_t i = 0; i < found; ++i) {
            if (!isPdfSpace(sv[i])) {
              onlyWs = false;
              break;
            }
          }
          if (onlyWs) {
            outStreamLen = directLen;
            outNextPos = probePos + found + kEndstreamLen;
            return true;
          }
        }
      }
    }
  }

  // Fallback path: indirect /Length or slightly off /Length -> bounded streaming scan for "endstream".
  if (!file.seek64(streamOffset)) {
    outNextPos = fileSize;
    return false;
  }

  constexpr size_t kOverlap = 16;
  const uint64_t maxEnd = std::min<uint64_t>(fileSize, streamOffset + kMaxEndstreamScanBytes);
  uint64_t curFilePos = streamOffset;
  size_t carry = 0;

  while (curFilePos < maxEnd) {
    const size_t space = workBufSize - carry;
    const size_t want = static_cast<size_t>(std::min<uint64_t>(space, maxEnd - curFilePos));
    const int n = file.read(workBuf + carry, want);
    if (n <= 0) break;

    const size_t total = carry + static_cast<size_t>(n);
    const std::string_view window(reinterpret_cast<const char*>(workBuf), total);
    const size_t found = window.find(kEndstream);
    if (found != std::string_view::npos) {
      const uint64_t windowStartOff = curFilePos - carry;
      const uint64_t endstreamOff = windowStartOff + found;
      uint64_t dataEnd = endstreamOff;
      // Strip one optional EOL (\r\n, \n, or \r) immediately preceding "endstream".
      if (found >= 2 && workBuf[found - 2] == '\r' && workBuf[found - 1] == '\n') {
        dataEnd -= 2;
      } else if (found >= 1 && (workBuf[found - 1] == '\n' || workBuf[found - 1] == '\r')) {
        dataEnd -= 1;
      }
      outStreamLen = (dataEnd >= streamOffset) ? (dataEnd - streamOffset) : 0;
      outNextPos = endstreamOff + kEndstreamLen;
      return true;
    }

    curFilePos += static_cast<uint64_t>(n);
    carry = std::min(total, kOverlap);
    std::memmove(workBuf, workBuf + total - carry, carry);
  }

  outNextPos = fileSize;
  return false;
}

// Streaming state-machine parser for PDF content streams (BT..ET text operators).
class PdfContentParser {
 public:
  explicit PdfContentParser(HalFile* outFile = nullptr, uint8_t* writeBuf = nullptr, const size_t writeBufSize = 0)
      : outFile_(outFile), writeBuf_(writeBuf), writeBufSize_(writeBufSize) {}

  void beginStream() {
    state_ = State::Normal;
    inTextObject_ = false;
    inArray_ = false;
    tokLen_ = 0;
    numCount_ = 0;
    hasLastStr_ = false;
    hasLastTmY_ = false;
    textRenderMode_ = 0;
    fontSize_ = 12.0;
    parenDepth_ = 0;
    skipNextLf_ = false;
    octalVal_ = 0;
    octalCount_ = 0;
    hexHaveHigh_ = false;
    hexHigh_ = 0;
    arrayPendingSpace_ = false;
    arrayHasText_ = false;
    curStr_.clear();
    lastStr_.clear();
    arrayText_.clear();
    streamEmittedText_ = false;
  }

  void endStream() {
    if (state_ == State::Normal) {
      flushToken();
    }
    if (streamEmittedText_) {
      pendingStreamBreak_ = true;
    }
  }

  void feed(const uint8_t* data, const size_t len) {
    for (size_t i = 0; i < len && !writeError_; ++i) {
      processByte(static_cast<char>(data[i]));
    }
  }

  bool flushOutput() {
    if (!outFile_ || !writeBuf_ || writePos_ == 0) return !writeError_;
    const size_t written = outFile_->write(writeBuf_, writePos_);
    if (written != writePos_) {
      writeError_ = true;
    }
    writePos_ = 0;
    return !writeError_;
  }

  bool hasWriteError() const { return writeError_; }
  bool sawTextOperator() const { return hadTextOp_; }
  size_t visibleChars() const { return visibleChars_; }
  size_t visibleNonHiddenChars() const { return visibleNonHiddenChars_; }

 private:
  enum class State : uint8_t {
    Normal,
    Comment,
    Name,
    LiteralString,
    LiteralEscape,
    LiteralOctal,
    SawLessThan,
    HexString,
  };

  double paragraphThreshold() const { return std::max(18.0, fontSize_ * 1.6); }

  void writeRawByte(const char c) {
    if (!outFile_ || !writeBuf_ || writeError_) return;
    writeBuf_[writePos_++] = static_cast<uint8_t>(c);
    if (writePos_ == writeBufSize_) {
      flushOutput();
    }
  }

  void emitNewline(const bool paragraph) {
    if (visibleChars_ == 0) return;
    if (paragraph) {
      while (consecutiveNewlines_ < 2) {
        writeRawByte('\n');
        ++consecutiveNewlines_;
      }
    } else if (consecutiveNewlines_ < 2) {
      writeRawByte('\n');
      ++consecutiveNewlines_;
    }
    hasTextOnLine_ = false;
    lastWasSpace_ = true;
  }

  void emitSpace() {
    if (hasTextOnLine_ && !lastWasSpace_) {
      writeRawByte(' ');
      lastWasSpace_ = true;
    }
  }

  void emitUtf8Text(const std::string_view utf8) {
    if (utf8.empty()) return;

    if (pendingStreamBreak_ && visibleChars_ > 0) {
      pendingStreamBreak_ = false;
      emitNewline(true);
    } else {
      pendingStreamBreak_ = false;
    }

    bool prevCr = false;
    for (const char c : utf8) {
      if (c == '\r') {
        emitNewline(false);
        prevCr = true;
        continue;
      }
      if (c == '\n') {
        if (!prevCr) emitNewline(false);
        prevCr = false;
        continue;
      }
      prevCr = false;

      if (c == ' ' || c == '\t') {
        emitSpace();
        continue;
      }
      if (static_cast<uint8_t>(c) < 0x20u) {
        continue;
      }

      writeRawByte(c);
      ++visibleChars_;
      if (textRenderMode_ != 3) {
        ++visibleNonHiddenChars_;
      }
      hasTextOnLine_ = true;
      lastWasSpace_ = false;
      consecutiveNewlines_ = 0;
      streamEmittedText_ = true;
    }
  }

  void onStringCompleted(const std::string& raw, const bool isHex) {
    if (!inTextObject_) return;
    if (inArray_) {
      std::string decoded;
      decodePdfStringToUtf8(raw, isHex, decoded, kMaxArrayTextBytes);
      if (!decoded.empty()) {
        if (arrayPendingSpace_ && arrayHasText_ && !arrayText_.empty() && !isPdfSpace(arrayText_.back()) &&
            !isPdfSpace(decoded.front())) {
          if (arrayText_.size() < kMaxArrayTextBytes) arrayText_.push_back(' ');
        }
        arrayPendingSpace_ = false;
        const size_t room = (arrayText_.size() < kMaxArrayTextBytes) ? (kMaxArrayTextBytes - arrayText_.size()) : 0;
        if (room > 0) {
          arrayText_.append(decoded.data(), std::min(room, decoded.size()));
        }
        arrayHasText_ = true;
      }
    } else {
      lastStr_ = raw;
      lastStrWasHex_ = isHex;
      hasLastStr_ = true;
    }
  }

  void pushNumber(const double val) {
    if (inTextObject_ && inArray_) {
      if (val < -180.0) {
        arrayPendingSpace_ = true;
      }
      return;
    }
    if (numCount_ < 6) {
      numArgs_[numCount_++] = val;
    } else {
      std::memmove(numArgs_, numArgs_ + 1, 5 * sizeof(double));
      numArgs_[5] = val;
    }
  }

  void flushToken() {
    if (tokLen_ == 0) return;
    tokBuf_[tokLen_] = '\0';
    const std::string_view tok(tokBuf_, tokLen_);
    tokLen_ = 0;

    // Fast check whether this token is a numeric operand.
    const char first = tok[0];
    if ((first >= '0' && first <= '9') || first == '-' || first == '+' || first == '.') {
      char* endPtr = nullptr;
      const double val = std::strtod(tokBuf_, &endPtr);
      if (endPtr == tokBuf_ + tok.size() && std::isfinite(val)) {
        pushNumber(val);
        return;
      }
    }

    // PDF operator.
    if (tok == "BT") {
      inTextObject_ = true;
      inArray_ = false;
      hasLastTmY_ = false;
      hasLastStr_ = false;
      arrayText_.clear();
      arrayHasText_ = false;
      arrayPendingSpace_ = false;
    } else if (tok == "ET") {
      if (inTextObject_) {
        inTextObject_ = false;
        inArray_ = false;
        if (hasTextOnLine_) emitNewline(false);
      }
    } else if (tok == "Q") {
      textRenderMode_ = 0;
    } else if (inTextObject_) {
      if (tok == "Tj") {
        if (hasLastStr_) {
          std::string decoded;
          decodePdfStringToUtf8(lastStr_, lastStrWasHex_, decoded, kMaxStringBytes);
          emitUtf8Text(decoded);
          hadTextOp_ = true;
        }
      } else if (tok == "'" || tok == "\"") {
        emitNewline(false);
        if (hasLastStr_) {
          std::string decoded;
          decodePdfStringToUtf8(lastStr_, lastStrWasHex_, decoded, kMaxStringBytes);
          emitUtf8Text(decoded);
          hadTextOp_ = true;
        }
      } else if (tok == "TJ") {
        if (!arrayText_.empty()) {
          emitUtf8Text(arrayText_);
          hadTextOp_ = true;
        }
        arrayText_.clear();
        arrayHasText_ = false;
        arrayPendingSpace_ = false;
      } else if (tok == "Td" || tok == "TD") {
        if (numCount_ >= 2) {
          const double tx = numArgs_[numCount_ - 2];
          const double ty = numArgs_[numCount_ - 1];
          if (std::fabs(ty) > 0.5) {
            emitNewline(std::fabs(ty) > paragraphThreshold());
          } else if (tx > 1.0) {
            emitSpace();
          }
          if (hasLastTmY_) {
            lastTmX_ += tx;
            lastTmY_ += ty;
          }
        }
      } else if (tok == "T*") {
        emitNewline(false);
        hasLastTmY_ = false;
      } else if (tok == "Tm") {
        if (numCount_ >= 6) {
          const double e = numArgs_[numCount_ - 2];
          const double f = numArgs_[numCount_ - 1];
          if (hasLastTmY_) {
            const double dy = std::fabs(f - lastTmY_);
            if (dy > 1.0) {
              emitNewline(dy > paragraphThreshold());
            } else if (std::fabs(e - lastTmX_) > 1.0) {
              emitSpace();
            }
          } else if (hasTextOnLine_) {
            emitNewline(false);
          }
          lastTmX_ = e;
          lastTmY_ = f;
          hasLastTmY_ = true;
        }
      } else if (tok == "Tf") {
        if (numCount_ >= 1) {
          const double sz = std::fabs(numArgs_[numCount_ - 1]);
          if (sz >= 4.0 && sz <= 120.0) fontSize_ = sz;
        }
      } else if (tok == "Tr") {
        if (numCount_ >= 1) {
          textRenderMode_ = static_cast<int>(numArgs_[numCount_ - 1]);
        }
      }
    }

    numCount_ = 0;
    hasLastStr_ = false;
  }

  void processByte(const char c) {
    for (;;) {
      switch (state_) {
        case State::Normal:
          if (c == '%') {
            flushToken();
            state_ = State::Comment;
          } else if (c == '(') {
            flushToken();
            curStr_.clear();
            parenDepth_ = 1;
            skipNextLf_ = false;
            state_ = State::LiteralString;
          } else if (c == '<') {
            flushToken();
            state_ = State::SawLessThan;
          } else if (c == '>') {
            flushToken();
          } else if (c == '[') {
            flushToken();
            if (inTextObject_) {
              inArray_ = true;
              arrayText_.clear();
              arrayHasText_ = false;
              arrayPendingSpace_ = false;
            }
          } else if (c == ']') {
            flushToken();
            inArray_ = false;
          } else if (c == '/') {
            flushToken();
            state_ = State::Name;
          } else if (isPdfSpace(c) || c == ')' || c == '{' || c == '}') {
            flushToken();
          } else {
            if (tokLen_ + 1 < sizeof(tokBuf_)) {
              tokBuf_[tokLen_++] = c;
            }
          }
          return;

        case State::Comment:
          if (c == '\n' || c == '\r') state_ = State::Normal;
          return;

        case State::Name:
          if (isPdfDelimiter(c)) {
            state_ = State::Normal;
            continue;  // re-process delimiter in Normal state
          }
          return;

        case State::SawLessThan:
          if (c == '<') {
            // Dictionary opener '<<' inside content stream (e.g. marked content props).
            state_ = State::Normal;
            return;
          }
          curStr_.clear();
          hexHaveHigh_ = false;
          hexHigh_ = 0;
          state_ = State::HexString;
          continue;  // re-process c as first byte of hex string

        case State::HexString:
          if (c == '>') {
            if (hexHaveHigh_ && curStr_.size() < kMaxStringBytes) {
              curStr_.push_back(static_cast<char>(hexHigh_ << 4));
            }
            onStringCompleted(curStr_, /*isHex=*/true);
            curStr_.clear();
            state_ = State::Normal;
          } else if (isHexChar(c)) {
            if (!hexHaveHigh_) {
              hexHigh_ = hexNibble(c);
              hexHaveHigh_ = true;
            } else {
              if (curStr_.size() < kMaxStringBytes) {
                curStr_.push_back(static_cast<char>((hexHigh_ << 4) | hexNibble(c)));
              }
              hexHaveHigh_ = false;
            }
          }
          return;

        case State::LiteralString:
          if (c == '\\') {
            skipNextLf_ = false;
            state_ = State::LiteralEscape;
          } else if (c == '(') {
            skipNextLf_ = false;
            ++parenDepth_;
            if (curStr_.size() < kMaxStringBytes) curStr_.push_back('(');
          } else if (c == ')') {
            skipNextLf_ = false;
            --parenDepth_;
            if (parenDepth_ <= 0) {
              onStringCompleted(curStr_, /*isHex=*/false);
              curStr_.clear();
              state_ = State::Normal;
            } else if (curStr_.size() < kMaxStringBytes) {
              curStr_.push_back(')');
            }
          } else if (c == '\r') {
            skipNextLf_ = true;
            if (curStr_.size() < kMaxStringBytes) curStr_.push_back('\n');
          } else if (c == '\n') {
            if (skipNextLf_) {
              skipNextLf_ = false;
            } else if (curStr_.size() < kMaxStringBytes) {
              curStr_.push_back('\n');
            }
          } else {
            skipNextLf_ = false;
            if (curStr_.size() < kMaxStringBytes) curStr_.push_back(c);
          }
          return;

        case State::LiteralEscape:
          if (c == 'n') {
            if (curStr_.size() < kMaxStringBytes) curStr_.push_back('\n');
            state_ = State::LiteralString;
          } else if (c == 'r') {
            if (curStr_.size() < kMaxStringBytes) curStr_.push_back('\r');
            state_ = State::LiteralString;
          } else if (c == 't') {
            if (curStr_.size() < kMaxStringBytes) curStr_.push_back('\t');
            state_ = State::LiteralString;
          } else if (c == 'b') {
            if (curStr_.size() < kMaxStringBytes) curStr_.push_back('\b');
            state_ = State::LiteralString;
          } else if (c == 'f') {
            if (curStr_.size() < kMaxStringBytes) curStr_.push_back('\f');
            state_ = State::LiteralString;
          } else if (c == '\r') {
            skipNextLf_ = true;
            state_ = State::LiteralString;
          } else if (c == '\n') {
            state_ = State::LiteralString;
          } else if (c >= '0' && c <= '7') {
            octalVal_ = static_cast<uint16_t>(c - '0');
            octalCount_ = 1;
            state_ = State::LiteralOctal;
          } else {
            if (curStr_.size() < kMaxStringBytes) curStr_.push_back(c);
            state_ = State::LiteralString;
          }
          return;

        case State::LiteralOctal:
          if (c >= '0' && c <= '7' && octalCount_ < 3) {
            octalVal_ = static_cast<uint16_t>((octalVal_ << 3) | static_cast<uint16_t>(c - '0'));
            ++octalCount_;
            if (octalCount_ == 3) {
              if (curStr_.size() < kMaxStringBytes) curStr_.push_back(static_cast<char>(octalVal_ & 0xFFu));
              state_ = State::LiteralString;
            }
            return;
          }
          if (curStr_.size() < kMaxStringBytes) curStr_.push_back(static_cast<char>(octalVal_ & 0xFFu));
          state_ = State::LiteralString;
          continue;  // re-process non-octal byte in LiteralString state
      }
    }
  }

  HalFile* outFile_ = nullptr;
  uint8_t* writeBuf_ = nullptr;
  size_t writeBufSize_ = 0;
  size_t writePos_ = 0;
  bool writeError_ = false;

  State state_ = State::Normal;
  bool inTextObject_ = false;
  bool inArray_ = false;
  char tokBuf_[64] = {};
  size_t tokLen_ = 0;

  double numArgs_[6] = {};
  int numCount_ = 0;
  double lastTmX_ = 0.0;
  double lastTmY_ = 0.0;
  bool hasLastTmY_ = false;
  double fontSize_ = 12.0;
  int textRenderMode_ = 0;

  int parenDepth_ = 0;
  bool skipNextLf_ = false;
  uint16_t octalVal_ = 0;
  int octalCount_ = 0;
  bool hexHaveHigh_ = false;
  uint8_t hexHigh_ = 0;

  std::string curStr_;
  std::string lastStr_;
  bool lastStrWasHex_ = false;
  bool hasLastStr_ = false;

  std::string arrayText_;
  bool arrayPendingSpace_ = false;
  bool arrayHasText_ = false;

  bool hadTextOp_ = false;
  bool streamEmittedText_ = false;
  bool pendingStreamBreak_ = false;
  bool hasTextOnLine_ = false;
  bool lastWasSpace_ = true;
  int consecutiveNewlines_ = 2;
  size_t visibleChars_ = 0;
  size_t visibleNonHiddenChars_ = 0;
};

struct RangeFillCtx {
  HalFile* file = nullptr;
  uint64_t remaining = 0;
  uint8_t* buf = nullptr;
  size_t bufSize = 0;
  bool ioError = false;
};

size_t rangeFillCallback(void* rawCtx, const uint8_t** outData) {
  auto* ctx = static_cast<RangeFillCtx*>(rawCtx);
  if (!ctx || ctx->ioError || ctx->remaining == 0) {
    *outData = nullptr;
    return 0;
  }
  const size_t want = static_cast<size_t>(std::min<uint64_t>(ctx->bufSize, ctx->remaining));
  const int n = ctx->file->read(ctx->buf, want);
  if (n <= 0) {
    if (n < 0) ctx->ioError = true;
    ctx->remaining = 0;
    *outData = nullptr;
    return 0;
  }
  ctx->remaining -= static_cast<uint64_t>(n);
  *outData = ctx->buf;
  return static_cast<size_t>(n);
}

void processContentStream(HalFile& file, const uint64_t streamOffset, const uint64_t streamLength,
                          const StreamFilter filter, uint8_t* readBuf, const size_t readBufSize,
                          const size_t maxDecompressedBytes, PdfContentParser& parser) {
  if (streamLength == 0 || streamLength > kMaxTextStreamBytes) return;
  if (!file.seek64(streamOffset)) return;

  parser.beginStream();

  if (filter == StreamFilter::None) {
    uint64_t remaining = std::min<uint64_t>(streamLength, maxDecompressedBytes);
    while (remaining > 0 && !parser.hasWriteError()) {
      const size_t want = static_cast<size_t>(std::min<uint64_t>(readBufSize, remaining));
      const int n = file.read(readBuf, want);
      if (n <= 0) break;
      parser.feed(readBuf, static_cast<size_t>(n));
      remaining -= static_cast<uint64_t>(n);
    }
    parser.endStream();
    return;
  }

  if (filter != StreamFilter::Flate) {
    parser.endStream();
    return;
  }

  InflateStream inflate;
  RangeFillCtx fillCtx{&file, streamLength, readBuf, readBufSize, false};

  if (inflate.init(/*streaming=*/true)) {
    auto outChunk = makeUniqueNoThrow<uint8_t[]>(kInflateOutChunkBytes);
    if (!outChunk) {
      LOG_ERR(kLogTag, "OOM: PDF inflate output chunk (%zu bytes)", kInflateOutChunkBytes);
      parser.endStream();
      return;
    }
    inflate.setZlibWrapped(InflateStream::Adler32::Skip);
    inflate.setFill(rangeFillCallback, &fillCtx);

    size_t totalOut = 0;
    while (totalOut < maxDecompressedBytes && !parser.hasWriteError()) {
      const size_t want = std::min(kInflateOutChunkBytes, maxDecompressedBytes - totalOut);
      size_t produced = 0;
      const InflateStream::Status st = inflate.readAtMost(outChunk.get(), want, &produced);
      if (produced > 0) {
        parser.feed(outChunk.get(), produced);
        totalOut += produced;
      }
      if (st == InflateStream::Status::Done) break;
      if (st == InflateStream::Status::Error) {
        LOG_ERR(kLogTag, "FlateDecode error at stream offset %" PRIu64, streamOffset);
        break;
      }
      if (produced == 0) break;
    }
    parser.endStream();
    return;
  }

  // Fallback for fragmented heaps where a contiguous 32 KB streaming ring cannot be allocated:
  // use one-shot mode (8 KB state + 16 KB output buffer = ~24 KB total).
  if (!inflate.init(/*streaming=*/false)) {
    LOG_ERR(kLogTag, "OOM: InflateStream init failed for PDF stream");
    parser.endStream();
    return;
  }
  const size_t oneShotCap = std::min(kOneShotFallbackBytes, maxDecompressedBytes);
  auto outBuf = makeUniqueNoThrow<uint8_t[]>(oneShotCap);
  if (!outBuf) {
    LOG_ERR(kLogTag, "OOM: PDF one-shot inflate buffer (%zu bytes)", oneShotCap);
    parser.endStream();
    return;
  }
  inflate.setZlibWrapped(InflateStream::Adler32::Skip);
  inflate.setFill(rangeFillCallback, &fillCtx);

  size_t produced = 0;
  const InflateStream::Status st = inflate.readAtMost(outBuf.get(), oneShotCap, &produced);
  if (produced > 0 && st != InflateStream::Status::Error) {
    parser.feed(outBuf.get(), produced);
  }
  parser.endStream();
}

// Generic streaming PDF structure walker shared by inspectPdf() and extractTextToFile().
// Non-template function-pointer callbacks avoid duplicating the scanner body in flash.
// Returning false from either callback stops scanning early.
using OnDictFn = bool (*)(void* ctx, std::string_view dict);
using OnStreamFn = bool (*)(void* ctx, std::string_view dict, uint64_t streamOffset, uint64_t streamLen);

void scanPdfStructure(HalFile& file, const uint64_t fileSize, uint8_t* readBuf, const size_t readBufSize, void* ctx,
                      const OnDictFn onDict, const OnStreamFn onStream) {
  BufferedPdfReader reader(file, fileSize, readBuf, readBufSize);
  if (!reader.seekTo(0)) return;

  std::string dictBuf;
  dictBuf.reserve(512);

  int b = 0;
  while ((b = reader.nextByte()) >= 0) {
    const char c = static_cast<char>(b);

    // Skip comments outside dictionaries.
    if (c == '%') {
      while ((b = reader.nextByte()) >= 0 && b != '\n' && b != '\r') {
      }
      continue;
    }

    // Skip stray literal strings outside dictionaries so "(<< /Encrypt >>)" is ignored.
    if (c == '(') {
      int pDepth = 1;
      bool esc = false;
      while (pDepth > 0 && (b = reader.nextByte()) >= 0) {
        const char sc = static_cast<char>(b);
        if (esc) {
          esc = false;
        } else if (sc == '\\') {
          esc = true;
        } else if (sc == '(') {
          ++pDepth;
        } else if (sc == ')') {
          --pDepth;
        }
      }
      continue;
    }

    // Detect start of a top-level dictionary "<<".
    if (c == '<' && reader.peekByte() == '<') {
      reader.nextByte();
      dictBuf.clear();
      dictBuf.append("<<");

      int dictDepth = 1;
      int parenDepth = 0;
      bool escaped = false;
      bool inHex = false;
      bool inComment = false;

      while (dictDepth > 0 && (b = reader.nextByte()) >= 0) {
        const char dc = static_cast<char>(b);
        if (dictBuf.size() < kMaxDictBytes) dictBuf.push_back(dc);

        if (inComment) {
          if (dc == '\n' || dc == '\r') inComment = false;
          continue;
        }
        if (parenDepth > 0) {
          if (escaped) {
            escaped = false;
          } else if (dc == '\\') {
            escaped = true;
          } else if (dc == '(') {
            ++parenDepth;
          } else if (dc == ')') {
            --parenDepth;
          }
          continue;
        }
        if (inHex) {
          if (dc == '>') inHex = false;
          continue;
        }

        if (dc == '%') {
          inComment = true;
        } else if (dc == '(') {
          parenDepth = 1;
          escaped = false;
        } else if (dc == '<') {
          if (reader.peekByte() == '<') {
            reader.nextByte();
            if (dictBuf.size() < kMaxDictBytes) dictBuf.push_back('<');
            ++dictDepth;
          } else {
            inHex = true;
          }
        } else if (dc == '>' && reader.peekByte() == '>') {
          reader.nextByte();
          if (dictBuf.size() < kMaxDictBytes) dictBuf.push_back('>');
          --dictDepth;
        }
      }

      if (dictDepth != 0) {
        // Truncated dictionary at EOF.
        break;
      }

      if (onDict && !onDict(ctx, std::string_view(dictBuf))) {
        return;
      }

      // Check if "stream\r\n" or "stream\n" immediately follows this dictionary.
      const uint64_t afterDictPos = reader.pos();
      while ((b = reader.peekByte()) >= 0 && isPdfSpace(static_cast<char>(b))) {
        reader.nextByte();
      }

      constexpr char kStreamKw[] = "stream";
      bool isStream = true;
      for (size_t k = 0; k < sizeof(kStreamKw) - 1; ++k) {
        if (reader.nextByte() != static_cast<unsigned char>(kStreamKw[k])) {
          isStream = false;
          break;
        }
      }

      if (isStream) {
        const int eol = reader.peekByte();
        if (eol == '\r') {
          reader.nextByte();
          if (reader.peekByte() == '\n') reader.nextByte();
        } else if (eol == '\n') {
          reader.nextByte();
        } else {
          isStream = false;
        }
      }

      if (!isStream) {
        if (!reader.seekTo(afterDictPos)) return;
        continue;
      }

      const uint64_t streamOffset = reader.pos();
      reader.invalidateBuffer();

      uint64_t streamLen = 0;
      uint64_t nextScanPos = fileSize;
      const bool validBounds =
          resolveStreamBounds(file, fileSize, streamOffset, dictBuf, readBuf, readBufSize, streamLen, nextScanPos);

      if (validBounds) {
        if (onStream && !onStream(ctx, std::string_view(dictBuf), streamOffset, streamLen)) {
          return;
        }
      }

      reader.invalidateBuffer();
      if (nextScanPos >= fileSize || !reader.seekTo(nextScanPos)) {
        return;
      }
    }
  }
}

}  // namespace

std::string cacheTxtPathForPdf(const std::string& pdfPath) {
  uint64_t hash = 0xcbf29ce484222325ULL;
  for (const unsigned char c : pdfPath) {
    hash ^= static_cast<uint64_t>(c);
    hash *= 0x100000001b3ULL;
  }
  char out[64];
  std::snprintf(out, sizeof(out), "/.crosspoint/pdf_cache/%016" PRIx64 ".txt", hash);
  return std::string(out);
}

PdfInspection inspectPdf(const std::string& pdfPath) {
  PdfInspection result;
  if (pdfPath.empty()) {
    result.message = "Invalid PDF path";
    return result;
  }

  HalFile file;
  if (!Storage.openFileForRead(kLogTag, pdfPath, file)) {
    LOG_ERR(kLogTag, "Failed to open PDF for inspection: %s", pdfPath.c_str());
    result.message = "Unable to open PDF";
    return result;
  }

  const uint64_t fileSize = file.fileSize64();
  auto readBuf = makeUniqueNoThrow<uint8_t[]>(kReadChunkBytes);
  if (!readBuf) {
    LOG_ERR(kLogTag, "OOM: PDF inspection buffer (%zu bytes)", kReadChunkBytes);
    file.close();
    result.message = "Out of memory inspecting PDF";
    return result;
  }

  if (!hasPdfHeader(file, fileSize, readBuf.get())) {
    file.close();
    result.kind = PdfKind::Invalid;
    result.message = "Not a valid PDF file";
    return result;
  }

  PdfContentParser parser;
  struct InspectCtx {
    PdfInspection* result;
    HalFile* file;
    uint8_t* readBuf;
    PdfContentParser* parser;
    bool encrypted = false;
    uint32_t textStreamCount = 0;
  } ctx{&result, &file, readBuf.get(), &parser};

  scanPdfStructure(
      file, fileSize, readBuf.get(), kReadChunkBytes, &ctx,
      [](void* raw, const std::string_view dict) -> bool {
        auto* c = static_cast<InspectCtx*>(raw);
        if (findDictKey(dict, "/Encrypt", /*topLevelOnly=*/false) != std::string_view::npos) {
          c->encrypted = true;
          return false;
        }
        if (parseDictNameValue(dict, "/Type") == "/Page") {
          ++c->result->pageCount;
        }
        tryExtractDictTitle(dict, c->result->title);
        return true;
      },
      [](void* raw, const std::string_view dict, const uint64_t streamOffset, const uint64_t streamLen) -> bool {
        auto* c = static_cast<InspectCtx*>(raw);
        const StreamFilter filter = parseStreamFilter(dict);
        const std::string_view subtype = parseDictNameValue(dict, "/Subtype");

        // Record embedded JPEG image streams (/Subtype /Image + /Filter /DCTDecode).
        if (subtype == "/Image" && filter == StreamFilter::Dct && streamLen >= 4 && streamLen <= kMaxImageStreamBytes &&
            c->result->imagePages.size() < kMaxImagePages) {
          uint8_t soi[2] = {0, 0};
          if (c->file->seek64(streamOffset) && c->file->read(soi, 2) == 2 && soi[0] == 0xFFu && soi[1] == 0xD8u) {
            uint64_t w = 0;
            uint64_t h = 0;
            parseDirectUint64(dict, "/Width", w);
            parseDirectUint64(dict, "/Height", h);
            PdfImagePage img;
            img.streamOffset = streamOffset;
            img.streamLength = static_cast<uint32_t>(streamLen);
            img.width = static_cast<uint16_t>(std::min<uint64_t>(w, std::numeric_limits<uint16_t>::max()));
            img.height = static_cast<uint16_t>(std::min<uint64_t>(h, std::numeric_limits<uint16_t>::max()));
            c->result->imagePages.push_back(img);
          }
          return true;
        }

        // Inspect candidate content streams until we confirm real text operators.
        if ((filter == StreamFilter::None || filter == StreamFilter::Flate) && !isNonTextStreamDict(dict) &&
            streamLen > 0 && streamLen <= kMaxTextStreamBytes) {
          if (c->parser->visibleNonHiddenChars() < kInspectEnoughTextChars) {
            const size_t beforeChars = c->parser->visibleNonHiddenChars();
            processContentStream(*c->file, streamOffset, streamLen, filter, c->readBuf, kReadChunkBytes,
                                 kInspectStreamBudgetBytes, *c->parser);
            if (c->parser->visibleNonHiddenChars() > beforeChars) {
              ++c->textStreamCount;
            }
          }
        }
        return true;
      });

  file.close();

  if (ctx.encrypted) {
    result.kind = PdfKind::Encrypted;
    result.imagePages.clear();
    result.message = kEncryptedMsg;
    return result;
  }

  const size_t visibleText = parser.visibleNonHiddenChars();
  const bool hasSubstantialText =
      parser.sawTextOperator() && visibleText > 0 &&
      (result.imagePages.empty() || visibleText >= 20u || visibleText >= result.imagePages.size() * 16u);

  if (hasSubstantialText) {
    result.kind = PdfKind::Text;
    if (result.pageCount == 0 && ctx.textStreamCount > 0) {
      result.pageCount = ctx.textStreamCount;
    }
    return result;
  }

  if (!result.imagePages.empty()) {
    result.kind = PdfKind::ImagePages;
    if (result.pageCount == 0) {
      result.pageCount = static_cast<uint32_t>(result.imagePages.size());
    }
    return result;
  }

  result.kind = PdfKind::Unsupported;
  result.message = kUnsupportedMsg;
  return result;
}

bool extractTextToFile(const std::string& pdfPath, const std::string& outTxtPath, std::string* outError) {
  auto setErr = [&](const char* msg) {
    if (outError) *outError = msg;
  };

  if (pdfPath.empty() || outTxtPath.empty()) {
    setErr("Invalid PDF or output path");
    return false;
  }

  HalFile src;
  if (!Storage.openFileForRead(kLogTag, pdfPath, src)) {
    LOG_ERR(kLogTag, "Failed to open PDF for text extraction: %s", pdfPath.c_str());
    setErr("Unable to open PDF");
    return false;
  }

  const uint64_t fileSize = src.fileSize64();
  auto readBuf = makeUniqueNoThrow<uint8_t[]>(kReadChunkBytes);
  auto writeBuf = makeUniqueNoThrow<uint8_t[]>(kWriteBufBytes);
  if (!readBuf || !writeBuf) {
    LOG_ERR(kLogTag, "OOM: PDF text extraction buffers");
    src.close();
    setErr("Out of memory extracting PDF text");
    return false;
  }

  if (!hasPdfHeader(src, fileSize, readBuf.get())) {
    src.close();
    setErr("Not a valid PDF file");
    return false;
  }

  if (!ensureParentDirectoryExists(outTxtPath)) {
    src.close();
    setErr("Unable to create output directory");
    return false;
  }

  const std::string tmpPath = outTxtPath + ".tmp";
  HalFile dst;
  if (!Storage.openFileForWrite(kLogTag, tmpPath, dst)) {
    LOG_ERR(kLogTag, "Failed to open temp output file: %s", tmpPath.c_str());
    src.close();
    setErr("Unable to open output file");
    return false;
  }

  PdfContentParser parser(&dst, writeBuf.get(), kWriteBufBytes);
  struct ExtractCtx {
    HalFile* src;
    uint8_t* readBuf;
    PdfContentParser* parser;
    bool encrypted = false;
  } ctx{&src, readBuf.get(), &parser};

  scanPdfStructure(
      src, fileSize, readBuf.get(), kReadChunkBytes, &ctx,
      [](void* raw, const std::string_view dict) -> bool {
        auto* c = static_cast<ExtractCtx*>(raw);
        if (findDictKey(dict, "/Encrypt", /*topLevelOnly=*/false) != std::string_view::npos) {
          c->encrypted = true;
          return false;
        }
        return true;
      },
      [](void* raw, const std::string_view dict, const uint64_t streamOffset, const uint64_t streamLen) -> bool {
        auto* c = static_cast<ExtractCtx*>(raw);
        if (c->parser->hasWriteError()) return false;
        const StreamFilter filter = parseStreamFilter(dict);
        if ((filter == StreamFilter::None || filter == StreamFilter::Flate) && !isNonTextStreamDict(dict) &&
            streamLen > 0 && streamLen <= kMaxTextStreamBytes) {
          processContentStream(*c->src, streamOffset, streamLen, filter, c->readBuf, kReadChunkBytes,
                               kMaxTextStreamBytes, *c->parser);
        }
        return !c->parser->hasWriteError();
      });

  const bool flushed = parser.flushOutput();
  dst.flush();
  dst.close();
  src.close();

  if (ctx.encrypted) {
    Storage.remove(tmpPath.c_str());
    setErr(kEncryptedMsg);
    return false;
  }

  if (!flushed || parser.hasWriteError()) {
    LOG_ERR(kLogTag, "Write error extracting PDF text to %s", outTxtPath.c_str());
    Storage.remove(tmpPath.c_str());
    setErr("Failed to write extracted text");
    return false;
  }

  if (parser.visibleChars() == 0) {
    Storage.remove(tmpPath.c_str());
    setErr(kUnsupportedMsg);
    return false;
  }

  if (!Storage.replaceFile(tmpPath.c_str(), outTxtPath.c_str())) {
    LOG_ERR(kLogTag, "Failed atomic replaceFile -> %s", outTxtPath.c_str());
    Storage.remove(tmpPath.c_str());
    setErr("Failed to save extracted text");
    return false;
  }

  return true;
}

bool extractImagePageToFile(const std::string& pdfPath, const PdfImagePage& page, const std::string& outJpgPath) {
  if (pdfPath.empty() || outJpgPath.empty() || page.streamLength < 4 || page.streamLength > kMaxImageStreamBytes) {
    LOG_ERR(kLogTag, "Invalid parameters for extractImagePageToFile");
    return false;
  }

  HalFile src;
  if (!Storage.openFileForRead(kLogTag, pdfPath, src)) {
    LOG_ERR(kLogTag, "Failed to open PDF for image extraction: %s", pdfPath.c_str());
    return false;
  }

  const uint64_t fileSize = src.fileSize64();
  if (page.streamOffset > fileSize || page.streamLength > fileSize - page.streamOffset) {
    LOG_ERR(kLogTag, "PDF image page bounds out of range (off=%" PRIu64 ", len=%u, size=%" PRIu64 ")",
            page.streamOffset, static_cast<unsigned>(page.streamLength), fileSize);
    src.close();
    return false;
  }

  if (!src.seek64(page.streamOffset)) {
    LOG_ERR(kLogTag, "Failed to seek to PDF image offset %" PRIu64, page.streamOffset);
    src.close();
    return false;
  }

  auto buf = makeUniqueNoThrow<uint8_t[]>(kReadChunkBytes);
  if (!buf) {
    LOG_ERR(kLogTag, "OOM: PDF image extraction buffer (%zu bytes)", kReadChunkBytes);
    src.close();
    return false;
  }

  // Read first chunk and verify JPEG SOI magic (FF D8) before creating destination file.
  uint32_t remaining = page.streamLength;
  const size_t firstWant = std::min<size_t>(kReadChunkBytes, remaining);
  const int firstRead = src.read(buf.get(), firstWant);
  if (firstRead < 2 || buf[0] != 0xFFu || buf[1] != 0xD8u) {
    LOG_ERR(kLogTag, "PDF image stream missing JPEG SOI magic at offset %" PRIu64, page.streamOffset);
    src.close();
    return false;
  }

  if (!ensureParentDirectoryExists(outJpgPath)) {
    src.close();
    return false;
  }

  const std::string tmpPath = outJpgPath + ".tmp";
  HalFile dst;
  if (!Storage.openFileForWrite(kLogTag, tmpPath, dst)) {
    LOG_ERR(kLogTag, "Failed to open temp JPEG path: %s", tmpPath.c_str());
    src.close();
    return false;
  }

  bool ok = (dst.write(buf.get(), static_cast<size_t>(firstRead)) == static_cast<size_t>(firstRead));
  remaining -= static_cast<uint32_t>(firstRead);

  while (ok && remaining > 0) {
    const size_t want = std::min<size_t>(kReadChunkBytes, remaining);
    const int n = src.read(buf.get(), want);
    if (n <= 0) {
      ok = false;
      break;
    }
    if (dst.write(buf.get(), static_cast<size_t>(n)) != static_cast<size_t>(n)) {
      ok = false;
      break;
    }
    remaining -= static_cast<uint32_t>(n);
  }

  dst.flush();
  dst.close();
  src.close();

  if (!ok || remaining != 0) {
    LOG_ERR(kLogTag, "Incomplete PDF JPEG extraction -> %s", outJpgPath.c_str());
    Storage.remove(tmpPath.c_str());
    return false;
  }

  if (!Storage.replaceFile(tmpPath.c_str(), outJpgPath.c_str())) {
    LOG_ERR(kLogTag, "Failed atomic replaceFile -> %s", outJpgPath.c_str());
    Storage.remove(tmpPath.c_str());
    return false;
  }

  return true;
}

}  // namespace litepdf
