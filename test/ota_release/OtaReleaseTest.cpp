#include <gtest/gtest.h>

#include <cstring>

#include "OtaRelease.h"

using ota_release::firmwareAssetName;
using ota_release::isAllowedOtaUrl;
using ota_release::isNewer;
using ota_release::parseSha256Digest;
using ota_release::parseVersion;
using ota_release::stripTagPrefix;

// The updater must follow CrossDeck's own releases, never another project's:
// a foreign repo's newer tag would install that firmware over CrossDeck.
TEST(OtaRelease, ChecksCrossDeckReleases) {
  EXPECT_STREQ(ota_release::kLatestReleaseUrl,
               "https://api.github.com/repos/gustavochanchien/CrossDeck/releases/latest");
}

TEST(OtaRelease, StripTagPrefix) {
  EXPECT_STREQ(stripTagPrefix("v2.1.0"), "2.1.0");
  EXPECT_STREQ(stripTagPrefix("V2.1.0"), "2.1.0");
  EXPECT_STREQ(stripTagPrefix("2.1.0"), "2.1.0");
  EXPECT_STREQ(stripTagPrefix(""), "");
  EXPECT_STREQ(stripTagPrefix(nullptr), "");
}

TEST(OtaRelease, ParseVersionAcceptsTagsAndBuildStrings) {
  ota_release::Version v;
  ASSERT_TRUE(parseVersion("v2.1.0", v));
  EXPECT_EQ(v.major, 2);
  EXPECT_EQ(v.minor, 1);
  EXPECT_EQ(v.patch, 0);
  ASSERT_TRUE(parseVersion("0.12.34-rc+abc123", v));
  EXPECT_EQ(v.major, 0);
  EXPECT_EQ(v.minor, 12);
  EXPECT_EQ(v.patch, 34);
  ASSERT_TRUE(parseVersion("2.1.0-dev-staging-7c73c3f", v));
  EXPECT_EQ(v.patch, 0);
}

TEST(OtaRelease, ParseVersionRejectsIncompleteInput) {
  ota_release::Version v;
  EXPECT_FALSE(parseVersion(nullptr, v));
  EXPECT_FALSE(parseVersion("", v));
  EXPECT_FALSE(parseVersion("v", v));
  EXPECT_FALSE(parseVersion("2.1", v));
  EXPECT_FALSE(parseVersion("2.x.0", v));
  EXPECT_FALSE(parseVersion("-1.0.0", v));
  EXPECT_FALSE(parseVersion("1234567890.0.0", v));  // would overflow int
}

// Regression: the old code ran sscanf("%d.%d.%d") straight on "v2.1.0", which
// matched nothing and compared uninitialized ints.
TEST(OtaRelease, VPrefixedTagComparesNumerically) {
  EXPECT_TRUE(isNewer("v2.1.1", "2.1.0"));
  EXPECT_TRUE(isNewer("v2.2.0", "2.1.9"));
  EXPECT_TRUE(isNewer("v3.0.0", "2.9.9"));
  EXPECT_FALSE(isNewer("v2.1.0", "2.1.0"));
  EXPECT_FALSE(isNewer("v2.0.9", "2.1.0"));
  EXPECT_FALSE(isNewer("v1.9.9", "2.0.0"));
}

TEST(OtaRelease, NumericNotLexicalComparison) {
  EXPECT_TRUE(isNewer("v2.10.0", "2.9.0"));
  EXPECT_FALSE(isNewer("v2.9.0", "2.10.0"));
}

TEST(OtaRelease, ReleaseCandidateMovesToFinalRelease) {
  EXPECT_TRUE(isNewer("v2.1.0", "2.1.0-rc+abc123"));
  EXPECT_FALSE(isNewer("v2.1.0", "2.1.0-dev-main-abc123"));
  EXPECT_FALSE(isNewer("v2.0.0", "2.1.0-rc+abc123"));
}

TEST(OtaRelease, UnparseableIsNeverNewer) {
  EXPECT_FALSE(isNewer("latest", "2.1.0"));
  EXPECT_FALSE(isNewer("v2.2.0", "unknown"));
  EXPECT_FALSE(isNewer("", ""));
}

// Names must match what .github/workflows/release.yml uploads:
// <matrix.firmware>-v<version>.bin.
TEST(OtaRelease, AssetNamesMatchReleaseWorkflow) {
  char name[48];
  ASSERT_TRUE(firmwareAssetName(name, sizeof(name), "x4", 2, "v2.2.0"));
  EXPECT_STREQ(name, "crossdeck-x3-x4-v2.2.0.bin");
  ASSERT_TRUE(firmwareAssetName(name, sizeof(name), "x4c", 3, "v2.2.0"));
  EXPECT_STREQ(name, "crossdeck-x4c-v2.2.0.bin");
  ASSERT_TRUE(firmwareAssetName(name, sizeof(name), "x4pro", 5, "v2.2.0"));
  EXPECT_STREQ(name, "crossdeck-x4pro-v2.2.0.bin");
  ASSERT_TRUE(firmwareAssetName(name, sizeof(name), "sticky", 6, "v2.2.0"));
  EXPECT_STREQ(name, "crossdeck-sticky-v2.2.0.bin");
}

