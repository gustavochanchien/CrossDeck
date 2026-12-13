#include <gtest/gtest.h>

#include "network/ProtectedPaths.h"

using protectedpaths::isHiddenSegment;
using protectedpaths::isPluginPath;
using protectedpaths::isProtectedUserPath;
using protectedpaths::isSensitivePath;

TEST(ProtectedPaths, CredentialStoresAreSensitive) {
  EXPECT_TRUE(isSensitivePath("/.crosspoint/wifi.json"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/opds.json"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/koreader.json"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/opds_tokens.json"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/lcp_passphrases.json"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/lcp_device.json"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/opds_tokens.json.tmp"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/LCP_DEVICE.JSON"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/wifi.json.tmp"));
  EXPECT_TRUE(isSensitivePath("/.CrossPoint/WIFI.json"));
  EXPECT_TRUE(isSensitivePath("/.crossink/qr_wallet.json"));
  EXPECT_TRUE(isSensitivePath("/.CROSSINK/QR_WALLET.JSON.tmp"));
  EXPECT_TRUE(isSensitivePath("/.crossink/app"));
  EXPECT_TRUE(isSensitivePath("/.crossink/app/app.js"));
}

TEST(ProtectedPaths, SpellingVariantsCannotDodgeTheMatch) {
  EXPECT_TRUE(isSensitivePath("/.crosspoint/./wifi.json"));
  EXPECT_TRUE(isSensitivePath("//.crosspoint//wifi.json"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/plugins/../wifi.json"));
  EXPECT_TRUE(isSensitivePath(".crosspoint/opds.json"));
}

TEST(ProtectedPaths, NamesSdFatWouldTrimOrAliasStillMatch) {
  EXPECT_TRUE(isSensitivePath("/.crosspoint/wifi.json."));
  EXPECT_TRUE(isSensitivePath("/.crosspoint./wifi.json"));
  EXPECT_TRUE(isSensitivePath("/ .crosspoint/ wifi.json"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint ./opds.json"));
  EXPECT_TRUE(isSensitivePath("/CROSSP~1/wifi.json"));
  EXPECT_TRUE(isSensitivePath("/.crosspoint/WIFI~1.JSO"));
  EXPECT_TRUE(isSensitivePath("/CROSSP~1/WIFI~1.JSO"));
  EXPECT_TRUE(isSensitivePath("/CROSSP~1"));                 // WebDAV PROPFIND would list the stores
  EXPECT_FALSE(isSensitivePath("/Books/Photos/IMG~1.JPG"));  // too deep to reach a store
  EXPECT_FALSE(isSensitivePath("/Books/a~b.epub"));
}

TEST(ProtectedPaths, EverythingElseStaysReachable) {
  EXPECT_FALSE(isSensitivePath("/.crosspoint/settings.json"));
  EXPECT_FALSE(isSensitivePath("/.crosspoint/library.idx"));
  EXPECT_FALSE(isSensitivePath("/.crosspoint/month-wallpaper.json"));
  EXPECT_FALSE(isSensitivePath("/.fonts/Noto/Noto_14.cpfont"));
  EXPECT_FALSE(isSensitivePath("/Books/wifi.json"));
}

TEST(ProtectedPaths, PluginPathRules) {
  EXPECT_FALSE(isPluginPath("/.crosspoint/plugins/../wifi.json"));
  EXPECT_FALSE(isPluginPath("/.crosspoint/./koreader.json"));
  EXPECT_FALSE(isPluginPath("/.crosspoint/opds_tokens.json"));
  EXPECT_FALSE(isPluginPath("/.crosspoint/lcp_passphrases.json"));
  EXPECT_FALSE(isPluginPath("/.crosspoint/lcp_device.json"));
  EXPECT_FALSE(isPluginPath("relative/path"));
  EXPECT_FALSE(isPluginPath("/"));
  EXPECT_TRUE(isPluginPath("/.crosspoint/month-wallpaper.json"));
  EXPECT_TRUE(isPluginPath("/Books/new.epub"));
}

TEST(ProtectedPaths, UnifiedUserFileApiProtection) {
  // Dot folders, traversal variants, and case-insensitive hidden system folders
  EXPECT_TRUE(isProtectedUserPath("/.crosspoint"));
  EXPECT_TRUE(isProtectedUserPath("/.crosspoint/anything.txt"));
  EXPECT_TRUE(isProtectedUserPath("/.CROSSPOINT/sub"));
  EXPECT_TRUE(isProtectedUserPath("/x/../.crosspoint/foo.epub"));
  EXPECT_TRUE(isProtectedUserPath("/.crossink/qr_wallet.json"));
  EXPECT_TRUE(isProtectedUserPath("/system volume information/IndexerVolumeGuid"));
  EXPECT_TRUE(isProtectedUserPath("/SYSTEM VOLUME INFORMATION"));
  EXPECT_TRUE(isProtectedUserPath("/xtcache/book.bmp"));
  EXPECT_TRUE(isProtectedUserPath("/XTCache."));
  EXPECT_TRUE(isProtectedUserPath("/CROSSP~1/opds_tokens.json"));
  EXPECT_TRUE(isProtectedUserPath(""));

  // Normal user books, folders, and root remain accessible
  EXPECT_FALSE(isProtectedUserPath("/"));
  EXPECT_FALSE(isProtectedUserPath("/Books"));
  EXPECT_FALSE(isProtectedUserPath("/Books/novel.epub"));
  EXPECT_FALSE(isProtectedUserPath("/./Books/novel.epub"));

  // Case-insensitive hidden segment helper
  EXPECT_TRUE(isHiddenSegment("system volume information", 25));
  EXPECT_TRUE(isHiddenSegment("xtcache", 7));
  EXPECT_TRUE(isHiddenSegment(" .hidden ", 9));
  EXPECT_FALSE(isHiddenSegment("Books", 5));
}
