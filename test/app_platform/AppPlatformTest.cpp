#include <gtest/gtest.h>

#include <HalStorage.h>

#include <algorithm>

#include "apps/AppIcon.h"
#include "apps/AppStore.h"
#include "apps/UnifiedStore.h"
#include "util/MidnightSleepSchedule.h"
#include "util/QrCapacity.h"
#include "util/ReaderDispatch.h"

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
  ASSERT_EQ(pkgs.size(), 33u);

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
  ASSERT_EQ(all.size(), 33u);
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

  EXPECT_EQ(apps::filterStorePackages(all, apps::StoreFilter::All, "").size(), 35u);
  EXPECT_EQ(apps::filterStorePackages(all, apps::StoreFilter::CrossDeckApps, "").size(), 33u);
  EXPECT_EQ(apps::filterStorePackages(all, apps::StoreFilter::LicoriceApps, "").size(), 1u);
  EXPECT_EQ(apps::filterStorePackages(all, apps::StoreFilter::CrossPointPlugins, "").size(), 1u);
  EXPECT_EQ(apps::filterStorePackages(all, apps::StoreFilter::Lockscreens, "").size(), 14u);
  EXPECT_EQ(apps::filterStorePackages(all, apps::StoreFilter::Featured, "").size(), 30u);

  // Case-insensitive search matches title, id, and description.
  const auto byTitle = apps::filterStorePackages(all, apps::StoreFilter::All, "WALLA");
  ASSERT_EQ(byTitle.size(), 1u);
  EXPECT_EQ(all[byTitle[0]].id, "wallabag");

  const auto byId = apps::filterStorePackages(all, apps::StoreFilter::All, "litclock");
  ASSERT_EQ(byId.size(), 1u);
  EXPECT_EQ(all[byId[0]].title, "Literary Clock");

  const auto byDesc = apps::filterStorePackages(all, apps::StoreFilter::Lockscreens, "COMIC");
  ASSERT_EQ(byDesc.size(), 2u);
  EXPECT_EQ(all[byDesc[0]].id, "cd_comics");
  EXPECT_EQ(all[byDesc[1]].id, "xkcd");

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
  for (const char* toolId : {"file_reader", "neko_lite", "reading_stats", "display_bench", "pocketai"}) {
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
  ASSERT_EQ(pkgs.size(), 33u);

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

TEST(UnifiedStoreTest, CompareSemverAndIsVersionNewer) {
  EXPECT_EQ(apps::compareSemver("1.0.0", "1.0.0"), 0);
  EXPECT_EQ(apps::compareSemver("v1.1.0", "1.1.0"), 0);
  EXPECT_EQ(apps::compareSemver("V1.1", "1.1.0"), 0);
  EXPECT_EQ(apps::compareSemver("2", "2.0.0"), 0);
  EXPECT_EQ(apps::compareSemver("  1.2.3 ", "1.2.3"), 0);

  EXPECT_GT(apps::compareSemver("1.1.0", "1.0.0"), 0);
  EXPECT_LT(apps::compareSemver("1.0.0", "1.1.0"), 0);
  EXPECT_GT(apps::compareSemver("1.10.0", "1.2.0"), 0);
  EXPECT_GT(apps::compareSemver("2.0.0", "1.99.99"), 0);
  EXPECT_GT(apps::compareSemver("1.2", "1.1.9"), 0);
  EXPECT_GT(apps::compareSemver("1.1.0", "1.1.0-beta"), 0);
  EXPECT_LT(apps::compareSemver("1.1.0-alpha", "1.1.0-beta"), 0);
  EXPECT_EQ(apps::compareSemver("1.1.0+build1", "1.1.0+build2"), 0);

  EXPECT_EQ(apps::compareSemver("", ""), 0);
  EXPECT_EQ(apps::compareSemver(nullptr, ""), 0);
  EXPECT_GT(apps::compareSemver("1.0.0", ""), 0);
  EXPECT_LT(apps::compareSemver("invalid", "1.0.0"), 0);

  EXPECT_TRUE(apps::isVersionNewer("1.0.0", "1.1.0"));
  EXPECT_TRUE(apps::isVersionNewer("1.1", "v1.2.0"));
  EXPECT_TRUE(apps::isVersionNewer("1.2.0", "1.10.0"));
  EXPECT_TRUE(apps::isVersionNewer("1.1.0-rc1", "1.1.0"));
  EXPECT_TRUE(apps::isVersionNewer("", "1.0.0"));

  EXPECT_FALSE(apps::isVersionNewer("1.1.0", "1.1.0"));
  EXPECT_FALSE(apps::isVersionNewer("1.2.0", "1.1.0"));
  EXPECT_FALSE(apps::isVersionNewer("1.1.0", "1.1"));
  EXPECT_FALSE(apps::isVersionNewer("1.0.0", ""));
  EXPECT_FALSE(apps::isVersionNewer("1.0.0", "not-a-version"));
  EXPECT_FALSE(apps::isVersionNewer("", ""));
}

TEST(UnifiedStoreTest, CrossDeckCatalogVersionStreamingAndSdCacheRoundTrip) {
  fake_storage::clear();

  constexpr const char* kCatalogJson = R"json({
    "name": "CrossDeck Apps",
    "schema_version": 1,
    "base_url": "https://raw.githubusercontent.com/gustavochanchien/crossdeck-apps/main/apps/",
    "apps": [
      {
        "id": "lockstudio",
        "title": "Lockscreen Studio",
        "description": "Custom lockscreen builder",
        "version": "1.1.0",
        "author": "CrossDeck",
        "files": ["manifest.json", "index.lua", "lockscreen.lua", "lib/cfg.lua"]
      },
      {
        "id": "../evil",
        "version": "9.9.9"
      },
      {
        "id": "weather",
        "title": "Weather",
        "version": "1.2.0",
        "files": ["manifest.json", "index.lua"]
      },
      {
        "id": "tasks",
        "version": "1.6.0",
        "badge": "X3 PORT"
      },
      {
        "id": "weather",
        "version": "1.2.5"
      }
    ]
  })json";

  apps::CrossDeckCatalogCache parsed;
  ASSERT_TRUE(apps::parseCrossDeckCatalogVersions(kCatalogJson, std::strlen(kCatalogJson), parsed));
  ASSERT_EQ(parsed.entries.size(), 3u);
  EXPECT_EQ(apps::remoteVersionForApp(parsed, "lockstudio"), "1.1.0");
  EXPECT_EQ(apps::remoteVersionForApp(parsed, "weather"), "1.2.5");
  EXPECT_EQ(apps::remoteVersionForApp(parsed, "tasks"), "1.6.0");
  EXPECT_TRUE(apps::remoteVersionForApp(parsed, "../evil").empty());
  EXPECT_TRUE(apps::remoteVersionForApp(parsed, "nonexistent").empty());

  parsed.updatedAt = 1735776000ULL;
  ASSERT_TRUE(apps::saveCrossDeckCatalogVersions(parsed));
  EXPECT_TRUE(Storage.exists(apps::CROSSDECK_CATALOG_CACHE_FILE));

  apps::CrossDeckCatalogCache loaded;
  ASSERT_TRUE(apps::loadCrossDeckCatalogVersions(loaded));
  EXPECT_EQ(loaded.updatedAt, 1735776000ULL);
  ASSERT_EQ(loaded.entries.size(), 3u);
  EXPECT_EQ(apps::remoteVersionForApp(loaded, "lockstudio"), "1.1.0");
  EXPECT_EQ(apps::remoteVersionForApp(loaded, "weather"), "1.2.5");
  EXPECT_EQ(apps::remoteVersionForApp(loaded, "tasks"), "1.6.0");

  // Applying cached versions populates CrossDeck packages without disturbing Plugin versions.
  auto pkgs = apps::curatedCrossDeckPackages();
  auto plugins = apps::curatedSuggestedPlugins();
  pkgs.push_back(plugins.front());
  const std::string origPluginVer = pkgs.back().version;
  apps::applyCrossDeckCatalogVersions(pkgs, loaded);

  auto findPkg = [&](const char* id) {
    return std::find_if(pkgs.begin(), pkgs.end(), [&](const apps::StorePackage& p) { return p.id == id; });
  };
  ASSERT_NE(findPkg("lockstudio"), pkgs.end());
  EXPECT_EQ(findPkg("lockstudio")->version, "1.1.0");
  EXPECT_EQ(findPkg("tasks")->version, "1.6.0");
  EXPECT_EQ(pkgs.back().version, origPluginVer);

  // Backup recovery when primary cache file is missing.
  const std::string bakPath = std::string(apps::CROSSDECK_CATALOG_CACHE_FILE) + ".bak";
  ASSERT_TRUE(Storage.rename(apps::CROSSDECK_CATALOG_CACHE_FILE, bakPath.c_str()));
  apps::CrossDeckCatalogCache recovered;
  ASSERT_TRUE(apps::loadCrossDeckCatalogVersions(recovered));
  EXPECT_EQ(recovered.updatedAt, 1735776000ULL);
  EXPECT_EQ(apps::remoteVersionForApp(recovered, "lockstudio"), "1.1.0");
}

