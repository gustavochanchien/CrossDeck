#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

class HalFile {
  friend class HalStorage;
  mutable std::fstream stream;
  std::filesystem::path physicalPath;

  HalFile(const std::filesystem::path& path, const bool write) : physicalPath(path) {
    stream.open(path, write ? (std::ios::binary | std::ios::out | std::ios::trunc) : (std::ios::binary | std::ios::in));
  }

 public:
  HalFile() = default;
  ~HalFile() { close(); }
  HalFile(HalFile&&) = default;
  HalFile& operator=(HalFile&&) = default;
  HalFile(const HalFile&) = delete;
  HalFile& operator=(const HalFile&) = delete;

  uint64_t fileSize64() const {
    std::error_code error;
    const auto sz = std::filesystem::file_size(physicalPath, error);
    return error ? 0 : static_cast<uint64_t>(sz);
  }
  size_t fileSize() const { return static_cast<size_t>(fileSize64()); }
  size_t size() const { return fileSize(); }

  bool seek64(const uint64_t position) {
    stream.clear();
    stream.seekg(static_cast<std::streamoff>(position), std::ios::beg);
    return static_cast<bool>(stream);
  }
  bool seek(const size_t position) { return seek64(position); }

  int read(void* buffer, const size_t count) {
    stream.read(static_cast<char*>(buffer), static_cast<std::streamsize>(count));
    const auto got = static_cast<int>(stream.gcount());
    if (stream.eof()) stream.clear();
    return got;
  }

  size_t write(const void* buffer, const size_t count) {
    stream.write(static_cast<const char*>(buffer), static_cast<std::streamsize>(count));
    return stream ? count : 0;
  }

  size_t write(const uint8_t* buffer, const size_t count) { return write(static_cast<const void*>(buffer), count); }
  size_t write(const uint8_t value) { return write(&value, 1); }

  void flush() {
    if (stream.is_open()) stream.flush();
  }

  bool close() {
    if (stream.is_open()) stream.close();
    return true;
  }

  bool isOpen() const { return stream.is_open(); }
  explicit operator bool() const { return stream.is_open(); }
};

class HalStorage {
  std::filesystem::path root;

 public:
  static HalStorage& getInstance() {
    static HalStorage storage;
    return storage;
  }

  void setRoot(std::filesystem::path value) { root = std::move(value); }

  std::filesystem::path resolve(const char* logicalPath) const {
    std::string relative = logicalPath ? logicalPath : "";
    while (!relative.empty() && relative.front() == '/') relative.erase(relative.begin());
    return root / relative;
  }

  bool exists(const char* path) const { return std::filesystem::exists(resolve(path)); }

  bool ensureDirectoryExists(const char* path) {
    std::error_code error;
    std::filesystem::create_directories(resolve(path), error);
    return !error;
  }

  bool mkdir(const char* path, bool = true) { return ensureDirectoryExists(path); }

  bool openFileForRead(const char*, const std::string& path, HalFile& file) {
    const auto physical = resolve(path.c_str());
    if (!std::filesystem::is_regular_file(physical)) {
      file = HalFile();
      return false;
    }
    file = HalFile(physical, false);
    return file.isOpen();
  }

  bool openFileForRead(const char* module, const char* path, HalFile& file) {
    return openFileForRead(module, std::string(path ? path : ""), file);
  }

  bool openFileForWrite(const char*, const std::string& path, HalFile& file) {
    const auto physical = resolve(path.c_str());
    if (!std::filesystem::is_directory(physical.parent_path())) {
      file = HalFile();
      return false;
    }
    file = HalFile(physical, true);
    return file.isOpen();
  }

  bool openFileForWrite(const char* module, const char* path, HalFile& file) {
    return openFileForWrite(module, std::string(path ? path : ""), file);
  }

  bool remove(const char* path) {
    std::error_code error;
    return std::filesystem::remove(resolve(path), error) && !error;
  }

  bool replaceFile(const char* tmpPath, const char* dstPath) {
    std::error_code error;
    std::filesystem::rename(resolve(tmpPath), resolve(dstPath), error);
    return !error;
  }
};

#define Storage HalStorage::getInstance()
