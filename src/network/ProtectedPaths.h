#pragma once

#include <string.h>
#include <strings.h>

#include <string>

// Credential stores no web request (file manager, plugin endpoints) or plugin
// manifest may read or write: their passwords are obfuscated with a device
// key, so the files must stay on the device. Mirrors the getFilePath() of
// WifiCredentialStore, OpdsServerStore and KOReaderCredentialStore. Prefix
// match, so the stores' temp/backup siblings are covered too.
namespace protectedpaths {

inline constexpr const char* SENSITIVE_FILES[] = {
    "/.crosspoint/wifi.json",
    "/.crosspoint/opds.json",
    "/.crosspoint/koreader.json",
    "/.crosspoint/opds_tokens.json",
    "/.crosspoint/lcp_passphrases.json",
    "/.crosspoint/lcp_device.json",
    "/.crossink/qr_wallet.json",
    "/.crossink/freebooks/config.json",
    "/.crossink/app",
};

inline constexpr const char* HIDDEN_SYSTEM_SEGMENTS[] = {
    "System Volume Information",
    "XTCache",
};

// True when a single directory/file segment is a dot-name or matches one of
// the system hidden folders (case-insensitive, after trimming spaces/dots the
// same way SdFat normalizes FAT names).
inline bool isHiddenSegment(const char* seg, size_t len) {
  if (!seg || len == 0) return false;
  const char* first = seg;
  const char* last = seg + len;
  while (first < last && *first == ' ') first++;
  if (first >= last) return false;
  if (*first == '.') return true;
  while (last > first && (last[-1] == '.' || last[-1] == ' ')) last--;
  const size_t trimmedLen = static_cast<size_t>(last - first);
  if (trimmedLen == 0) return false;
  for (const char* item : HIDDEN_SYSTEM_SEGMENTS) {
    const size_t itemLen = strlen(item);
    if (trimmedLen == itemLen && strncasecmp(first, item, itemLen) == 0) return true;
  }
  return false;
}

// SdFat also opens a name by its generated 8.3 alias (".crosspoint" is
// CROSSP~1), which no spelling check can map back to the long name.
inline bool isShortAlias(const char* first, const char* last) {
  const char* tilde = static_cast<const char*>(memchr(first, '~', static_cast<size_t>(last - first)));
  if (!tilde || tilde + 1 >= last || tilde[1] < '0' || tilde[1] > '9') return false;
  const char* dot = static_cast<const char*>(memchr(first, '.', static_cast<size_t>(last - first)));
  const size_t base = static_cast<size_t>((dot ? dot : last) - first);
  const size_t ext = dot ? static_cast<size_t>(last - dot - 1) : 0;
  return base <= 8 && ext <= 3;
}

inline bool isSensitivePath(const char* path) {
  // Canonicalise first ("//", "/./" and ".." would otherwise dodge the prefix
  // match while still opening the same file).
  std::string canon;
  canon.reserve(strlen(path) + 1);
  int depth = 0;
  for (const char* seg = path; *seg;) {
    while (*seg == '/') seg++;
    const char* end = strchr(seg, '/');
    const size_t len = end ? static_cast<size_t>(end - seg) : strlen(seg);
    if (len == 2 && seg[0] == '.' && seg[1] == '.') {
      const size_t slash = canon.rfind('/');
      canon.erase(slash == std::string::npos ? 0 : slash);
      if (depth > 0) depth--;
    } else {
      // SdFat skips leading spaces and drops trailing dots and spaces when it
      // opens a name, so compare the name it would actually open.
      const char* first = seg;
      const char* last = seg + len;
      while (first < last && *first == ' ') first++;
      while (last > first && (last[-1] == '.' || last[-1] == ' ')) last--;
      // The stores sit two levels deep; an alias further down cannot reach one.
      if (depth < 2 && isShortAlias(first, last)) return true;
      if (first < last) {
        canon += '/';
        canon.append(first, static_cast<size_t>(last - first));
        depth++;
      }
    }
    seg += len;
  }
  for (const char* file : SENSITIVE_FILES) {
    // FAT names are case-insensitive.
    if (strncasecmp(canon.c_str(), file, strlen(file)) == 0) return true;
  }
  return false;
}

// Unified path guard for user-facing file endpoints (/api/files, /download,
// /upload, /mkdir, /move, /rename, /delete, WebSocket uploads, and WebDAV).
// Blocks all credential stores (including 8.3 aliases), every dot-prefixed
// folder/file (e.g. /.crosspoint, /.crossink, /.fonts), and case-insensitive
// system hidden folders (System Volume Information, XTCache). Root ("/") is
// allowed so callers can list or upload into root; delete/rename/move guard "/"
// explicitly.
inline bool isProtectedUserPath(const char* path) {
  if (!path || !path[0]) return true;
  if (isSensitivePath(path)) return true;

  std::string canon;
  canon.reserve(strlen(path) + 1);
  for (const char* seg = path; *seg;) {
    while (*seg == '/') seg++;
    if (!*seg) break;
    const char* end = strchr(seg, '/');
    const size_t len = end ? static_cast<size_t>(end - seg) : strlen(seg);
    if (len == 2 && seg[0] == '.' && seg[1] == '.') {
      const size_t slash = canon.rfind('/');
      canon.erase(slash == std::string::npos ? 0 : slash);
    } else if (len == 1 && seg[0] == '.') {
      // Current-directory segment; skip so "/./Books" stays allowed while "/.hidden" is caught below.
    } else {
      const char* first = seg;
      const char* last = seg + len;
      while (first < last && *first == ' ') first++;
      while (last > first && (last[-1] == '.' || last[-1] == ' ')) last--;
      if (first < last) {
        canon += '/';
        canon.append(first, static_cast<size_t>(last - first));
      } else {
        // Segment was only dots/spaces (e.g. "..." or " . ") — treat as hidden/unsafe.
        return true;
      }
    }
    seg += len;
  }

  for (size_t pos = 0; pos < canon.size();) {
    while (pos < canon.size() && canon[pos] == '/') pos++;
    if (pos >= canon.size()) break;
    size_t slash = canon.find('/', pos);
    if (slash == std::string::npos) slash = canon.size();
    if (isHiddenSegment(canon.c_str() + pos, slash - pos)) return true;
    pos = slash;
  }
  return false;
}

// A plugin-supplied path (web request or device.json): absolute, no parent
// refs, not a credential store.
inline bool isPluginPath(const std::string& p) {
  return p.size() > 1 && p[0] == '/' && p.find("..") == std::string::npos && !isSensitivePath(p.c_str());
}

}  // namespace protectedpaths
