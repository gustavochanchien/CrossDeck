#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

namespace wsupload {

static constexpr size_t PREFIX_CRC_BYTES = 4096;
static constexpr size_t MAX_CONTROL_MSG_BYTES = 512;
static constexpr size_t MAX_UPLOAD_BYTES = 512UL * 1024UL * 1024UL;
static constexpr unsigned long DEFAULT_IDLE_TIMEOUT_MS = 5UL * 60UL * 1000UL;

inline uint32_t crc32Update(uint32_t crc, const uint8_t* data, const size_t len) {
  if (!data || len == 0) return crc;
  for (size_t i = 0; i < len; ++i) {
    crc ^= data[i];
    for (int b = 0; b < 8; ++b) {
      crc = (crc & 1U) ? ((crc >> 1) ^ 0xEDB88320U) : (crc >> 1);
    }
  }
  return crc;
}

inline uint32_t crc32Buffer(const uint8_t* data, const size_t len) {
  return crc32Update(0xFFFFFFFFU, data, len) ^ 0xFFFFFFFFU;
}

inline bool parseHexU32(const char* s, const size_t len, uint32_t& out) {
  if (!s || len != 8) return false;
  uint32_t val = 0;
  for (size_t i = 0; i < 8; ++i) {
    const char c = s[i];
    uint32_t nib = 0;
    if (c >= '0' && c <= '9') {
      nib = static_cast<uint32_t>(c - '0');
    } else if (c >= 'a' && c <= 'f') {
      nib = static_cast<uint32_t>(10 + (c - 'a'));
    } else if (c >= 'A' && c <= 'F') {
      nib = static_cast<uint32_t>(10 + (c - 'A'));
    } else {
      return false;
    }
    val = (val << 4) | nib;
  }
  out = val;
  return true;
}

inline bool parseSizeToken(const char* s, const size_t len, size_t& out) {
  if (!s || len == 0) return false;
  size_t i = 0;
  if (s[0] == '+') {
    if (len < 2) return false;
    i = 1;
  }
  uint64_t val = 0;
  for (; i < len; ++i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < '0' || c > '9') return false;
    val = val * 10ULL + static_cast<uint64_t>(c - '0');
    if (val > MAX_UPLOAD_BYTES) return false;
  }
  out = static_cast<size_t>(val);
  return true;
}

struct ControlRequest {
  bool isResume = false;
  std::string filename;
  size_t totalSize = 0;
  std::string path;
  uint32_t prefixCrc32 = 0;
  bool hasPrefixCrc = false;
};

// Parse "START:<filename>:<size>:<path>" or
// "RESUME:<filename>:<size>:<path>:<crc32_prefix_hex>".
inline bool parseControlMessage(const char* msg, const size_t len, ControlRequest& out) {
  out = ControlRequest{};
  if (!msg || len == 0 || len > MAX_CONTROL_MSG_BYTES) return false;
  if (std::memchr(msg, '\0', len) != nullptr) return false;

  size_t prefixLen = 0;
  if (len > 6 && std::memcmp(msg, "START:", 6) == 0) {
    out.isResume = false;
    prefixLen = 6;
  } else if (len > 7 && std::memcmp(msg, "RESUME:", 7) == 0) {
    out.isResume = true;
    prefixLen = 7;
  } else {
    return false;
  }

  const char* body = msg + prefixLen;
  const size_t bodyLen = len - prefixLen;

  const char* firstColon = static_cast<const char*>(std::memchr(body, ':', bodyLen));
  if (!firstColon) return false;
  const size_t nameLen = static_cast<size_t>(firstColon - body);
  if (nameLen == 0) return false;

  const char* afterFirst = firstColon + 1;
  const size_t remAfterFirst = bodyLen - nameLen - 1;
  const char* secondColon = static_cast<const char*>(std::memchr(afterFirst, ':', remAfterFirst));
  if (!secondColon) return false;
  const size_t sizeLen = static_cast<size_t>(secondColon - afterFirst);

  size_t parsedSize = 0;
  if (!parseSizeToken(afterFirst, sizeLen, parsedSize)) return false;

  const char* pathStart = secondColon + 1;
  size_t pathLen = remAfterFirst - sizeLen - 1;

  if (out.isResume) {
    // Trailing :<8-hex-digit crc32> after path.
    const char* lastColon = nullptr;
    for (size_t i = pathLen; i > 0; --i) {
      if (pathStart[i - 1] == ':') {
        lastColon = pathStart + (i - 1);
        break;
      }
    }
    if (!lastColon) return false;
    const char* crcStart = lastColon + 1;
    const size_t crcLen = pathLen - static_cast<size_t>(crcStart - pathStart);
    uint32_t crc = 0;
    if (!parseHexU32(crcStart, crcLen, crc)) return false;
    pathLen = static_cast<size_t>(lastColon - pathStart);
    out.prefixCrc32 = crc;
    out.hasPrefixCrc = true;
  }

  out.filename.assign(body, nameLen);
  out.totalSize = parsedSize;
  out.path.assign(pathStart, pathLen);
  return true;
}

struct ResumeDecision {
  bool canResume = false;
  size_t offset = 0;
};

// Decide whether an existing staged .part file can be resumed safely.
// `readChunk(uint8_t* dst, size_t n) -> int` reads sequential bytes starting at offset 0.
template <typename ReadChunkFn>
inline ResumeDecision evaluateResume(const size_t existingPartSize, const size_t totalSize,
                                     const uint32_t expectedPrefixCrc, ReadChunkFn&& readChunk) {
  ResumeDecision decision;
  if (totalSize == 0 || existingPartSize == 0 || existingPartSize >= totalSize) {
    return decision;
  }
  const size_t prefixLen = std::min(totalSize, PREFIX_CRC_BYTES);
  if (existingPartSize < prefixLen) {
    // Fewer than 4 KB on disk: restart cleanly from 0 so prefix CRC is always verified.
    return decision;
  }

  uint8_t buf[256];
  uint32_t crc = 0xFFFFFFFFU;
  size_t verified = 0;
  while (verified < prefixLen) {
    const size_t want = std::min(sizeof(buf), prefixLen - verified);
    const int got = readChunk(buf, want);
    if (got <= 0) return decision;
    crc = crc32Update(crc, buf, static_cast<size_t>(got));
    verified += static_cast<size_t>(got);
  }
  if ((crc ^ 0xFFFFFFFFU) != expectedPrefixCrc) {
    return decision;
  }

  decision.canResume = true;
  decision.offset = existingPartSize;
  return decision;
}

inline bool shouldAutoExitIdle(const unsigned long nowMs, const unsigned long lastActivityMs,
                               const bool hasActiveTransfer,
                               const unsigned long idleTimeoutMs = DEFAULT_IDLE_TIMEOUT_MS) {
  if (hasActiveTransfer || idleTimeoutMs == 0) return false;
  return static_cast<unsigned long>(nowMs - lastActivityMs) >= idleTimeoutMs;
}

}  // namespace wsupload
