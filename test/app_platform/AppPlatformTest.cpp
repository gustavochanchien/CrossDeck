#include <gtest/gtest.h>

#include <HalStorage.h>

#include "apps/AppStore.h"
#include "util/QrCapacity.h"

TEST(QrCapacityTest, ByteModeVersionSelectionAndBounds) {
  EXPECT_EQ(QrUtils::selectVersionForBytes(0), 0u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(1), 1u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(17), 1u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(18), 2u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(78), 4u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(79), 5u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(105), 5u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(114), 6u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(271), 10u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(272), 11u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(395), 13u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(QrUtils::MAX_WASM_QR_BYTES), 15u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(858), 20u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(1732), 30u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(2953), 40u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(2954), 0u);
  EXPECT_EQ(QrUtils::selectVersionForBytes(3000), 0u);
}

TEST(AppStoreTest, SanitizeIdsAndKvKeys) {
  EXPECT_EQ(apps::sanitizeAppId("Hello Counter!! v2"), "hello_counter_v2");
  EXPECT_EQ(apps::sanitizeAppId("   !!!   "), "app");
  EXPECT_EQ(apps::sanitizeKvKey("../Score.DAT"), "score.dat");
  EXPECT_EQ(apps::sanitizeKvKey("state.bak"), "state_bak");
  EXPECT_EQ(apps::sanitizeKvKey("state.tmp"), "state_tmp");
}

TEST(AppStoreTest, ConfigPersistenceRoundTrip) {
  fake_storage::clear();

  apps::AppUserConfig cfg;
  cfg.setEnabled("display_bench", false);
  cfg.setPinned("reading_stats", true);
  cfg.setPinned("plugins", true);
  ASSERT_TRUE(cfg.movePinned("plugins", -1));
  cfg.compactDrawer = false;
  ASSERT_TRUE(apps::saveAppConfig(cfg));

  apps::AppUserConfig loaded;
  ASSERT_TRUE(apps::loadAppConfig(loaded));
  EXPECT_TRUE(loaded.isDisabled("display_bench"));
  EXPECT_EQ(loaded.pinnedRank("plugins"), 0);
  EXPECT_EQ(loaded.pinnedRank("reading_stats"), 1);
  EXPECT_FALSE(loaded.compactDrawer);
}
