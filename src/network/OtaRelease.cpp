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

bool isAllowedOtaUrl(const char* url) {
  if (url == nullptr) return false;
  // Require https:// (case-insensitive scheme)
  static constexpr char kScheme[] = "https://";
  for (size_t i = 0; i < sizeof(kScheme) - 1; ++i) {
    char c = url[i];
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    if (c != kScheme[i]) return false;
  }

  const char* hostStart = url + sizeof(kScheme) - 1;
  const char* p = hostStart;
  while (*p != '\0' && *p != '/' && *p != '?' && *p != '#') {
    const unsigned char uc = static_cast<unsigned char>(*p);
    // Reject userinfo ('@'), explicit ports (':'), backslashes, whitespace, and control chars.
    if (uc <= 0x20 || uc >= 0x7F || *p == '@' || *p == ':' || *p == '\\') {
      return false;
    }
    ++p;
  }
  const size_t hostLen = static_cast<size_t>(p - hostStart);
  if (hostLen == 0 || hostLen >= 64) return false;

  // Also reject control characters or backslashes anywhere in the remainder of the URL.
  for (const char* q = p; *q != '\0'; ++q) {
    const unsigned char uc = static_cast<unsigned char>(*q);
    if (uc <= 0x20 || uc >= 0x7F || *q == '\\') return false;
  }

  char host[64];
  for (size_t i = 0; i < hostLen; ++i) {
    char c = hostStart[i];
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    host[i] = c;
  }
  host[hostLen] = '\0';

  static constexpr const char* kAllowedHosts[] = {
      "api.github.com",
      "github.com",
      "objects.githubusercontent.com",
      "release-assets.githubusercontent.com",
      "releases.githubusercontent.com",
  };
  for (const char* allowed : kAllowedHosts) {
    if (strcmp(host, allowed) == 0) return true;
  }
  return false;
}

}  // namespace ota_release
