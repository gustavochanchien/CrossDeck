#pragma once
#include <Arduino.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>

#ifndef O_RDONLY
#define O_RDONLY 0x00
#endif
#ifndef O_RDWR
#define O_RDWR 0x02
#endif
#ifndef O_CREAT
#define O_CREAT 0x04
#endif
#ifndef O_APPEND
#define O_APPEND 0x08
#endif

namespace fake_storage {
inline std::map<std::string, std::string> files;
inline void clear() { files.clear(); }
}  // namespace fake_storage

class HalFile {
 public:
  std::string path;
  size_t pos = 0;
  bool openFlag = false;
  bool writable = false;
  bool appendMode = false;

  int available() const {
    if (!openFlag) return 0;
    auto it = fake_storage::files.find(path);
    if (it == fake_storage::files.end() || pos >= it->second.size()) return 0;
    return static_cast<int>(it->second.size() - pos);
  }

  int read() {
    if (!openFlag) return -1;
    auto it = fake_storage::files.find(path);
    if (it == fake_storage::files.end() || pos >= it->second.size()) return -1;
    return static_cast<unsigned char>(it->second[pos++]);
  }

  size_t write(const uint8_t* data, size_t len) {
    if (!openFlag || !writable) return 0;
    auto& buf = fake_storage::files[path];
    if (appendMode) {
      buf.append(reinterpret_cast<const char*>(data), len);
      pos = buf.size();
    } else {
      buf.append(reinterpret_cast<const char*>(data), len);
      pos = buf.size();
    }
    return len;
  }

  size_t write(uint8_t b) { return write(&b, 1); }
  bool close() {
    openFlag = false;
    return true;
  }
  explicit operator bool() const { return openFlag; }
};

class HalStorage {
 public:
  bool ensureDirectoryExists(const char*) { return true; }

  bool exists(const char* p) { return fake_storage::files.count(p ? p : "") > 0; }

  bool remove(const char* p) { return fake_storage::files.erase(p ? p : "") > 0; }

  bool rename(const char* oldPath, const char* newPath) {
    auto it = fake_storage::files.find(oldPath);
    if (it == fake_storage::files.end()) return false;
    fake_storage::files[newPath] = std::move(it->second);
    fake_storage::files.erase(it);
    return true;
  }

  bool writeFile(const char* p, const String& content) {
    fake_storage::files[p] = content;
    return true;
  }

  bool readFileToString(const char*, const std::string& p, size_t cap, std::string& out) {
    auto it = fake_storage::files.find(p);
    if (it == fake_storage::files.end() || it->second.size() > cap) return false;
    out = it->second;
    return true;
  }

  bool openFileForRead(const char*, const std::string& p, HalFile& out) {
    if (!exists(p.c_str())) return false;
    out = HalFile{};
    out.path = p;
    out.openFlag = true;
    out.writable = false;
    return true;
  }

  bool openFileForWrite(const char*, const std::string& p, HalFile& out) {
    fake_storage::files[p].clear();
    out = HalFile{};
    out.path = p;
    out.openFlag = true;
    out.writable = true;
    return true;
  }

  HalFile open(const char* p, int flags = O_RDONLY) {
    HalFile f;
    f.path = p ? p : "";
    if (flags & O_APPEND) {
      f.openFlag = true;
      f.writable = true;
      f.appendMode = true;
      return f;
    }
    if (flags & O_CREAT) {
      f.openFlag = true;
      f.writable = true;
      return f;
    }
    if (exists(f.path.c_str())) {
      f.openFlag = true;
    }
    return f;
  }
};

inline HalStorage Storage;
