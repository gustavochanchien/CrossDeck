#!/usr/bin/env python3
"""Host ASan/UBSan fixture tests for backwards compatibility & non-destructive migration (#106)."""

import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
FIXTURES = ROOT / "test" / "fixtures" / "compat"


def find_arduinojson_include() -> Path:
    env = os.environ.get("ARDUINOJSON_INCLUDE")
    candidates = [Path(env)] if env else []
    candidates += sorted(ROOT.glob(".pio/libdeps/*/ArduinoJson/src"))
    candidates += sorted(ROOT.glob("build/test/_deps/arduinojson-src/src"))
    candidates += sorted(ROOT.glob("build/*/_deps/arduinojson-src/src"))
    candidates += sorted(ROOT.glob("test/build/_deps/arduinojson-src/src"))
    for candidate in candidates:
        if (candidate / "ArduinoJson.h").is_file():
            return candidate
    raise SystemExit(
        "ArduinoJson headers not found: run `pio pkg install -e default`, configure CTest, "
        "or set ARDUINOJSON_INCLUDE"
    )


STUB_ARDUINO_H = r"""#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

class String : public std::string {
 public:
  using std::string::string;
  String(const std::string& s) : std::string(s) {}
  String(std::string&& s) : std::string(std::move(s)) {}
  bool isEmpty() const { return empty(); }
  size_t length() const { return size(); }
  int indexOf(const char* needle) const {
    if (!needle) return -1;
    const size_t pos = find(needle);
    return pos == std::string::npos ? -1 : static_cast<int>(pos);
  }
  size_t write(uint8_t c) { push_back(static_cast<char>(c)); return 1; }
  size_t write(const uint8_t* p, size_t n) { append(reinterpret_cast<const char*>(p), n); return n; }
};
"""

STUB_LOGGING_H = r"""#pragma once
#define LOG_ERR(...) ((void)0)
#define LOG_INF(...) ((void)0)
#define LOG_DBG(...) ((void)0)
"""

STUB_OBFUSCATION_H = r"""#pragma once
#include <string>
namespace obfuscation {
inline std::string deobfuscateFromBase64(const char* in, size_t, bool* ok, bool* tooLong) {
  if (tooLong) *tooLong = false;
  if (ok) *ok = (in && in[0] != '\0');
  return in ? std::string(in) : std::string();
}
inline bool isCurrentFormat(const char*) { return true; }
}  // namespace obfuscation
"""

STUB_HAL_STORAGE_H = r"""#pragma once
#include <Arduino.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <string>

namespace fake_storage {
inline std::map<std::string, std::string> files;
inline std::set<std::string> dirs;
inline void clear() {
  files.clear();
  dirs.clear();
}
}  // namespace fake_storage

class HalFile {
 public:
  HalFile() = default;
  HalFile(std::string path, bool writable) : path_(std::move(path)), open_(true), writable_(writable) {
    if (!writable_) {
      auto it = fake_storage::files.find(path_);
      if (it == fake_storage::files.end()) {
        open_ = false;
      } else {
        buf_ = it->second;
      }
    }
  }
  ~HalFile() { close(); }
  HalFile(HalFile&& o) noexcept
      : path_(std::move(o.path_)), buf_(std::move(o.buf_)), pos_(o.pos_), open_(o.open_), writable_(o.writable_) {
    o.open_ = false;
  }
  HalFile& operator=(HalFile&& o) noexcept {
    if (this != &o) {
      close();
      path_ = std::move(o.path_);
      buf_ = std::move(o.buf_);
      pos_ = o.pos_;
      open_ = o.open_;
      writable_ = o.writable_;
      o.open_ = false;
    }
    return *this;
  }
  explicit operator bool() const { return open_; }
  int read(void* dst, size_t n) {
    if (!open_ || pos_ >= buf_.size()) return 0;
    const size_t k = std::min(n, buf_.size() - pos_);
    std::memcpy(dst, buf_.data() + pos_, k);
    pos_ += k;
    return static_cast<int>(k);
  }
  size_t write(const uint8_t* src, size_t n) {
    if (!open_ || !writable_) return 0;
    buf_.append(reinterpret_cast<const char*>(src), n);
    return n;
  }
  bool close() {
    if (!open_) return true;
    if (writable_) fake_storage::files[path_] = buf_;
    open_ = false;
    return true;
  }
 private:
  std::string path_;
  std::string buf_;
  size_t pos_ = 0;
  bool open_ = false;
  bool writable_ = false;
};

class HalStorage {
 public:
  bool mkdir(const char* path, bool = true) {
    if (path) fake_storage::dirs.insert(path);
    return true;
  }
  bool ensureDirectoryExists(const char* path) { return mkdir(path); }
  bool exists(const char* path) const {
    return path && fake_storage::files.count(path) > 0;
  }
  bool remove(const char* path) {
    return path && fake_storage::files.erase(path) > 0;
  }
  bool rename(const char* from, const char* to) {
    if (!from || !to) return false;
    auto it = fake_storage::files.find(from);
    if (it == fake_storage::files.end()) return false;
    std::string data = std::move(it->second);
    fake_storage::files.erase(it);
    fake_storage::files[to] = std::move(data);
    return true;
  }
  bool replaceFile(const char* tmpPath, const char* dstPath) {
    return rename(tmpPath, dstPath);
  }
  bool openFileForRead(const char*, const char* path, HalFile& out) {
    if (!exists(path)) return false;
    out = HalFile(path, false);
    return static_cast<bool>(out);
  }
  bool openFileForRead(const char* tag, const std::string& path, HalFile& out) {
    return openFileForRead(tag, path.c_str(), out);
  }
  bool openFileForWrite(const char*, const char* path, HalFile& out) {
    out = HalFile(path, true);
    return static_cast<bool>(out);
  }
  bool openFileForWrite(const char* tag, const std::string& path, HalFile& out) {
    return openFileForWrite(tag, path.c_str(), out);
  }
  String readFile(const char* path) const {
    auto it = fake_storage::files.find(path ? path : "");
    return it == fake_storage::files.end() ? String("") : String(it->second);
  }
  bool writeFile(const char* path, const String& content) {
    if (!path) return false;
    fake_storage::files[path] = content.c_str();
    return true;
  }
};

inline HalStorage Storage;
"""

