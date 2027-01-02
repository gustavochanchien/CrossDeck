#include <gtest/gtest.h>

#include <cstring>

#include "apps/BenchmarkSuite.h"
#include "util/PowerEstimator.h"

namespace {

TEST(BenchmarkSuiteTest, ImuBullseyeRotates90DegCwForPortraitUpright) {
  int dx = 0;
  int dy = 0;

  // Upright portrait on X3 PCB: ax = -1000 mG, ay = 0 -> dot at straight UP (0, -r)
  bench::mapImuBullseye(-1000, 0, 38, dx, dy);
  EXPECT_EQ(dx, 0);
  EXPECT_EQ(dy, -38);

  // Upside-down portrait: ax = +1000 mG, ay = 0 -> dot at straight DOWN (0, +r)
  bench::mapImuBullseye(1000, 0, 38, dx, dy);
  EXPECT_EQ(dx, 0);
  EXPECT_EQ(dy, 38);

  // Horizontal axes after 90 deg CW rotation: +ay -> right, -ay -> left
  bench::mapImuBullseye(0, 1000, 38, dx, dy);
  EXPECT_EQ(dx, 38);
  EXPECT_EQ(dy, 0);

  bench::mapImuBullseye(0, -1000, 38, dx, dy);
  EXPECT_EQ(dx, -38);
  EXPECT_EQ(dy, 0);

  // Flat: centered
  bench::mapImuBullseye(0, 0, 38, dx, dy);
  EXPECT_EQ(dx, 0);
  EXPECT_EQ(dy, 0);

  // Diagonal partial tilt
  bench::mapImuBullseye(-500, 500, 40, dx, dy);
  EXPECT_EQ(dx, 20);
  EXPECT_EQ(dy, -20);

  // Clamped beyond +/-1g
  bench::mapImuBullseye(-2500, 3000, 38, dx, dy);
  EXPECT_EQ(dx, 38);
  EXPECT_EQ(dy, -38);

  // Zero or negative radius safely yields origin
  bench::mapImuBullseye(-1000, 1000, 0, dx, dy);
  EXPECT_EQ(dx, 0);
  EXPECT_EQ(dy, 0);
  bench::mapImuBullseye(-1000, 1000, -5, dx, dy);
  EXPECT_EQ(dx, 0);
  EXPECT_EQ(dy, 0);
}

TEST(BenchmarkSuiteTest, BatteryDrainRatesAndProjections) {
  EXPECT_EQ(bench::batteryDropPct(85, 80), 5u);
  EXPECT_EQ(bench::batteryDropPct(80, 82), 0u);  // voltage/SoC rebound clamps to 0
  EXPECT_EQ(bench::batteryDropMv(4050, 3930), 120u);
  EXPECT_EQ(bench::batteryDropMv(3900, 3950), 0u);

  // 5% drop in 1800s (0.5 hr) = 10.0 %/hr (100 tenths)
  EXPECT_EQ(bench::batteryDrainPctPerHrTenths(85, 80, 1800), 100u);
  EXPECT_EQ(bench::batteryDrainPctPerHrTenths(85, 85, 1800), 0u);
  EXPECT_EQ(bench::batteryDrainPctPerHrTenths(85, 80, 0), 0u);

  // 120 mV drop in 1800s (0.5 hr) = 240 mV/hr
  EXPECT_EQ(bench::batteryDrainMvPerHr(4050, 3930, 1800), 240u);
  EXPECT_EQ(bench::batteryDrainMvPerHr(4050, 4050, 1800), 0u);
  EXPECT_EQ(bench::batteryDrainMvPerHr(4050, 3930, 0), 0u);

  // Short-stage mV fallback when <1% integer SoC drop occurred:
  // 7 mV drop in 180s (3 min) => 140 mV/hr at avg 3980 mV (7 mV/%) => 20.0 %/hr (200 tenths)
  EXPECT_EQ(bench::batteryStagePctPerHrTenths(80, 80, 3984, 3977, 180), 200u);
  // 90 turns in 180s at 20.0 %/hr (1% takes 180s) => 90.0 turns/1% (900 tenths)
  EXPECT_EQ(bench::batteryStageTurnsPerPctTenths(90, 80, 80, 3984, 3977, 180), 900u);

  // 245 page turns over 5% drop = 49.0 turns/1% (490 tenths), est 100->20% = 3920 turns
  EXPECT_EQ(bench::batteryTurnsPerPctTenths(245, 85, 80), 490u);
  EXPECT_EQ(bench::batteryEstTurns100to20(245, 85, 80), 3920u);
  EXPECT_EQ(bench::batteryProfileEstTurns100to20(490), 3920u);

  // 10% drop in 3600s (1 hr) -> 80% window takes 8.0 hrs (80 tenths)
  EXPECT_EQ(bench::batteryEstHours100to20Tenths(90, 80, 3600), 80u);
  // 2% drop in 900s (0.25 hr) -> 80% window takes 10.0 hrs (100 tenths)
  EXPECT_EQ(bench::batteryEstHours100to20Tenths(82, 80, 900), 100u);

  // % per 10 MB: 36.0 %/hr at 100 KiB/s (~102.4s/10MB) => 1.0 %/10MB (10 tenths)
  EXPECT_EQ(bench::batteryPctPer10MbTenths(360, 100), 10u);
  // 18.0 %/hr at 512 KiB/s (20s/10MB) => 0.1 %/10MB (1 tenth)
  EXPECT_EQ(bench::batteryPctPer10MbTenths(180, 512), 1u);
  EXPECT_EQ(bench::batteryPctPer10MbTenths(180, 0), 0u);
}

TEST(BenchmarkSuiteTest, BatteryStopConditions) {
  const char* reason = nullptr;

  // USB plugged in always stops immediately
  EXPECT_TRUE(bench::batteryShouldStop(bench::BatteryStopTarget::Floor20, 85, 85, 10, true, &reason));
  EXPECT_STREQ(reason, "USB Plugged In");

  // 20% safety floor enforced on every target
  EXPECT_FALSE(bench::batteryShouldStop(bench::BatteryStopTarget::Floor20, 85, 21, 600, false, &reason));
  EXPECT_TRUE(bench::batteryShouldStop(bench::BatteryStopTarget::Floor20, 85, 20, 600, false, &reason));
  EXPECT_STREQ(reason, "20% Floor");
  EXPECT_TRUE(bench::batteryShouldStop(bench::BatteryStopTarget::Duration15m, 25, 19, 30, false, &reason));
  EXPECT_STREQ(reason, "20% Floor");

  // -5% Drop target
  EXPECT_FALSE(bench::batteryShouldStop(bench::BatteryStopTarget::Drop5, 80, 76, 300, false, &reason));
  EXPECT_TRUE(bench::batteryShouldStop(bench::BatteryStopTarget::Drop5, 80, 75, 300, false, &reason));
  EXPECT_STREQ(reason, "-5% Reached");

  // -10% Drop target
  EXPECT_FALSE(bench::batteryShouldStop(bench::BatteryStopTarget::Drop10, 80, 71, 600, false, &reason));
  EXPECT_TRUE(bench::batteryShouldStop(bench::BatteryStopTarget::Drop10, 80, 70, 600, false, &reason));
  EXPECT_STREQ(reason, "-10% Reached");

  // 15 minute duration target
  EXPECT_FALSE(bench::batteryShouldStop(bench::BatteryStopTarget::Duration15m, 80, 79, 899, false, &reason));
  EXPECT_TRUE(bench::batteryShouldStop(bench::BatteryStopTarget::Duration15m, 80, 79, 900, false, &reason));
  EXPECT_STREQ(reason, "15m Complete");
}

TEST(BenchmarkSuiteTest, DevicePowerProfileJsonAndHealthTracking) {
  bench::DevicePowerProfile run1{};
  run1.valid = true;
  run1.epochSec = 1798840000u;
  run1.startPct = 88;
  run1.endPct = 82;
  run1.startMv = 4080;
  run1.endMv = 4010;
  run1.idleMvPerHr = 10;
  run1.idlePctPerHrTenths = 14;
  run1.pageTurnMvPerHr = 45;
  run1.pageTurnPctPerHrTenths = 65;
  run1.pageTurnsPerPctTenths = 500;  // 50.0 turns/1%
  run1.bleMvPerHr = 28;
  run1.blePctPerHrTenths = 40;
  run1.wifiIdleMvPerHr = 60;
  run1.wifiIdlePctPerHrTenths = 85;
  run1.wifiDlMvPerHr = 132;
  run1.wifiDlPctPerHrTenths = 188;  // 18.8 %/hr
  run1.wifiDlAvgKbps = 215;
  run1.wifiSagMv = 40;

  // First run establishes device baseline -> health is 100%, runCount = 1
  bench::DevicePowerProfile emptyPrev{};
  bench::mergePowerProfileBaseline(run1, emptyPrev, true);
  EXPECT_EQ(run1.runCount, 1u);
  EXPECT_EQ(run1.baselineSagMv, 40u);
  EXPECT_EQ(run1.baselineTurnsPerPctTenths, 500u);
  EXPECT_EQ(bench::computeBatteryHealthPct(run1), 100u);

  // JSON round-trip via stack buffer
  char json[512];
  const size_t len = bench::formatPowerProfileJson(run1, json, sizeof(json));
  ASSERT_GT(len, 0u);
  ASSERT_LT(len, sizeof(json));

  bench::DevicePowerProfile parsed{};
  ASSERT_TRUE(bench::parsePowerProfileJson(json, parsed));
  EXPECT_TRUE(parsed.valid);
  EXPECT_EQ(parsed.epochSec, run1.epochSec);
  EXPECT_EQ(parsed.runCount, 1u);
  EXPECT_EQ(parsed.startPct, 88u);
  EXPECT_EQ(parsed.endPct, 82u);
  EXPECT_EQ(parsed.idlePctPerHrTenths, 14u);
  EXPECT_EQ(parsed.pageTurnsPerPctTenths, 500u);
  EXPECT_EQ(parsed.blePctPerHrTenths, 40u);
  EXPECT_EQ(parsed.wifiIdlePctPerHrTenths, 85u);
  EXPECT_EQ(parsed.wifiDlMvPerHr, 132u);
  EXPECT_EQ(parsed.wifiDlPctPerHrTenths, 188u);
  EXPECT_EQ(parsed.wifiDlAvgKbps, 215u);
  EXPECT_EQ(parsed.wifiSagMv, 40u);
  EXPECT_EQ(parsed.baselineSagMv, 40u);
  EXPECT_EQ(parsed.baselineTurnsPerPctTenths, 500u);

  // Second run months later with higher internal resistance sag (50mV vs 40mV => 80%)
  // and slightly lower turns/1% (45.0 vs 50.0 => 90%) -> combined health 85%
  bench::DevicePowerProfile run2 = parsed;
  run2.wifiSagMv = 50;
  run2.pageTurnsPerPctTenths = 450;
  bench::mergePowerProfileBaseline(run2, parsed, true);
  EXPECT_EQ(run2.runCount, 2u);
  EXPECT_EQ(run2.baselineSagMv, 40u);
  EXPECT_EQ(run2.baselineTurnsPerPctTenths, 500u);
  EXPECT_EQ(bench::computeBatteryHealthPct(run2), 85u);

  // Invalid inputs rejected cleanly
  bench::DevicePowerProfile bad{};
  EXPECT_FALSE(bench::parsePowerProfileJson("", bad));
  EXPECT_FALSE(bench::parsePowerProfileJson("{}", bad));
  EXPECT_FALSE(bench::parsePowerProfileJson("{\"runCount\":0,\"startPct\":80,\"endPct\":78}", bad));
}

TEST(BenchmarkSuiteTest, BatteryResultJsonRoundTripAndValidation) {
  bench::BatteryBenchResult in{};
  in.valid = true;
  in.profile = bench::BatteryProfile::PageTurnsRead;
  in.target = bench::BatteryStopTarget::Drop5;
  in.startPct = 84;
  in.endPct = 79;
  in.startMv = 4050;
  in.endMv = 3940;
  in.elapsedSec = 1234;
  in.turns = 580;
  in.dlAvgKbps = 0;
  std::snprintf(in.stopReason, sizeof(in.stopReason), "-5%% Reached");

  char json[352];
  const size_t len = bench::formatBatteryResultJson(in, json, sizeof(json));
  ASSERT_GT(len, 0u);

  bench::BatteryBenchResult out{};
  ASSERT_TRUE(bench::parseBatteryResultJson(json, out));
  EXPECT_TRUE(out.valid);
  EXPECT_EQ(out.profile, in.profile);
  EXPECT_EQ(out.target, in.target);
  EXPECT_EQ(out.turns, 580u);
  EXPECT_STREQ(out.stopReason, "-5% Reached");

  // Wi-Fi Download fields + reason sanitization
  bench::BatteryBenchResult dlIn{};
  dlIn.valid = true;
  dlIn.profile = bench::BatteryProfile::WifiDownload;
  dlIn.target = bench::BatteryStopTarget::Duration15m;
  dlIn.startPct = 70;
  dlIn.endPct = 66;
  dlIn.startMv = 3910;
  dlIn.endMv = 3850;
  dlIn.elapsedSec = 900;
  dlIn.probesOk = 58;
  dlIn.probesFail = 2;
  dlIn.dlAvgKbps = 240;
  dlIn.frontlightPct = 50;
  std::snprintf(dlIn.stopReason, sizeof(dlIn.stopReason), "Bad\"Quote\\Stop");

  ASSERT_GT(bench::formatBatteryResultJson(dlIn, json, sizeof(json)), 0u);
  bench::BatteryBenchResult dlOut{};
  ASSERT_TRUE(bench::parseBatteryResultJson(json, dlOut));
  EXPECT_EQ(dlOut.profile, bench::BatteryProfile::WifiDownload);
  EXPECT_EQ(dlOut.dlAvgKbps, 240u);
  EXPECT_STREQ(dlOut.stopReason, "BadQuoteStop");
}

TEST(PowerEstimatorTest, FallbackWithoutProfileRequiresSettleAndLiveWindow) {
  PowerEstimator::clearLearnedRate();
  PowerEstimator est;
  est.reset(0);

  PowerEstimator::Estimate out{};
  // No profile and no samples yet -> false
  EXPECT_FALSE(est.estimateForRemainingSec(600, out));

  // Samples inside 6s settle window ignored
  est.addSample(1000, 4050, 85, false);
  est.addSample(4000, 4000, 84, false);
  EXPECT_FALSE(est.estimateForRemainingSec(600, out));

  // Post-settle samples over 15s window at -2 mV/min (3980mV band = 7 mV/% => ~17.1%/hr)
  est.addSample(6500, 3985, 84, false);
  est.addSample(11500, 3984, 84, false);
  est.addSample(16500, 3982, 84, false);
  est.addSample(21500, 3980, 84, false);
  ASSERT_TRUE(est.estimateForRemainingSec(360, out));  // 0.1 hr
  EXPECT_GT(out.pctPerHour, 10.0f);
  EXPECT_GT(out.estPctTenths, 0u);

  // USB connected suppresses estimate cleanly
  est.addSample(25000, 4020, 85, true);
  EXPECT_FALSE(est.estimateForRemainingSec(360, out));
}

TEST(PowerEstimatorTest, LearnedDeviceProfileGivesImmediateEstimateAndBlendsWithLive) {
  PowerEstimator::clearLearnedRate();
  // Seed calibrated device profile from a completed Power Study: 20.0 %/hr, 2.5 mV/min
  PowerEstimator::setDeviceProfileRate(20.0f, 2.5f);

  PowerEstimator est;
  est.reset(0);

  // Right from second 0 (before 6s settle or 10s live window), calibrated estimate is ready!
  // 180s (0.05 hr) at 20.0%/hr => 1.0% (10 tenths)
  PowerEstimator::Estimate out{};
  ASSERT_TRUE(est.estimateForRemainingSec(180, out));
  EXPECT_NEAR(out.pctPerHour, 20.0f, 0.05f);
  EXPECT_EQ(out.estPctTenths, 10u);

  // estimateForTransfer works immediately too: 10 MB at 50 KB/s = ~205s (~1.1%)
  ASSERT_TRUE(est.estimateForTransfer(0, 10ULL * 1024ULL * 1024ULL, 50ULL * 1024ULL, out));
  EXPECT_GE(out.estPctTenths, 10u);
  EXPECT_LE(out.estPctTenths, 13u);

  // USB connected still suppresses even with a loaded device profile
  est.addSample(1000, 4050, 85, true);
  EXPECT_FALSE(est.estimateForRemainingSec(180, out));

  // Unplugging restores profile estimate, then settled live samples smoothly blend in
  est.addSample(2000, 3980, 84, false);
  ASSERT_TRUE(est.estimateForRemainingSec(180, out));
  EXPECT_NEAR(out.pctPerHour, 20.0f, 0.05f);

  // Anchor at t=8500ms, then drop steadily faster than profile (~34 %/hr live) over 12s
  est.addSample(8500, 3990, 84, false);
  est.addSample(12500, 3988, 84, false);
  est.addSample(16500, 3985, 84, false);
  est.addSample(20500, 3982, 84, false);  // 8mV / 12s = 40 mV/min -> capped/high live rate
  ASSERT_TRUE(est.estimateForRemainingSec(180, out));
  // Blended rate should move upward from 20.0 %/hr toward live rate without jumping straight to max
  EXPECT_GT(out.pctPerHour, 22.0f);
  EXPECT_LT(out.pctPerHour, 45.0f);

  // Formatting check
  char buf[24];
  ASSERT_GT(PowerEstimator::formatCost(14, buf, sizeof(buf)), 0u);
  EXPECT_STREQ(buf, "~1.4% batt");

  PowerEstimator::clearLearnedRate();
}

}  // namespace