TEST(UnifiedStoreTest, InvalidateXtAppBytecodeCachesPreservesUserFiles) {
  fake_storage::clear();

  // Standard /xtapps/<id> install with root, lib/, .cache/, and user files/.
  Storage.ensureDirectoryExists("/xtapps");
  Storage.ensureDirectoryExists("/xtapps/lockstudio");
  Storage.ensureDirectoryExists("/xtapps/lockstudio/lib");
  Storage.ensureDirectoryExists("/xtapps/lockstudio/.cache");
  Storage.ensureDirectoryExists("/xtapps/lockstudio/files");

  Storage.writeFile("/xtapps/lockstudio/manifest.json", String("{\"version\":\"1.1.0\"}"));
  Storage.writeFile("/xtapps/lockstudio/index.lua", String("return 1"));
  Storage.writeFile("/xtapps/lockstudio/index.luac", String("stale_root_bytecode"));
  Storage.writeFile("/xtapps/lockstudio/lockscreen.lua", String("return 2"));
  Storage.writeFile("/xtapps/lockstudio/lockscreen.luac", String("stale_lock_bytecode"));
  Storage.writeFile("/xtapps/lockstudio/lib/cfg.lua", String("return {}"));
  Storage.writeFile("/xtapps/lockstudio/lib/cfg.luac", String("stale_lib_bytecode"));
  Storage.writeFile("/xtapps/lockstudio/.cache/index.lua.luac", String("stale_cache_1"));
  Storage.writeFile("/xtapps/lockstudio/.cache/lib__cfg.lua.luac", String("stale_cache_2"));
  Storage.writeFile("/xtapps/lockstudio/files/config.json", String("{\"city\":\"NYC\"}"));
  Storage.writeFile("/xtapps/lockstudio/files/keep_even_if.luac", String("user_data"));

  const size_t removed = apps::invalidateXtAppBytecodeCaches(
      "/xtapps/lockstudio", {"manifest.json", "index.lua", "lockscreen.lua", "lib/cfg.lua"});
  EXPECT_EQ(removed, 5u);

  // All stale .luac caches in root, lib/, and .cache/ must be gone.
  EXPECT_FALSE(Storage.exists("/xtapps/lockstudio/index.luac"));
  EXPECT_FALSE(Storage.exists("/xtapps/lockstudio/lockscreen.luac"));
  EXPECT_FALSE(Storage.exists("/xtapps/lockstudio/lib/cfg.luac"));
  EXPECT_FALSE(Storage.exists("/xtapps/lockstudio/.cache/index.lua.luac"));
  EXPECT_FALSE(Storage.exists("/xtapps/lockstudio/.cache/lib__cfg.lua.luac"));
  EXPECT_FALSE(Storage.exists("/xtapps/lockstudio/.cache"));

  // Source .lua scripts and manifest must remain intact.
  EXPECT_TRUE(Storage.exists("/xtapps/lockstudio/manifest.json"));
  EXPECT_TRUE(Storage.exists("/xtapps/lockstudio/index.lua"));
  EXPECT_TRUE(Storage.exists("/xtapps/lockstudio/lib/cfg.lua"));

  // User data under files/ must NEVER be deleted.
  EXPECT_TRUE(Storage.exists("/xtapps/lockstudio/files/config.json"));
  EXPECT_EQ(Storage.readFile("/xtapps/lockstudio/files/config.json"), String("{\"city\":\"NYC\"}"));
  EXPECT_TRUE(Storage.exists("/xtapps/lockstudio/files/keep_even_if.luac"));

  // Hidden /.xtapps/<id> layout also preserves files/ while removing stale .luac.
  Storage.ensureDirectoryExists("/.xtapps");
  Storage.ensureDirectoryExists("/.xtapps/weather");
  Storage.ensureDirectoryExists("/.xtapps/weather/files");
  Storage.writeFile("/.xtapps/weather/index.lua", String("return 1"));
  Storage.writeFile("/.xtapps/weather/index.luac", String("stale"));
  Storage.writeFile("/.xtapps/weather/files/saved.json", String("{\"ok\":true}"));

  EXPECT_EQ(apps::invalidateXtAppBytecodeCaches("/.xtapps/weather", {"index.lua"}), 1u);
  EXPECT_FALSE(Storage.exists("/.xtapps/weather/index.luac"));
  EXPECT_TRUE(Storage.exists("/.xtapps/weather/files/saved.json"));
}

