#include <gtest/gtest.h>

#include <HalStorage.h>

#include <algorithm>

#include "apps/AppStore.h"
#include "apps/UnifiedStore.h"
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

TEST(UnifiedStoreTest, CuratedLicoriceCatalogAndLitClockHours) {
  const auto pkgs = apps::curatedLicoricePackages();
  ASSERT_EQ(pkgs.size(), 12u);

  const auto it = std::find_if(pkgs.begin(), pkgs.end(), [](const apps::StorePackage& p) { return p.id == "litclock"; });
  ASSERT_NE(it, pkgs.end());
  EXPECT_TRUE(it->isLockscreen);
  EXPECT_TRUE(it->appendLitClockHours);

  const auto files = apps::resolvePackageFiles(*it);
  EXPECT_EQ(files.size(), 27u);  // manifest.json, index.lua, lockscreen.lua + data/h00..h23.txt
  EXPECT_NE(std::find(files.begin(), files.end(), "data/h00.txt"), files.end());
  EXPECT_NE(std::find(files.begin(), files.end(), "data/h23.txt"), files.end());
}

TEST(UnifiedStoreTest, SafetyValidatorsRejectTraversalAndInsecureUrls) {
  EXPECT_TRUE(apps::isSafeCatalogId("bookfusion"));
  EXPECT_TRUE(apps::isSafeCatalogId("my_plugin-1.2"));
  EXPECT_FALSE(apps::isSafeCatalogId(""));
  EXPECT_FALSE(apps::isSafeCatalogId("."));
  EXPECT_FALSE(apps::isSafeCatalogId(".."));
  EXPECT_FALSE(apps::isSafeCatalogId("../evil"));
  EXPECT_FALSE(apps::isSafeCatalogId("a/b"));
  EXPECT_FALSE(apps::isSafeCatalogId(".hidden"));

  EXPECT_TRUE(apps::isSafeCatalogRelPath("manifest.json"));
  EXPECT_TRUE(apps::isSafeCatalogRelPath("assets/icon.png"));
  EXPECT_FALSE(apps::isSafeCatalogRelPath(""));
  EXPECT_FALSE(apps::isSafeCatalogRelPath("/etc/passwd"));
  EXPECT_FALSE(apps::isSafeCatalogRelPath("../secrets.json"));
  EXPECT_FALSE(apps::isSafeCatalogRelPath("data/../../escape.lua"));
  EXPECT_FALSE(apps::isSafeCatalogRelPath("data\\file.txt"));
  EXPECT_FALSE(apps::isSafeCatalogRelPath("dir/"));

  EXPECT_TRUE(apps::isSafeCatalogBaseUrl("https://raw.githubusercontent.com/org/repo/main/"));
  EXPECT_FALSE(apps::isSafeCatalogBaseUrl("http://example.com/plugin/"));
  EXPECT_FALSE(apps::isSafeCatalogBaseUrl("https://"));
  EXPECT_FALSE(apps::isSafeCatalogBaseUrl("https://example.com/bad url/"));
}

TEST(UnifiedStoreTest, ParsePluginHubCatalogFilteringAndCompatibility) {
  constexpr const char* kJson = R"json({
    "plugins": [
      {
        "name": "pluginhub",
        "title": "Plugin Hub",
        "description": "Should be skipped",
        "version": "1.0.0",
        "base": "https://example.com/pluginhub/",
        "files": ["manifest.json", "device.json"]
      },
      {
        "name": "bookfusion",
        "title": "BookFusion",
        "description": "Sync books from BookFusion cloud",
        "version": "1.2.3",
        "base": "https://raw.githubusercontent.com/example/bookfusion/main",
        "files": ["manifest.json", "device.json", "README.md"],
        "compatibility": {
          "firmware_family": "crosspoint",
          "plugin_api_min": 1,
          "requires": ["catalog.lists", "catalog.bundle_install"]
        },
        "extra_unused_blob": "ignored by ArduinoJson filter"
      },
      {
        "name": "future_plugin",
        "title": "Future API Plugin",
        "description": "Needs API 99",
        "version": "2.0.0",
        "base": "https://example.com/future/",
        "files": ["manifest.json"],
        "compatibility": {
          "firmware_family": "crosspoint",
          "plugin_api_min": 99
        }
      },
      {
        "name": "other_family",
        "title": "Wrong Family",
        "base": "https://example.com/other/",
        "files": ["manifest.json"],
        "compatibility": {
          "firmware_family": "otherfw"
        }
      },
      {
        "name": "missing_cap",
        "title": "Missing Cap",
        "base": "https://example.com/cap/",
        "files": ["manifest.json"],
        "compatibility": {
          "requires": ["nonexistent.capability"]
        }
      },
      {
        "name": "unsafe_files",
        "title": "Unsafe Traversal",
        "base": "https://example.com/evil/",
        "files": ["manifest.json", "../token.json"]
      },
      {
        "name": "empty_files",
        "title": "No Files",
        "base": "https://example.com/empty/",
        "files": []
      },
      {
        "name": "web_helper",
        "title": "Web Helper",
        "description": "Browser-only plugin",
        "version": "0.5.0",
        "base": "https://example.com/webhelper/",
        "files": ["manifest.json", "plugin.js"]
      }
    ]
  })json";

  std::vector<apps::StorePackage> out;
  ASSERT_TRUE(apps::parsePluginHubCatalogJson(kJson, std::strlen(kJson), out));
  ASSERT_EQ(out.size(), 2u);
  EXPECT_EQ(out[0].id, "bookfusion");
  EXPECT_EQ(out[0].title, "BookFusion");
  EXPECT_EQ(out[0].version, "1.2.3");
  EXPECT_EQ(out[0].baseUrl, "https://raw.githubusercontent.com/example/bookfusion/main/");
  EXPECT_EQ(out[0].kind, apps::StorePackageKind::CrossPointPlugin);
  EXPECT_EQ(out[0].files.size(), 3u);
  EXPECT_EQ(out[1].id, "web_helper");

  // Also supports bare root JSON array and maxEntries cap.
  constexpr const char* kRootArray = R"json([
    {"name": "p1", "title": "One", "base": "https://example.com/1/", "files": ["manifest.json"]},
    {"name": "p2", "title": "Two", "base": "https://example.com/2/", "files": ["manifest.json"]}
  ])json";
  ASSERT_TRUE(apps::parsePluginHubCatalogJson(kRootArray, std::strlen(kRootArray), out, 1));
  ASSERT_EQ(out.size(), 1u);
  EXPECT_EQ(out[0].id, "p1");
}

