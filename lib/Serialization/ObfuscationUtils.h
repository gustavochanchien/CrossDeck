#pragma once

#include <Arduino.h>

#include <cstddef>
#include <cstdint>
#include <string>

/**
 * Credential obfuscation utilities backed by the per-device NVS DeviceSecret.
 *
 * Current ("v2:") format derives a 32-byte key via SHA-256("crossdeck-obf-v2:" ||
 * deviceSecret), generates a fresh 12-byte random nonce per saved secret, and
 * XORs with a SHA-256 counter keystream so neither the public Wi-Fi MAC address
 * nor known plaintext (e.g. JWT prefixes) reveals stored credentials.
 *
 * Legacy entries written without the "v2:" prefix still decode via the legacy
 * 6-byte MAC XOR key so existing SD cards upgrade transparently on next save.
 */
namespace obfuscation {

inline constexpr const char* V2_PREFIX = "v2:";
inline constexpr size_t V2_NONCE_LEN = 12;

// True when `encoded` uses the current DeviceSecret-backed "v2:" format.
inline bool isCurrentFormat(const char* encoded) {
  return encoded != nullptr && encoded[0] == 'v' && encoded[1] == '2' && encoded[2] == ':';
}

// XOR obfuscate/deobfuscate in-place using legacy hardware MAC key (symmetric).
void xorTransform(std::string& data);

// Obfuscate a plaintext string using DeviceSecret ("v2:" + base64(nonce || ct)).
String obfuscateToBase64(const std::string& plaintext);

// Decode base64 and de-obfuscate back to plaintext.
// Returns empty string on invalid base64 input; sets *ok to false if decode fails.
std::string deobfuscateFromBase64(const char* encoded, bool* ok = nullptr);

// Bounded variant. Rejects decoded output larger than maxDecodedLength before
// allocating its result buffer and reports that case through tooLong.
std::string deobfuscateFromBase64(const char* encoded, size_t maxDecodedLength, bool* ok, bool* tooLong);

}  // namespace obfuscation
