#include <gtest/gtest.h>

#include <HalStorage.h>

#include <algorithm>

#include "apps/AppIcon.h"
#include "apps/AppStore.h"
#include "apps/UnifiedStore.h"
#include "util/MidnightSleepSchedule.h"
#include "util/QrCapacity.h"

#include <cstdlib>
#include <fstream>
#include <sstream>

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

TEST(UnifiedStoreTest, CuratedCrossDeckCatalogAndLitClockHours) {
  const auto pkgs = apps::curatedCrossDeckPackages();
  ASSERT_EQ(pkgs.size(), 14u);

  const auto it = std::find_if(pkgs.begin(), pkgs.end(), [](const apps::StorePackage& p) { return p.id == "litclock"; });
  ASSERT_NE(it, pkgs.end());
  EXPECT_EQ(it->kind, apps::StorePackageKind::CrossDeckXtApp);
  EXPECT_FALSE(it->usesTouch);
  EXPECT_TRUE(it->isX3Port);
  EXPECT_TRUE(it->isLockscreen);
  EXPECT_TRUE(it->appendLitClockHours);

  const auto files = apps::resolvePackageFiles(*it);
  EXPECT_EQ(files.size(), 28u);  // manifest.json, favicon.ico, index.lua, lockscreen.lua + data/h00..h23.txt
  EXPECT_NE(std::find(files.begin(), files.end(), "favicon.ico"), files.end());
  EXPECT_NE(std::find(files.begin(), files.end(), "data/h00.txt"), files.end());
  EXPECT_NE(std::find(files.begin(), files.end(), "data/h23.txt"), files.end());

  // All 12 original carryover apps were promoted to CrossDeck keypress ports.
  EXPECT_TRUE(apps::curatedLicoricePackages().empty());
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
  auto all = apps::curatedCrossDeckPackages();
  ASSERT_EQ(all.size(), 14u);
  EXPECT_EQ(all[0].id, "lockstudio");
  EXPECT_TRUE(all[0].isFeatured);
  EXPECT_TRUE(all[0].isLockscreen);
  EXPECT_EQ(all[1].id, "magic8ball");
  EXPECT_TRUE(all[1].isFeatured);

  auto licorice = apps::curatedLicoricePackages();
  for (auto& p : licorice) all.push_back(std::move(p));

  const auto suggested = apps::curatedSuggestedPlugins();
  ASSERT_GE(suggested.size(), 8u);
  EXPECT_TRUE(apps::isSuggestedPluginId("fireside-folio"));
  EXPECT_TRUE(apps::isSuggestedPluginId("bookfusion"));

  apps::StorePackage hubPkg;
  hubPkg.kind = apps::StorePackageKind::CrossPointPlugin;
  hubPkg.id = "wallabag";
  hubPkg.title = "Wallabag";
  hubPkg.description = "Read saved articles offline";
  hubPkg.baseUrl = "https://example.com/wallabag/";
  hubPkg.files = {"manifest.json", "device.json"};
  all.push_back(hubPkg);

  apps::StorePackage touchPkg;
  touchPkg.kind = apps::StorePackageKind::LicoriceXtApp;
  touchPkg.id = "sample_touch";
  touchPkg.title = "Sample Touch";
  touchPkg.description = "Third-party touch app";
  touchPkg.baseUrl = "https://example.com/touch/";
  touchPkg.files = {"manifest.json", "index.lua"};
  touchPkg.usesTouch = true;
  all.push_back(touchPkg);

  EXPECT_EQ(apps::filterStorePackages(all, apps::StoreFilter::All, "").size(), 16u);
  EXPECT_EQ(apps::filterStorePackages(all, apps::StoreFilter::CrossDeckApps, "").size(), 14u);
  EXPECT_EQ(apps::filterStorePackages(all, apps::StoreFilter::LicoriceApps, "").size(), 1u);
  EXPECT_EQ(apps::filterStorePackages(all, apps::StoreFilter::CrossPointPlugins, "").size(), 1u);
  EXPECT_EQ(apps::filterStorePackages(all, apps::StoreFilter::Lockscreens, "").size(), 7u);
  EXPECT_EQ(apps::filterStorePackages(all, apps::StoreFilter::Featured, "").size(), 11u);  // lockstudio + magic8ball + 9 featured ports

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

  // Licorice apps remain tagged as touch-oriented and searchable by "licorice".
  const auto byLicorice = apps::filterStorePackages(all, apps::StoreFilter::All, "licorice");
  EXPECT_EQ(byLicorice.size(), 1u);
  EXPECT_STREQ(apps::storeFilterLabel(apps::StoreFilter::LicoriceApps), "Licorice (Touch)");

  // X3 PORT apps are searchable by "x3 port".
  const auto byX3Port = apps::filterStorePackages(all, apps::StoreFilter::All, "x3 port");
  EXPECT_EQ(byX3Port.size(), 12u);

  // Filter cycle wraps cleanly.
  auto f = apps::StoreFilter::Featured;
  f = apps::nextStoreFilter(f);
  EXPECT_EQ(f, apps::StoreFilter::All);
  f = apps::nextStoreFilter(f);
  EXPECT_EQ(f, apps::StoreFilter::Lockscreens);
  f = apps::nextStoreFilter(f);
  EXPECT_EQ(f, apps::StoreFilter::CrossDeckApps);
  f = apps::nextStoreFilter(f);
  EXPECT_EQ(f, apps::StoreFilter::LicoriceApps);
  f = apps::nextStoreFilter(f);
  EXPECT_EQ(f, apps::StoreFilter::CrossPointPlugins);
  f = apps::nextStoreFilter(f);
  EXPECT_EQ(f, apps::StoreFilter::Featured);
}

