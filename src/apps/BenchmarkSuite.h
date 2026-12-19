#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace bench {

enum class CheckStatus : uint8_t {
  Pending = 0,
  Pass = 1,
  Warn = 2,
  Fail = 3,
  Skipped = 4,
};

inline const char* statusTag(const CheckStatus s) {
  switch (s) {
    case CheckStatus::Pass:
      return "PASS";
    case CheckStatus::Warn:
      return "WARN";
    case CheckStatus::Fail:
      return "FAIL";
    case CheckStatus::Skipped:
      return "N/A";
    case CheckStatus::Pending:
    default:
      return "---";
  }
}

struct TimingStats {
  uint32_t count = 0;
  uint32_t lastMs = 0;
  uint32_t minMs = 0;
  uint32_t maxMs = 0;
  uint64_t sumMs = 0;

  void reset() {
    count = 0;
    lastMs = 0;
    minMs = 0;
    maxMs = 0;
    sumMs = 0;
  }

  void record(const uint32_t ms) {
    lastMs = ms;
    if (count == 0) {
      minMs = ms;
      maxMs = ms;
    } else {
      if (ms < minMs) minMs = ms;
      if (ms > maxMs) maxMs = ms;
    }
    sumMs += ms;
    count++;
  }

  uint32_t avgMs() const { return (count > 0) ? static_cast<uint32_t>((sumMs + count / 2u) / count) : 0u; }

  uint32_t hzTenths() const {
    const uint32_t avg = avgMs();
    return (avg > 0u) ? (10000u / avg) : 0u;
  }

  uint32_t lastHzTenths() const { return (lastMs > 0u) ? (10000u / lastMs) : 0u; }
};

// 4x4 ordered Bayer threshold matrix (0..15) in flash for 17-step (0..16) grayscale halftoning.
constexpr uint8_t kBayer4x4[4][4] = {
    {0, 8, 2, 10},
    {12, 4, 14, 6},
    {3, 11, 1, 9},
    {15, 7, 13, 5},
};

// darkness0to16: 0 = pure white, 16 = pure black.
constexpr bool bayer4x4Black(const int x, const int y, const int darkness0to16) {
  if (darkness0to16 <= 0) return false;
  if (darkness0to16 >= 16) return true;
  return darkness0to16 > static_cast<int>(kBayer4x4[y & 3][x & 3]);
}

// Map horizontal position [0, span) to 4-level grayscale (0 = Black, 1 = Dark, 2 = Light, 3 = White).
constexpr uint8_t gradientToGray4(const int pos, const int span) {
  if (span <= 1) return 0u;
  const int clamped = std::clamp(pos, 0, span - 1);
  return static_cast<uint8_t>((clamped * 4) / span);
}

// Map horizontal position [0, span) smoothly to 0..16 Bayer darkness (0 = White, 16 = Black).
constexpr int gradientToBayer16(const int pos, const int span) {
  if (span <= 1) return 16;
  const int clamped = std::clamp(pos, 0, span - 1);
  return (clamped * 16 + (span - 1) / 2) / (span - 1);
}

constexpr uint32_t fragmentationPct(const size_t freeBytes, const size_t largestBlockBytes) {
  if (freeBytes == 0) return 100u;
  if (largestBlockBytes >= freeBytes) return 0u;
  return static_cast<uint32_t>(((freeBytes - largestBlockBytes) * 100ull) / freeBytes);
}

// Compute KiB/s throughput safely in 64-bit integer arithmetic.
constexpr uint32_t throughputKbps(const uint32_t bytes, const uint32_t elapsedUs) {
  if (bytes == 0u || elapsedUs == 0u) return 0u;
  return static_cast<uint32_t>((static_cast<uint64_t>(bytes) * 1000000ull) / (1024ull * elapsedUs));
}

// Compute megapixels/sec in tenths (e.g. 425 -> 42.5 MP/s).
constexpr uint32_t drawMpixTenths(const uint32_t pixels, const uint32_t elapsedUs) {
  if (pixels == 0u || elapsedUs == 0u) return 0u;
  return static_cast<uint32_t>((static_cast<uint64_t>(pixels) * 10ull) / elapsedUs);
}

// Deterministic non-repeating byte pattern for SD write/read-back integrity verification.
constexpr uint8_t diagPatternByte(const uint32_t index) {
  return static_cast<uint8_t>(((index * 73u) + 0x5Au) ^ (index >> 3));
}

struct DiagReport {
  bool hasRun = false;

  // Refresh benchmark results
  bool turboSupported = false;
  uint32_t turboAvgMs = 0;
  uint32_t turboHzTenths = 0;
  uint32_t fastAvgMs = 0;
  uint32_t fastHzTenths = 0;
  uint32_t halfMs = 0;
  uint32_t fullMs = 0;
  bool graySupported = false;
  uint32_t grayMs = 0;

  // Graphics CPU/RAM throughput
  uint32_t fillUs = 0;
  uint32_t fillMpixTenths = 0;
  uint32_t ditherUs = 0;
  uint32_t textUs = 0;

  // SD card integrity & I/O speed
  uint32_t sdWriteKbps = 0;
  uint32_t sdReadKbps = 0;
  uint32_t sdMaxStallMs = 0;
  uint32_t sdTestKb = 0;

  // Sensor & subsystem snapshots
  int32_t imuMagMilliG = 0;
  uint16_t batteryPct = 0;
  uint32_t freeHeapKb = 0;
  uint32_t maxBlockKb = 0;
  uint32_t heapFragPct = 0;

  CheckStatus displayStatus = CheckStatus::Pending;
  CheckStatus heapStatus = CheckStatus::Pending;
  CheckStatus sdStatus = CheckStatus::Pending;
  CheckStatus powerStatus = CheckStatus::Pending;
  CheckStatus rtcStatus = CheckStatus::Pending;
  CheckStatus imuStatus = CheckStatus::Pending;

  static CheckStatus evaluateHeap(const size_t freeBytes, const size_t largestBlockBytes) {
    if (freeBytes < 24u * 1024u || largestBlockBytes < 8u * 1024u) return CheckStatus::Fail;
    if (freeBytes < 44u * 1024u || largestBlockBytes < 16u * 1024u) return CheckStatus::Warn;
    return CheckStatus::Pass;
  }

  static CheckStatus evaluateImuMagnitudeMilliG(const int32_t magMilliG) {
    return (magMilliG >= 700 && magMilliG <= 1350) ? CheckStatus::Pass : CheckStatus::Warn;
  }

  static CheckStatus evaluatePower(const uint16_t batteryPct, const bool usbConnected) {
    if (usbConnected || batteryPct >= 15u) return CheckStatus::Pass;
    return CheckStatus::Warn;
  }

  static CheckStatus evaluateSdCard(const bool ioOk, const uint32_t writeKbps, const uint32_t maxStallMs) {
    if (!ioOk) return CheckStatus::Fail;
    if (maxStallMs >= 250u || writeKbps < 100u) return CheckStatus::Warn;
    return CheckStatus::Pass;
  }

  int countByStatus(const CheckStatus target) const {
    const CheckStatus all[6] = {displayStatus, heapStatus, sdStatus, powerStatus, rtcStatus, imuStatus};
    return static_cast<int>(std::count(all, all + 6, target));
  }

  const char* overallVerdict() const {
    if (!hasRun) return "READY TO RUN";
    if (countByStatus(CheckStatus::Fail) > 0) return "FAILURES DETECTED";
    if (countByStatus(CheckStatus::Warn) > 0) return "PASS WITH WARNINGS";
    return "ALL CHECKS PASSED";
  }
};

}  // namespace bench