TEST(UnifiedStoreTest, RealCrossDeckCatalogVersionsWhenConfigured) {
  const char* realPath = std::getenv("CROSSDECK_CATALOG_JSON");
  if (!realPath || !realPath[0]) GTEST_SKIP() << "Set CROSSDECK_CATALOG_JSON to test real CrossDeck catalog";

  std::ifstream ifs(realPath, std::ios::binary);
  ASSERT_TRUE(ifs.good());
  std::ostringstream oss;
  oss << ifs.rdbuf();
  const std::string raw = oss.str();
  ASSERT_GT(raw.size(), 1000u);

  fake_storage::clear();
  ASSERT_TRUE(Storage.writeFile("/.crosspoint/crossdeck_raw.json", String(raw.c_str())));

  apps::CrossDeckCatalogCache parsed;
  std::string err;
  ASSERT_TRUE(apps::parseCrossDeckCatalogVersionsFile("/.crosspoint/crossdeck_raw.json", parsed, &err)) << err;
  EXPECT_GE(parsed.entries.size(), 21u);
  EXPECT_FALSE(apps::remoteVersionForApp(parsed, "lockstudio").empty());
  EXPECT_FALSE(apps::remoteVersionForApp(parsed, "tasks").empty());
  EXPECT_TRUE(apps::isVersionNewer("1.0.0", apps::remoteVersionForApp(parsed, "tasks")));

  parsed.updatedAt = 1735776000ULL;
  ASSERT_TRUE(apps::saveCrossDeckCatalogVersions(parsed));

  apps::CrossDeckCatalogCache loaded;
  ASSERT_TRUE(apps::loadCrossDeckCatalogVersions(loaded));
  EXPECT_EQ(loaded.entries.size(), parsed.entries.size());
  EXPECT_EQ(apps::remoteVersionForApp(loaded, "tasks"), apps::remoteVersionForApp(parsed, "tasks"));
}