HARNESS_CPP = r"""
#include <ArduinoJson.h>
#include <BlePageTurnerJson.h>
#include <HalStorage.h>
#include <PersistableStore.h>

#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "CrossPointState.h"
#include "FavoriteBooksStore.h"
#include "RecentBooksStore.h"
#include "util/MigrationBackup.h"
#include "util/ReadingStats.h"

namespace fs = std::filesystem;

namespace {

std::string readHostFile(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

void mountFixtureTree(const fs::path& root) {
  fake_storage::clear();
  for (const auto& entry : fs::recursive_directory_iterator(root)) {
    if (!entry.is_regular_file()) continue;
    const std::string rel = "/" + fs::relative(entry.path(), root).generic_string();
    fake_storage::files[rel] = readHostFile(entry.path());
  }
}

// Mirrors CrossPointSettings::toJson's unknown-key preservation + optional-key removal
// contract through the real PersistableStore<T> CRTP pipeline.
class FakeSettingsStore : public PersistableStore<FakeSettingsStore> {
  FakeSettingsStore() = default;
  friend class PersistableStore<FakeSettingsStore>;

 public:
  static constexpr bool preserveUnknownKeys = true;
  static const char* getFilePath() { return "/.crosspoint/settings.json"; }

  uint8_t uiTheme = 0;
  uint8_t fontPointSize = 14;
  uint8_t crossdeckNavVersion = 2;
  uint8_t setupCompleted = 0;
  std::string sdFontFamilyName;
  std::string dictionaryName;
  uint16_t keyboardLayouts = 0;
  bleturner::Config ble{};

  void toJson(JsonDocument& doc) const {
    doc["uiTheme"] = uiTheme;
    doc["fontSize"] = fontPointSize;
    doc["crossdeckNavVersion"] = crossdeckNavVersion;
    doc["setupCompleted"] = setupCompleted;
    if (!sdFontFamilyName.empty()) {
      doc["sdFontFamilyName"] = sdFontFamilyName;
    } else {
      doc.remove("sdFontFamilyName");
    }
    if (!dictionaryName.empty()) {
      doc["dictionaryName"] = dictionaryName;
    } else {
      doc.remove("dictionaryName");
    }
    if (keyboardLayouts != 0) {
      doc["keyboardLayouts"] = keyboardLayouts;
    } else {
      doc.remove("keyboardLayouts");
    }
    bleturner::writeJson(ble, doc);
  }

  bool fromJson(JsonVariantConst doc) {
    const uint8_t rawTheme = doc["uiTheme"] | uint8_t{0};
    uiTheme = rawTheme < 5 ? rawTheme : 0;
    uint8_t sz = doc["fontSize"] | uint8_t{14};
    if (sz <= 3) sz = static_cast<uint8_t>(12 + sz * 2);
    else if (sz < 8 || sz > 72) sz = 14;
    fontPointSize = sz;
    sdFontFamilyName = doc["sdFontFamilyName"] | "";
    dictionaryName = doc["dictionaryName"] | "";
    keyboardLayouts = doc["keyboardLayouts"] | uint16_t{0};
    setupCompleted = (doc["setupCompleted"] | uint8_t{1}) ? 1 : 0;
    bleturner::readJson(ble, doc);
    return true;
  }
};

void testCrossPointFixture(const fs::path& fixtureRoot) {
  mountFixtureTree(fixtureRoot);
  const std::string origSettings = fake_storage::files.at("/.crosspoint/settings.json");
  const std::string origState = fake_storage::files.at("/.crosspoint/state.json");
  const std::string origRecent = fake_storage::files.at("/.crosspoint/recent.json");
  const std::string origFav = fake_storage::files.at("/.crosspoint/favorites.json");
  const std::string origSessions = fake_storage::files.at("/.crosspoint/reading_sessions.jsonl");
  const std::string origWifi = fake_storage::files.at("/.crosspoint/wifi.json");

  // 1. Pre-migration backup captures all shared metadata verbatim before any save.
  const auto probe1 = migrationBackup::ensurePreMigrationBackup();
  assert(probe1.hasExistingCrossPointMetadata);
  assert(probe1.hasExistingSettingsJson);
  assert(!probe1.hasCrossDeckMarker);
  assert(probe1.backupCreated);
  assert(probe1.filesBackedUp == 5);
  assert(fake_storage::files.at("/.crossink/pre_migration_backup/settings.json") == origSettings);
  assert(fake_storage::files.at("/.crossink/pre_migration_backup/state.json") == origState);
  assert(fake_storage::files.at("/.crossink/pre_migration_backup/recent.json") == origRecent);
  assert(fake_storage::files.at("/.crossink/pre_migration_backup/favorites.json") == origFav);
  assert(fake_storage::files.at("/.crossink/pre_migration_backup/reading_sessions.jsonl") == origSessions);
  assert(fake_storage::files.count("/.crossink/pre_migration_backup/wifi.json") == 0);
  assert(Storage.exists(migrationBackup::kDoneMarker));

  // 2. Settings load clamps foreign uiTheme=99 & maps legacy fontSize=2->16 without failing,
  //    skips Setup Wizard (setupCompleted==1), and round-trip save preserves unknown upstream keys.
  auto& settings = FakeSettingsStore::getInstance();
  assert(settings.loadFromFile());
  assert(!settings.loadFailed());
  assert(settings.uiTheme == 0);
  assert(settings.fontPointSize == 16);
  assert(settings.setupCompleted == 1);
  assert(settings.sdFontFamilyName == "NotoSerif");
  assert(settings.ble.remoteCount == 1);

  // Clear optional fields and save: cleared fields must be removed, unknown keys must stay!
  settings.sdFontFamilyName.clear();
  settings.ble.remoteCount = 0;
  assert(settings.saveToFile());

  JsonDocument savedSettings;
  assert(!deserializeJson(savedSettings, fake_storage::files.at("/.crosspoint/settings.json")));
  assert(savedSettings["upstreamOnlyFlag"].as<bool>() == true);
  assert(std::string(savedSettings["upstreamProfile"]["name"] | "") == "crosspoint-2.x");
  assert((savedSettings["upstreamProfile"]["customMargin"] | 0) == 18);
  assert(savedSettings["forkCustomList"].as<JsonArrayConst>().size() == 3);
  assert(savedSettings["crossdeckNavVersion"].as<int>() == 2);
  assert(savedSettings["sdFontFamilyName"].isNull());
  assert(savedSettings["bleRemotes"].isNull());
  assert(std::string(savedSettings["dictionaryName"] | "") == "en-en");

  // 3. Subsequent boots never overwrite the original pre-migration backup snapshot.
  const auto probe2 = migrationBackup::ensurePreMigrationBackup();
  assert(!probe2.backupCreated);
  assert(fake_storage::files.at("/.crossink/pre_migration_backup/settings.json") == origSettings);

  // 4. State, RecentBooks, and FavoriteBooks preserve unknown top-level keys across saves.
  assert(APP_STATE.loadFromFile());
  assert(APP_STATE.openEpubPath == "/Books/Moby Dick.epub");
  assert(APP_STATE.saveToFile());
  JsonDocument savedState;
  assert(!deserializeJson(savedState, fake_storage::files.at("/.crosspoint/state.json")));
  assert(std::string(savedState["upstreamSyncCursor"] | "") == "cp-cursor-99");

  assert(RECENT_BOOKS.loadFromFile());
  assert(RECENT_BOOKS.getCount() == 1);
  assert(RECENT_BOOKS.saveToFile());
  JsonDocument savedRecent;
  assert(!deserializeJson(savedRecent, fake_storage::files.at("/.crosspoint/recent.json")));
  assert((savedRecent["upstreamSchemaVersion"] | 0) == 2);

  FAVORITE_BOOKS.releaseMemory();
  assert(FAVORITE_BOOKS.loadFromFile());
  assert(FAVORITE_BOOKS.count() == 1);
  assert(FAVORITE_BOOKS.saveToFile());
  JsonDocument savedFav;
  assert(!deserializeJson(savedFav, fake_storage::files.at("/.crosspoint/favorites.json")));
  assert(std::string(savedFav["upstreamFavoritesTag"] | "") == "keep-me");

  // 5. Reading sessions stream cleanly into ReadingStats with totals & streak intact.
  readingstats::Params params;
  params.today = readingstats::epochDay(1760086400, -300);
  params.goalMinutes = 10;
  readingstats::Accumulator acc(params);
  std::istringstream iss(origSessions);
  std::string line;
  while (std::getline(iss, line)) {
    if (!line.empty()) assert(acc.addLine(line.c_str(), line.size()));
  }
  readingstats::Summary summary;
  acc.finish(summary);
  assert(summary.sessions == 2);
  assert(summary.totalSeconds == 2100);
  assert(summary.pagesRead == 30);
  assert(summary.currentStreak == 2);

  // 6. Credentials untouched.
  assert(fake_storage::files.at("/.crosspoint/wifi.json") == origWifi);
}

void testCrossInkFixture(const fs::path& fixtureRoot) {
  mountFixtureTree(fixtureRoot);
  const auto probe = migrationBackup::ensurePreMigrationBackup();
  assert(probe.hasExistingCrossPointMetadata);
  assert(probe.hasExistingSettingsJson);
  assert(probe.backupCreated);
  assert(probe.filesBackedUp == 2);

  auto& settings = FakeSettingsStore::getInstance();
  assert(settings.loadFromFile());
  assert(settings.saveToFile());
  JsonDocument saved;
  assert(!deserializeJson(saved, fake_storage::files.at("/.crosspoint/settings.json")));
  assert(std::string(saved["crossinkExperimentalKey"] | "") == "preserve-me");
}

void testLicoriceFixture(const fs::path& fixtureRoot) {
  mountFixtureTree(fixtureRoot);
  const std::string origNote = fake_storage::files.at("/Books/Notes.txt");
  const auto probe = migrationBackup::ensurePreMigrationBackup();
  assert(!probe.hasExistingCrossPointMetadata);
  assert(!probe.hasExistingSettingsJson);
  assert(!probe.backupCreated);
  assert(!Storage.exists(migrationBackup::kDoneMarker));
  assert(fake_storage::files.at("/Books/Notes.txt") == origNote);
}

}  // namespace

int main(int argc, char** argv) {
  assert(argc == 2);
  const fs::path fixtures(argv[1]);
  testCrossPointFixture(fixtures / "crosspoint");
  testCrossInkFixture(fixtures / "crossink");
  testLicoriceFixture(fixtures / "licorice");
  std::puts("BackwardsCompatTest PASSED (CrossPoint + CrossInk + Licorice fixtures)");
  return 0;
}
"""


