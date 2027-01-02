#pragma once

#include <Arduino.h>

#include <algorithm>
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
#ifndef O_TRUNC
#define O_TRUNC 0x08
#endif

namespace fake_storage {
inline std::map<std::string, std::string> files;
inline std::set<std::string> dirs;
inline void clear() {
  files.clear();
  dirs.clear();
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
  bool openFlag = false;
  bool dirFlag = false;
  bool writable = false;
  size_t pos = 0;
  std::vector<std::pair<std::string, bool>> dirEntries;
  size_t dirCursor = 0;

  bool isDirectory() const { return openFlag && dirFlag; }
  bool isOpen() const { return openFlag; }

  size_t size() const {
    if (!openFlag || dirFlag) return 0;
    auto it = fake_storage::files.find(path);
    return (it == fake_storage::files.end()) ? 0 : it->second.size();
  }
  size_t fileSize() const { return size(); }

  bool seekSet(size_t offset) {
    if (!openFlag || dirFlag) return false;
    pos = offset;
    return true;
  }

  void getName(char* buf, size_t len) const {
    if (!buf || len == 0) return;
    const size_t slash = path.find_last_of('/');
    const std::string base = (slash == std::string::npos) ? path : path.substr(slash + 1);
    std::strncpy(buf, base.c_str(), len - 1);
    buf[len - 1] = '\0';
  }

  int read(void* dst, size_t n) {
    if (!openFlag || dirFlag || !dst) return -1;
    auto it = fake_storage::files.find(path);
    if (it == fake_storage::files.end() || pos >= it->second.size()) return 0;
    const size_t take = std::min(n, it->second.size() - pos);
    std::memcpy(dst, it->second.data() + pos, take);
    pos += take;
    return static_cast<int>(take);
  }

  size_t write(const uint8_t* data, size_t len) {
    if (!openFlag || !writable || dirFlag) return 0;
    auto& buf = fake_storage::files[path];
    buf.append(reinterpret_cast<const char*>(data), len);
    pos = buf.size();
    return len;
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

  bool exists(const char* p) {
    if (!p || !p[0]) return false;
    const std::string np = fake_storage::norm(p);
    return fake_storage::files.count(np) > 0 || fake_storage::dirs.count(np) > 0;
  }

  bool remove(const char* p) { return fake_storage::files.erase(fake_storage::norm(p ? p : "")) > 0; }

  bool removeDir(const char* p) {
    if (!p || !p[0]) return false;
    const std::string np = fake_storage::norm(p);
    if (np.empty() || np == "/") return false;
    const std::string prefix = np + "/";
    bool removedAny = false;
    for (auto it = fake_storage::files.begin(); it != fake_storage::files.end();) {
      if (it->first == np || it->first.rfind(prefix, 0) == 0) {
        it = fake_storage::files.erase(it);
        removedAny = true;
      } else {
        ++it;
      }
    }
    for (auto it = fake_storage::dirs.begin(); it != fake_storage::dirs.end();) {
      if (*it == np || it->rfind(prefix, 0) == 0) {
        it = fake_storage::dirs.erase(it);
        removedAny = true;
      } else {
        ++it;
      }
    }
    return removedAny;
  }

  bool rename(const char* oldPath, const char* newPath) {
    const std::string o = fake_storage::norm(oldPath ? oldPath : "");
    const std::string n = fake_storage::norm(newPath ? newPath : "");
    auto it = fake_storage::files.find(o);
    if (it == fake_storage::files.end()) return false;
    fake_storage::files[n] = std::move(it->second);
    fake_storage::files.erase(it);
    return true;
  }

  bool replaceFile(const char* tmpPath, const char* path) { return rename(tmpPath, path); }

  bool writeFile(const char* p, const String& content) {
    const std::string np = fake_storage::norm(p ? p : "");
    fake_storage::files[np] = content;
    return true;
  }

  bool readFileToString(const char*, const std::string& p, size_t cap, std::string& out) {
    auto it = fake_storage::files.find(fake_storage::norm(p));
    if (it == fake_storage::files.end() || it->second.size() > cap) return false;
    out = it->second;
    return true;
  }

  bool openFileForRead(const char*, const std::string& p, HalFile& f) {
    f = open(p.c_str(), O_RDONLY);
    return static_cast<bool>(f) && !f.isDirectory();
  }

  bool openFileForWrite(const char*, const std::string& p, HalFile& f) {
    f = open(p.c_str(), O_RDWR | O_CREAT | O_TRUNC);
    return static_cast<bool>(f);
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
    if (flags & (O_RDWR | O_CREAT | O_TRUNC)) {
      if (flags & O_TRUNC) fake_storage::files[np].clear();
      f.openFlag = true;
      f.writable = true;
      return f;
    }
    if (fake_storage::files.count(np) > 0) {
      f.openFlag = true;
      f.writable = false;
    }
    return f;
  }
};

inline HalStorage Storage;
