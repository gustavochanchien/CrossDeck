#include "ObfuscationUtils.h"

#include <DeviceSecret.h>
#include <Logging.h>
#include <base64.h>
#include <esp_mac.h>
#include <esp_random.h>
#include <mbedtls/base64.h>
#include <mbedtls/sha256.h>

#include <array>
#include <cstring>
#include <limits>

namespace obfuscation {

namespace {
constexpr size_t HW_KEY_LEN = 6;
constexpr char V2_DOMAIN[] = "crossdeck-obf-v2:";

const uint8_t* getHwKey() {
  // Function-local static initialization is synchronized by C++, including
  // on dual-core targets. The previous hand-rolled boolean could expose a
  // partially initialized key to another task.
  static const std::array<uint8_t, HW_KEY_LEN> key = [] {
    std::array<uint8_t, HW_KEY_LEN> value{};
    esp_efuse_mac_get_default(value.data());
    return value;
  }();
  return key.data();
}

bool deriveV2Key(uint8_t outKey[32]) {
  uint8_t secret[32];
  if (!deviceSecret(secret)) return false;

  mbedtls_sha256_context ctx;
  mbedtls_sha256_init(&ctx);
  mbedtls_sha256_starts(&ctx, /*is224=*/0);
  mbedtls_sha256_update(&ctx, reinterpret_cast<const uint8_t*>(V2_DOMAIN), sizeof(V2_DOMAIN) - 1);
  mbedtls_sha256_update(&ctx, secret, sizeof(secret));
  mbedtls_sha256_finish(&ctx, outKey);
  mbedtls_sha256_free(&ctx);
  memset(secret, 0, sizeof(secret));
  return true;
}

void v2StreamXor(const uint8_t key[32], const uint8_t nonce[V2_NONCE_LEN], uint8_t* data, size_t len) {
  uint8_t block[32];
  uint32_t counter = 0;
  size_t offset = 0;
  while (offset < len) {
    uint8_t ctrBytes[4] = {
        static_cast<uint8_t>(counter & 0xFFu),
        static_cast<uint8_t>((counter >> 8) & 0xFFu),
        static_cast<uint8_t>((counter >> 16) & 0xFFu),
        static_cast<uint8_t>((counter >> 24) & 0xFFu),
    };
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts(&ctx, /*is224=*/0);
    mbedtls_sha256_update(&ctx, key, 32);
    mbedtls_sha256_update(&ctx, nonce, V2_NONCE_LEN);
    mbedtls_sha256_update(&ctx, ctrBytes, sizeof(ctrBytes));
    mbedtls_sha256_finish(&ctx, block);
    mbedtls_sha256_free(&ctx);

    const size_t chunk = (len - offset < sizeof(block)) ? (len - offset) : sizeof(block);
    for (size_t i = 0; i < chunk; ++i) {
      data[offset + i] ^= block[i];
    }
    offset += chunk;
    ++counter;
  }
  memset(block, 0, sizeof(block));
}
}  // namespace

void xorTransform(std::string& data) {
  const uint8_t* key = getHwKey();
  for (size_t i = 0; i < data.size(); i++) {
    data[i] ^= key[i % HW_KEY_LEN];
  }
}

String obfuscateToBase64(const std::string& plaintext) {
  if (plaintext.empty()) return "";
  uint8_t v2Key[32];
  if (deriveV2Key(v2Key)) {
    std::string buf(V2_NONCE_LEN + plaintext.size(), '\0');
    uint8_t* raw = reinterpret_cast<uint8_t*>(&buf[0]);
    esp_fill_random(raw, V2_NONCE_LEN);
    memcpy(raw + V2_NONCE_LEN, plaintext.data(), plaintext.size());
    v2StreamXor(v2Key, raw, raw + V2_NONCE_LEN, plaintext.size());
    memset(v2Key, 0, sizeof(v2Key));
    String out(V2_PREFIX);
    out += base64::encode(raw, buf.size());
    return out;
  }
  // Only reached if NVS is unavailable: fall back to legacy format so credentials
  // are still persistable, and will upgrade on next save once NVS recovers.
  std::string temp = plaintext;
  xorTransform(temp);
  return base64::encode(reinterpret_cast<const uint8_t*>(temp.data()), temp.size());
}

std::string deobfuscateFromBase64(const char* encoded, bool* ok) {
  return deobfuscateFromBase64(encoded, std::numeric_limits<size_t>::max(), ok, nullptr);
}

std::string deobfuscateFromBase64(const char* encoded, const size_t maxDecodedLength, bool* ok, bool* tooLong) {
  if (tooLong) *tooLong = false;
  if (encoded == nullptr || encoded[0] == '\0') {
    if (ok) *ok = false;
    return "";
  }
  if (ok) *ok = true;

  const bool isV2 = isCurrentFormat(encoded);
  const char* b64 = isV2 ? (encoded + 3) : encoded;
  size_t encodedLen = strlen(b64);
  if (encodedLen == 0) {
    if (ok) *ok = false;
    return "";
  }

  // First call: get required output buffer size
  size_t decodedLen = 0;
  int ret = mbedtls_base64_decode(nullptr, 0, &decodedLen, reinterpret_cast<const unsigned char*>(b64), encodedLen);
  if (ret != 0 && ret != MBEDTLS_ERR_BASE64_BUFFER_TOO_SMALL) {
    LOG_ERR("OBF", "Base64 decode size query failed (ret=%d)", ret);
    if (ok) *ok = false;
    return "";
  }
  const size_t overhead = isV2 ? V2_NONCE_LEN : 0;
  if (isV2 && decodedLen < V2_NONCE_LEN) {
    if (ok) *ok = false;
    return "";
  }
  if (decodedLen - overhead > maxDecodedLength) {
    if (ok) *ok = false;
    if (tooLong) *tooLong = true;
    return "";
  }
  std::string raw(decodedLen, '\0');
  ret = mbedtls_base64_decode(reinterpret_cast<unsigned char*>(&raw[0]), decodedLen, &decodedLen,
                              reinterpret_cast<const unsigned char*>(b64), encodedLen);
  if (ret != 0) {
    LOG_ERR("OBF", "Base64 decode failed (ret=%d)", ret);
    if (ok) *ok = false;
    return "";
  }
  raw.resize(decodedLen);

  if (isV2) {
    if (decodedLen < V2_NONCE_LEN) {
      if (ok) *ok = false;
      return "";
    }
    uint8_t v2Key[32];
    if (!deriveV2Key(v2Key)) {
      if (ok) *ok = false;
      return "";
    }
    const size_t ptLen = decodedLen - V2_NONCE_LEN;
    std::string result(raw.data() + V2_NONCE_LEN, ptLen);
    v2StreamXor(v2Key, reinterpret_cast<const uint8_t*>(raw.data()), reinterpret_cast<uint8_t*>(&result[0]), ptLen);
    memset(v2Key, 0, sizeof(v2Key));
    return result;
  }

  xorTransform(raw);
  return raw;
}

}  // namespace obfuscation