def main() -> None:
    arduinojson = find_arduinojson_include()
    with tempfile.TemporaryDirectory(prefix="crossdeck-backwards-compat-") as tmp:
        tmp_path = Path(tmp)
        (tmp_path / "Arduino.h").write_text(STUB_ARDUINO_H)
        (tmp_path / "Logging.h").write_text(STUB_LOGGING_H)
        (tmp_path / "ObfuscationUtils.h").write_text(STUB_OBFUSCATION_H)
        (tmp_path / "HalStorage.h").write_text(STUB_HAL_STORAGE_H)
        harness = tmp_path / "harness.cpp"
        harness.write_text(HARNESS_CPP)
        binary = tmp_path / "backwards_compat_test"

        cmd = [
            "c++",
            "-std=c++20",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-fsanitize=address,undefined",
            f"-I{tmp_path}",
            f"-I{arduinojson}",
            f"-I{ROOT / 'lib' / 'Serialization'}",
            f"-I{ROOT / 'lib' / 'BlePageTurner' / 'include'}",
            f"-I{ROOT / 'freeink-sdk' / 'libs' / 'network' / 'BleKeyboardHost' / 'include'}",
            f"-I{ROOT / 'src'}",
            str(harness),
            str(ROOT / "lib" / "Serialization" / "PersistableStore.cpp"),
            str(ROOT / "src" / "CrossPointState.cpp"),
            str(ROOT / "src" / "RecentBooksStore.cpp"),
            str(ROOT / "src" / "FavoriteBooksStore.cpp"),
            str(ROOT / "src" / "util" / "MigrationBackup.cpp"),
            str(ROOT / "src" / "util" / "ReadingStats.cpp"),
            "-o",
            str(binary),
        ]
        subprocess.run(cmd, check=True)
        subprocess.run([str(binary), str(FIXTURES)], check=True)


if __name__ == "__main__":
    main()
