#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// The hotspot's Wi-Fi name is "CrossDeck-<id>". The id is generated once per
// device, so two units in one room don't advertise the same network, and the
// user can change it in Settings > Connectivity. Pure helpers, so the host
// suite pins them; hotspot_identity (HotspotIdentity.h) owns the RNG and the
// saved value.
namespace hotspot_name {

constexpr std::string_view kPrefix = "CrossDeck-";
// Keeps the SSID at 10 + 12 = 22 of Wi-Fi's 32 bytes.
constexpr size_t kMaxIdLength = 12;
constexpr size_t kGeneratedIdLength = 4;

inline bool isIdChar(const char c) {
  return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
}

// Letters, digits, '-' and '_' only, at most kMaxIdLength. The SSID also goes
// into the Wi-Fi QR code (WIFI:T:WPA;S:<ssid>;...), where ';', ',', ':' and '\'
// would need escaping; dropping them keeps the code scannable.
inline std::string sanitizeId(const std::string_view raw) {
  std::string out;
  out.reserve(kMaxIdLength);
  for (const char c : raw) {
    if (out.size() >= kMaxIdLength) break;
    if (isIdChar(c)) out.push_back(c);
  }
  return out;
}

// Four characters from 32 that cannot be misread (no 0/O, no 1/I): about a
// million ids, typed easily from the screen.
inline std::string formatGeneratedId(const uint8_t randomBytes[kGeneratedIdLength]) {
  static constexpr char ALPHABET[33] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ";
  std::string out;
  out.reserve(kGeneratedIdLength);
  for (size_t i = 0; i < kGeneratedIdLength; ++i) {
    out.push_back(ALPHABET[randomBytes[i] & 0x1Fu]);
  }
  return out;
}

inline std::string ssidFor(const std::string_view id) {
  std::string out(kPrefix);
  out.append(id);
  return out;
}

}  // namespace hotspot_name
