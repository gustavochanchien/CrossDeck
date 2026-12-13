#pragma once
// In-memory SD card for the favorites store tests. writeFile() and
// replaceFile() follow the SDK's SDCardManager swap: <path>.tmp is written
// first, the old file is parked at <path>.bak, the temp is renamed over the
// target, then the backup is removed. `failNextReplaceAfterBackup` stops a
// swap after the backup rename, the state a power cut leaves.
#include <Arduino.h>

#include <map>
#include <set>
#include <string>

namespace fake_sd {
inline std::map<std::string, std::string> files;
inline std::set<std::string> dirs;
inline bool failNextReplaceAfterBackup = false;
inline bool failWrites = false;
inline void reset() {
  files.clear();
  dirs.clear();
  failNextReplaceAfterBackup = false;
  failWrites = false;
}
}  // namespace fake_sd

class HalStorage {
 public:
  bool exists(const char* path) { return fake_sd::files.count(path) > 0 || fake_sd::dirs.count(path) > 0; }
  bool mkdir(const char* path, bool = true) {
    fake_sd::dirs.insert(path);
    return true;
  }
  bool remove(const char* path) { return fake_sd::files.erase(path) > 0; }
  bool rename(const char* from, const char* to) {
    auto it = fake_sd::files.find(from);
    if (it == fake_sd::files.end()) return false;
    fake_sd::files[to] = std::move(it->second);
    fake_sd::files.erase(from);
    return true;
  }
  bool replaceFile(const char* tmpPath, const char* path) {
    const std::string backup = std::string(path) + ".bak";
    const bool previous = exists(path);
    if (previous && !rename(path, backup.c_str())) return false;
    if (fake_sd::failNextReplaceAfterBackup) {
      fake_sd::failNextReplaceAfterBackup = false;
      return false;  // power cut: only the backup and the temp remain
    }
    if (!rename(tmpPath, path)) return false;
    if (previous) remove(backup.c_str());
    return true;
  }
  bool writeFile(const char* path, const String& content) {
    if (fake_sd::failWrites) return false;
    const std::string tmp = std::string(path) + ".tmp";
    fake_sd::files[tmp] = content;
    return replaceFile(tmp.c_str(), path);
  }
  String readFile(const char* path) {
    auto it = fake_sd::files.find(path);
    return it == fake_sd::files.end() ? String() : String(it->second);
  }
  static HalStorage& getInstance() {
    static HalStorage instance;
    return instance;
  }
};

#define Storage HalStorage::getInstance()
