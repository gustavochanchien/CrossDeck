#include "OtaUpdater.h"

// clang-format off
// HttpDownloader.h pulls Arduino/SdFat, whose macros collide with lwip's
// ip4_addr.h unless seen first. Pin this order; clang-format would otherwise sort
// the local header last and break the build.
#include "HttpDownloader.h"
#include <Arduino.h>
#include <Logging.h>
#include <Memory.h>
#include <ReleaseJsonParser.h>
#include <esp_ota_ops.h>
#include <mbedtls/sha256.h>
// clang-format on

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

#include "FirmwareBoardTag.h"
#include "FirmwareFlasher.h"
#include "OtaRelease.h"

namespace {

std::string formatLowMemoryDetail(const uint32_t freeHeap) {
  char buf[48];
  std::snprintf(buf, sizeof(buf), "Low memory (%uKB free)", static_cast<unsigned>(freeHeap / 1024));
  return buf;
}

// Same floor the other TLS screens use (HttpDownloader.h). Below it the TLS
// session or its record buffer can fail mid-transfer, and with -fno-exceptions
// an interior allocation failure aborts the device instead of returning.
bool hasTlsHeadroom(const char* step, std::string& detailOut) {
  const uint32_t freeHeap = ESP.getFreeHeap();
  const uint32_t maxAlloc = ESP.getMaxAllocHeap();
  if (freeHeap >= HttpDownloader::MIN_TLS_FREE_HEAP && maxAlloc >= HttpDownloader::MIN_TLS_MAX_ALLOC) return true;
  detailOut = formatLowMemoryDetail(freeHeap);
  LOG_ERR("OTA", "%s: low heap for TLS (free %u, max block %u; need %u / %u)", step, static_cast<unsigned>(freeHeap),
          static_cast<unsigned>(maxAlloc), static_cast<unsigned>(HttpDownloader::MIN_TLS_FREE_HEAP),
          static_cast<unsigned>(HttpDownloader::MIN_TLS_MAX_ALLOC));
  return false;
}

std::string formatHttpFailureDetail(const int httpCode) {
  if (httpCode == 404) {
    return "HTTP 404 · No release yet";
  }
  if (httpCode > 0) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "HTTP %d", httpCode);
    return buf;
  }
  const std::string& dlErr = HttpDownloader::lastErrorDetail();
  return !dlErr.empty() ? dlErr : "Network / TLS error";
}

}  // namespace

OtaUpdater::OtaUpdaterError OtaUpdater::checkForUpdate() {
  LOG_DBG("OTA", "Checking for update (current: %s)", CROSSPOINT_VERSION);
  updateAvailable = false;
  hasExpectedSha256 = false;
  latestVersion.clear();
  otaUrl.clear();
  otaSize = 0;
  totalSize = 0;
  lastHttpCode_ = 0;
  lastErrorDetail_.clear();

  if (!hasTlsHeadroom("check", lastErrorDetail_)) return LOW_MEMORY_ERROR;

  // Stream the ~32KB release JSON straight into the parser as it arrives.
  // Buffering the whole body in a std::string would add a growing allocation
  // on top of the TLS session's heap during the fetch; with -fno-exceptions an
  // OOM there aborts. fetchUrl handles the verified-https GET, redirects, and
  // User-Agent (see HttpDownloader).
  // Heap-allocated: the parser embeds a 2 KB JSON token buffer.
  auto releaseParserPtr = makeUniqueNoThrow<ReleaseJsonParser>();
  if (!releaseParserPtr) {
    lastErrorDetail_ = formatLowMemoryDetail(ESP.getFreeHeap());
    LOG_ERR("OTA", "OOM: release parser");
    return OOM_ERROR;
  }
  ReleaseJsonParser& releaseParser = *releaseParserPtr;
  releaseParser.setFirmwareAssetName("");
  // Each board updates from the asset release.yml publishes for it,
  // crossdeck-<board>-v<version>.bin (see OtaRelease.h). The asset name needs
  // the tag, so feed byte-by-byte until tag_name arrives; GitHub sends it
  // before the assets array.
  char assetName[48] = {};
  bool assetNameSet = false;
  const std::vector<HttpDownloader::Header> headers = {{"Accept", "application/vnd.github+json"}};
  const bool ok = HttpDownloader::fetchUrl(
      ota_release::kLatestReleaseUrl,
      [&](const uint8_t* data, size_t len) {
        size_t offset = 0;
        while (!assetNameSet && offset < len) {
          releaseParser.feed(reinterpret_cast<const char*>(data + offset), 1);
          offset++;
          if (releaseParser.foundTag()) {
            if (!ota_release::firmwareAssetName(assetName, sizeof(assetName), board_tag::boardName(),
                                                board_tag::boardNameLen(), releaseParser.getTagName())) {
              LOG_ERR("OTA", "Cannot build asset name for tag %s", releaseParser.getTagName());
            }
            // An empty name matches no asset, which reports NO_UPDATE below.
            releaseParser.setFirmwareAssetName(assetName);
            assetNameSet = true;
          }
        }
        if (offset < len) releaseParser.feed(reinterpret_cast<const char*>(data + offset), len - offset);
        return true;
      },
      "", "", headers);
  lastHttpCode_ = HttpDownloader::lastStatus();
  if (!ok) {
    lastErrorDetail_ = formatHttpFailureDetail(lastHttpCode_);
    LOG_ERR("OTA", "Release check fetch failed (HTTP %d: %s)", lastHttpCode_, lastErrorDetail_.c_str());
    return HTTP_ERROR;
  }

  LOG_DBG("OTA", "Parser results: tag=%s firmware=%s", releaseParser.foundTag() ? "yes" : "no",
          releaseParser.foundFirmware() ? "yes" : "no");

  if (!releaseParser.foundTag()) {
    lastErrorDetail_ = "Invalid release JSON";
    LOG_ERR("OTA", "No tag_name in release JSON");
    return JSON_PARSE_ERROR;
  }

  // Release tags are "v<version>"; CROSSPOINT_VERSION has no prefix. Store the
  // bare number so the confirmation / no-update screen shows both the same way.
  latestVersion = ota_release::stripTagPrefix(releaseParser.getTagName());

  if (!releaseParser.foundFirmware()) {
    char buf[80];
    std::snprintf(buf, sizeof(buf), "No %.*s firmware in v%s", static_cast<int>(board_tag::boardNameLen()),
                  board_tag::boardName(), latestVersion.c_str());
    lastErrorDetail_ = buf;
    LOG_INF("OTA", "No %s asset in latest release", assetName);
    return NO_UPDATE;
  }

  otaUrl = releaseParser.getFirmwareUrl();
  otaSize = releaseParser.getFirmwareSize();
  totalSize = otaSize;
  if (!ota_release::isAllowedOtaUrl(otaUrl.c_str())) {
    lastErrorDetail_ = "Untrusted OTA asset URL";
    LOG_ERR("OTA", "Rejected OTA asset URL outside GitHub allow-list: %s", otaUrl.c_str());
    return VERIFY_ERROR;
  }
  hasExpectedSha256 = ota_release::parseSha256Digest(releaseParser.getFirmwareDigest(), expectedSha256);
  if (!hasExpectedSha256) {
    lastErrorDetail_ = "Missing SHA-256 digest";
    LOG_ERR("OTA", "Release asset is missing a valid sha256 digest; refusing unverified update");
    return VERIFY_ERROR;
  }
  updateAvailable = true;

  LOG_DBG("OTA", "Found update: version=%s size=%zu", latestVersion.c_str(), otaSize);
  LOG_DBG("OTA", "Firmware URL: %s", otaUrl.c_str());
  return OK;
}

