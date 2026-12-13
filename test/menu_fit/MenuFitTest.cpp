#include <gtest/gtest.h>

#include "MenuFit.h"

// Classic on an X3 (792 px tall): rows start at y=460, the hints at 752.
constexpr int kTop = 460;
constexpr int kAvail = 288;
constexpr int kRow = 45;
constexpr int kGap = 8;
constexpr int kMinRow = 30;

TEST(MenuFit, RowsThatFitKeepTheThemeSize) {
  const auto rows = menufit::fit(kTop, kAvail, 5, kRow, kGap, kMinRow);  // 5*45 + 4*8 = 257
  EXPECT_EQ(rows.top, kTop);
  EXPECT_EQ(rows.rowHeight, kRow);
  EXPECT_EQ(rows.pitch, kRow + kGap);
}

TEST(MenuFit, OverflowingRowsShrinkToFit) {
  // Six rows (Apps plus a Plugins slot) need 310 px of 288.
  const auto rows = menufit::fit(kTop, kAvail, 6, kRow, kGap, kMinRow);
  EXPECT_LT(rows.rowHeight, kRow);
  EXPECT_EQ(rows.pitch, rows.rowHeight + kGap);
  EXPECT_LE(6 * rows.rowHeight + 5 * kGap, kAvail);
}

TEST(MenuFit, NeverBelowTheMinimum) {
  const auto rows = menufit::fit(kTop, 100, 8, kRow, kGap, kMinRow);
  EXPECT_EQ(rows.rowHeight, kMinRow);
}

TEST(MenuFit, EmptyMenuKeepsTheThemeSize) {
  const auto rows = menufit::fit(kTop, 0, 0, kRow, kGap, kMinRow);
  EXPECT_EQ(rows.rowHeight, kRow);
}

TEST(MenuFit, ExactFitIsNotShrunk) {
  const auto rows = menufit::fit(0, 5 * kRow + 4 * kGap, 5, kRow, kGap, kMinRow);
  EXPECT_EQ(rows.rowHeight, kRow);
}
