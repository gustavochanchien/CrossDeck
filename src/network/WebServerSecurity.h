#pragma once

#include <ctype.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

#include <string>

// Compact HTTP request-security guards for the on-device Wi-Fi web server.
// Stops DNS-rebinding, cross-origin drive-by API access (CSRF/CORS abuse),
// Content-Disposition header injection, and path-traversal filenames without
// allocating dynamic tables on the tight ESP32-C3 heap.
namespace websec {

// Extract the host component from a Host header value ("host[:port]" or "[ipv6]:port").
inline bool extractHostName(const char* raw, const char*& outStart, size_t& outLen) {
  outStart = nullptr;
  outLen = 0;
  if (!raw) return false;
  while (*raw == ' ' || *raw == '\t') ++raw;
  if (!*raw) return false;

  if (*raw == '[') {
    const char* close = strchr(raw + 1, ']');
    if (!close || close == raw + 1) return false;
    // After ']', only end-of-string or ":port" is legal.
    if (close[1] != '\0' && close[1] != ':') return false;
    outStart = raw;
    outLen = static_cast<size_t>((close - raw) + 1);
    return true;
  }

  const char* p = raw;
  while (*p && *p != ':' && *p != '/' && *p != '?' && *p != '#' && *p != ' ' && *p != '\t') {
    const unsigned char uc = static_cast<unsigned char>(*p);
    if (uc <= 32 || uc >= 127 || uc == '@' || uc == '\\') return false;
    ++p;
  }
  if (*p && *p != ':') return false;
  if (*p == ':') {
    const char* port = p + 1;
    if (!*port) return false;
    while (*port) {
      if (*port < '0' || *port > '9') return false;
      ++port;
    }
  }
  outStart = raw;
  outLen = static_cast<size_t>(p - raw);
  return outLen > 0;
}

inline bool equalsIgnoreCaseN(const char* a, size_t aLen, const char* b) {
  const size_t bLen = b ? strlen(b) : 0;
  return aLen == bLen && aLen > 0 && strncasecmp(a, b, aLen) == 0;
}

// Allow requests addressed directly to this device's IP, local mDNS hostname,
// configured Wi-Fi hostname, or localhost (simulator). Rejects arbitrary
// external domains to defeat DNS rebinding attacks where attacker.com
// temporarily resolves to 192.168.x.x.
inline bool isAllowedHost(const char* hostHeader, const char* localIp, const char* localHostname = nullptr) {
  if (!hostHeader || !hostHeader[0]) return true;  // Non-browser HTTP/1.0 callers without Host
  const char* host = nullptr;
  size_t len = 0;
  if (!extractHostName(hostHeader, host, len)) return false;

  // Strip optional trailing dot (RFC 3986 FQDN form like "crosspoint.local.")
  while (len > 1 && host[len - 1] == '.') --len;

  if (localIp && localIp[0] && equalsIgnoreCaseN(host, len, localIp)) return true;
  if (localHostname && localHostname[0]) {
    const size_t hnLen = strlen(localHostname);
    if (equalsIgnoreCaseN(host, len, localHostname)) return true;
    if (len == hnLen + 6 && strncasecmp(host, localHostname, hnLen) == 0 &&
        strncasecmp(host + hnLen, ".local", 6) == 0) {
      return true;
    }
  }
  if (equalsIgnoreCaseN(host, len, "crosspoint.local")) return true;
  if (equalsIgnoreCaseN(host, len, "crossdeck.local")) return true;
  if (equalsIgnoreCaseN(host, len, "crosspoint")) return true;
  if (equalsIgnoreCaseN(host, len, "crossdeck")) return true;
  if (equalsIgnoreCaseN(host, len, "localhost")) return true;
  if (equalsIgnoreCaseN(host, len, "127.0.0.1")) return true;
  if (equalsIgnoreCaseN(host, len, "[::1]")) return true;
  return false;
}

// Validate the HTTP Origin header (when present) to block cross-origin browser
// requests (fetch, XHR, forms, sandboxed "null" origins).
inline bool isAllowedOrigin(const char* originHeader, const char* hostHeader, const char* localIp,
                            const char* localHostname = nullptr) {
  if (!originHeader || !originHeader[0]) return true;
  if (strcasecmp(originHeader, "null") == 0) return false;

  const char* authority = nullptr;
  if (strncasecmp(originHeader, "http://", 7) == 0) {
    authority = originHeader + 7;
  } else if (strncasecmp(originHeader, "https://", 8) == 0) {
    authority = originHeader + 8;
  } else {
    return false;
  }

  const char* originHost = nullptr;
  size_t originLen = 0;
  if (!extractHostName(authority, originHost, originLen)) return false;
  while (originLen > 1 && originHost[originLen - 1] == '.') --originLen;

  // Origin host itself must be one of our allowed local device hosts.
  std::string originHostCopy(originHost, originLen);
  if (!isAllowedHost(originHostCopy.c_str(), localIp, localHostname)) return false;

  // When Host is also supplied, Origin's host must match Host's hostname.
  if (hostHeader && hostHeader[0]) {
    const char* reqHost = nullptr;
    size_t reqLen = 0;
    if (!extractHostName(hostHeader, reqHost, reqLen)) return false;
    while (reqLen > 1 && reqHost[reqLen - 1] == '.') --reqLen;
    if (reqLen != originLen || strncasecmp(reqHost, originHost, reqLen) != 0) return false;
  }
  return true;
}

// Reject browser cross-site fetches (Sec-Fetch-Site: cross-site) targeting
// mutating methods or device API/data endpoints, while preserving top-level
// GET navigation from the hosted Companion PWA (e.g. http://192.168.4.1/#handoff=...).
inline bool isBlockedCrossSiteRequest(const char* secFetchSite, const bool isSafeReadMethod, const char* uri) {
  if (!secFetchSite || strcasecmp(secFetchSite, "cross-site") != 0) return false;
  if (!isSafeReadMethod) return true;
  if (!uri) return true;
  if (strncmp(uri, "/api/", 5) == 0 || strcmp(uri, "/api") == 0) return true;
  if (strncmp(uri, "/download", 9) == 0) return true;
  if (strncmp(uri, "/plugin", 7) == 0) return true;
  return false;
}

// Strip header-breaking characters from a filename placed inside
// Content-Disposition: attachment; filename="...".
inline std::string sanitizeHeaderFilename(const char* raw) {
  std::string out;
  if (!raw) return "download";
  out.reserve(64);
  for (const unsigned char* p = reinterpret_cast<const unsigned char*>(raw); *p && out.size() < 120; ++p) {
    if (*p < 0x20 || *p == 0x7f || *p == '"' || *p == '\\' || *p == '/' || *p == ';') continue;
    out.push_back(static_cast<char>(*p));
  }
  return out.empty() ? "download" : out;
}

// Single directory-entry filename check (no separators, traversal, or control bytes).
inline bool isSafeFileNameComponent(const char* name) {
  if (!name || !name[0]) return false;
  if (name[0] == '.') return false;
  size_t len = 0;
  for (const unsigned char* p = reinterpret_cast<const unsigned char*>(name); *p; ++p, ++len) {
    if (len >= 120) return false;
    if (*p < 0x20 || *p == 0x7f || *p == '/' || *p == '\\') return false;
    if (*p == '.' && p[1] == '.') return false;
  }
  return len > 0;
}

// Generate an 8-character readable WPA2-PSK passphrase from random bytes using
// an unambiguous 32-character alphabet (no 0/O/1/I/l confusion on e-ink).
inline std::string formatHotspotPassphrase(const uint8_t randomBytes[8]) {
  static constexpr char ALPHABET[33] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ";
  std::string out;
  out.reserve(8);
  for (size_t i = 0; i < 8; ++i) {
    out.push_back(ALPHABET[randomBytes[i] & 0x1Fu]);
  }
  return out;
}

}  // namespace websec
