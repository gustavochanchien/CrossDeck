// Adapted from InkPointX lib/Serialization/CacheIntegrity.h
// (https://github.com/yokki-vans/InkPointX, branch dev) under the MIT License.
// See licenses/borrowed-code.txt.
#pragma once

#include <HalStorage.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace cache_integrity {

inline constexpr uint64_t FNV1A_OFFSET_BASIS = 14695981039346656037ull;
inline constexpr uint64_t FNV1A_PRIME = 1099511628211ull;

inline uint64_t mixBytes(uint64_t hash, const void* data, const size_t length) {
  const auto* bytes = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < length; ++i) {
    hash ^= bytes[i];
    hash *= FNV1A_PRIME;
  }
  return hash;
}

// std::hash is implementation-defined, so a toolchain upgrade may change it.
// New cache formats use this explicit FNV-1a hash so their keys stay stable.
// Existing EPUB/XTC/clipping/sleep keys keep std::hash: switching them would
// orphan every user's cache, clippings and reading progress.
inline uint64_t stablePathHash(const std::string_view value) {
  return mixBytes(FNV1A_OFFSET_BASIS, value.data(), value.size());
}

struct SourceFingerprint {
  uint64_t size = 0;
  uint64_t sampleHash = 0;

  bool operator==(const SourceFingerprint& other) const { return size == other.size && sampleHash == other.sampleHash; }
};

// Hash 1 KB samples from the start, middle and end of a file, plus its size.
// This catches same-size replacements (an edited book copied over the old one,
// or an upload whose timestamp the device cannot set) without a full sequential
// read on every open, which would be slow on SD cards. Offsets are mixed into
// the hash so identical chunks at different positions cannot cancel out.
inline bool fingerprintFile(const std::string& path, SourceFingerprint& result) {
  HalFile file;
  if (!Storage.openFileForRead("CFP", path, file)) return false;

  result = {};
  result.size = file.fileSize64();
  uint64_t hash = mixBytes(FNV1A_OFFSET_BASIS, &result.size, sizeof(result.size));

  constexpr uint64_t SAMPLE_BYTES = 1024;
  const std::array<uint64_t, 3> offsets = {
      0,
      result.size > SAMPLE_BYTES ? (result.size - SAMPLE_BYTES) / 2 : 0,
      result.size > SAMPLE_BYTES ? result.size - SAMPLE_BYTES : 0,
  };
  // 256 bytes keeps the stack small; the three samples are read in four chunks each.
  uint8_t buffer[256];
  uint64_t previousOffset = UINT64_MAX;
  for (const uint64_t offset : offsets) {
    if (offset == previousOffset) continue;
    previousOffset = offset;
    if (!file.seek64(offset)) {
      file.close();
      return false;
    }
    hash = mixBytes(hash, &offset, sizeof(offset));
    size_t remaining = static_cast<size_t>(std::min<uint64_t>(SAMPLE_BYTES, result.size - offset));
    while (remaining > 0) {
      const size_t requested = std::min(remaining, sizeof(buffer));
      const int read = file.read(buffer, requested);
      if (read != static_cast<int>(requested)) {
        file.close();
        return false;
      }
      hash = mixBytes(hash, buffer, requested);
      remaining -= requested;
    }
  }
  file.close();
  result.sampleHash = hash;
  return true;
}

}  // namespace cache_integrity
