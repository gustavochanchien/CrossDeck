#pragma once
#include <Arduino.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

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
inline std::map<std::string, uint32_t> mtimes;
inline std::set<std::string> dirs;
inline uint32_t singleByteReadCalls = 0;
inline uint32_t blockReadCalls = 0;
inline uint32_t openReadCalls = 0;
inline void resetReadCounters() {
  singleByteReadCalls = 0;
  blockReadCalls = 0;
  openReadCalls = 0;
}
inline void clear() {
  files.clear();
  mtimes.clear();
  dirs.clear();
  resetReadCounters();
}
inline std::string norm(const std::string& p) {
  std::string s = p;
  while (s.size() > 1 && s.back() == '/') s.pop_back();
  return s;
}
}  // namespace fake_storage

class HalFile {
 public:
  std::string path;
  size_t pos = 0;
  bool openFlag = false;
  bool dirFlag = false;
  bool writable = false;
  bool appendMode = false;
  std::vector<std::pair<std::string, bool>> dirEntries;
  size_t dirCursor = 0;

  bool isDirectory() const { return openFlag && dirFlag; }

  size_t size() const {
    if (!openFlag || dirFlag) return 0;
    auto it = fake_storage::files.find(path);
    return (it == fake_storage::files.end()) ? 0 : it->second.size();
  }

  uint32_t modificationTime() const {
    if (!openFlag || dirFlag) return 0;
    auto it = fake_storage::mtimes.find(path);
    return (it == fake_storage::mtimes.end()) ? 0 : it->second;
  }

  void getName(char* buf, size_t len) const {
    if (!buf || len == 0) return;
    const size_t slash = path.find_last_of('/');
    const std::string base = (slash == std::string::npos) ? path : path.substr(slash + 1);
    std::strncpy(buf, base.c_str(), len - 1);
    buf[len - 1] = '\0';
  }

  HalFile openNextFile() {
    HalFile out;
    if (!openFlag || !dirFlag || dirCursor >= dirEntries.size()) return out;
    const auto& entry = dirEntries[dirCursor++];
    out.path = entry.first;
    out.dirFlag = entry.second;
    out.openFlag = true;
    return out;
  }

  int available() const {
    if (!openFlag) return 0;
    auto it = fake_storage::files.find(path);
    if (it == fake_storage::files.end() || pos >= it->second.size()) return 0;
    return static_cast<int>(it->second.size() - pos);
  }

  int read() {
    if (!openFlag) return -1;
    fake_storage::singleByteReadCalls++;
    auto it = fake_storage::files.find(path);
    if (it == fake_storage::files.end() || pos >= it->second.size()) return -1;
    return static_cast<unsigned char>(it->second[pos++]);
  }

  int read(void* buf, size_t count) {
    if (!openFlag || !buf) return -1;
    fake_storage::blockReadCalls++;
    auto it = fake_storage::files.find(path);
    if (it == fake_storage::files.end() || pos >= it->second.size()) return 0;
    const size_t avail = it->second.size() - pos;
    const size_t n = (count < avail) ? count : avail;
    std::memcpy(buf, it->second.data() + pos, n);
    pos += n;
    return static_cast<int>(n);
  }

  bool seek(size_t offset) {
    if (!openFlag) return false;
    pos = offset;
    return true;
  }

  size_t write(const void* data, size_t len) {
    return write(static_cast<const uint8_t*>(data), len);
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
  void flush() {}
  bool close() {
    openFlag = false;
    return true;
  }
  explicit operator bool() const { return openFlag; }
};

class HalStorage {
 public:
  bool ensureDirectoryExists(const char* p) {
    if (!p || !p[0]) return false;
    fake_storage::dirs.insert(fake_storage::norm(p));
    return true;
  }

  bool mkdir(const char* p) { return ensureDirectoryExists(p); }

  String readFile(const char* p) {
    auto it = fake_storage::files.find(fake_storage::norm(p ? p : ""));
    return (it == fake_storage::files.end()) ? String() : String(it->second);
  }

  bool exists(const char* p) {
    if (!p || !p[0]) return false;
    const std::string np = fake_storage::norm(p);
    return fake_storage::files.count(np) > 0 || fake_storage::dirs.count(np) > 0;
  }

  bool remove(const char* p) { return fake_storage::files.erase(fake_storage::norm(p ? p : "")) > 0; }

  bool rename(const char* oldPath, const char* newPath) {
    const std::string o = fake_storage::norm(oldPath);
    const std::string n = fake_storage::norm(newPath);
    auto it = fake_storage::files.find(o);
    if (it == fake_storage::files.end()) return false;
    fake_storage::files[n] = std::move(it->second);
    fake_storage::files.erase(it);
    return true;
  }

  bool replaceFile(const char* tmpPath, const char* path) { return rename(tmpPath, path); }

  bool writeFile(const char* p, const String& content) {
    fake_storage::files[fake_storage::norm(p)] = content;
    return true;
  }

  bool readFileToString(const char*, const std::string& p, size_t cap, std::string& out) {
    auto it = fake_storage::files.find(fake_storage::norm(p));
    if (it == fake_storage::files.end() || it->second.size() > cap) return false;
    out = it->second;
    return true;
  }

  bool openFileForRead(const char*, const std::string& p, HalFile& out) {
    const std::string np = fake_storage::norm(p);
    if (fake_storage::files.count(np) == 0) return false;
    fake_storage::openReadCalls++;
    out = HalFile{};
    out.path = np;
    out.openFlag = true;
    out.writable = false;
    return true;
  }

  bool openFileForWrite(const char*, const std::string& p, HalFile& out) {
    const std::string np = fake_storage::norm(p);
    fake_storage::files[np].clear();
    out = HalFile{};
    out.path = np;
    out.openFlag = true;
    out.writable = true;
    return true;
  }

  HalFile open(const char* p, int flags = O_RDONLY) {
    HalFile f;
    const std::string np = fake_storage::norm(p ? p : "");
    f.path = np;
    if (flags == O_RDONLY && fake_storage::dirs.count(np) > 0) {
      f.dirFlag = true;
      f.openFlag = true;
      const std::string prefix = np + "/";
      std::set<std::string> seen;
      for (const auto& d : fake_storage::dirs) {
        if (d.rfind(prefix, 0) == 0) {
          const std::string rest = d.substr(prefix.size());
          if (!rest.empty() && rest.find('/') == std::string::npos && seen.insert(d).second) {
            f.dirEntries.emplace_back(d, true);
          }
        }
      }
      for (const auto& kv : fake_storage::files) {
        if (kv.first.rfind(prefix, 0) == 0) {
          const std::string rest = kv.first.substr(prefix.size());
          if (!rest.empty() && rest.find('/') == std::string::npos && seen.insert(kv.first).second) {
            f.dirEntries.emplace_back(kv.first, false);
          }
        }
      }
      return f;
    }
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
    if (fake_storage::files.count(np) > 0) {
      f.openFlag = true;
    }
    return f;
  }
};

inline HalStorage Storage;
