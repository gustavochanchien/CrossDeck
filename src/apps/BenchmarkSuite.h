#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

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

// Map raw accelerometer X/Y (milli-G) to spirit-level bullseye offsets in portrait screen
// coordinates (+x right, +y down). Rotates the X3 PCB frame 90 deg CW ((dx, dy) -> (-dy, dx)
// from the prior (ax, -ay) mapping) so upright portrait (ax = -1000, ay = 0) places the dot
// straight UP at (0, -maxOffset).
constexpr void mapImuBullseye(const int32_t axMilliG, const int32_t ayMilliG, const int maxOffset, int& outDx,
                              int& outDy) {
  if (maxOffset <= 0) {
    outDx = 0;
    outDy = 0;
    return;
  }
  outDx = std::clamp<int>(static_cast<int>((static_cast<int64_t>(ayMilliG) * maxOffset) / 1000), -maxOffset, maxOffset);
  outDy = std::clamp<int>(static_cast<int>((static_cast<int64_t>(axMilliG) * maxOffset) / 1000), -maxOffset, maxOffset);
}

// --- Automated Battery Life, Multi-Stage Power Study & Health Profile ---

constexpr const char* kPowerProfilePath = "/.crossink/power_profile.json";
constexpr const char* kBatteryBenchPath = "/.crossink/battery_bench.json";

enum class BatteryProfile : uint8_t {
  FullPowerStudy = 0,
  PageTurnsRead = 1,
  WifiDownload = 2,
  BleDrain = 3,
  IdleFrontlight = 4,
};

constexpr int kBatteryProfileCount = 5;

enum class StudyStage : uint8_t {
  Idle = 0,
  Ble = 1,
  PageTurns = 2,
  WifiIdle = 3,
  WifiDownload = 4,
};

constexpr int kStudyStageCount = 5;
constexpr uint32_t kStudySettleMs = 10000u;
constexpr uint32_t kStudyWifiSagDelayMs = 3000u;

enum class StudyStageDuration : uint8_t {
  Min3 = 0,
  Min5 = 1,
  Min10 = 2,
};

constexpr int kStudyDurationCount = 3;

enum class BatteryStopTarget : uint8_t {
  Floor20 = 0,
  Drop5 = 1,
  Drop10 = 2,
  Duration15m = 3,
};

constexpr int kBatteryStopTargetCount = 4;
constexpr uint16_t kBatteryFloorPct = 20u;
constexpr uint32_t kBatteryDuration15mSec = 900u;

inline const char* batteryProfileName(const BatteryProfile p) {
  switch (p) {
    case BatteryProfile::FullPowerStudy:
      return "Full Power Study (Auto)";
    case BatteryProfile::PageTurnsRead:
      return "Page Turns (Read 15s)";
    case BatteryProfile::WifiDownload:
      return "Wi-Fi Download";
    case BatteryProfile::BleDrain:
      return "BLE Radio";
    case BatteryProfile::IdleFrontlight:
    default:
      return "Idle / Frontlight";
  }
}

inline const char* batteryProfileShort(const BatteryProfile p) {
  switch (p) {
    case BatteryProfile::FullPowerStudy:
      return "POWER STUDY";
    case BatteryProfile::PageTurnsRead:
      return "READ 15S";
    case BatteryProfile::WifiDownload:
      return "WI-FI DL";
    case BatteryProfile::BleDrain:
      return "BLE RADIO";
    case BatteryProfile::IdleFrontlight:
    default:
      return "IDLE/LIGHT";
  }
}

inline const char* studyStageName(const StudyStage s) {
  switch (s) {
    case StudyStage::Idle:
      return "Idle Baseline";
    case StudyStage::PageTurns:
      return "Page Turns (2s)";
    case StudyStage::Ble:
      return "BLE Radio";
    case StudyStage::WifiIdle:
      return "Wi-Fi Idle";
    case StudyStage::WifiDownload:
    default:
      return "Wi-Fi Download";
  }
}

constexpr uint32_t studyStageDurationSec(const StudyStageDuration d) {
  switch (d) {
    case StudyStageDuration::Min3:
      return 180u;
    case StudyStageDuration::Min5:
      return 300u;
    case StudyStageDuration::Min10:
    default:
      return 600u;
  }
}

