#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

namespace bounded_list {

constexpr size_t MAX_SIBLING_IMAGES = 256;
constexpr size_t MAX_SIBLING_BYTES = 16 * 1024;

constexpr size_t MAX_BROWSER_ENTRIES = 512;
constexpr size_t MAX_BROWSER_BYTES = 32 * 1024;

// Collects directory entries within strict count and heap-byte ceilings so
// multi-thousand-file folders never trigger a bare-new OOM abort on ESP32-C3.
struct BoundedListCollector {
  size_t maxEntries = 256;
  size_t maxTotalBytes = 16 * 1024;
  size_t totalSeen = 0;
  size_t bytesUsed = 0;
  bool truncated = false;

  bool tryPush(std::vector<std::string>& out, std::string entry) {
    ++totalSeen;
    const size_t cost = entry.size() + 1;
    if (out.size() >= maxEntries || bytesUsed + cost > maxTotalBytes) {
      truncated = true;
      return false;
    }
    bytesUsed += cost;
    out.push_back(std::move(entry));
    return true;
  }

  // Ensures a required entry (such as the currently opened image) is present
  // even if the folder exceeded maxEntries before it was encountered.
  void ensureRequired(std::vector<std::string>& out, const std::string& required) {
    if (required.empty()) return;
    if (std::find(out.begin(), out.end(), required) != out.end()) return;
    if (!out.empty() && (out.size() >= maxEntries || bytesUsed + required.size() + 1 > maxTotalBytes)) {
      bytesUsed -= std::min(bytesUsed, out.back().size() + 1);
      out.pop_back();
    }
    bytesUsed += required.size() + 1;
    out.push_back(required);
  }
};

}  // namespace bounded_list
