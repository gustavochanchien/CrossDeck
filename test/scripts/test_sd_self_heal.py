#!/usr/bin/env python3
"""Host ASan/UBSan tests for SD self-healing, diagnostics, and safe cache clearing (#60)."""

from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]

STUB_LOGGING_H = r"""#pragma once
#define LOG_ERR(...) ((void)0)
#define LOG_INF(...) ((void)0)
#define LOG_DBG(...) ((void)0)
"""

STUB_HAL_STORAGE_H = r"""#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace fake_storage {
inline std::map<std::string, std::string> files;
inline std::set<std::string> dirs;
inline bool readOnly = false;
inline void clear() {
  files.clear();
  dirs.clear();
  dirs.insert("/");
  readOnly = false;
}
}  // namespace fake_storage

class HalFile {
 public:
  HalFile() = default;
  static HalFile openFile(std::string path, bool writable) {
    HalFile f;
    f.path_ = std::move(path);
    f.writable_ = writable;
    if (writable) {
      if (fake_storage::readOnly) return f;
      f.open_ = true;
    } else {
      auto it = fake_storage::files.find(f.path_);
      if (it != fake_storage::files.end()) {
        f.open_ = true;
        f.buf_ = it->second;
      }
    }
    return f;
  }
  static HalFile openDir(std::string path) {
    HalFile f;
    if (fake_storage::dirs.count(path) == 0) return f;
    f.path_ = std::move(path);
    f.open_ = true;
    f.isDir_ = true;
    const std::string prefix = f.path_ == "/" ? "/" : f.path_ + "/";
    for (const auto& kv : fake_storage::files) {
      if (kv.first.rfind(prefix, 0) == 0) {
        const std::string rest = kv.first.substr(prefix.size());
        if (rest.find('/') == std::string::npos) {
          f.children_.push_back({rest, false});
        }
      }
    }
    for (const auto& d : fake_storage::dirs) {
      if (d != f.path_ && d.rfind(prefix, 0) == 0) {
        const std::string rest = d.substr(prefix.size());
        if (rest.find('/') == std::string::npos) {
          f.children_.push_back({rest, true});
        }
      }
    }
    return f;
  }
  ~HalFile() { close(); }
  HalFile(HalFile&& o) noexcept
      : path_(std::move(o.path_)),
        leafName_(std::move(o.leafName_)),
        buf_(std::move(o.buf_)),
        pos_(o.pos_),
        open_(o.open_),
        writable_(o.writable_),
        isDir_(o.isDir_),
        children_(std::move(o.children_)),
        childIdx_(o.childIdx_) {
    o.open_ = false;
  }
  HalFile& operator=(HalFile&& o) noexcept {
    if (this != &o) {
      close();
      path_ = std::move(o.path_);
      leafName_ = std::move(o.leafName_);
      buf_ = std::move(o.buf_);
      pos_ = o.pos_;
      open_ = o.open_;
      writable_ = o.writable_;
      isDir_ = o.isDir_;
      children_ = std::move(o.children_);
      childIdx_ = o.childIdx_;
      o.open_ = false;
    }
    return *this;
  }
  explicit operator bool() const { return open_; }
  bool isDirectory() const { return open_ && isDir_; }
  int read(void* dst, size_t n) {
    if (!open_ || isDir_ || pos_ >= buf_.size()) return 0;
    const size_t k = std::min(n, buf_.size() - pos_);
    std::memcpy(dst, buf_.data() + pos_, k);
    pos_ += k;
    return static_cast<int>(k);
  }
  size_t write(const uint8_t* src, size_t n) {
    if (!open_ || !writable_ || fake_storage::readOnly) return 0;
    buf_.append(reinterpret_cast<const char*>(src), n);
    return n;
  }
  bool close() {
    if (!open_) return true;
    if (writable_) {
      if (fake_storage::readOnly) {
        open_ = false;
        return false;
      }
      fake_storage::files[path_] = buf_;
    }
    open_ = false;
    return true;
  }
  HalFile openNextFile() {
    if (!open_ || !isDir_ || childIdx_ >= children_.size()) return HalFile();
    const auto [name, isChildDir] = children_[childIdx_++];
    const std::string full = (path_ == "/" ? "/" : path_ + "/") + name;
    HalFile child = isChildDir ? openDir(full) : openFile(full, false);
    child.leafName_ = name;
    return child;
  }
  size_t getName(char* out, size_t len) const {
    if (!out || len == 0) return 0;
    std::strncpy(out, leafName_.c_str(), len - 1);
    out[len - 1] = '\0';
    return std::strlen(out);
  }

 private:
  std::string path_;
  std::string leafName_;
  std::string buf_;
  size_t pos_ = 0;
  bool open_ = false;
  bool writable_ = false;
  bool isDir_ = false;
  std::vector<std::pair<std::string, bool>> children_;
  size_t childIdx_ = 0;
};

class HalStorage {
 public:
  bool exists(const char* path) const {
    return path && (fake_storage::files.count(path) > 0 || fake_storage::dirs.count(path) > 0);
  }
  bool mkdir(const char* path, bool = true) {
    if (!path || fake_storage::readOnly) return false;
    if (fake_storage::files.count(path) > 0) return false;
    fake_storage::dirs.insert(path);
    return true;
  }
  HalFile open(const char* path) {
    if (!path) return HalFile();
    if (fake_storage::dirs.count(path) > 0) return HalFile::openDir(path);
    if (fake_storage::files.count(path) > 0) return HalFile::openFile(path, false);
    return HalFile();
  }
  bool remove(const char* path) {
    if (!path || fake_storage::readOnly) return false;
    return fake_storage::files.erase(path) > 0;
  }
  bool rename(const char* from, const char* to) {
    if (!from || !to || fake_storage::readOnly) return false;
    auto it = fake_storage::files.find(from);
    if (it == fake_storage::files.end()) return false;
    std::string data = std::move(it->second);
    fake_storage::files.erase(it);
    fake_storage::files[to] = std::move(data);
    return true;
  }
  bool openFileForRead(const char*, const char* path, HalFile& out) {
    out = HalFile::openFile(path ? path : "", false);
    return static_cast<bool>(out);
  }
  bool openFileForWrite(const char*, const char* path, HalFile& out) {
    out = HalFile::openFile(path ? path : "", true);
    return static_cast<bool>(out);
  }
};

inline HalStorage Storage;
"""