inline const char* studyStageDurationName(const StudyStageDuration d) {
  switch (d) {
    case StudyStageDuration::Min3:
      return "3m/stage (~15m)";
    case StudyStageDuration::Min5:
      return "5m/stage (~25m)";
    case StudyStageDuration::Min10:
    default:
      return "10m/stage (~50m)";
  }
}

constexpr uint32_t batteryProfileIntervalMs(const BatteryProfile p) {
  switch (p) {
    case BatteryProfile::FullPowerStudy:
      return 2000u;
    case BatteryProfile::PageTurnsRead:
      return 15000u;
    case BatteryProfile::WifiDownload:
      return 2500u;
    case BatteryProfile::BleDrain:
      return 15000u;
    case BatteryProfile::IdleFrontlight:
    default:
      return 60000u;
  }
}

constexpr bool batteryProfileIsPageTurns(const BatteryProfile p) { return p == BatteryProfile::PageTurnsRead; }

inline const char* batteryStopTargetName(const BatteryStopTarget t) {
  switch (t) {
    case BatteryStopTarget::Floor20:
      return "To 20%";
    case BatteryStopTarget::Drop5:
      return "-5% Drop";
    case BatteryStopTarget::Drop10:
      return "-10% Drop";
    case BatteryStopTarget::Duration15m:
    default:
      return "15 min";
  }
}

constexpr uint16_t batteryDropPct(const uint16_t startPct, const uint16_t curPct) {
  return (startPct > curPct) ? static_cast<uint16_t>(startPct - curPct) : 0u;
}

constexpr uint16_t batteryDropMv(const uint16_t startMv, const uint16_t curMv) {
  return (startMv > curMv) ? static_cast<uint16_t>(startMv - curMv) : 0u;
}

// Universal 1S Li-ion / LiPo OCV slope (mV per 1% SoC) by operating voltage band.
// Above 4.11V (99-100%), fresh-off-charger surface charge drops steeply (~18 mV/%).
constexpr uint32_t batteryBandMvPerPct(const uint16_t avgMv) {
  if (avgMv >= 4110u) return 18u;
  if (avgMv >= 4050u) return 12u;
  if (avgMv >= 3920u) return 7u;
  if (avgMv >= 3740u) return 5u;
  if (avgMv >= 3650u) return 8u;
  return 12u;
}

// Drain rate in tenths of %/hour (e.g. 125 => 12.5 %/hr).
constexpr uint32_t batteryDrainPctPerHrTenths(const uint16_t startPct, const uint16_t curPct,
                                              const uint32_t elapsedSec) {
  const uint16_t drop = batteryDropPct(startPct, curPct);
  if (drop == 0u || elapsedSec == 0u) return 0u;
  return static_cast<uint32_t>((static_cast<uint64_t>(drop) * 36000ull + elapsedSec / 2u) / elapsedSec);
}

// Voltage drain rate in mV/hour.
constexpr uint32_t batteryDrainMvPerHr(const uint16_t startMv, const uint16_t curMv, const uint32_t elapsedSec) {
  const uint16_t drop = batteryDropMv(startMv, curMv);
  if (drop == 0u || elapsedSec == 0u) return 0u;
  return static_cast<uint32_t>((static_cast<uint64_t>(drop) * 3600ull + elapsedSec / 2u) / elapsedSec);
}

// Stage drain rate in tenths of %/hour: uses direct SoC delta when >=1% dropped,
// otherwise derives from settled mV/hr using the 1S Li-ion band slope so short
// 3-minute stages still capture realistic subsystem drain rates.
constexpr uint32_t batteryStagePctPerHrTenths(const uint16_t startPct, const uint16_t endPct, const uint16_t startMv,
                                              const uint16_t endMv, const uint32_t elapsedSec) {
  if (elapsedSec == 0u) return 0u;
  if (batteryDropPct(startPct, endPct) >= 1u) {
    return batteryDrainPctPerHrTenths(startPct, endPct, elapsedSec);
  }
  const uint32_t mvHr = batteryDrainMvPerHr(startMv, endMv, elapsedSec);
  if (mvHr == 0u) return 0u;
  const uint16_t avgMv = static_cast<uint16_t>((static_cast<uint32_t>(startMv) + endMv) / 2u);
  const uint32_t mvPerPct = batteryBandMvPerPct(avgMv);
  return static_cast<uint32_t>((static_cast<uint64_t>(mvHr) * 10ull + mvPerPct / 2u) / mvPerPct);
}