TEST(UnifiedStoreTest, SdCacheRoundTripStreamingValidationAndLazyLookup) {
  fake_storage::clear();
  EXPECT_FALSE(apps::hasCachedPluginHubCatalog());

  constexpr const char* kCached =
      R"json({"name":"Hub","schema_version":1,"plugins":[
        {"name":"bookfusion","title":"BookFusion","description":"Sync books","version":"1.3.0","base":"https://example.com/bf/","files":["manifest.json","device.json"]},
        {"name":"gutenberg","title":"Project Gutenberg","description":"Free ebooks","base":"https://example.com/g/","files":["manifest.json","device.json"]}
      ]})json";
  ASSERT_TRUE(Storage.writeFile(apps::PLUGIN_HUB_CACHE_FILE, String(kCached)));
  EXPECT_TRUE(apps::hasCachedPluginHubCatalog());

  // Constant-RAM validator returns count without allocating a StorePackage vector.
  size_t validCount = 0;
  std::string err;
  ASSERT_TRUE(apps::validatePluginHubCatalogFile(apps::PLUGIN_HUB_CACHE_FILE, &validCount, &err));
  EXPECT_EQ(validCount, 2u);

  // Summary-only load omits baseUrl & files while marking deferred lookup + featured flag.
  std::vector<apps::StorePackage> summary;
  ASSERT_TRUE(apps::loadCachedPluginHubCatalog(summary, /*summaryOnly=*/true));
  ASSERT_EQ(summary.size(), 2u);
  EXPECT_EQ(summary[0].id, "bookfusion");
  EXPECT_TRUE(summary[0].isFeatured);
  EXPECT_TRUE(summary[0].filesDeferredInHubCache);
  EXPECT_TRUE(summary[0].baseUrl.empty());
  EXPECT_TRUE(summary[0].files.empty());
  EXPECT_EQ(summary[1].id, "gutenberg");
  EXPECT_FALSE(summary[1].isFeatured);

  // On-demand single-entry lookup resolves full baseUrl & files from SD cache.
  apps::StorePackage resolved;
  ASSERT_TRUE(apps::findCachedPluginHubPackageById("gutenberg", resolved));
  EXPECT_EQ(resolved.baseUrl, "https://example.com/g/");
  ASSERT_EQ(resolved.files.size(), 2u);
  EXPECT_EQ(resolved.files[1], "device.json");
}

