#pragma once

#include <cstdint>
#include <string>

class OtaUpdater {
  bool updateAvailable = false;
  std::string latestVersion;
  std::string otaUrl;
  size_t otaSize = 0;
  // SHA-256 GitHub publishes for the asset; checked before the image can boot.
  uint8_t expectedSha256[32] = {};
  bool hasExpectedSha256 = false;
  size_t processedSize = 0;
  size_t totalSize = 0;
  int lastHttpCode_ = 0;
  std::string lastErrorDetail_;

 public:
  using ProgressCallback = void (*)(void* ctx);

  enum OtaUpdaterError {
    OK = 0,
    NO_UPDATE,
    HTTP_ERROR,
    JSON_PARSE_ERROR,
    UPDATE_OLDER_ERROR,
    INTERNAL_UPDATE_ERROR,
    OOM_ERROR,
    WRONG_DEVICE_ERROR,
    // Not enough internal heap to open a TLS session safely.
    LOW_MEMORY_ERROR,
    // The download did not match the published size or SHA-256.
    VERIFY_ERROR,
  };

  size_t getProcessedSize() const { return processedSize; }

  size_t getTotalSize() const { return totalSize; }

  int lastHttpCode() const { return lastHttpCode_; }

  const std::string& lastErrorDetail() const { return lastErrorDetail_; }

  OtaUpdater() = default;
  bool isUpdateNewer() const;
  const std::string& getLatestVersion() const;
  OtaUpdaterError checkForUpdate();
  OtaUpdaterError installUpdate(ProgressCallback onProgress = nullptr, void* ctx = nullptr);
};