// Page turns per 1% battery drop, in tenths (e.g. 473 => 47.3 turns/1%).
constexpr uint32_t batteryTurnsPerPctTenths(const uint32_t turns, const uint16_t startPct, const uint16_t curPct) {
  const uint16_t drop = batteryDropPct(startPct, curPct);
  if (drop == 0u || turns == 0u) return 0u;
  return static_cast<uint32_t>((static_cast<uint64_t>(turns) * 10ull + drop / 2u) / drop);
}

// Stage page turns per 1% (in tenths), falling back to mV-derived %/hr if <1% integer SoC drop occurred.
constexpr uint32_t batteryStageTurnsPerPctTenths(const uint32_t turns, const uint16_t startPct, const uint16_t endPct,
                                                 const uint16_t startMv, const uint16_t endMv,
                                                 const uint32_t elapsedSec) {
  if (turns == 0u || elapsedSec == 0u) return 0u;
  if (batteryDropPct(startPct, endPct) >= 1u) {
    return batteryTurnsPerPctTenths(turns, startPct, endPct);
  }
  const uint32_t pctHrT = batteryStagePctPerHrTenths(startPct, endPct, startMv, endMv, elapsedSec);
  if (pctHrT == 0u) return 0u;
  const uint64_t denom = static_cast<uint64_t>(elapsedSec) * static_cast<uint64_t>(pctHrT);
  return static_cast<uint32_t>((static_cast<uint64_t>(turns) * 360000ull + denom / 2ull) / denom);
}

// Projected hours for an 80% discharge window (100% -> 20%), in tenths (e.g. 66 => 6.6 h).
constexpr uint32_t batteryEstHours100to20Tenths(const uint16_t startPct, const uint16_t curPct,
                                                const uint32_t elapsedSec) {
  const uint16_t drop = batteryDropPct(startPct, curPct);
  if (drop == 0u || elapsedSec == 0u) return 0u;
  const uint64_t denom = static_cast<uint64_t>(drop) * 3600ull;
  return static_cast<uint32_t>((static_cast<uint64_t>(elapsedSec) * 800ull + denom / 2ull) / denom);
}

// Projected total page turns across an 80% discharge window (100% -> 20%).
constexpr uint32_t batteryEstTurns100to20(const uint32_t turns, const uint16_t startPct, const uint16_t curPct) {
  const uint16_t drop = batteryDropPct(startPct, curPct);
  if (drop == 0u || turns == 0u) return 0u;
  return static_cast<uint32_t>((static_cast<uint64_t>(turns) * 80ull + drop / 2u) / drop);
}

// Projected 100% -> 20% turns directly from turnsPerPctTenths (80% * (tenths / 10) = tenths * 8).
constexpr uint32_t batteryProfileEstTurns100to20(const uint32_t turnsPerPctTenths) { return turnsPerPctTenths * 8u; }

// Battery % consumed per 10 MB downloaded, in tenths of % (e.g. 14 => 1.4% / 10MB).
constexpr uint32_t batteryPctPer10MbTenths(const uint32_t wifiDlPctPerHrTenths, const uint32_t wifiDlAvgKbps) {
  if (wifiDlPctPerHrTenths == 0u || wifiDlAvgKbps == 0u) return 0u;
  const uint64_t denom = static_cast<uint64_t>(wifiDlAvgKbps) * 3600ull;
  return static_cast<uint32_t>((static_cast<uint64_t>(wifiDlPctPerHrTenths) * 10240ull + denom / 2ull) / denom);
}

// Evaluate automatic stop conditions. Always enforces USB plug-in guard and 20% floor.
constexpr bool batteryShouldStop(const BatteryStopTarget target, const uint16_t startPct, const uint16_t curPct,
                                 const uint32_t elapsedSec, const bool usbConnected, const char** outReason = nullptr) {
  if (usbConnected) {
    if (outReason) *outReason = "USB Plugged In";
    return true;
  }
  if (curPct > 0u && curPct <= kBatteryFloorPct) {
    if (outReason) *outReason = "20% Floor";
    return true;
  }
  const uint16_t drop = batteryDropPct(startPct, curPct);
  if (target == BatteryStopTarget::Drop5 && drop >= 5u) {
    if (outReason) *outReason = "-5% Reached";
    return true;
  }
  if (target == BatteryStopTarget::Drop10 && drop >= 10u) {
    if (outReason) *outReason = "-10% Reached";
    return true;
  }
  if (target == BatteryStopTarget::Duration15m && elapsedSec >= kBatteryDuration15mSec) {
    if (outReason) *outReason = "15m Complete";
    return true;
  }
  if (outReason) *outReason = "";
  return false;
}

