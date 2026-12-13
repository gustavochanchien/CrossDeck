#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>

#include "util/QrCapacity.h"

namespace apps {

// Split an arbitrary UTF-8 string into phone-scannable QR payloads.
// - Single-page payloads (<= maxChunkBytes) are emitted verbatim with zero wrapper.
// - Multi-page payloads are prefixed with "CIQR:<page>/<total>\n" while staying <= maxChunkBytes
//   and never splitting inside a multi-byte UTF-8 sequence.
inline std::vector<std::string> chunkQrPayload(const std::string& payload,
                                               const size_t maxChunkBytes = QrUtils::DEFAULT_QR_EXPORT_CHUNK_BYTES) {
  std::vector<std::string> out;
  if (payload.empty()) {
    return out;
  }
  const size_t limit = std::max<size_t>(64, maxChunkBytes);
  if (payload.size() <= limit) {
    out.push_back(payload);
    return out;
  }

  // Reserve 16 bytes for "CIQR:9999/9999\n" header so every page stays cleanly under Version 10 capacity (271 B).
  const size_t bodyCap = limit > 16 ? (limit - 16) : 48;
  std::vector<std::string> slices;
  size_t pos = 0;
  while (pos < payload.size()) {
    size_t end = std::min(payload.size(), pos + bodyCap);
    // Back up off UTF-8 continuation bytes (10xxxxxx) so we never split a codepoint.
    if (end < payload.size()) {
      size_t adjusted = end;
      while (adjusted > pos && (static_cast<unsigned char>(payload[adjusted]) & 0xC0u) == 0x80u) {
        --adjusted;
      }
      if (adjusted > pos) {
        end = adjusted;
      }
    }
    slices.push_back(payload.substr(pos, end - pos));
    pos = end;
  }

  const size_t total = slices.size();
  out.reserve(total);
  for (size_t i = 0; i < total; ++i) {
    char header[24];
    std::snprintf(header, sizeof(header), "CIQR:%u/%u\n", static_cast<unsigned>(i + 1), static_cast<unsigned>(total));
    out.push_back(std::string(header) + slices[i]);
  }
  return out;
}

}  // namespace apps
