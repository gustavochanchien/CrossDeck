#pragma once

#include <string>
#include <string_view>

namespace FsHelpers {
inline std::string decodeUriEscapes(const std::string& path) { return path; }
inline std::string normalisePath(const std::string& path) { return path; }
inline bool hasTxtExtension(std::string_view name) { return name.ends_with(".txt"); }
inline bool hasMarkdownExtension(std::string_view name) { return name.ends_with(".md"); }
inline bool hasPlainTextCodeExtension(std::string_view name) {
  return name.ends_with(".json") || name.ends_with(".csv") || name.ends_with(".log") || name.ends_with(".lua") ||
         name.ends_with(".ini") || name.ends_with(".yaml") || name.ends_with(".yml") || name.ends_with(".xml") ||
         name.ends_with(".cfg") || name.ends_with(".conf");
}
}  // namespace FsHelpers
