#pragma once

#include <cctype>
#include <cstddef>
#include <cstring>
#include <string>
#include <string_view>

namespace file_browser_safety {

// FAT32 LFN allows up to 255 UTF-16 code units, which expands to at most 765 bytes in UTF-8 (+ NUL).
constexpr size_t MAX_FAT_UTF8_NAME_BUF = 768;

inline std::string normalizePath(std::string_view raw) {
  std::string out;
  out.reserve(raw.size() + 1);
  bool prevSlash = false;
  for (const char c : raw) {
    if (c == '/') {
      if (!prevSlash) out.push_back('/');
      prevSlash = true;
    } else {
      out.push_back(c);
      prevSlash = false;
    }
  }
  if (out.empty() || out[0] != '/') {
    out.insert(out.begin(), '/');
  }
  while (out.size() > 1 && out.back() == '/') {
    out.pop_back();
  }
  return out;
}

inline bool isValidDirEntryName(const char* name) {
  if (!name || name[0] == '\0') return false;
  if (std::strcmp(name, ".") == 0 || std::strcmp(name, "..") == 0) return false;
  for (const char* p = name; *p != '\0'; ++p) {
    if (*p == '/' || *p == '\\') return false;
  }
  return true;
}

inline bool equalsIgnoreCase(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

// Returns true for root "/" and firmware-owned / system directories that must never
// be deleted from the on-device file browser.
inline bool isProtectedFirmwarePath(std::string_view rawPath) {
  const std::string norm = normalizePath(rawPath);
  if (norm == "/") return true;
  // Extract first path segment after leading '/'
  const size_t slash = norm.find('/', 1);
  const std::string_view firstSeg =
      (slash == std::string::npos) ? std::string_view(norm).substr(1) : std::string_view(norm).substr(1, slash - 1);
  return equalsIgnoreCase(firstSeg, ".crosspoint") || equalsIgnoreCase(firstSeg, ".crossink") ||
         equalsIgnoreCase(firstSeg, "System Volume Information");
}

// Validates and resolves a file-browser entry selected for deletion.
// Returns false for blank names, "/", ".", "..", paths equal to or an ancestor of
// currentBasePath, or protected firmware directories.
inline bool resolveDeleteTarget(std::string_view currentBasePath, std::string_view entry, std::string& resolvedOut) {
  resolvedOut.clear();
  if (entry.empty()) return false;
  std::string_view stripped = entry;
  if (stripped.back() == '/') {
    stripped.remove_suffix(1);
  }
  if (stripped.empty()) return false;
  std::string nameStr(stripped);
  if (!isValidDirEntryName(nameStr.c_str())) return false;

  const std::string normBase = normalizePath(currentBasePath);
  const std::string joined = (normBase == "/") ? ("/" + nameStr) : (normBase + "/" + nameStr);
  const std::string target = normalizePath(joined);

  if (target == "/" || target == normBase) return false;
  if (normBase.size() > target.size() && normBase.compare(0, target.size(), target) == 0 &&
      normBase[target.size()] == '/') {
    return false;
  }
  if (isProtectedFirmwarePath(target)) return false;

  resolvedOut = target;
  return true;
}

inline std::string formatFolderDeleteSubtitle(std::string_view displayName, const size_t totalItems,
                                              const size_t hiddenItems, const bool capped) {
  std::string out(displayName);
  if (totalItems == 0) {
    out += " (empty)";
    return out;
  }
  out += " (";
  out += std::to_string(totalItems);
  if (capped) out += "+";
  out += (totalItems == 1 && !capped) ? " item" : " items";
  if (hiddenItems > 0) {
    out += ", ";
    out += std::to_string(hiddenItems);
    out += " hidden";
  }
  out += ")";
  return out;
}

}  // namespace file_browser_safety