// Per-device power & battery-health profile persisted on SD at /.crossink/power_profile.json.
struct DevicePowerProfile {
  bool valid = false;
  uint32_t epochSec = 0;
  uint32_t runCount = 0;
  uint16_t startPct = 0;
  uint16_t endPct = 0;
  uint16_t startMv = 0;
  uint16_t endMv = 0;

  uint32_t idleMvPerHr = 0;
  uint32_t idlePctPerHrTenths = 0;

  uint32_t pageTurnMvPerHr = 0;
  uint32_t pageTurnPctPerHrTenths = 0;
  uint32_t pageTurnsPerPctTenths = 0;

  uint32_t bleMvPerHr = 0;
  uint32_t blePctPerHrTenths = 0;

  uint32_t wifiIdleMvPerHr = 0;
  uint32_t wifiIdlePctPerHrTenths = 0;

  uint32_t wifiDlMvPerHr = 0;
  uint32_t wifiDlPctPerHrTenths = 0;
  uint32_t wifiDlAvgKbps = 0;

  // Battery health / internal resistance proxy: immediate loaded voltage drop (~3s after Wi-Fi TX starts)
  // plus device's own first-run baselines for longitudinal health tracking.
  uint16_t wifiSagMv = 0;
  uint16_t baselineSagMv = 0;
  uint32_t baselineTurnsPerPctTenths = 0;
};

// Preserve the device's first-run baselines across subsequent completed studies.
constexpr void mergePowerProfileBaseline(DevicePowerProfile& cur, const DevicePowerProfile& prev,
                                         const bool completedRun) {
  cur.baselineSagMv = (prev.valid && prev.baselineSagMv > 0u) ? prev.baselineSagMv : cur.wifiSagMv;
  cur.baselineTurnsPerPctTenths =
      (prev.valid && prev.baselineTurnsPerPctTenths > 0u) ? prev.baselineTurnsPerPctTenths : cur.pageTurnsPerPctTenths;
  const uint32_t prevRuns = prev.valid ? prev.runCount : 0u;
  cur.runCount = completedRun ? (prevRuns + 1u) : std::max<uint32_t>(prevRuns, 1u);
}

// Compute longitudinal battery health % (0..100) comparing current internal resistance sag
// and page-turns-per-% against the device's own first-run baseline.
constexpr uint16_t computeBatteryHealthPct(const DevicePowerProfile& p) {
  if (!p.valid || p.runCount <= 1u) return 100u;
  uint32_t sum = 0u;
  uint32_t parts = 0u;
  if (p.baselineSagMv >= 10u && p.wifiSagMv > 0u) {
    const uint32_t sagPct = std::clamp<uint32_t>(
        static_cast<uint32_t>((static_cast<uint64_t>(p.baselineSagMv) * 100ull + p.wifiSagMv / 2u) / p.wifiSagMv), 0u,
        100u);
    sum += sagPct;
    parts++;
  }
  if (p.baselineTurnsPerPctTenths > 0u && p.pageTurnsPerPctTenths > 0u) {
    const uint32_t turnsPct =
        std::clamp<uint32_t>(static_cast<uint32_t>((static_cast<uint64_t>(p.pageTurnsPerPctTenths) * 100ull +
                                                    p.baselineTurnsPerPctTenths / 2u) /
                                                   p.baselineTurnsPerPctTenths),
                             0u, 100u);
    sum += turnsPct;
    parts++;
  }
  if (parts == 0u) return 100u;
  return static_cast<uint16_t>((sum + parts / 2u) / parts);
}

