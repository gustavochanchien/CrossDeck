#pragma once

#include <cstddef>
#include <cstdint>

namespace QrUtils {

// ISO/IEC 18004 byte-mode capacities at Error Correction Level L (ECC_LOW)
// for QR versions 1 through 40.
// Derived directly from:
//   dataCodewords = floor(NUM_RAW_DATA_MODULES[v-1] / 8) - ECC_LOW_CODEWORDS[v-1]
//   headerBits    = 4 + (v <= 9 ? 8 : 16)
//   byteCapacity  = floor((dataCodewords * 8 - headerBits) / 8)
inline constexpr uint8_t MIN_QR_VERSION = 1;
inline constexpr uint8_t MAX_QR_VERSION = 40;
inline constexpr uint16_t ECC_LOW_BYTE_CAPACITY[MAX_QR_VERSION] = {
    17,   32,   53,   78,   106,  134,  154,  192,  230,  271,   // v1..v10
    321,  367,  425,  458,  520,  586,  644,  718,  792,  858,   // v11..v20
    929,  1003, 1091, 1171, 1273, 1367, 1465, 1528, 1628, 1732,  // v21..v30
    1840, 1952, 2068, 2188, 2303, 2431, 2563, 2699, 2809, 2953,  // v31..v40
};

inline constexpr size_t MAX_QR_BYTE_CAPACITY = ECC_LOW_BYTE_CAPACITY[MAX_QR_VERSION - 1];  // 2953 bytes (v40, ECC_LOW)
inline constexpr size_t DEFAULT_QR_EXPORT_CHUNK_BYTES = 256;  // Fits cleanly inside Version 10 (271 B)
inline constexpr size_t MAX_WASM_QR_BYTES = 512;              // Fits cleanly inside Version 15 (520 B)

// Returns the ECC_LOW byte-mode capacity for a QR version (1..40), or 0 if out of range.
constexpr uint16_t maxBytesForVersion(const uint8_t version) {
  if (version < MIN_QR_VERSION || version > MAX_QR_VERSION) {
    return 0;
  }
  return ECC_LOW_BYTE_CAPACITY[version - 1];
}

// Returns the smallest QR version (1..maxVersion) whose ECC_LOW byte-mode capacity
// fits `byteLen`, or 0 if `byteLen == 0` or exceeds `maxBytesForVersion(maxVersion)`.
constexpr uint8_t selectVersionForBytes(const size_t byteLen, const uint8_t maxVersion = MAX_QR_VERSION) {
  if (byteLen == 0 || maxVersion < MIN_QR_VERSION) {
    return 0;
  }
  const uint8_t cappedMax = (maxVersion > MAX_QR_VERSION) ? MAX_QR_VERSION : maxVersion;
  for (uint8_t v = MIN_QR_VERSION; v <= cappedMax; ++v) {
    if (byteLen <= ECC_LOW_BYTE_CAPACITY[v - 1]) {
      return v;
    }
  }
  return 0;
}

}  // namespace QrUtils