HARNESS_CPP = r"""
#include <HalStorage.h>

#include <cassert>
#include <cstdio>

#include "apps/BenchmarkSuite.h"
#include "util/BookCacheUtils.h"
#include "util/SdSelfHeal.h"

int main() {
  // 1. File-vs-folder recovery for /.crosspoint and /.crossink
  fake_storage::clear();
  fake_storage::files["/.crosspoint"] = "stray-file-bytes";
  fake_storage::files["/.crossink"] = "stray-crossink-file";
  {
    const auto r = sdselfheal::runBootSelfHeal();
    assert(r.repairedCrossPoint);
    assert(r.repairedCrossInk);
    assert(!r.readOnlyOrWriteFailed);
    assert(fake_storage::dirs.count("/.crosspoint") == 1);
    assert(fake_storage::dirs.count("/.crossink") == 1);
    assert(fake_storage::files.at("/.crosspoint.corrupt") == "stray-file-bytes");
    assert(fake_storage::files.at("/.crossink.corrupt") == "stray-crossink-file");
    assert(!Storage.exists("/.crosspoint/.rw_probe"));
  }

  // 2. Read-only card detection
  fake_storage::clear();
  fake_storage::dirs.insert("/.crosspoint");
  fake_storage::dirs.insert("/.crossink");
  fake_storage::readOnly = true;
  {
    const auto r = sdselfheal::runBootSelfHeal();
    assert(r.readOnlyOrWriteFailed);
    assert(!r.repairedCrossPoint);
    assert(!r.repairedCrossInk);
  }

  // 3. Orphaned .tmp cleanup and .bak recovery (without clobbering live files)
  fake_storage::clear();
  fake_storage::dirs.insert("/.crosspoint");
  fake_storage::dirs.insert("/.crossink");
  fake_storage::files["/.crosspoint/settings.json.tmp"] = "half-written";
  fake_storage::files["/.crosspoint/state.json.bak"] = "{\"openEpubPath\":\"/Books/A.epub\"}";
  fake_storage::files["/.crossink/todos.json"] = "{\"live\":true}";
  fake_storage::files["/.crossink/todos.json.bak"] = "{\"stale\":true}";
  {
    const auto r = sdselfheal::runBootSelfHeal();
    assert(!r.readOnlyOrWriteFailed);
    assert(r.orphanedTmpRemoved == 1);
    assert(r.orphanedBakRecovered == 1);
    assert(!Storage.exists("/.crosspoint/settings.json.tmp"));
    assert(!Storage.exists("/.crosspoint/state.json.bak"));
    assert(fake_storage::files.at("/.crosspoint/state.json") == "{\"openEpubPath\":\"/Books/A.epub\"}");
    assert(fake_storage::files.at("/.crossink/todos.json") == "{\"live\":true}");
  }

  // 4. Safe cache-clear allow-list: matches ONLY book caches, never settings/bookmarks/plugins
  assert(isBookCacheDirectoryName("epub_123456"));
  assert(isBookCacheDirectoryName("xtc_987654"));
  assert(isBookCacheDirectoryName("txt_111"));
  assert(isBookCacheDirectoryName("fb2_222"));
  assert(!isBookCacheDirectoryName("settings.json"));
  assert(!isBookCacheDirectoryName("wifi.json"));
  assert(!isBookCacheDirectoryName("bookmarks"));
  assert(!isBookCacheDirectoryName("clippings"));
  assert(!isBookCacheDirectoryName("reading_sessions.jsonl"));
  assert(!isBookCacheDirectoryName("plugins"));
  assert(!isBookCacheDirectoryName(".crossink"));

  // 5. SD health verdict thresholds (Healthy vs Slow/Stalling vs Write/CRC Fail)
  assert(bench::DiagReport::evaluateSdCard(true, 450, 12) == bench::CheckStatus::Pass);
  assert(bench::DiagReport::evaluateSdCard(true, 60, 12) == bench::CheckStatus::Warn);
  assert(bench::DiagReport::evaluateSdCard(true, 450, 300) == bench::CheckStatus::Warn);
  assert(bench::DiagReport::evaluateSdCard(false, 450, 12) == bench::CheckStatus::Fail);

  std::puts("SdSelfHealTest PASSED (5/5 scenarios under ASan/UBSan)");
  return 0;
}
"""


