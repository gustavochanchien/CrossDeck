#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

class Print {
 public:
  virtual ~Print() = default;
  virtual size_t write(uint8_t data) = 0;
  virtual size_t write(const uint8_t* data, size_t size) {
    size_t written = 0;
    while (written < size && write(data[written]) == 1) written++;
    return written;
  }
};

// In-memory read-only file. Records every read offset so tests can prove
// which regions of the archive a lookup touched. Reads starting at or past
// failReadsFrom return -1, like an SD card with a bad region.
class HalFile : public Print {
  friend class HalStorage;

 public:
  size_t size() { return data ? data->size() : 0; }
  size_t position() const { return pos; }
  int available() const { return data ? static_cast<int>(data->size() - pos) : 0; }
  bool seek(size_t offset) { return seekSet(offset); }
  bool seekSet(size_t offset) {
    if (!data || offset > data->size()) return false;
    pos = offset;
    return true;
  }
  bool seekCur(int64_t offset) {
    const int64_t target = static_cast<int64_t>(pos) + offset;
    if (target < 0) return false;
    return seekSet(static_cast<size_t>(target));
  }
  int read(void* dst, size_t len) {
    if (!data) return -1;
    readOffsets.push_back(pos);
    if (pos >= failReadsFrom) {
      // A loop that ignores the error would retry forever; fail loudly instead.
      if (++failedReads > 10000) {
        std::fprintf(stderr, "reader kept reading after %d I/O errors\n", failedReads);
        std::abort();
      }
      return -1;
    }
    const size_t remaining = data->size() - pos;
    const size_t count = len < remaining ? len : remaining;
    std::memcpy(dst, data->data() + pos, count);
    pos += count;
    return static_cast<int>(count);
  }
  size_t write(uint8_t) override { return 0; }
  size_t write(const uint8_t*, size_t) override { return 0; }
  bool close() {
    data = nullptr;
    pos = 0;
    return true;
  }
  bool isOpen() const { return data != nullptr; }
  explicit operator bool() const { return isOpen(); }

  static inline std::vector<size_t> readOffsets;
  static inline size_t failReadsFrom = SIZE_MAX;
  static inline int failedReads = 0;

 private:
  const std::vector<uint8_t>* data = nullptr;
  size_t pos = 0;
};

class HalStorage {
 public:
  static HalStorage& getInstance() {
    static HalStorage instance;
    return instance;
  }

  bool openFileForRead(const char*, const std::string& path, HalFile& file) {
    openCount++;
    if (path != filePath) return false;
    file.data = &fileData;
    file.pos = 0;
    return true;
  }

  void setFile(const std::string& path, std::vector<uint8_t> bytes) {
    filePath = path;
    fileData = std::move(bytes);
    openCount = 0;
    HalFile::readOffsets.clear();
    HalFile::failReadsFrom = SIZE_MAX;
    HalFile::failedReads = 0;
  }

  int openCount = 0;

 private:
  std::string filePath;
  std::vector<uint8_t> fileData;
};

#define Storage HalStorage::getInstance()
