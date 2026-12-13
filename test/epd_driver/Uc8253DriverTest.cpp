// Regression tests for the UC8253 (original X3) wake promotion. Issue #30.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>

#include "FakeEpdBus.h"
#include "freeink-sdk/libs/display/FreeInkDisplay/src/driver/Uc8253X3Driver.h"

namespace {
constexpr uint8_t DTM1 = 0x10;
constexpr uint8_t kCdiFullOrFast = 0x29;
constexpr uint8_t kCdiHalf = 0xA9;
std::array<uint8_t, 792 / 8 * 528> frame{};

bool filledOldPlane() {
  return std::find(fakebus::fills.begin(), fakebus::fills.end(), DTM1) != fakebus::fills.end();
}
}  // namespace

class Uc8253DriverTest : public ::testing::Test {
 protected:
  freeink::EpdBus bus;
  freeink::Uc8253X3Driver driver;

  void SetUp() override {
    fakebus::resetAll();
    driver.begin(bus);
    driver.skipInitialResync();  // RED/DTM1 holds the displayed frame; no boot clears
    fakebus::clearLog();
  }
  void paint(freeink::RefreshMode mode, bool turnOff = false) {
    driver.display(bus, frame.data(), nullptr, mode, turnOff);
  }
};

// Before the fix, an explicit Full request on a powered-down panel (after the
// idle power-off) was rewritten to Half and never ran the full clear.
TEST_F(Uc8253DriverTest, FullRequestWhilePanelOffStaysFull) {
  paint(freeink::RefreshMode::Full);
  EXPECT_TRUE(filledOldPlane());
  ASSERT_FALSE(fakebus::cdiFirstBytes.empty());
  EXPECT_EQ(fakebus::cdiFirstBytes.front(), kCdiFullOrFast);
}

TEST_F(Uc8253DriverTest, FastRequestWhilePanelOffIsStillPromotedToHalf) {
  paint(freeink::RefreshMode::Fast);
  EXPECT_FALSE(filledOldPlane());
  ASSERT_FALSE(fakebus::cdiFirstBytes.empty());
  EXPECT_EQ(fakebus::cdiFirstBytes.front(), kCdiHalf);
}

TEST_F(Uc8253DriverTest, FastRequestWhilePanelOnStaysFast) {
  paint(freeink::RefreshMode::Fast);  // powers the panel on (promoted to Half)
  fakebus::clearLog();
  paint(freeink::RefreshMode::Fast);
  EXPECT_FALSE(filledOldPlane());
  ASSERT_FALSE(fakebus::cdiFirstBytes.empty());
  EXPECT_EQ(fakebus::cdiFirstBytes.front(), kCdiFullOrFast);
}
