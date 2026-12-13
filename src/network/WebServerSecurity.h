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

// Validate the HTTP Referer header (when present) by extracting its origin
// ("scheme://host[:port]") and applying the same rules as isAllowedOrigin().
inline bool isAllowedReferer(const char* refererHeader, const char* hostHeader, const char* localIp,
                             const char* localHostname = nullptr) {
  if (!refererHeader || !refererHeader[0]) return true;

  size_t schemeLen = 0;
  if (strncasecmp(refererHeader, "http://", 7) == 0) {
    schemeLen = 7;
  } else if (strncasecmp(refererHeader, "https://", 8) == 0) {
    schemeLen = 8;
  } else {
    return false;
  }

  const char* p = refererHeader + schemeLen;
  while (*p && *p != '/' && *p != '?' && *p != '#') ++p;
  if (p == refererHeader + schemeLen) return false;

  std::string originPart(refererHeader, static_cast<size_t>(p - refererHeader));
  return isAllowedOrigin(originPart.c_str(), hostHeader, localIp, localHostname);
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

// Reject browser state-changing requests sent in modes that skip CORS preflight
// (fetch(..., {mode: 'no-cors'}) and HTML <form method="POST"> navigations).
// Same-origin portal/companion requests use fetch/XHR (cors or same-origin),
// and CLI/Calibre/WebDAV clients do not send Sec-Fetch-Mode.
inline bool isBlockedFetchMode(const char* secFetchMode, const bool isSafeReadMethod) {
  if (isSafeReadMethod || !secFetchMode || !secFetchMode[0]) return false;
  return strcasecmp(secFetchMode, "no-cors") == 0 || strcasecmp(secFetchMode, "navigate") == 0;
}

enum class RequestDecision : uint8_t {
  Allowed = 0,
  ForbiddenHost,
  CrossOrigin,
  CrossSite,
};

// Single source of truth for HTTP request security checks, used both before
// request bodies are streamed (canUpload/canRaw + START callbacks) and in the
// post-parse middleware.
inline RequestDecision evaluateRequestSecurity(const char* hostHeader, const char* originHeader,
                                               const char* refererHeader, const char* secFetchSite,
                                               const char* secFetchMode, const bool isSafeReadMethod, const char* uri,
                                               const char* localIp, const char* localHostname = nullptr) {
  if (!isAllowedHost(hostHeader, localIp, localHostname)) {
    return RequestDecision::ForbiddenHost;
  }
  if (!isAllowedOrigin(originHeader, hostHeader, localIp, localHostname)) {
    return RequestDecision::CrossOrigin;
  }
  if (!isSafeReadMethod && (!originHeader || !originHeader[0]) &&
      !isAllowedReferer(refererHeader, hostHeader, localIp, localHostname)) {
    return RequestDecision::CrossOrigin;
  }
  if (isBlockedCrossSiteRequest(secFetchSite, isSafeReadMethod, uri)) {
    return RequestDecision::CrossSite;
  }
  if (isBlockedFetchMode(secFetchMode, isSafeReadMethod)) {
    return RequestDecision::CrossSite;
  }
  return RequestDecision::Allowed;
}

inline bool isLoopbackHost(const char* host, size_t len) {
  return equalsIgnoreCaseN(host, len, "localhost") || equalsIgnoreCaseN(host, len, "127.0.0.1") ||
         equalsIgnoreCaseN(host, len, "[::1]");
}

// Validate one HTTP upgrade header on the port-81 WebSocket upload server.
// Wire with "Host" as the mandatory header in onValidateHttpHeader():
//  - Host must be non-empty and match this device (defeats DNS rebinding).
//  - Origin, whenever present (all browsers send it), must match a local
//    device origin; omitting Origin stays allowed for Calibre/CLI clients.
//    Loopback origins (localhost / 127.0.0.1 / [::1]) are only accepted when
//    the server itself is running on loopback (simulator), so a page served
//    on http://localhost:<port> on a user's laptop cannot connect to a real
//    device on the LAN.
//  - Sec-Fetch-Site: cross-site and Sec-Fetch-Mode: no-cors are rejected.
inline bool isAllowedWebSocketHeader(const char* headerName, const char* headerValue, const char* localIp,
                                     const char* localHostname = nullptr) {
  if (!headerName || !headerName[0]) return false;
  if (strcasecmp(headerName, "Host") == 0) {
    return headerValue && headerValue[0] && isAllowedHost(headerValue, localIp, localHostname);
  }
  if (strcasecmp(headerName, "Origin") == 0) {
    if (!headerValue || !headerValue[0]) return false;
    if (!isAllowedOrigin(headerValue, nullptr, localIp, localHostname)) return false;
    const char* authority =
        (strncasecmp(headerValue, "https://", 8) == 0) ? (headerValue + 8) : (headerValue + 7);
    const char* originHost = nullptr;
    size_t originLen = 0;
    if (!extractHostName(authority, originHost, originLen)) return false;
    while (originLen > 1 && originHost[originLen - 1] == '.') --originLen;
    if (isLoopbackHost(originHost, originLen)) {
      const size_t localLen = localIp ? strlen(localIp) : 0;
      if (localLen > 0 && !isLoopbackHost(localIp, localLen)) return false;
    }
    return true;
  }
  if (strcasecmp(headerName, "Sec-Fetch-Site") == 0) {
    return !headerValue || strcasecmp(headerValue, "cross-site") != 0;
  }
  if (strcasecmp(headerName, "Sec-Fetch-Mode") == 0) {
    return !headerValue || strcasecmp(headerValue, "no-cors") != 0;
  }
  return true;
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

inline constexpr size_t HOTSPOT_PASSPHRASE_LEN = 12;

// Generate a 12-character readable WPA2-PSK passphrase (60 bits of entropy)
// from random bytes using an unambiguous 32-character alphabet (no 0/O/1/I/l
// confusion on e-ink).
inline std::string formatHotspotPassphrase(const uint8_t randomBytes[HOTSPOT_PASSPHRASE_LEN]) {
  static constexpr char ALPHABET[33] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ";
  std::string out;
  out.reserve(HOTSPOT_PASSPHRASE_LEN);
  for (size_t i = 0; i < HOTSPOT_PASSPHRASE_LEN; ++i) {
    out.push_back(ALPHABET[randomBytes[i] & 0x1Fu]);
  }
  return out;
}

// Redact the password field (P:...) of a WIFI: QR payload before returning it
// over HTTP (GET/POST /api/qr), while preserving SSID/type metadata for UI lists.
// Handles ZXing backslash-escaped semicolons (\;) and backslashes (\\).
inline std::string redactQrPayload(const std::string& payload) {
  if (payload.size() < 5 || strncasecmp(payload.c_str(), "WIFI:", 5) != 0) {
    return payload;
  }
  std::string out;
  out.reserve(payload.size() + 16);
  out.append(payload, 0, 5);
  size_t i = 5;
  while (i < payload.size()) {
    // Parse one field "KEY:VALUE;" (terminated by an unescaped ';').
    const size_t fieldStart = i;
    size_t colon = std::string::npos;
    bool escaped = false;
    while (i < payload.size()) {
      const char c = payload[i];
      if (escaped) {
        escaped = false;
      } else if (c == '\\') {
        escaped = true;
      } else if (c == ':' && colon == std::string::npos) {
        colon = i;
      } else if (c == ';') {
        break;
      }
      ++i;
    }
    const size_t fieldEnd = i;
    const bool hasSemi = (i < payload.size() && payload[i] == ';');
    if (hasSemi) ++i;

    if (colon != std::string::npos && colon == fieldStart + 1 &&
        (payload[fieldStart] == 'P' || payload[fieldStart] == 'p')) {
      out.push_back(payload[fieldStart]);
      out.push_back(':');
      if (fieldEnd > colon + 1) {
        out.append("[redacted]");
      }
    } else {
      out.append(payload, fieldStart, fieldEnd - fieldStart);
    }
    if (hasSemi) out.push_back(';');
  }
  return out;
}

}  // namespace websec