TEST(UnifiedStoreTest, InstalledTabUpdateDetectionAndBatchUpdatePreservation) {
  fake_storage::clear();

  // Save a CrossDeck catalog version cache simulating Check for Updates output.
  apps::CrossDeckCatalogCache cache;
  cache.updatedAt = 1735800000ULL;
  cache.entries = {
      {"lockstudio", "1.2.0"},
      {"tasks", "1.6.0"},
      {"weather", "1.1.0"},
      {"notes", "1.0.0"},
  };
  ASSERT_TRUE(apps::saveCrossDeckCatalogVersions(cache));

  apps::CrossDeckCatalogCache loaded;
  ASSERT_TRUE(apps::loadCrossDeckCatalogVersions(loaded));

  auto storePkgs = apps::curatedCrossDeckPackages();
  apps::applyCrossDeckCatalogVersions(storePkgs, loaded);

  // Simulate installed XTApps: 2 outdated (lockstudio, tasks), 1 current (weather), 1 ahead (notes), 1 custom.
  struct InstalledMock {
    std::string id;
    std::string version;
  };
  const std::vector<InstalledMock> installed = {
      {"lockstudio", "1.1.0"},
      {"tasks", "1.5.0"},
      {"weather", "1.1.0"},
      {"notes", "1.0.1"},
      {"custom_local", "0.9.0"},
  };

  std::vector<apps::StorePackage> updatable;
  for (const auto& inst : installed) {
    const std::string remote = apps::remoteVersionForApp(loaded, inst.id);
    if (!remote.empty() && apps::isVersionNewer(inst.version, remote)) {
      const auto it = std::find_if(storePkgs.begin(), storePkgs.end(),
                                   [&](const apps::StorePackage& p) { return p.id == inst.id; });
      ASSERT_NE(it, storePkgs.end());
      updatable.push_back(*it);
    }
  }

  // >= 2 updatable apps triggers Update All (2) on the Installed tab.
  ASSERT_EQ(updatable.size(), 2u);
  EXPECT_EQ(updatable[0].id, "lockstudio");
  EXPECT_EQ(updatable[0].version, "1.2.0");
  EXPECT_EQ(updatable[1].id, "tasks");
  EXPECT_EQ(updatable[1].version, "1.6.0");

  // Simulate Update All iterating across both XTApps: verify files/ is preserved
  // and stale .luac caches are invalidated on every app in the batch.
  for (const auto& pkg : updatable) {
    const std::string dir = "/xtapps/" + pkg.id;
    Storage.ensureDirectoryExists("/xtapps");
    Storage.ensureDirectoryExists(dir.c_str());
    Storage.ensureDirectoryExists((dir + "/lib").c_str());
    Storage.ensureDirectoryExists((dir + "/files").c_str());
    Storage.writeFile((dir + "/index.lua").c_str(), String("return 1"));
    Storage.writeFile((dir + "/index.luac").c_str(), String("stale_root"));
    Storage.writeFile((dir + "/lib/helper.luac").c_str(), String("stale_lib"));
    Storage.writeFile((dir + "/files/user_state.json").c_str(), String("{\"keep\":true}"));

    const auto files = apps::resolvePackageFiles(pkg);
    ASSERT_FALSE(files.empty());
    for (const auto& rel : files) {
      EXPECT_TRUE(apps::isSafeCatalogRelPath(rel));
      EXPECT_NE(rel, "files");
      EXPECT_NE(rel.rfind("files/", 0), 0u);
    }

    const size_t removed = apps::invalidateXtAppBytecodeCaches(dir, files);
    EXPECT_EQ(removed, 2u);
    EXPECT_FALSE(Storage.exists((dir + "/index.luac").c_str()));
    EXPECT_FALSE(Storage.exists((dir + "/lib/helper.luac").c_str()));
    EXPECT_TRUE(Storage.exists((dir + "/files/user_state.json").c_str()));
    EXPECT_EQ(Storage.readFile((dir + "/files/user_state.json").c_str()), String("{\"keep\":true}"));
  }
}

