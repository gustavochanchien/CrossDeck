#pragma once

// In-memory stand-in for lib/hal/HalStorage.h, covering the HalFile surface
// that ZipFile and XtcParser use. It mirrors the SdFat semantics those parsers
// rely on: seeks past the end fail and leave the position unchanged, short
// reads return the bytes that remain, and a failed read returns -1 without
// moving the position.
//
// Two hooks exist only for the fuzzer:
//  - read fault injection (one failing read, or every read from then on) to
//    model an SD card error or removal part-way through a parse;
//  - an I/O operation budget, so a parser loop that stops making progress is
//    reported as a hang instead of stalling CI until the job timeout.

#include <cstddef>
#include <cstdint>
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

namespace fuzzio {

struct IoState {
  // Read calls are numbered from 1 within a case; 0 disables injection.
  uint64_t failReadAt = 0;
  bool failPersistently = false;
  uint64_t reads = 0;
  uint64_t operations = 0;
  uint64_t operationBudget = 0;  // 0 = unlimited
};

inline IoState& io() {
  static IoState state;
  return state;
}

// Defined by the harness: report the hang with a reproducer and abort.
[[noreturn]] void operationBudgetExceeded();

inline void countOperation() {
  IoState& state = io();
  if (state.operationBudget != 0 && ++state.operations > state.operationBudget) operationBudgetExceeded();
}

}  // namespace fuzzio

class HalFile : public Print {
  friend class HalStorage;

 public:
  size_t size() const { return data ? data->size() : 0; }
  size_t fileSize() const { return size(); }
  uint64_t fileSize64() const { return size(); }
  size_t position() const { return pos; }
  int available() const {
    if (!data) return 0;
    const size_t remaining = data->size() - pos;
    return remaining > 0x7FFFFFFF ? 0x7FFFFFFF : static_cast<int>(remaining);
  }

  bool seek(size_t offset) { return seek64(offset); }
  bool seekSet(size_t offset) { return seek64(offset); }
  bool seek64(uint64_t offset) {
    fuzzio::countOperation();
    if (!data || offset > data->size()) return false;
    pos = static_cast<size_t>(offset);
    return true;
  }
  bool seekCur(int64_t offset) {
    const int64_t target = static_cast<int64_t>(pos) + offset;
    if (target < 0) {
      fuzzio::countOperation();
      return false;
    }
    return seek64(static_cast<uint64_t>(target));
  }

  int read(void* dst, size_t len) {
    fuzzio::countOperation();
    if (!data) return -1;
    fuzzio::IoState& state = fuzzio::io();
    ++state.reads;
    if (state.failReadAt != 0 &&
        (state.reads == state.failReadAt || (state.failPersistently && state.reads > state.failReadAt))) {
      return -1;
    }
    const size_t remaining = data->size() - pos;
    const size_t count = len < remaining ? len : remaining;
    if (count > 0) std::memcpy(dst, data->data() + pos, count);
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

 private:
  const std::vector<uint8_t>* data = nullptr;
  size_t pos = 0;
};

// One file at a time is all the parsers need: the harness installs each
// mutated case under a fixed path before driving the parser.
class HalStorage {
 public:
  static HalStorage& getInstance() {
    static HalStorage instance;
    return instance;
  }

  bool openFileForRead(const char*, const char* path, HalFile& file) {
    return openFileForRead(nullptr, std::string(path), file);
  }
  bool openFileForRead(const char*, const std::string& path, HalFile& file) {
    fuzzio::countOperation();
    if (path != filePath) return false;
    file.data = &fileData;
    file.pos = 0;
    return true;
  }

  void setFile(const std::string& path, std::vector<uint8_t> bytes) {
    filePath = path;
    fileData = std::move(bytes);
  }
  const std::vector<uint8_t>& currentFile() const { return fileData; }

 private:
  std::string filePath;
  std::vector<uint8_t> fileData;
};

#define Storage HalStorage::getInstance()