TEST(UnifiedStoreTest, RealPluginHubCatalogStreamWhenConfigured) {
  const char* realPath = std::getenv("PLUGIN_HUB_REAL_JSON");
  if (!realPath || !realPath[0]) GTEST_SKIP() << "Set PLUGIN_HUB_REAL_JSON to test real catalog";

  std::ifstream ifs(realPath, std::ios::binary);
  ASSERT_TRUE(ifs.good());
  std::ostringstream oss;
  oss << ifs.rdbuf();
  const std::string raw = oss.str();
  ASSERT_GT(raw.size(), 10000u);

  fake_storage::clear();
  ASSERT_TRUE(Storage.writeFile(apps::PLUGIN_HUB_CACHE_FILE, String(raw.c_str())));

  size_t validCount = 0;
  std::string err;
  ASSERT_TRUE(apps::validatePluginHubCatalogFile(apps::PLUGIN_HUB_CACHE_FILE, &validCount, &err)) << err;
  EXPECT_GT(validCount, 40u);

  std::vector<apps::StorePackage> summary;
  ASSERT_TRUE(apps::loadCachedPluginHubCatalog(summary, /*summaryOnly=*/true));
  EXPECT_EQ(summary.size(), validCount);

  apps::StorePackage bf;
  ASSERT_TRUE(apps::findCachedPluginHubPackageById("bookfusion", bf));
  EXPECT_FALSE(bf.baseUrl.empty());
  EXPECT_GE(bf.files.size(), 3u);
}

TEST(MidnightSleepScheduleTest, LicoriceAlignedIntervalWake) {
  // 2026-12-28 12:07:20 UTC, offsetQ=48 (UTC+0)
  uint32_t nowUtc = 0;
  ASSERT_TRUE(MidnightSleepSchedule::utcDateTimeToEpoch(2026, 12, 28, 12, 7, 20, nowUtc));

  // 60s interval -> next minute 12:08:00 + 2s pad = 42s
  const uint32_t t60 = MidnightSleepSchedule::nextAlignedIntervalTargetUtc(nowUtc, 48, 60);
  EXPECT_EQ(t60 - nowUtc, 42u);

  // 900s (15 min) interval -> 12:15:00 + 2s pad = 7m40s + 2s = 462s
  const uint32_t t900 = MidnightSleepSchedule::nextAlignedIntervalTargetUtc(nowUtc, 48, 900);
  EXPECT_EQ(t900 - nowUtc, 462u);

  // 3600s (1 hr) interval -> 13:00:00 + 2s pad = 52m40s + 2s = 3162s
  const uint32_t t3600 = MidnightSleepSchedule::nextAlignedIntervalTargetUtc(nowUtc, 48, 3600);
  EXPECT_EQ(t3600 - nowUtc, 3162u);
}

TEST(AppIconTest, MonogramDrawsCircleAndDistinctLetters) {
  apps::AppIconBitmap iconA;
  apps::AppIconBitmap iconM;
  apps::AppIconBitmap iconFallback;
  apps::renderMonogramIcon("Alpha", iconA);
  apps::renderMonogramIcon("Magic 8-Ball", iconM);
  apps::renderMonogramIcon("!!!", iconFallback);

  // Outer circle ring has ink at top/bottom/left/right midpoints, corners remain clear.
  EXPECT_FALSE(iconA.getPixel(0, 0));
  EXPECT_FALSE(iconA.getPixel(31, 31));
  EXPECT_TRUE(iconA.getPixel(16, 1));
  EXPECT_TRUE(iconA.getPixel(1, 16));
  EXPECT_TRUE(iconA.getPixel(30, 16));
  EXPECT_TRUE(iconA.getPixel(16, 30));

  // Distinct first letters produce distinct bitmaps.
  EXPECT_NE(std::memcmp(iconA.bits, iconM.bits, sizeof(iconA.bits)), 0);
  EXPECT_NE(std::memcmp(iconA.bits, iconFallback.bits, sizeof(iconA.bits)), 0);
}