TEST(AppRegistryTest, NekoLiteRemovedFromBuiltinNativeTools) {
  const std::string repoRoot(CROSSDECK_REPO_ROOT);
  {
    std::ifstream regFile(repoRoot + "/src/apps/AppRegistry.cpp");
    ASSERT_TRUE(regFile.good());
    std::ostringstream ss;
    ss << regFile.rdbuf();
    const std::string src = ss.str();
    EXPECT_EQ(src.find("neko_lite"), std::string::npos);
    EXPECT_EQ(src.find("NekoLiteActivity"), std::string::npos);
    EXPECT_NE(src.find("\"file_reader\""), std::string::npos);
    EXPECT_NE(src.find("\"reading_stats\""), std::string::npos);
    EXPECT_NE(src.find("\"display_bench\""), std::string::npos);
  }
  {
    std::ifstream hFile(repoRoot + "/src/apps/NekoLiteActivity.h");
    std::ifstream cppFile(repoRoot + "/src/apps/NekoLiteActivity.cpp");
    EXPECT_FALSE(hFile.good()) << "NekoLiteActivity.h should be removed";
    EXPECT_FALSE(cppFile.good()) << "NekoLiteActivity.cpp should be removed";
  }
}

TEST(ReaderDispatchTest, DefaultsRouteUnsupportedFormatsToFileReader) {
  const reader_dispatch::ReaderPreferences defaults{};  // all 0s

  // Native CrossPoint books & manga stay on CrossPoint engines by default.
  EXPECT_EQ(reader_dispatch::resolveReaderForPath("/Books/Dune.epub", defaults),
            reader_dispatch::ReaderTarget::CrossPointEpub);
  EXPECT_EQ(reader_dispatch::resolveReaderForPath("/Books/Story.fb2", defaults),
            reader_dispatch::ReaderTarget::CrossPointEpub);
  EXPECT_EQ(reader_dispatch::resolveReaderForPath("/Notes/todo.txt", defaults),
            reader_dispatch::ReaderTarget::CrossPointEpub);
  EXPECT_EQ(reader_dispatch::resolveReaderForPath("/Notes/readme.md", defaults),
            reader_dispatch::ReaderTarget::CrossPointEpub);
  EXPECT_EQ(reader_dispatch::resolveReaderForPath("/Manga/ch01.xtc", defaults),
            reader_dispatch::ReaderTarget::CrossPointXtc);
  EXPECT_EQ(reader_dispatch::resolveReaderForPath("/Manga/ch02.xtch", defaults),
            reader_dispatch::ReaderTarget::CrossPointXtc);

  // Formats CrossPoint does not natively support default to FileReader.
  EXPECT_EQ(reader_dispatch::resolveReaderForPath("/Comics/vol1.cbz", defaults),
            reader_dispatch::ReaderTarget::FileReaderVisual);
  EXPECT_TRUE(reader_dispatch::defaultCbzRtl(defaults));
  EXPECT_EQ(reader_dispatch::resolveReaderForPath("/Docs/manual.pdf", defaults),
            reader_dispatch::ReaderTarget::FileReaderPdfAuto);
  EXPECT_EQ(reader_dispatch::resolveReaderForPath("/Photos/cover.webp", defaults),
            reader_dispatch::ReaderTarget::FileReaderVisual);
  EXPECT_EQ(reader_dispatch::resolveReaderForPath("/Photos/scan.jpg", defaults),
            reader_dispatch::ReaderTarget::FileReaderVisual);
  EXPECT_EQ(reader_dispatch::resolveReaderForPath("/Photos/page.png", defaults),
            reader_dispatch::ReaderTarget::FileReaderVisual);
  EXPECT_EQ(reader_dispatch::resolveReaderForPath("/Photos/art.bmp", defaults),
            reader_dispatch::ReaderTarget::FileReaderVisual);
  for (const char* p : {"/cfg/a.json", "/logs/app.log", "/data/t.csv", "/xtapps/x/index.lua", "/a.ini", "/a.yaml",
                        "/a.yml", "/a.xml", "/a.cfg", "/a.conf"}) {
    EXPECT_EQ(reader_dispatch::resolveReaderForPath(p, defaults), reader_dispatch::ReaderTarget::FileReaderTextCode)
        << "Failed for " << p;
  }
}

