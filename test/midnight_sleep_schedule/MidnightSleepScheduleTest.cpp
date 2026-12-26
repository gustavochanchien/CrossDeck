#include <gtest/gtest.h>

#include "MidnightSleepSchedule.h"

namespace {

uint32_t mustEpoch(const uint16_t y, const uint8_t m, const uint8_t d, const uint8_t hh, const uint8_t mm,
                   const uint8_t ss) {
  uint32_t epoch = 0;
  EXPECT_TRUE(MidnightSleepSchedule::utcDateTimeToEpoch(y, m, d, hh, mm, ss, epoch));
  return epoch;
}

}  // namespace

TEST(MidnightSleepSchedule, RejectsInvalidAndPre2024Dates) {
  uint32_t epoch = 0;
  EXPECT_FALSE(MidnightSleepSchedule::utcDateTimeToEpoch(2023, 12, 31, 23, 59, 59, epoch));
  EXPECT_FALSE(MidnightSleepSchedule::utcDateTimeToEpoch(2026, 2, 29, 12, 0, 0, epoch));  // non-leap year
  EXPECT_TRUE(MidnightSleepSchedule::utcDateTimeToEpoch(2028, 2, 29, 12, 0, 0, epoch));   // leap year
  EXPECT_FALSE(MidnightSleepSchedule::utcDateTimeToEpoch(2026, 13, 1, 0, 0, 0, epoch));
  EXPECT_FALSE(MidnightSleepSchedule::utcDateTimeToEpoch(2026, 12, 9, 24, 0, 0, epoch));
  EXPECT_FALSE(MidnightSleepSchedule::utcDateTimeToEpoch(2026, 12, 9, 0, 60, 0, epoch));
  EXPECT_FALSE(MidnightSleepSchedule::utcDateTimeToEpoch(2026, 12, 9, 0, 0, 60, epoch));
}

TEST(MidnightSleepSchedule, ComputesNextMidnightInUtc) {
  // 2026-12-09 14:43:59 UTC -> 2026-12-10 00:00:30 UTC
  const uint32_t now = mustEpoch(2026, 12, 9, 14, 43, 59);
  const uint32_t expected = mustEpoch(2026, 12, 10, 0, 0, 30);
  const uint32_t target = MidnightSleepSchedule::nextLocalMidnightTargetUtc(now, /*utcOffsetQ=*/48);
  EXPECT_EQ(target, expected);
  EXPECT_EQ(MidnightSleepSchedule::secondsUntilTarget(now, target), 9U * 3600U + 16U * 60U + 31U);
}

TEST(MidnightSleepSchedule, ComputesNextMidnightForNegativeAndPositiveOffsets) {
  // UTC-5 (EST): offsetQ = 48 - 20 = 28.
  // 2026-12-09 19:45:00 local = 2026-12-10 00:45:00 UTC.
  // Next local midnight + 30s = 2026-12-10 00:00:30 local = 2026-12-10 05:00:30 UTC.
  const uint32_t nowEst = mustEpoch(2026, 12, 10, 0, 45, 0);
  const uint32_t expectedEst = mustEpoch(2026, 12, 10, 5, 0, 30);
  EXPECT_EQ(MidnightSleepSchedule::nextLocalMidnightTargetUtc(nowEst, 28), expectedEst);

  // UTC+5:45 (Nepal): offsetQ = 48 + 23 = 71.
  // 2026-12-09 18:10:00 UTC = 2026-12-09 23:55:00 local -> 5m30s until 2026-12-10 00:00:30 local.
  const uint32_t nowNepal = mustEpoch(2026, 12, 9, 18, 10, 0);
  const uint32_t targetNepal = MidnightSleepSchedule::nextLocalMidnightTargetUtc(nowNepal, 71);
  EXPECT_EQ(MidnightSleepSchedule::secondsUntilTarget(nowNepal, targetNepal), 5U * 60U + 30U);
}

TEST(MidnightSleepSchedule, JustAfterMidnightTargetsTomorrowNotToday) {
  // Right after midnight (00:00:30 local), next target is 24h later.
  const uint32_t atTarget = mustEpoch(2026, 12, 10, 5, 0, 30);  // 00:00:30 EST
  const uint32_t nextTarget = MidnightSleepSchedule::nextLocalMidnightTargetUtc(atTarget, 28);
  EXPECT_EQ(nextTarget - atTarget, 86400U);

  // At 00:00:05 local, next target is still tomorrow 00:00:30 (86425s away).
  const uint32_t justPast = mustEpoch(2026, 12, 10, 5, 0, 5);
  const uint32_t nextFromJustPast = MidnightSleepSchedule::nextLocalMidnightTargetUtc(justPast, 28);
  EXPECT_EQ(nextFromJustPast - justPast, 86425U);
}

TEST(MidnightSleepSchedule, HandlesYearEndAndLeapDayRollover) {
  // 2026-12-31 23:59:50 UTC -> 2027-01-01 00:00:30 UTC (40s)
  const uint32_t nye = mustEpoch(2026, 12, 31, 23, 59, 50);
  const uint32_t newYear = mustEpoch(2027, 1, 1, 0, 0, 30);
  EXPECT_EQ(MidnightSleepSchedule::nextLocalMidnightTargetUtc(nye, 48), newYear);

  // 2028-02-28 23:00:00 UTC -> 2028-02-29 00:00:30 UTC
  const uint32_t feb28 = mustEpoch(2028, 2, 28, 23, 0, 0);
  const uint32_t feb29 = mustEpoch(2028, 2, 29, 0, 0, 30);
  EXPECT_EQ(MidnightSleepSchedule::nextLocalMidnightTargetUtc(feb28, 48), feb29);
}

