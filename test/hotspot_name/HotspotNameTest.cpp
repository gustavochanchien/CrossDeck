#include <gtest/gtest.h>

#include "HotspotName.h"

TEST(HotspotName, SsidIsPrefixedId) { EXPECT_EQ(hotspot_name::ssidFor("K7QX"), "CrossDeck-K7QX"); }

TEST(HotspotName, SanitizeKeepsAllowedCharacters) {
  EXPECT_EQ(hotspot_name::sanitizeId("Scott-X3_2"), "Scott-X3_2");
}

TEST(HotspotName, SanitizeDropsQrSpecialsAndSpaces) {
  // ';', ',', ':' and '\' would need escaping in the WIFI: QR payload.
  EXPECT_EQ(hotspot_name::sanitizeId("a;b,c:d\\e f"), "abcdef");
}

TEST(HotspotName, SanitizeCapsLength) {
  EXPECT_EQ(hotspot_name::sanitizeId("ABCDEFGHIJKLMNOP"), "ABCDEFGHIJKL");
  EXPECT_LE(hotspot_name::ssidFor(hotspot_name::sanitizeId(std::string(40, 'Z'))).size(), 32u);  // Wi-Fi SSID limit
}

TEST(HotspotName, SanitizeOfNothingUsableIsEmpty) {
  EXPECT_TRUE(hotspot_name::sanitizeId("  ;;; ").empty());
  EXPECT_TRUE(hotspot_name::sanitizeId("").empty());
}

TEST(HotspotName, GeneratedIdIsFourUnambiguousCharacters) {
  for (int seed = 0; seed < 256; ++seed) {
    const uint8_t rnd[4] = {static_cast<uint8_t>(seed), static_cast<uint8_t>(seed * 7),
                            static_cast<uint8_t>(seed * 13), static_cast<uint8_t>(seed * 31)};
    const std::string id = hotspot_name::formatGeneratedId(rnd);
    ASSERT_EQ(id.size(), 4u);
    EXPECT_EQ(hotspot_name::sanitizeId(id), id);
    EXPECT_EQ(id.find_first_of("01IO"), std::string::npos) << id;
  }
}
