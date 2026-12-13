#pragma once

// Pure path helpers for on-device file moves (File Browser "Move to Folder" and
// its folder picker). Header-only and SD-free so host tests cover them.
// The join/inside rules follow yokki-vans/InkPointX
// src/activities/home/FileBrowserActivity.cpp (dev branch), adapted under the
// MIT License.

#include <string>
#include <string_view>

namespace book_path {

// Last path component ("/Books/a.epub" -> "a.epub"; "/Books/" -> "Books").
inline std::string baseName(std::string_view path) {
  while (path.size() > 1 && path.back() == '/') path.remove_suffix(1);
  const size_t slash = path.find_last_of('/');
  return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

// "/Books" + "a.epub" -> "/Books/a.epub"; "/" + "a.epub" -> "/a.epub".
inline std::string joinPath(std::string_view directory, std::string_view name) {
  std::string out(directory.empty() ? std::string_view("/") : directory);
  if (out.back() != '/') out += '/';
  while (!name.empty() && name.front() == '/') name.remove_prefix(1);
  out.append(name);
  return out;
}

// Folder that holds `path` ("/Books/a.epub" -> "/Books"; "/a.epub" -> "/").
inline std::string parentPath(std::string_view path) {
  while (path.size() > 1 && path.back() == '/') path.remove_suffix(1);
  const size_t slash = path.find_last_of('/');
  if (slash == std::string_view::npos || slash == 0) return "/";
  return std::string(path.substr(0, slash));
}

// Trailing slashes dropped, so "/Books/" and "/Books" compare equal.
inline std::string normalizeDirectory(std::string_view directory) {
  if (directory.empty()) return "/";
  while (directory.size() > 1 && directory.back() == '/') directory.remove_suffix(1);
  return std::string(directory);
}

// Where moving `sourcePath` into `destinationDirectory` puts it.
inline std::string moveDestination(std::string_view sourcePath, std::string_view destinationDirectory) {
  return joinPath(normalizeDirectory(destinationDirectory), baseName(sourcePath));
}

// True when the move would leave the file where it already is.
inline bool isSameFolder(std::string_view sourcePath, std::string_view destinationDirectory) {
  return parentPath(sourcePath) == normalizeDirectory(destinationDirectory);
}

// True when `path` is `directory` itself or lies below it. A folder cannot be
// moved into itself or one of its own subfolders.
inline bool isPathInside(std::string_view path, std::string_view directory) {
  const std::string dir = normalizeDirectory(directory);
  const std::string p = normalizeDirectory(path);
  if (dir == "/") return true;
  return p == dir || (p.size() > dir.size() && p.compare(0, dir.size(), dir) == 0 && p[dir.size()] == '/');
}

// Folders the move picker never offers: OS state and the FAT system folder.
// Matched case-insensitively because FAT names are.
inline bool isSystemFolderName(std::string_view name) {
  const auto equalsIgnoreCase = [](std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++) {
      char x = a[i];
      char y = b[i];
      if (x >= 'A' && x <= 'Z') x = static_cast<char>(x - 'A' + 'a');
      if (y >= 'A' && y <= 'Z') y = static_cast<char>(y - 'A' + 'a');
      if (x != y) return false;
    }
    return true;
  };
  return equalsIgnoreCase(name, ".crosspoint") || equalsIgnoreCase(name, ".crossink") ||
         equalsIgnoreCase(name, "System Volume Information");
}

}  // namespace book_path