def main() -> None:
    book_cache_src = (ROOT / "src" / "util" / "BookCacheUtils.cpp").read_text(encoding="utf-8")
    # Extract pure isBookCacheDirectoryName() without ESP-only Epub/Xtc headers.
    start = book_cache_src.index("bool isBookCacheDirectoryName(")
    end = book_cache_src.index("\n}\n", start) + 3
    is_cache_fn = book_cache_src[start:end]

    with tempfile.TemporaryDirectory(prefix="crossdeck-sd-self-heal-") as tmp:
        tmp_path = Path(tmp)
        (tmp_path / "Logging.h").write_text(STUB_LOGGING_H)
        (tmp_path / "HalStorage.h").write_text(STUB_HAL_STORAGE_H)
        cache_tu = tmp_path / "book_cache_name.cpp"
        cache_tu.write_text("#include <cstring>\n#include <iterator>\n" + is_cache_fn)
        harness = tmp_path / "harness.cpp"
        harness.write_text(HARNESS_CPP)
        binary = tmp_path / "sd_self_heal_test"

        subprocess.run(
            [
                "c++",
                "-std=c++20",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-fsanitize=address,undefined",
                f"-I{tmp_path}",
                f"-I{ROOT / 'src'}",
                str(harness),
                str(cache_tu),
                str(ROOT / "src" / "util" / "SdSelfHeal.cpp"),
                "-o",
                str(binary),
            ],
            check=True,
        )
        subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    main()
