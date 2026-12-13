#pragma once

#include <ctype.h>
#include <string.h>

#include <string>

namespace webdav {

// Trim leading spaces and trailing dots/spaces from a single FAT path segment
// (mirrors SdFat's filename normalization and ProtectedPaths.h).
inline std::string trimFatSegment(const char* seg, size_t len) {
  const char* first = seg;
  const char* last = seg + len;
  while (first < last && *first == ' ') first++;
  while (last > first && (last[-1] == '.' || last[-1] == ' ')) last--;
  return std::string(first, static_cast<size_t>(last - first));
}

// Canonicalize a path the way SdFat resolves it on FAT32:
// resolves //, /./, .., trims leading spaces & trailing dots/spaces per segment,
// and optionally lowercases ASCII when caseInsensitive is true.
inline std::string canonicalizeFatPath(const char* path, const bool caseInsensitive = true) {
  if (!path || !path[0]) return "/";
  std::string out;
  out.reserve(strlen(path) + 1);
  for (const char* seg = path; *seg;) {
    while (*seg == '/') seg++;
    if (!*seg) break;
    const char* end = strchr(seg, '/');
    const size_t len = end ? static_cast<size_t>(end - seg) : strlen(seg);
    if (len == 2 && seg[0] == '.' && seg[1] == '.') {
      const size_t slash = out.rfind('/');
      out.erase(slash == std::string::npos ? 0 : slash);
    } else if (len == 1 && seg[0] == '.') {
      // current directory
    } else {
      std::string clean = trimFatSegment(seg, len);
      if (!clean.empty()) {
        out.push_back('/');
        if (caseInsensitive) {
          for (char& c : clean) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
        }
        out += clean;
      }
    }
    seg += len;
  }
  return out.empty() ? "/" : out;
}

// True when two paths resolve to the exact same FAT32 directory entry
// (e.g. "/Books/book.epub", "/Books/Book.epub", "/Books/book.epub.").
inline bool isSameFatPath(const char* a, const char* b) {
  return canonicalizeFatPath(a, true) == canonicalizeFatPath(b, true);
}

// True when two paths have identical trimmed spelling including letter case
// (e.g. "/Books/book.epub" vs "/Books/book.epub." — no case change needed).
inline bool isSameTrimmedCaseSensitive(const char* a, const char* b) {
  return canonicalizeFatPath(a, false) == canonicalizeFatPath(b, false);
}

// True when candidatePath lies inside parentPath's subtree on FAT32
// (e.g. parent="/Books", candidate="/BOOKS/sub/Books" or "/Books./sub").
inline bool isSubtreePath(const char* parentPath, const char* candidatePath) {
  const std::string parent = canonicalizeFatPath(parentPath, true);
  const std::string cand = canonicalizeFatPath(candidatePath, true);
  if (parent == "/" || cand.size() <= parent.size()) return false;
  return cand.compare(0, parent.size(), parent) == 0 && cand[parent.size()] == '/';
}

}  // namespace webdav
