#pragma once

#include <cstddef>
#include <cstdint>

// Pure helpers for matching CrossDeck GitHub releases. No Arduino or ESP-IDF
// dependencies, so the host test suite covers them (test/ota_release).
namespace ota_release {

// The releases this firmware updates from. Must name the repository that
// .github/workflows/release.yml publishes to: pointing anywhere else would
// offer that project's firmware in place of CrossDeck.
constexpr char kLatestReleaseUrl[] = "https://api.github.com/repos/gustavochanchien/CrossDeck/releases/latest";

struct Version {
  int major = 0;
  int minor = 0;
  int patch = 0;
};

// Skips one leading 'v' or 'V' ("v2.1.0" -> "2.1.0"). Release tags carry it;
// CROSSPOINT_VERSION does not.
const char* stripTagPrefix(const char* tag);

// Reads the leading MAJOR.MINOR.PATCH of a release tag or build version
// ("v2.1.0", "2.1.0-rc+abc", "2.1.0-dev-main-1a2b3c"). False unless all three
// numbers are present.
bool parseVersion(const char* text, Version& out);

// True when latestTag names a newer release than currentVersion. A release
// candidate build treats the final release with the same number as newer.
// Input that does not parse is never newer.
bool isNewer(const char* latestTag, const char* currentVersion);

// Writes the release asset this board installs, matching release.yml:
// "crossdeck-<board>-v<version>.bin". The combined X3/X4 image (board tag
// "x4") is published as "x3-x4". False when the tag is empty or the name does
// not fit in outSize.
bool firmwareAssetName(char* out, size_t outSize, const char* boardName, size_t boardNameLen, const char* tag);

// Decodes a GitHub release asset digest ("sha256:" + 64 hex digits) into 32
// bytes. False when the digest is absent or malformed.
bool parseSha256Digest(const char* digest, uint8_t out[32]);

// True only when `url` is an HTTPS URL pointing at an allow-listed GitHub
// Releases or GitHub release-asset CDN host (no http://, userinfo, non-default
// ports, backslashes, or control characters).
bool isAllowedOtaUrl(const char* url);

}  // namespace ota_release