namespace detail {

inline bool parseJsonUint(const char* json, const char* key, uint32_t& val) {
  const char* p = std::strstr(json, key);
  if (!p) return false;
  p += std::strlen(key);
  while (*p == ' ' || *p == '\t') ++p;
  if (*p < '0' || *p > '9') return false;
  uint32_t v = 0;
  while (*p >= '0' && *p <= '9') {
    const uint32_t d = static_cast<uint32_t>(*p - '0');
    if (v > (UINT32_MAX - d) / 10u) return false;
    v = v * 10u + d;
    ++p;
  }
  val = v;
  return true;
}

// Parse a non-negative integer or decimal (e.g. "18.4" -> 184, "18" -> 180) into tenths.
inline bool parseJsonTenths(const char* json, const char* key, uint32_t& tenthsOut) {
  const char* p = std::strstr(json, key);
  if (!p) return false;
  p += std::strlen(key);
  while (*p == ' ' || *p == '\t') ++p;
  if (*p < '0' || *p > '9') return false;
  uint32_t whole = 0;
  while (*p >= '0' && *p <= '9') {
    const uint32_t d = static_cast<uint32_t>(*p - '0');
    if (whole > (UINT32_MAX - d) / 100u) return false;
    whole = whole * 10u + d;
    ++p;
  }
  uint32_t frac = 0;
  if (*p == '.') {
    ++p;
    if (*p >= '0' && *p <= '9') {
      frac = static_cast<uint32_t>(*p - '0');
      ++p;
      if (*p >= '5' && *p <= '9') {
        frac++;
        if (frac == 10u) {
          frac = 0u;
          whole++;
        }
      }
      while (*p >= '0' && *p <= '9') ++p;
    }
  }
  tenthsOut = whole * 10u + frac;
  return true;
}

}  // namespace detail

inline size_t formatPowerProfileJson(const DevicePowerProfile& p, char* out, const size_t cap) {
  if (!out || cap == 0) return 0;
  const int n = std::snprintf(
      out, cap,
      "{\"v\":1,\"epochSec\":%u,\"runCount\":%u,\"startPct\":%u,\"endPct\":%u,\"startMv\":%u,\"endMv\":%u,"
      "\"idleMvPerHr\":%u,\"idlePctPerHr\":%u.%u,"
      "\"pageTurnMvPerHr\":%u,\"pageTurnPctPerHr\":%u.%u,\"pageTurnsPerPct\":%u.%u,"
      "\"bleMvPerHr\":%u,\"blePctPerHr\":%u.%u,"
      "\"wifiIdleMvPerHr\":%u,\"wifiIdlePctPerHr\":%u.%u,"
      "\"wifiDlMvPerHr\":%u,\"wifiDlPctPerHr\":%u.%u,\"wifiDlAvgKbps\":%u,"
      "\"wifiSagMv\":%u,\"baselineSagMv\":%u,\"baselineTurnsPerPct\":%u.%u}",
      static_cast<unsigned>(p.epochSec), static_cast<unsigned>(p.runCount), static_cast<unsigned>(p.startPct),
      static_cast<unsigned>(p.endPct), static_cast<unsigned>(p.startMv), static_cast<unsigned>(p.endMv),
      static_cast<unsigned>(p.idleMvPerHr), static_cast<unsigned>(p.idlePctPerHrTenths / 10u),
      static_cast<unsigned>(p.idlePctPerHrTenths % 10u), static_cast<unsigned>(p.pageTurnMvPerHr),
      static_cast<unsigned>(p.pageTurnPctPerHrTenths / 10u), static_cast<unsigned>(p.pageTurnPctPerHrTenths % 10u),
      static_cast<unsigned>(p.pageTurnsPerPctTenths / 10u), static_cast<unsigned>(p.pageTurnsPerPctTenths % 10u),
      static_cast<unsigned>(p.bleMvPerHr), static_cast<unsigned>(p.blePctPerHrTenths / 10u),
      static_cast<unsigned>(p.blePctPerHrTenths % 10u), static_cast<unsigned>(p.wifiIdleMvPerHr),
      static_cast<unsigned>(p.wifiIdlePctPerHrTenths / 10u), static_cast<unsigned>(p.wifiIdlePctPerHrTenths % 10u),
      static_cast<unsigned>(p.wifiDlMvPerHr), static_cast<unsigned>(p.wifiDlPctPerHrTenths / 10u),
      static_cast<unsigned>(p.wifiDlPctPerHrTenths % 10u), static_cast<unsigned>(p.wifiDlAvgKbps),
      static_cast<unsigned>(p.wifiSagMv), static_cast<unsigned>(p.baselineSagMv),
      static_cast<unsigned>(p.baselineTurnsPerPctTenths / 10u),
      static_cast<unsigned>(p.baselineTurnsPerPctTenths % 10u));
  if (n <= 0) {
    out[0] = '\0';
    return 0;
  }
  return (static_cast<size_t>(n) < cap) ? static_cast<size_t>(n) : (cap - 1);
}