bool OtaUpdater::isUpdateNewer() const {
  return updateAvailable && ota_release::isNewer(latestVersion.c_str(), CROSSPOINT_VERSION);
}

const std::string& OtaUpdater::getLatestVersion() const { return latestVersion; }

OtaUpdater::OtaUpdaterError OtaUpdater::installUpdate(ProgressCallback onProgress, void* ctx) {
  lastHttpCode_ = 0;
  lastErrorDetail_.clear();

  if (!isUpdateNewer()) {
    lastErrorDetail_ = "No newer update";
    return UPDATE_OLDER_ERROR;
  }
  if (!ota_release::isAllowedOtaUrl(otaUrl.c_str()) || !hasExpectedSha256) {
    lastErrorDetail_ = "Unverified OTA package";
    LOG_ERR("OTA", "Refusing install: unverified OTA URL or missing sha256 digest");
    return VERIFY_ERROR;
  }
  if (!hasTlsHeadroom("install", lastErrorDetail_)) return LOW_MEMORY_ERROR;

  // esp_https_ota is hardwired to esp-tls/mbedTLS, whose precompiled build on this
  // package can't negotiate TLS 1.3 (see SecureClient.h). Drive the OTA partition
  // ourselves and stream the firmware through HttpDownloader, which runs over
  // wolfSSL when FREEINK_NET_WOLFSSL is set, reusing its redirect handling for the
  // GitHub -> CDN hop.
  const esp_partition_t* updatePartition = esp_ota_get_next_update_partition(nullptr);
  if (!updatePartition) {
    lastErrorDetail_ = "No OTA partition available";
    LOG_ERR("OTA", "No OTA partition available");
    return INTERNAL_UPDATE_ERROR;
  }

  esp_ota_handle_t otaHandle = 0;
  esp_err_t esp_err = esp_ota_begin(updatePartition, OTA_SIZE_UNKNOWN, &otaHandle);
  if (esp_err != ESP_OK) {
    lastErrorDetail_ = "OTA flash begin failed";
    LOG_ERR("OTA", "esp_ota_begin failed: %s", esp_err_to_name(esp_err));
    return INTERNAL_UPDATE_ERROR;
  }

  processedSize = 0;
  int lastReportedPct = -1;
  bool flashOk = true;
  // The image streams in chunks; only the first bytes carry the header. Buffer
  // the first 14 bytes so we can read chip_id (esp_image_header_t offset 12)
  // and reject a wrong-MCU image before it overwrites the OTA partition.
  uint8_t hdr[14];
  size_t hdrLen = 0;
  bool wrongChip = false;
  // All S3 boards share a chip_id, so also scan the stream for the embedded
  // board tag (FirmwareBoardTag.h). An untagged image passes; a tag naming a
  // different board aborts the download. The wrong image may partially land in
  // the inactive OTA slot, but esp_ota_abort() below means it never becomes
  // the boot target.
  board_tag::Scanner tagScanner;
  // Hash every byte written to flash. The downloader resumes a dropped
  // transfer with a Range request, so the sink still sees each byte once and
  // in order, and the running hash stays valid across resumes.
  mbedtls_sha256_context shaCtx;
  mbedtls_sha256_init(&shaCtx);
  mbedtls_sha256_starts(&shaCtx, /*is224=*/0);
  const bool fetchOk = HttpDownloader::fetchUrl(otaUrl, [&](const uint8_t* data, size_t len) {
    if (hdrLen < sizeof(hdr)) {
      const size_t take = std::min(len, sizeof(hdr) - hdrLen);
      std::memcpy(hdr + hdrLen, data, take);
      hdrLen += take;
      if (hdrLen == sizeof(hdr)) {
        uint16_t imageChip;
        std::memcpy(&imageChip, hdr + 12, sizeof(imageChip));
        const uint16_t deviceChip = firmware_flash::runningPartitionChipId();
        if (deviceChip != 0xFFFF && imageChip != deviceChip) {
          LOG_ERR("OTA", "wrong chip: image=0x%04X device=0x%04X", imageChip, deviceChip);
          wrongChip = true;
          return false;  // abort the transfer
        }
      }
    }
    tagScanner.feed(data, len);
    if (tagScanner.mismatch()) {
      LOG_ERR("OTA", "wrong board: image=%s device=%.*s", tagScanner.foundName(),
              static_cast<int>(board_tag::boardNameLen()), board_tag::boardName());
      return false;  // abort the transfer
    }
    if (esp_ota_write(otaHandle, data, len) != ESP_OK) {
      flashOk = false;
      return false;  // abort the transfer
    }
    mbedtls_sha256_update(&shaCtx, data, len);
    processedSize += len;
    // Fire the callback only on whole-percent change. Per-chunk updates wake the
    // render task, whose framebuffer work contends with TLS on the internal arena,
    // and e-ink can't repaint faster than a percent tick anyway.
    if (onProgress && totalSize > 0) {
      const int pct = static_cast<int>(static_cast<uint64_t>(processedSize) * 100 / totalSize);
      if (pct != lastReportedPct) {
        lastReportedPct = pct;
        onProgress(ctx);
      }
    }
    return true;
  });

  uint8_t actualSha256[32];
  mbedtls_sha256_finish(&shaCtx, actualSha256);
  mbedtls_sha256_free(&shaCtx);

  if (wrongChip || tagScanner.mismatch()) {
    lastErrorDetail_ = "Wrong device firmware";
    LOG_ERR("OTA", "Firmware install aborted: wrong device");
    esp_ota_abort(otaHandle);
    return WRONG_DEVICE_ERROR;
  }

  if (!fetchOk || !flashOk) {
    lastHttpCode_ = HttpDownloader::lastStatus();
    lastErrorDetail_ = flashOk ? formatHttpFailureDetail(lastHttpCode_) : "Flash write failed";
    LOG_ERR("OTA", "Firmware install failed (%s: %s)", flashOk ? "download" : "flash write", lastErrorDetail_.c_str());
    esp_ota_abort(otaHandle);
    return flashOk ? HTTP_ERROR : INTERNAL_UPDATE_ERROR;
  }

  // Verify before esp_ota_end()/set_boot_partition: until then the new image
  // sits in the inactive slot and can never boot, so a mismatch costs nothing.
  if (otaSize > 0 && processedSize != otaSize) {
    lastErrorDetail_ = "Download size mismatch";
    LOG_ERR("OTA", "verify:size got %zu bytes, release lists %zu", processedSize, otaSize);
    esp_ota_abort(otaHandle);
    return VERIFY_ERROR;
  }
  if (!hasExpectedSha256 || memcmp(actualSha256, expectedSha256, sizeof(actualSha256)) != 0) {
    lastErrorDetail_ = "SHA-256 checksum mismatch";
    LOG_ERR("OTA", "verify:sha256 download does not match the published digest");
    esp_ota_abort(otaHandle);
    return VERIFY_ERROR;
  }

  esp_err = esp_ota_end(otaHandle);  // verifies the written image
  if (esp_err != ESP_OK) {
    lastErrorDetail_ = "Firmware image validation failed";
    LOG_ERR("OTA", "esp_ota_end failed: %s", esp_err_to_name(esp_err));
    return INTERNAL_UPDATE_ERROR;
  }

  esp_err = esp_ota_set_boot_partition(updatePartition);
  if (esp_err != ESP_OK) {
    lastErrorDetail_ = "Set boot partition failed";
    LOG_ERR("OTA", "esp_ota_set_boot_partition failed: %s", esp_err_to_name(esp_err));
    return INTERNAL_UPDATE_ERROR;
  }

  LOG_INF("OTA", "Update completed");
  return OK;
}
