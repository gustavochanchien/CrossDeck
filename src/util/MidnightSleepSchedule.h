#pragma once

#include <cstdint>

namespace MidnightSleepSchedule {

// Wake slightly after local 00:00:00 so hardware RTC date, local date helpers,
// and weather forecast boundaries have cleanly crossed into the new day even
// if an NTP adjustment nudges the clock backwards by a few seconds.
constexpr uint32_t kSecondsPerDay = 86400U;
constexpr uint32_t kMinLockscreenIntervalSec = 60U;
constexpr uint32_t kPostMidnightBufferSec = 30U;
constexpr uint32_t kMaxSleepTimerSec = 86400U + 300U;
constexpr uint32_t kEarlyWakePadSec = 2U;
constexpr uint8_t kMaxEarlyWakeRetries = 6;
constexpr uint16_t kMinBatteryPctForMidnightWake = 5;

constexpr uint16_t kMinValidYear = 2024;
constexpr uint16_t kMaxValidYear = 2099;
// 2024-01-01T00:00:00Z .. 2100-01-02T00:00:00Z (fits cleanly in uint32_t through 2106).
constexpr uint32_t kMinValidUtcEpoch = 1704067200U;
constexpr uint32_t kMaxValidUtcEpoch = 4102531200U;

constexpr bool isLeapYear(const uint16_t year) {
  return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

constexpr uint8_t daysInMonth(const uint16_t year, const uint8_t month) {
  constexpr uint8_t kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (month < 1 || month > 12) return 0;
  return (month == 2 && isLeapYear(year)) ? 29 : kDays[month - 1];
}

// Howard Hinnant's civil-to-epoch-day algorithm (exact for years >= 2024).
constexpr uint32_t daysFromCivil(uint32_t y, const uint32_t m, const uint32_t d) {
  y -= (m <= 2U) ? 1U : 0U;
  const uint32_t era = y / 400U;
  const uint32_t yoe = y - era * 400U;
  const uint32_t doy = (153U * (m + (m > 2U ? static_cast<uint32_t>(-3) : 9U)) + 2U) / 5U + d - 1U;
  const uint32_t doe = yoe * 365U + yoe / 4U - yoe / 100U + doy;
  return era * 146097U + doe - 719468U;
}

constexpr bool utcDateTimeToEpoch(const uint16_t year, const uint8_t month, const uint8_t day, const uint8_t hour,
                                  const uint8_t minute, const uint8_t second, uint32_t& outUtcEpoch) {
  if (year < kMinValidYear || year > kMaxValidYear) return false;
  const uint8_t dim = daysInMonth(year, month);
  if (dim == 0 || day < 1 || day > dim || hour >= 24 || minute >= 60 || second >= 60) return false;
  outUtcEpoch = daysFromCivil(year, month, day) * kSecondsPerDay + static_cast<uint32_t>(hour) * 3600U +
                static_cast<uint32_t>(minute) * 60U + static_cast<uint32_t>(second);
  return true;
}

constexpr uint8_t clampUtcOffsetQ(const uint8_t utcOffsetQ) { return utcOffsetQ > 104 ? 104 : utcOffsetQ; }

constexpr int32_t utcOffsetSeconds(const uint8_t utcOffsetQ) {
  return (static_cast<int32_t>(clampUtcOffsetQ(utcOffsetQ)) - 48) * 900;
}

// Compute the UTC epoch of the next local midnight (+ kPostMidnightBufferSec).
// Always targets 00:00:30 of (currentLocalDay + 1), even right after midnight.
constexpr uint32_t nextLocalMidnightTargetUtc(const uint32_t nowUtcEpoch, const uint8_t utcOffsetQ) {
  // nowUtcEpoch >= 1.7e9 and |offset| <= 50400, so localEpoch stays strictly within uint32_t.
  const uint32_t localEpoch = static_cast<uint32_t>(static_cast<int64_t>(nowUtcEpoch) + utcOffsetSeconds(utcOffsetQ));
  const uint32_t secOfLocalDay = localEpoch % kSecondsPerDay;
  return nowUtcEpoch + (kSecondsPerDay - secOfLocalDay) + kPostMidnightBufferSec;
}

// Compute the next Licorice-aligned periodic lockscreen wake UTC epoch.
// Aligns wakes to clean local multiples of intervalSec (e.g. 60s -> every :00 minute,
// 900s -> :00/:15/:30/:45, 3600s -> top of each hour) with a 2s RTC settle margin.
constexpr uint32_t nextAlignedIntervalTargetUtc(const uint32_t nowUtcEpoch, const uint8_t utcOffsetQ,
                                                const uint32_t rawIntervalSec) {
  const uint32_t interval = rawIntervalSec < kMinLockscreenIntervalSec
                                ? kMinLockscreenIntervalSec
                                : (rawIntervalSec > kSecondsPerDay ? kSecondsPerDay : rawIntervalSec);
  const uint32_t localEpoch = static_cast<uint32_t>(static_cast<int64_t>(nowUtcEpoch) + utcOffsetSeconds(utcOffsetQ));
  const uint32_t rem = localEpoch % interval;
  uint32_t delta = interval - rem;
  if (delta < 10U) delta += interval;
  return nowUtcEpoch + delta + kEarlyWakePadSec;
}

// Seconds from nowUtcEpoch until targetUtcEpoch, clamped to [0, kMaxSleepTimerSec].
// Returns 0 if targetUtcEpoch is already reached or impossibly far away.
constexpr uint32_t secondsUntilTarget(const uint32_t nowUtcEpoch, const uint32_t targetUtcEpoch) {
  if (targetUtcEpoch <= nowUtcEpoch) return 0;
  const uint32_t diff = targetUtcEpoch - nowUtcEpoch;
  return diff <= kMaxSleepTimerSec ? diff : 0;
}

// Persisted in RTC_NOINIT memory across ESP32 deep sleep.
// No member initializers so RTC_NOINIT storage stays trivially constructible
// and tolerates uninitialized cold-boot garbage via magic + checksum validation.
struct WakeToken {
  uint32_t magic;
  uint32_t targetUtcEpoch;
  uint32_t checksum;
  uint8_t utcOffsetQ;
  uint8_t earlyWakeCount;
  uint8_t libraryIndexClean;
  uint8_t reserved;

  void clear() {
    magic = 0;
    checksum = 0;
  }

  void arm(const uint32_t targetUtc, const uint8_t offsetQ, const uint8_t retries, const bool libClean) {
    magic = kMagic;
    targetUtcEpoch = targetUtc;
    utcOffsetQ = clampUtcOffsetQ(offsetQ);
    earlyWakeCount = retries;
    libraryIndexClean = libClean ? 1 : 0;
    reserved = 0;
    checksum = computeChecksum(targetUtcEpoch, utcOffsetQ, earlyWakeCount, libraryIndexClean);
  }

  constexpr bool isValid(const bool deepSleepReset) const {
    if (!deepSleepReset || magic != kMagic) return false;
    if (utcOffsetQ > 104 || earlyWakeCount > kMaxEarlyWakeRetries || libraryIndexClean > 1 || reserved != 0) {
      return false;
    }
    if (targetUtcEpoch < kMinValidUtcEpoch || targetUtcEpoch > kMaxValidUtcEpoch) return false;
    return checksum == computeChecksum(targetUtcEpoch, utcOffsetQ, earlyWakeCount, libraryIndexClean);
  }

 private:
  static constexpr uint32_t kMagic = 0x4D49444Eu;  // 'MIDN'

  static constexpr uint32_t computeChecksum(const uint32_t targetUtc, const uint8_t offsetQ, const uint8_t retries,
                                            const uint8_t libClean) {
    const uint32_t packed = static_cast<uint32_t>(offsetQ) | (static_cast<uint32_t>(retries) << 8) |
                            (static_cast<uint32_t>(libClean) << 16);
    return ((targetUtc ^ 0xA5A55A5Au) * 0x01000193u) ^ (packed * 0x9E3779B1u);
  }
};

enum class WakeAction : uint8_t {
  NotMidnightWake,
  ResleepUntilTarget,
  RefreshDashboard,
};

// Decide what to do on boot after checking esp_reset_reason / esp_sleep_get_wakeup_cause.
// ESP32 internal RC oscillator can drift a few percent in deep sleep: if the timer wakes
// early compared to the hardware RTC, ResleepUntilTarget re-arms the exact remaining
// interval without mounting SD, touching the panel, or enabling Wi-Fi.
constexpr WakeAction evaluateTimerWake(const bool isDeepSleepTimerWake, const WakeToken& token, const bool hasRtcEpoch,
                                       const uint32_t nowUtcEpoch, uint32_t& outResleepSeconds) {
  outResleepSeconds = 0;
  if (!isDeepSleepTimerWake) return WakeAction::NotMidnightWake;

  if (token.isValid(true) && hasRtcEpoch && nowUtcEpoch < token.targetUtcEpoch) {
    const uint32_t remaining = secondsUntilTarget(nowUtcEpoch, token.targetUtcEpoch);
    if (remaining > 0 && token.earlyWakeCount < kMaxEarlyWakeRetries) {
      outResleepSeconds = remaining + kEarlyWakePadSec;
      return WakeAction::ResleepUntilTarget;
    }
  }
  return WakeAction::RefreshDashboard;
}

// Compute remaining seconds to preserve an already-armed midnight timer across an
// aborted wake (e.g. accidental brief Power tap or USB-power-only wake).
constexpr uint32_t preserveTimerSeconds(const WakeToken& token, const bool deepSleepReset, const bool hasRtcEpoch,
                                        const uint32_t nowUtcEpoch) {
  if (!token.isValid(deepSleepReset) || !hasRtcEpoch) return 0;
  if (nowUtcEpoch >= token.targetUtcEpoch) {
    return 5U;
  }
  const uint32_t remaining = secondsUntilTarget(nowUtcEpoch, token.targetUtcEpoch);
  return remaining > 0 ? remaining + kEarlyWakePadSec : 0;
}

}  // namespace MidnightSleepSchedule