inline bool parsePowerProfileJson(const char* json, DevicePowerProfile& out) {
  if (!json || json[0] == '\0') return false;
  uint32_t runCount = 0;
  uint32_t sp = 0;
  uint32_t ep = 0;
  if (!detail::parseJsonUint(json, "\"runCount\":", runCount) || !detail::parseJsonUint(json, "\"startPct\":", sp) ||
      !detail::parseJsonUint(json, "\"endPct\":", ep)) {
    return false;
  }
  if (runCount == 0u) return false;

  DevicePowerProfile p{};
  p.valid = true;
  p.runCount = runCount;
  p.startPct = static_cast<uint16_t>(std::min<uint32_t>(sp, 100u));
  p.endPct = static_cast<uint16_t>(std::min<uint32_t>(ep, 100u));

  uint32_t tmp = 0;
  if (detail::parseJsonUint(json, "\"epochSec\":", tmp)) p.epochSec = tmp;
  if (detail::parseJsonUint(json, "\"startMv\":", tmp))
    p.startMv = static_cast<uint16_t>(std::min<uint32_t>(tmp, 65535u));
  if (detail::parseJsonUint(json, "\"endMv\":", tmp)) p.endMv = static_cast<uint16_t>(std::min<uint32_t>(tmp, 65535u));

  if (detail::parseJsonUint(json, "\"idleMvPerHr\":", tmp)) p.idleMvPerHr = tmp;
  if (detail::parseJsonTenths(json, "\"idlePctPerHr\":", tmp)) p.idlePctPerHrTenths = tmp;

  if (detail::parseJsonUint(json, "\"pageTurnMvPerHr\":", tmp)) p.pageTurnMvPerHr = tmp;
  if (detail::parseJsonTenths(json, "\"pageTurnPctPerHr\":", tmp)) p.pageTurnPctPerHrTenths = tmp;
  if (detail::parseJsonTenths(json, "\"pageTurnsPerPct\":", tmp)) p.pageTurnsPerPctTenths = tmp;

  if (detail::parseJsonUint(json, "\"bleMvPerHr\":", tmp)) p.bleMvPerHr = tmp;
  if (detail::parseJsonTenths(json, "\"blePctPerHr\":", tmp)) p.blePctPerHrTenths = tmp;

  if (detail::parseJsonUint(json, "\"wifiIdleMvPerHr\":", tmp)) p.wifiIdleMvPerHr = tmp;
  if (detail::parseJsonTenths(json, "\"wifiIdlePctPerHr\":", tmp)) p.wifiIdlePctPerHrTenths = tmp;

  if (detail::parseJsonUint(json, "\"wifiDlMvPerHr\":", tmp)) p.wifiDlMvPerHr = tmp;
  if (detail::parseJsonTenths(json, "\"wifiDlPctPerHr\":", tmp)) p.wifiDlPctPerHrTenths = tmp;
  if (detail::parseJsonUint(json, "\"wifiDlAvgKbps\":", tmp)) p.wifiDlAvgKbps = tmp;

  if (detail::parseJsonUint(json, "\"wifiSagMv\":", tmp)) {
    p.wifiSagMv = static_cast<uint16_t>(std::min<uint32_t>(tmp, 65535u));
  }
  if (detail::parseJsonUint(json, "\"baselineSagMv\":", tmp)) {
    p.baselineSagMv = static_cast<uint16_t>(std::min<uint32_t>(tmp, 65535u));
  }
  if (detail::parseJsonTenths(json, "\"baselineTurnsPerPct\":", tmp)) p.baselineTurnsPerPctTenths = tmp;

  out = p;
  return true;
}

struct BatteryBenchResult {
  bool valid = false;
  BatteryProfile profile = BatteryProfile::FullPowerStudy;
  BatteryStopTarget target = BatteryStopTarget::Floor20;
  uint16_t startPct = 0;
  uint16_t endPct = 0;
  uint16_t startMv = 0;
  uint16_t endMv = 0;
  uint32_t elapsedSec = 0;
  uint32_t turns = 0;
  uint32_t probesOk = 0;
  uint32_t probesFail = 0;
  uint32_t dlAvgKbps = 0;
  uint8_t frontlightPct = 0;
  char stopReason[24] = "";
};