TEST(MidnightSleepSchedule, TokenValidatesDeepSleepAndRejectsGarbageOrCorruption) {
  MidnightSleepSchedule::WakeToken token;
  token.magic = 0xDEADBEEFu;
  token.targetUtcEpoch = 12345;
  token.checksum = 0x12345678u;
  token.utcOffsetQ = 200;
  token.earlyWakeCount = 99;
  token.libraryIndexClean = 2;
  token.reserved = 7;
  EXPECT_FALSE(token.isValid(true));

  const uint32_t target = mustEpoch(2026, 12, 10, 5, 0, 30);
  token.arm(target, 28, 0, true);
  EXPECT_TRUE(token.isValid(true));
  EXPECT_FALSE(token.isValid(false));  // Must be discarded on non-deep-sleep reset.

  // Single-bit corruption invalidates checksum.
  token.targetUtcEpoch ^= 1U;
  EXPECT_FALSE(token.isValid(true));
  token.targetUtcEpoch ^= 1U;
  EXPECT_TRUE(token.isValid(true));

  token.clear();
  EXPECT_FALSE(token.isValid(true));
}

TEST(MidnightSleepSchedule, EvaluatesEarlyRcDriftWakeAndRefreshTransition) {
  const uint32_t target = mustEpoch(2026, 12, 10, 5, 0, 30);
  MidnightSleepSchedule::WakeToken token;
  token.arm(target, 28, 0, true);

  // Non-timer wakeup -> NotMidnightWake.
  uint32_t resleep = 999;
  EXPECT_EQ(MidnightSleepSchedule::evaluateTimerWake(false, token, true, target - 600, resleep),
            MidnightSleepSchedule::WakeAction::NotMidnightWake);
  EXPECT_EQ(resleep, 0U);

  // Timer woke 10 minutes early due to fast internal RC oscillator -> quick resleep.
  EXPECT_EQ(MidnightSleepSchedule::evaluateTimerWake(true, token, true, target - 600, resleep),
            MidnightSleepSchedule::WakeAction::ResleepUntilTarget);
  EXPECT_EQ(resleep, 600U + MidnightSleepSchedule::kEarlyWakePadSec);

  // Once target reached -> RefreshDashboard.
  EXPECT_EQ(MidnightSleepSchedule::evaluateTimerWake(true, token, true, target, resleep),
            MidnightSleepSchedule::WakeAction::RefreshDashboard);
  EXPECT_EQ(resleep, 0U);

  // Retry limit reached -> fall through to RefreshDashboard instead of looping forever.
  token.arm(target, 28, MidnightSleepSchedule::kMaxEarlyWakeRetries, true);
  EXPECT_EQ(MidnightSleepSchedule::evaluateTimerWake(true, token, true, target - 60, resleep),
            MidnightSleepSchedule::WakeAction::RefreshDashboard);
}

TEST(MidnightSleepSchedule, PreservesArmedTimerAcrossAbortedWake) {
  const uint32_t target = mustEpoch(2026, 12, 10, 5, 0, 30);
  MidnightSleepSchedule::WakeToken token;
  token.arm(target, 28, 0, false);

  EXPECT_EQ(MidnightSleepSchedule::preserveTimerSeconds(token, true, true, target - 3600),
            3600U + MidnightSleepSchedule::kEarlyWakePadSec);
  // Already past target -> prompt 5s catch-up.
  EXPECT_EQ(MidnightSleepSchedule::preserveTimerSeconds(token, true, true, target + 10), 5U);
  // Cold boot or missing RTC -> 0.
  EXPECT_EQ(MidnightSleepSchedule::preserveTimerSeconds(token, false, true, target - 3600), 0U);
  EXPECT_EQ(MidnightSleepSchedule::preserveTimerSeconds(token, true, false, target - 3600), 0U);
}

TEST(MidnightSleepSchedule, DstAwareOffsetTargetsLocalMidnightNotOneAm) {
  // During EDT (UTC-4, offsetQ = 48 - 16 = 32), 2026-07-15 22:00 local is 2026-07-16 02:00 UTC.
  // Next local midnight + 30s is 2026-07-16 00:00:30 EDT = 2026-07-16 04:00:30 UTC (2h30s away).
  const uint32_t nowEdt = mustEpoch(2026, 7, 16, 2, 0, 0);
  const uint32_t expectedEdtMidnight = mustEpoch(2026, 7, 16, 4, 0, 30);
  const uint32_t targetEdt = MidnightSleepSchedule::nextLocalMidnightTargetUtc(nowEdt, /*utcOffsetQ=*/32);
  EXPECT_EQ(targetEdt, expectedEdtMidnight);
  EXPECT_EQ(MidnightSleepSchedule::secondsUntilTarget(nowEdt, targetEdt), 2U * 3600U + 30U);
}