TEST(AppIconTest, DecodesValidIcoAndRejectsGarbage) {
  std::vector<uint8_t> ico;
  auto push16 = [&](uint16_t v) {
    ico.push_back(static_cast<uint8_t>(v & 0xFF));
    ico.push_back(static_cast<uint8_t>(v >> 8));
  };
  auto push32 = [&](uint32_t v) {
    for (int i = 0; i < 4; ++i) ico.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
  };
  const uint32_t xorSize = 16u * 16u * 4u;
  const uint32_t andSize = 16u * 4u;
  const uint32_t dibSize = 40u + xorSize + andSize;
  push16(0);
  push16(1);
  push16(1);
  ico.push_back(16);
  ico.push_back(16);
  ico.push_back(0);
  ico.push_back(0);
  push16(1);
  push16(32);
  push32(dibSize);
  push32(22);
  push32(40);
  push32(16);
  push32(32);
  push16(1);
  push16(32);
  push32(0);
  push32(xorSize);
  push32(0);
  push32(0);
  push32(0);
  push32(0);
  for (int y = 0; y < 16; ++y) {
    for (int x = 0; x < 16; ++x) {
      const bool inside = (x >= 4 && x < 12 && y >= 4 && y < 12);
      ico.push_back(inside ? 0 : 255);
      ico.push_back(inside ? 0 : 255);
      ico.push_back(inside ? 0 : 255);
      ico.push_back(inside ? 255 : 0);
    }
  }
  ico.insert(ico.end(), andSize, 0);

  apps::AppIconBitmap decoded;
  ASSERT_TRUE(apps::decodeIcoToIcon(ico.data(), ico.size(), decoded));
  EXPECT_TRUE(decoded.getPixel(16, 16));
  EXPECT_FALSE(decoded.getPixel(0, 0));

  const uint8_t bad[8] = {0, 0, 2, 0, 1, 0, 0, 0};
  EXPECT_FALSE(apps::decodeIcoToIcon(bad, sizeof(bad), decoded));
}

TEST(AppIconTest, EmbeddedBuiltinIconsExistForAllCuratedAppsAndTools) {
  for (const auto& pkg : apps::curatedCrossDeckPackages()) {
    apps::AppIconBitmap icon;
    ASSERT_TRUE(apps::renderBuiltinAppIcon(pkg.id, icon)) << "Missing embedded icon for " << pkg.id;
    bool anyInk = false;
    for (uint8_t b : icon.bits) {
      if (b != 0) {
        anyInk = true;
        break;
      }
    }
    EXPECT_TRUE(anyInk) << "Blank embedded icon for " << pkg.id;
  }
  for (const char* toolId : {"neko_lite", "reading_stats", "display_bench", "pocketai"}) {
    apps::AppIconBitmap icon;
    EXPECT_TRUE(apps::renderBuiltinAppIcon(toolId, icon)) << "Missing embedded icon for " << toolId;
  }
  apps::AppIconBitmap unknown;
  EXPECT_FALSE(apps::renderBuiltinAppIcon("nonexistent_app_xyz", unknown));
}

TEST(AppIconTest, AllCuratedCrossDeckPackagesHaveValidFilesAndIcons) {
  const char* dirEnv = std::getenv("XTAPP_CROSSDECK_APPS_DIR");
  if (!dirEnv || !dirEnv[0]) GTEST_SKIP() << "Set XTAPP_CROSSDECK_APPS_DIR to verify catalog files & favicons";

  const std::string base(dirEnv);
  const auto pkgs = apps::curatedCrossDeckPackages();
  ASSERT_EQ(pkgs.size(), 14u);

  for (const auto& pkg : pkgs) {
    SCOPED_TRACE("Package: " + pkg.id);
    const auto files = apps::resolvePackageFiles(pkg);
    ASSERT_FALSE(files.empty());
    bool checkedIco = false;
    for (const auto& rel : files) {
      const std::string full = base + "/" + pkg.id + "/" + rel;
      std::ifstream ifs(full, std::ios::binary);
      ASSERT_TRUE(ifs.good()) << "Missing file: " << full;
      if (rel == "favicon.ico") {
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        apps::AppIconBitmap icon;
        ASSERT_TRUE(apps::decodeIcoToIcon(bytes.data(), bytes.size(), icon)) << "Invalid ICO: " << full;
        checkedIco = true;
      }
    }
    EXPECT_TRUE(checkedIco) << "Missing favicon.ico in file list for " << pkg.id;
  }
}