TEST(ReaderDispatchTest, UserOverridesAndUnsupportedFallbacks) {
  reader_dispatch::ReaderPreferences prefs{};
  prefs.images = 1;    // CrossPoint BmpViewerActivity for BMP/JPG/PNG
  prefs.comics = 1;    // FileReader LTR
  prefs.pdf = 1;       // FileReader Text
  prefs.textCode = 1;  // CrossPoint

  EXPECT_EQ(reader_dispatch::resolveReaderForPath("/Photos/scan.jpg", prefs),
            reader_dispatch::ReaderTarget::CrossPointImageViewer);
  EXPECT_EQ(reader_dispatch::resolveReaderForPath("/Photos/page.png", prefs),
            reader_dispatch::ReaderTarget::CrossPointImageViewer);
  EXPECT_EQ(reader_dispatch::resolveReaderForPath("/Photos/art.bmp", prefs),
            reader_dispatch::ReaderTarget::CrossPointImageViewer);
  // WebP and CBZ are unsupported by CrossPoint's viewer -> always stay on FileReader.
  EXPECT_EQ(reader_dispatch::resolveReaderForPath("/Photos/cover.webp", prefs),
            reader_dispatch::ReaderTarget::FileReaderVisual);
  EXPECT_EQ(reader_dispatch::resolveReaderForPath("/Comics/vol1.cbz", prefs),
            reader_dispatch::ReaderTarget::FileReaderVisual);
  EXPECT_FALSE(reader_dispatch::defaultCbzRtl(prefs));
  EXPECT_EQ(reader_dispatch::resolveReaderForPath("/Docs/manual.pdf", prefs),
            reader_dispatch::ReaderTarget::FileReaderPdfText);
  EXPECT_EQ(reader_dispatch::resolveReaderForPath("/logs/app.log", prefs),
            reader_dispatch::ReaderTarget::CrossPointEpub);

  prefs.pdf = 2;  // FileReader Images
  EXPECT_EQ(reader_dispatch::resolveReaderForPath("/Docs/scan.pdf", prefs),
            reader_dispatch::ReaderTarget::FileReaderPdfImages);
}