inline size_t formatBatteryResultJson(const BatteryBenchResult& r, char* out, const size_t cap) {
  if (!out || cap == 0) return 0;
  char cleanReason[sizeof(r.stopReason)];
  size_t ri = 0;
  for (size_t i = 0; i < sizeof(r.stopReason) - 1 && r.stopReason[i] != '\0'; ++i) {
    const unsigned char c = static_cast<unsigned char>(r.stopReason[i]);
    if (c >= 0x20u && c != '"' && c != '\\') {
      cleanReason[ri++] = static_cast<char>(c);
    }
  }
  cleanReason[ri] = '\0';
  const int n = std::snprintf(
      out, cap,
      "{\"v\":1,\"profile\":%u,\"target\":%u,\"startPct\":%u,\"endPct\":%u,\"startMv\":%u,\"endMv\":%u,"
      "\"elapsedSec\":%u,\"turns\":%u,\"probesOk\":%u,\"probesFail\":%u,\"dlKbps\":%u,\"flPct\":%u,\"reason\":\"%s\"}",
      static_cast<unsigned>(r.profile), static_cast<unsigned>(r.target), static_cast<unsigned>(r.startPct),
      static_cast<unsigned>(r.endPct), static_cast<unsigned>(r.startMv), static_cast<unsigned>(r.endMv),
      static_cast<unsigned>(r.elapsedSec), static_cast<unsigned>(r.turns), static_cast<unsigned>(r.probesOk),
      static_cast<unsigned>(r.probesFail), static_cast<unsigned>(r.dlAvgKbps), static_cast<unsigned>(r.frontlightPct),
      cleanReason);
  if (n <= 0) {
    out[0] = '\0';
    return 0;
  }
  return (static_cast<size_t>(n) < cap) ? static_cast<size_t>(n) : (cap - 1);
}

inline bool parseBatteryResultJson(const char* json, BatteryBenchResult& out) {
  if (!json || json[0] == '\0') return false;

  uint32_t prof = 0, targ = 0, sp = 0, ep = 0, smv = 0, emv = 0, el = 0;
  if (!detail::parseJsonUint(json, "\"profile\":", prof) || !detail::parseJsonUint(json, "\"target\":", targ) ||
      !detail::parseJsonUint(json, "\"startPct\":", sp) || !detail::parseJsonUint(json, "\"endPct\":", ep) ||
      !detail::parseJsonUint(json, "\"elapsedSec\":", el)) {
    return false;
  }
  if (prof >= static_cast<uint32_t>(kBatteryProfileCount) || targ >= static_cast<uint32_t>(kBatteryStopTargetCount)) {
    return false;
  }

  BatteryBenchResult res{};
  res.valid = true;
  res.profile = static_cast<BatteryProfile>(prof);
  res.target = static_cast<BatteryStopTarget>(targ);
  res.startPct = static_cast<uint16_t>(std::min<uint32_t>(sp, 100u));
  res.endPct = static_cast<uint16_t>(std::min<uint32_t>(ep, 100u));
  if (detail::parseJsonUint(json, "\"startMv\":", smv)) {
    res.startMv = static_cast<uint16_t>(std::min<uint32_t>(smv, 65535u));
  }
  if (detail::parseJsonUint(json, "\"endMv\":", emv)) {
    res.endMv = static_cast<uint16_t>(std::min<uint32_t>(emv, 65535u));
  }
  res.elapsedSec = el;
  uint32_t tmp = 0;
  if (detail::parseJsonUint(json, "\"turns\":", tmp)) res.turns = tmp;
  if (detail::parseJsonUint(json, "\"probesOk\":", tmp)) res.probesOk = tmp;
  if (detail::parseJsonUint(json, "\"probesFail\":", tmp)) res.probesFail = tmp;
  if (detail::parseJsonUint(json, "\"dlKbps\":", tmp)) res.dlAvgKbps = tmp;
  if (detail::parseJsonUint(json, "\"flPct\":", tmp)) {
    res.frontlightPct = static_cast<uint8_t>(std::min<uint32_t>(tmp, 100u));
  }

  const char* rp = std::strstr(json, "\"reason\":\"");
  if (rp) {
    rp += 10;
    size_t i = 0;
    while (rp[i] != '\0' && rp[i] != '"' && i + 1 < sizeof(res.stopReason)) {
      res.stopReason[i] = rp[i];
      ++i;
    }
    res.stopReason[i] = '\0';
  }

  out = res;
  return true;
}

}  // namespace bench