TEST(OtaRelease, AssetNameUsesBoardNameLength) {
  // board_tag::boardName() points into "CROSSPOINT-BOARD-V1:x4;" and is not
  // terminated at the name boundary.
  const char tag[] = "x4c;trailing";
  char name[48];
  ASSERT_TRUE(firmwareAssetName(name, sizeof(name), tag, 3, "v2.2.0"));
  EXPECT_STREQ(name, "crossdeck-x4c-v2.2.0.bin");
  ASSERT_TRUE(firmwareAssetName(name, sizeof(name), "x4;", 2, "v2.2.0"));
  EXPECT_STREQ(name, "crossdeck-x3-x4-v2.2.0.bin");
}

TEST(OtaRelease, AssetNameAcceptsUnprefixedTag) {
  char name[48];
  ASSERT_TRUE(firmwareAssetName(name, sizeof(name), "x4", 2, "2.2.0"));
  EXPECT_STREQ(name, "crossdeck-x3-x4-v2.2.0.bin");
}

TEST(OtaRelease, AssetNameRejectsEmptyOrOversized) {
  char name[48];
  EXPECT_FALSE(firmwareAssetName(name, sizeof(name), "x4", 2, ""));
  EXPECT_STREQ(name, "");
  EXPECT_FALSE(firmwareAssetName(name, sizeof(name), "x4", 2, "v"));
  EXPECT_FALSE(firmwareAssetName(name, sizeof(name), "", 0, "v2.2.0"));
  char tiny[12];
  EXPECT_FALSE(firmwareAssetName(tiny, sizeof(tiny), "x4", 2, "v2.2.0"));
  EXPECT_STREQ(tiny, "");
}

TEST(OtaRelease, ParsesSha256Digest) {
  uint8_t out[32];
  // Mixed-case hex is accepted.
  ASSERT_TRUE(parseSha256Digest("sha256:000102030405060708090a0b0c0d0e0f101112131415161718191A1B1C1D1E1F", out));
  for (int i = 0; i < 32; ++i) EXPECT_EQ(out[i], i) << "byte " << i;
}

TEST(OtaRelease, RejectsMalformedDigest) {
  uint8_t out[32];
  memset(out, 0xAB, sizeof(out));
  EXPECT_FALSE(parseSha256Digest(nullptr, out));
  EXPECT_FALSE(parseSha256Digest("", out));
  EXPECT_FALSE(parseSha256Digest("sha256:", out));
  EXPECT_FALSE(parseSha256Digest("sha1:0011", out));
  EXPECT_FALSE(parseSha256Digest("SHA256:000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", out));
  EXPECT_FALSE(parseSha256Digest("sha256:000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1", out));
  EXPECT_FALSE(parseSha256Digest("sha256:000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1g", out));
  EXPECT_FALSE(
      parseSha256Digest("sha256:000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1fff", out));
  // A failed parse leaves the output untouched.
  for (const uint8_t b : out) EXPECT_EQ(b, 0xAB);
}

TEST(OtaRelease, AllowsOnlyHttpsGitHubReleaseHosts) {
  EXPECT_TRUE(isAllowedOtaUrl(ota_release::kLatestReleaseUrl));
  EXPECT_TRUE(isAllowedOtaUrl("https://github.com/gustavochanchien/CrossDeck/releases/download/v2.2.0/fw.bin"));
  EXPECT_TRUE(isAllowedOtaUrl("https://objects.githubusercontent.com/github-production-release-asset/123"));
  EXPECT_TRUE(isAllowedOtaUrl("https://release-assets.githubusercontent.com/github-production-release-asset/123"));
  EXPECT_TRUE(isAllowedOtaUrl("https://releases.githubusercontent.com/asset.bin"));
  EXPECT_TRUE(isAllowedOtaUrl("HTTPS://API.GITHUB.COM/repos/gustavochanchien/CrossDeck/releases/latest"));

  // Plain HTTP and non-HTTPS schemes must be refused.
  EXPECT_FALSE(isAllowedOtaUrl("http://github.com/gustavochanchien/CrossDeck/releases/download/v2.2.0/fw.bin"));
  EXPECT_FALSE(isAllowedOtaUrl("http://objects.githubusercontent.com/asset.bin"));
  EXPECT_FALSE(isAllowedOtaUrl("ftp://github.com/asset.bin"));
  EXPECT_FALSE(isAllowedOtaUrl("//github.com/asset.bin"));

  // Foreign hosts, lookalikes, userinfo, explicit ports, and malformed URLs must be refused.
  EXPECT_FALSE(isAllowedOtaUrl(nullptr));
  EXPECT_FALSE(isAllowedOtaUrl(""));
  EXPECT_FALSE(isAllowedOtaUrl("https://"));
  EXPECT_FALSE(isAllowedOtaUrl("https://evil.example/fw.bin"));
  EXPECT_FALSE(isAllowedOtaUrl("https://github.com.evil.example/fw.bin"));
  EXPECT_FALSE(isAllowedOtaUrl("https://evil-github.com/fw.bin"));
  EXPECT_FALSE(isAllowedOtaUrl("https://github.com@evil.example/fw.bin"));
  EXPECT_FALSE(isAllowedOtaUrl("https://github.com:8443/fw.bin"));
  EXPECT_FALSE(isAllowedOtaUrl("https://github.com\\@evil.example/fw.bin"));
  EXPECT_FALSE(isAllowedOtaUrl("https://github.com/fw.bin\r\nX-Inject: 1"));
}
