#pragma once

#include <HalStorage.h>
#include <Logging.h>

#include <cstddef>
#include <cstdint>
#include <string>

#include "ProgressPersistence.h"

namespace ProgressFile {

// Writes `len` bytes of reader progress to `<cachePath>/progress.bin` via a
// temporary file and `Storage.replaceFile()` (which preserves `<dst>.bak` until
// the new file is in place). An interrupted write or power cut between directory
// operations therefore leaves either `progress.bin`, a complete `progress.bin.tmp`,
// or `progress.bin.bak` recoverable by `readWithRecovery()`.
//
// Returns true only if the new progress.bin is fully in place.
inline bool writeAtomic(const std::string& cachePath, const uint8_t* data, size_t len) {
  const std::string finalPath = cachePath + "/progress.bin";
  const std::string tmpPath = cachePath + "/progress.bin.tmp";

  {
    HalFile f;
    if (!Storage.openFileForWrite("PRG", tmpPath, f)) {
      LOG_ERR("PRG", "Could not open temp progress file for write: %s", tmpPath.c_str());
      return false;
    }
    const size_t written = f.write(data, len);
    if (written != len) {
      LOG_ERR("PRG", "Short write saving progress to %s: %u/%u bytes", tmpPath.c_str(), (unsigned)written,
              (unsigned)len);
      f.close();
      Storage.remove(tmpPath.c_str());
      return false;
    }
    f.flush();
    if (!f.close()) {
      LOG_ERR("PRG", "Failed to close temp progress file: %s", tmpPath.c_str());
      Storage.remove(tmpPath.c_str());
      return false;
    }
  }

  if (!Storage.replaceFile(tmpPath.c_str(), finalPath.c_str())) {
    LOG_ERR("PRG", "Failed to replace progress file: %s", finalPath.c_str());
    if (Storage.exists(tmpPath.c_str())) {
      Storage.remove(tmpPath.c_str());
    }
    return false;
  }
  return true;
}

template <typename ValidLenFn>
inline int readWithRecovery(const char* moduleName, const std::string& cachePath, uint8_t* data, size_t capacity,
                            ValidLenFn isValidLen) {
  struct HalProgressOps {
    const char* module;
    int readFile(const std::string& path, uint8_t* buf, size_t cap) const {
      if (!Storage.exists(path.c_str())) return 0;
      HalFile f;
      if (!Storage.openFileForRead(module, path, f)) return 0;
      const size_t fileSz = f.fileSize();
      if (fileSz == 0 || fileSz > cap) return 0;
      const int n = f.read(buf, fileSz);
      return (n == static_cast<int>(fileSz)) ? n : 0;
    }
    bool exists(const std::string& path) const { return Storage.exists(path.c_str()); }
    bool rename(const std::string& from, const std::string& to) const {
      return Storage.rename(from.c_str(), to.c_str());
    }
    bool remove(const std::string& path) const { return Storage.remove(path.c_str()); }
  } ops{moduleName};

  return readerprogress::readWithRecovery(ops, cachePath, data, capacity, isValidLen);
}

}  // namespace ProgressFile