TEST(UnifiedStoreTest, SearchAndFilterAcrossUnifiedPackages) {
  auto all = apps::curatedLicoricePackages();
  apps::StorePackage hubPkg;
  hubPkg.kind = apps::StorePackageKind::CrossPointPlugin;
  hubPkg.id = "wallabag";
  hubPkg.title = "Wallabag";
  hubPkg.description = "Read saved articles offline";
  hubPkg.baseUrl = "https://example.com/wallabag/";
  hubPkg.files = {"manifest.json", "device.json"};
  all.push_back(hubPkg);

  EXPECT_EQ(apps::filterStorePackages(all, apps::StoreFilter::All, "").size(), 13u);
  EXPECT_EQ(apps::filterStorePackages(all, apps::StoreFilter::LicoriceApps, "").size(), 12u);
  EXPECT_EQ(apps::filterStorePackages(all, apps::StoreFilter::CrossPointPlugins, "").size(), 1u);
  EXPECT_EQ(apps::filterStorePackages(all, apps::StoreFilter::Lockscreens, "").size(), 6u);

  // Case-insensitive search matches title, id, and description.
  const auto byTitle = apps::filterStorePackages(all, apps::StoreFilter::All, "WALLA");
  ASSERT_EQ(byTitle.size(), 1u);
  EXPECT_EQ(all[byTitle[0]].id, "wallabag");

  const auto byId = apps::filterStorePackages(all, apps::StoreFilter::All, "litclock");
  ASSERT_EQ(byId.size(), 1u);
  EXPECT_EQ(all[byId[0]].title, "Literary Clock");

  const auto byDesc = apps::filterStorePackages(all, apps::StoreFilter::Lockscreens, "COMIC");
  ASSERT_EQ(byDesc.size(), 1u);
  EXPECT_EQ(all[byDesc[0]].id, "xkcd");

  // Filter cycle wraps cleanly.
  auto f = apps::StoreFilter::All;
  f = apps::nextStoreFilter(f);
  EXPECT_EQ(f, apps::StoreFilter::LicoriceApps);
  f = apps::nextStoreFilter(f);
  EXPECT_EQ(f, apps::StoreFilter::CrossPointPlugins);
  f = apps::nextStoreFilter(f);
  EXPECT_EQ(f, apps::StoreFilter::Lockscreens);
  f = apps::nextStoreFilter(f);
  EXPECT_EQ(f, apps::StoreFilter::All);
}

TEST(UnifiedStoreTest, SdCacheRoundTrip) {
  fake_storage::clear();
  EXPECT_FALSE(apps::hasCachedPluginHubCatalog());

  constexpr const char* kCached =
      R"json({"plugins":[{"name":"gutenberg","title":"Project Gutenberg","description":"Free ebooks","base":"https://example.com/g/","files":["manifest.json","device.json"]}]})json";
  ASSERT_TRUE(Storage.writeFile(apps::PLUGIN_HUB_CACHE_FILE, String(kCached)));
  EXPECT_TRUE(apps::hasCachedPluginHubCatalog());

  std::vector<apps::StorePackage> loaded;
  ASSERT_TRUE(apps::loadCachedPluginHubCatalog(loaded));
  ASSERT_EQ(loaded.size(), 1u);
  EXPECT_EQ(loaded[0].id, "gutenberg");
  EXPECT_EQ(loaded[0].title, "Project Gutenberg");
}
