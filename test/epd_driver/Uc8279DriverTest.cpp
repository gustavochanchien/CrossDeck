// Regression tests for the UC8279 (newer X3) panel driver: PTL window leaks,
// abandoned grayscale planes, the BUSY-start handshake, and night-mode
// anti-residue. Issue #30; scenarios follow InkPointX's driver tests (MIT),
// rewritten for CrossDeck's driver and bus API.
#include <gtest/gtest.h>

#include <array>

#include "FakeEpdBus.h"
#include "freeink-sdk/libs/display/FreeInkDisplay/src/driver/Uc8279Driver.h"
#include "freeink-sdk/libs/display/FreeInkDisplay/src/lut/Uc8279X3Luts.h"

namespace {
constexpr uint8_t DTM1 = 0x10;
constexpr uint8_t DTM2 = 0x13;
constexpr std::array<uint8_t, 9> kFullWindow = {0x00, 0x00, 0x03, 0x17, 0x00, 0x00, 0x02, 0x0F, 0x01};
std::array<uint8_t, 792 / 8 * 528> frame{};

const fakebus::PlaneWrite* firstWrite(uint8_t cmd) {
  for (const auto& w : fakebus::planeWrites)
    if (w.cmd == cmd) return &w;
  return nullptr;
}
}  // namespace

class Uc8279DriverTest : public ::testing::Test {
 protected:
  freeink::EpdBus bus;
  freeink::Uc8279Driver driver;

  void SetUp() override {
    fakebus::resetAll();
    driver.begin(bus);
    driver.skipInitialResync();
    // Establish a real baseline: one full paint, DTM1 synced afterwards.
    driver.display(bus, frame.data(), nullptr, freeink::RefreshMode::Full, false);
    fakebus::clearLog();
  }
  bool startFast() { return driver.displayStart(bus, frame.data(), nullptr, freeink::RefreshMode::Fast, false); }
  bool usedDu() const { return fakebus::bankAfterVcomCmd == &freeink::kUc8279X3_BwDu[0][1]; }
  bool usedGc() const { return fakebus::bankAfterVcomCmd == &freeink::kUc8279X3_BwGc[0][1]; }
};

TEST_F(Uc8279DriverTest, FastWithBaselineWritesOnlyNewPlaneInFullWindow) {
  ASSERT_TRUE(startFast());
  EXPECT_TRUE(usedDu());
  ASSERT_NE(firstWrite(DTM2), nullptr);
  EXPECT_EQ(firstWrite(DTM1), nullptr);
  EXPECT_TRUE(firstWrite(DTM2)->partialMode);
  EXPECT_EQ(firstWrite(DTM2)->window, kFullWindow);
  driver.displayFinish(bus, frame.data());
  EXPECT_EQ(fakebus::planeCount(DTM1), 1);  // baseline sync after the waveform
}

// The old 50 ms poll returned early on units that assert BUSY late, so the
// completion wait could see an idle line mid-waveform.
TEST_F(Uc8279DriverTest, LateBusyStartIsAwaitedInsteadOfSkipped) {
  fakebus::startDelayMs = 250;
  ASSERT_TRUE(startFast());
  EXPECT_GE(fakebus::clockMs - fakebus::refreshAt, 250u);
  EXPECT_EQ(fakebus::drfCount, 1);
}

TEST_F(Uc8279DriverTest, MissingBusyStartRetriesOnceThenReinitializes) {
  fakebus::busyNeverStarts = true;
  EXPECT_FALSE(startFast());
  EXPECT_EQ(fakebus::drfCount, 2);  // original DRF plus one soft retry
  EXPECT_EQ(fakebus::resets, 1);    // then a controller reinit
  EXPECT_EQ(bus.busyStartTimeouts(), 2u);

  // Nothing ran, so there is nothing to finish or sync.
  driver.displayFinish(bus, frame.data());
  EXPECT_EQ(fakebus::planeCount(DTM1), 0);

  // The next paint must not trust the stale baseline: clean GC from a rewritten OLD plane.
  fakebus::busyNeverStarts = false;
  fakebus::clearLog();
  ASSERT_TRUE(startFast());
  EXPECT_TRUE(usedGc());
  ASSERT_FALSE(fakebus::planeWrites.empty());
  EXPECT_EQ(fakebus::planeWrites.front().cmd, DTM1);
}

TEST_F(Uc8279DriverTest, GrayStripWindowIsReplacedBeforeTheNextFrame) {
  std::array<uint8_t, 99 * 8> rows{};
  driver.writeGrayscalePlaneStrip(bus, freeink::GrayPlane::Msb, rows.data(), 100, 8);
  ASSERT_NE(fakebus::window, kFullWindow);  // the strip left a narrow PTL behind
  fakebus::clearLog();
  ASSERT_TRUE(startFast());
  ASSERT_NE(firstWrite(DTM2), nullptr);
  EXPECT_EQ(firstWrite(DTM2)->window, kFullWindow);
}

TEST_F(Uc8279DriverTest, PreconditionWindowIsReplacedBeforeTheNextFrame) {
  driver.preconditionGrayscale(bus, 8, 8, 64, 64);
  ASSERT_NE(fakebus::window, kFullWindow);
  fakebus::clearLog();
  ASSERT_TRUE(startFast());
  ASSERT_NE(firstWrite(DTM2), nullptr);
  EXPECT_EQ(firstWrite(DTM2)->window, kFullWindow);
}

// copyGrayscaleLsb() overwrites DTM1. If the gray pass is then abandoned, a DU
// diff against that plane would drive garbage.
TEST_F(Uc8279DriverTest, AbandonedLsbPlaneForcesCleanBaseline) {
  driver.copyGrayscaleLsb(bus, frame.data());
  fakebus::clearLog();
  ASSERT_TRUE(startFast());
  EXPECT_TRUE(usedGc());
  ASSERT_FALSE(fakebus::planeWrites.empty());
  EXPECT_EQ(fakebus::planeWrites.front().cmd, DTM1);
  EXPECT_FALSE(fakebus::planeWrites.front().inverted);
}

TEST_F(Uc8279DriverTest, NightModeFastRedrivesEveryPixel) {
  driver.setBackgroundHint(true);
  ASSERT_TRUE(startFast());
  EXPECT_TRUE(usedDu());
  ASSERT_NE(firstWrite(DTM1), nullptr);
  EXPECT_TRUE(firstWrite(DTM1)->inverted);
  driver.displayFinish(bus, frame.data());
  EXPECT_FALSE(fakebus::planeWrites.back().inverted);  // true baseline restored
}

TEST_F(Uc8279DriverTest, NightModeFullRefreshKeepsTrueOldPlane) {
  driver.setBackgroundHint(true);
  ASSERT_TRUE(driver.displayStart(bus, frame.data(), nullptr, freeink::RefreshMode::Full, false));
  EXPECT_TRUE(usedGc());
  for (const auto& w : fakebus::planeWrites) EXPECT_FALSE(w.inverted);
}

TEST_F(Uc8279DriverTest, DayModeFastLeavesOldPlaneAlone) {
  driver.setBackgroundHint(false);
  ASSERT_TRUE(startFast());
  EXPECT_EQ(firstWrite(DTM1), nullptr);
}
