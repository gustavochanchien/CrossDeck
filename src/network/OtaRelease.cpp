#include "OtaRelease.h"

#include <cstdio>
#include <cstring>

namespace ota_release {

namespace {

// Parses a run of decimal digits. Rejects signs and values past 9 digits so
// the int never overflows.
const char* parseNumber(const char* p, int& out) {
  if (*p < '0' || *p > '9') return nullptr;
  int value = 0;
  int digits = 0;
  while (*p >= '0' && *p <= '9') {
    if (++digits > 9) return nullptr;
    value = value * 10 + (*p - '0');
    ++p;
  }
  out = value;
  return p;
}

int hexValue(const char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

}  // namespace

const char* stripTagPrefix(const char* tag) {
  if (tag == nullptr) return "";
  return (tag[0] == 'v' || tag[0] == 'V') ? tag + 1 : tag;
}

bool parseVersion(const char* text, Version& out) {
  if (text == nullptr) return false;
  const char* p = stripTagPrefix(text);
  Version v;
  p = parseNumber(p, v.major);
  if (p == nullptr || *p != '.') return false;
  p = parseNumber(p + 1, v.minor);
  if (p == nullptr || *p != '.') return false;
  p = parseNumber(p + 1, v.patch);
  if (p == nullptr) return false;
  out = v;
  return true;
}

bool isNewer(const char* latestTag, const char* currentVersion) {
  Version latest;
  Version current;
  if (!parseVersion(latestTag, latest) || !parseVersion(currentVersion, current)) return false;
  if (latest.major != current.major) return latest.major > current.major;
  if (latest.minor != current.minor) return latest.minor > current.minor;
  if (latest.patch != current.patch) return latest.patch > current.patch;
  // Same number: only a release candidate build should move to the final release.
  return strstr(currentVersion, "-rc") != nullptr;
}

bool firmwareAssetName(char* out, const size_t outSize, const char* boardName, const size_t boardNameLen,
                       const char* tag) {
  if (out == nullptr || outSize == 0) return false;
  out[0] = '\0';
  const char* version = stripTagPrefix(tag);
  if (version[0] == '\0' || boardName == nullptr || boardNameLen == 0) return false;

  const bool combinedX3X4 = boardNameLen == 2 && memcmp(boardName, "x4", 2) == 0;
  const int boardLen = static_cast<int>(boardNameLen);
  const int n = combinedX3X4 ? snprintf(out, outSize, "crossdeck-x3-x4-v%s.bin", version)
                             : snprintf(out, outSize, "crossdeck-%.*s-v%s.bin", boardLen, boardName, version);
  if (n <= 0 || static_cast<size_t>(n) >= outSize) {
    out[0] = '\0';
    return false;
  }
  return true;
}

bool parseSha256Digest(const char* digest, uint8_t out[32]) {
  static constexpr char kPrefix[] = "sha256:";
  static constexpr size_t kPrefixLen = sizeof(kPrefix) - 1;
  if (digest == nullptr || strncmp(digest, kPrefix, kPrefixLen) != 0) return false;
  const char* hex = digest + kPrefixLen;
  if (strlen(hex) != 64) return false;
  uint8_t bytes[32];
  for (size_t i = 0; i < 32; ++i) {
    const int hi = hexValue(hex[2 * i]);
    const int lo = hexValue(hex[2 * i + 1]);
    if (hi < 0 || lo < 0) return false;
    bytes[i] = static_cast<uint8_t>((hi << 4) | lo);
  }
  memcpy(out, bytes, sizeof(bytes));
  return true;
}

}  // namespace ota_release
