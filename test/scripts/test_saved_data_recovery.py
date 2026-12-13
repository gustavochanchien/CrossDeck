#!/usr/bin/env python3
"""Host ASan/UBSan regression tests for saved-data recovery (PER-01..11, SET-14, APP-11)."""

import importlib.util
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def find_arduinojson_include() -> Path:
    """Locate ArduinoJson headers fetched by PlatformIO or by the CTest suite (test/CMakeLists.txt)."""
    env = os.environ.get("ARDUINOJSON_INCLUDE")
    candidates = [Path(env)] if env else []
    candidates += sorted(ROOT.glob(".pio/libdeps/*/ArduinoJson/src"))
    candidates += sorted(ROOT.glob("build/test/_deps/arduinojson-src/src"))
    candidates += sorted(ROOT.glob("build/*/_deps/arduinojson-src/src"))
    for candidate in candidates:
        if (candidate / "ArduinoJson.h").is_file():
            return candidate
    raise SystemExit(
        "ArduinoJson headers not found: run `pio pkg install -e default`, configure the CTest suite "
        "(cmake -S test -B build/test), or set ARDUINOJSON_INCLUDE"
    )

STUB_HAL_STORAGE_H = r"""#pragma once
#include <Arduino.h>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

constexpr int O_RDONLY = 0x01;
constexpr int O_RDWR = 0x02;
constexpr int O_CREAT = 0x04;
constexpr int O_APPEND = 0x08;
constexpr int O_TRUNC = 0x10;

namespace fake_storage {
inline std::map<std::string, std::string> files;
inline void clear() { files.clear(); }
}  // namespace fake_storage

class HalFile {
 public:
  HalFile() = default;
  HalFile(std::string path, bool writable, bool append)
      : path_(std::move(path)), open_(true), writable_(writable), append_(append) {
    if (writable_) {
      if (append_) {
        buf_ = fake_storage::files[path_];
        pos_ = buf_.size();
      } else {
        buf_.clear();
        pos_ = 0;
      }
    } else {
      auto it = fake_storage::files.find(path_);
      if (it == fake_storage::files.end()) open_ = false;
      else buf_ = it->second;
    }
  }
  ~HalFile() { close(); }
  HalFile(HalFile&& o) noexcept
      : path_(std::move(o.path_)), buf_(std::move(o.buf_)), pos_(o.pos_), open_(o.open_),
        writable_(o.writable_), append_(o.append_) { o.open_ = false; }
  HalFile& operator=(HalFile&& o) noexcept {
    if (this != &o) {
      close();
      path_ = std::move(o.path_); buf_ = std::move(o.buf_); pos_ = o.pos_;
      open_ = o.open_; writable_ = o.writable_; append_ = o.append_;
      o.open_ = false;
    }
    return *this;
  }
  explicit operator bool() const { return open_; }
  bool isDirectory() const { return false; }
  size_t size() const { return buf_.size(); }
  size_t fileSize() const { return buf_.size(); }
  int available() const { return open_ && pos_ < buf_.size() ? static_cast<int>(buf_.size() - pos_) : 0; }
  int read() { return available() ? static_cast<unsigned char>(buf_[pos_++]) : -1; }
  int read(void* dst, size_t n) {
    if (!open_ || pos_ >= buf_.size()) return 0;
    size_t k = std::min(n, buf_.size() - pos_);
    std::memcpy(dst, buf_.data() + pos_, k);
    pos_ += k;
    return static_cast<int>(k);
  }
  size_t write(uint8_t b) { if (!open_ || !writable_) return 0; buf_.push_back(static_cast<char>(b)); return 1; }
  size_t write(const uint8_t* src, size_t n) {
    if (!open_ || !writable_) return 0;
    buf_.append(reinterpret_cast<const char*>(src), n);
    return n;
  }
  void flush() { if (open_ && writable_) fake_storage::files[path_] = buf_; }
  bool close() {
    if (!open_) return true;
    if (writable_) fake_storage::files[path_] = buf_;
    open_ = false;
    return true;
  }
  void rewindDirectory() {}
  HalFile openNextFile() { return HalFile(); }
  size_t getName(char* out, size_t len) { if (len) out[0] = '\0'; return 0; }

 private:
  std::string path_;
  std::string buf_;
  size_t pos_ = 0;
  bool open_ = false;
  bool writable_ = false;
  bool append_ = false;
};

class HalStorage {
 public:
  bool mkdir(const char*, bool = true) { return true; }
  bool ensureDirectoryExists(const char*) { return true; }
  bool exists(const char* p) const { return fake_storage::files.count(p) > 0; }
  bool remove(const char* p) { return fake_storage::files.erase(p) > 0; }
  bool removeDir(const char*) { return true; }
  bool rename(const char* from, const char* to) {
    auto it = fake_storage::files.find(from);
    if (it == fake_storage::files.end()) return false;
    std::string data = std::move(it->second);
    fake_storage::files.erase(it);
    fake_storage::files[to] = std::move(data);
    return true;
  }
  bool replaceFile(const char* tmp, const char* dst) { return rename(tmp, dst); }
  bool writeFile(const char* p, const String& s) {
    fake_storage::files[p] = std::string(s.c_str(), s.length());
    return true;
  }
  String readFile(const char* p) {
    auto it = fake_storage::files.find(p);
    if (it == fake_storage::files.end()) return String("");
    return String(it->second.c_str());
  }
  HalFile open(const char* p, int flags = O_RDONLY) {
    const bool w = (flags & O_RDWR) != 0 || (flags & O_CREAT) != 0;
    const bool a = (flags & O_APPEND) != 0;
    return HalFile(p, w, a);
  }
  bool openFileForRead(const char*, const std::string& p, HalFile& f) {
    f = HalFile(p, false, false);
    return static_cast<bool>(f);
  }
  bool openFileForWrite(const char*, const std::string& p, HalFile& f) {
    f = HalFile(p, true, false);
    return static_cast<bool>(f);
  }
  bool readFileToString(const char*, const std::string& p, size_t cap, std::string& out) {
    out.clear();
    const bool isSidecar = (p.size() >= 4 && (p.compare(p.size() - 4, 4, ".bak") == 0 ||
                                              p.compare(p.size() - 4, 4, ".tmp") == 0));
    if (!isSidecar) {
      const std::string bak = p + ".bak";
      if (!exists(p.c_str()) && exists(bak.c_str())) rename(bak.c_str(), p.c_str());
      else if (exists(p.c_str()) && exists(bak.c_str())) remove(bak.c_str());
    }
    auto it = fake_storage::files.find(p);
    if (it == fake_storage::files.end()) return false;
    if (it->second.empty() || it->second.size() > cap) return false;
    out = it->second;
    return true;
  }
  std::vector<String> listFiles(const char*, int = 200) { return {}; }
};

inline HalStorage Storage;
"""

STUB_OBFUSCATION_H = r"""#pragma once
#include <cstddef>
#include <string>

namespace obfuscation {
inline std::string g_devicePrefix = "devA:";

inline std::string obfuscateToBase64(const std::string& plain) {
  return g_devicePrefix + plain;
}

inline bool isCurrentFormat(const char*) { return true; }

inline std::string deobfuscateFromBase64(const std::string& encoded, size_t maxLen, bool* ok, bool* tooLong) {
  if (tooLong) *tooLong = false;
  if (encoded.empty()) {
    if (ok) *ok = false;
    return "";
  }
  if (encoded.rfind(g_devicePrefix, 0) == 0) {
    std::string plain = encoded.substr(g_devicePrefix.size());
    if (plain.size() > maxLen) {
      if (tooLong) *tooLong = true;
      if (ok) *ok = false;
      return "";
    }
    if (ok) *ok = true;
    return plain;
  }
  // Simulate wrong-device key decoding to different bytes (fails CRC check)
  if (ok) *ok = true;
  return "wrong_device_bytes";
}
}  // namespace obfuscation
"""

CPP_HARNESS = r"""
#include <cassert>
#include <string>
#include <vector>

#include <ArduinoJson.h>
#include <HalStorage.h>
#include <ObfuscationUtils.h>
#include <PersistableStore.h>

#include "WifiCredentialStore.h"
#include "apps/AppStore.h"
#include "util/QrWalletStore.h"
#include "util/TodoStore.h"

namespace {

class DemoStore : public PersistableStore<DemoStore> {
  friend class PersistableStore<DemoStore>;
  DemoStore() = default;

 public:
  int value = 0;
  static const char* getFilePath() { return "/.crosspoint/demo.json"; }
  void toJson(JsonDocument& doc) const { doc["value"] = value; }
  bool fromJson(JsonVariantConst doc) {
    value = doc["value"] | 0;
    return true;
  }
};

}  // namespace

int main() {
  // 1. PER-01: Power cut leaves only .bak -> PersistableStore recovers it automatically
  fake_storage::clear();
  Storage.writeFile("/.crosspoint/demo.json.bak", String("{\"value\":42}"));
  auto& store = DemoStore::getInstance();
  store.value = 0;
  assert(store.loadFromFile());
  assert(!store.loadFailed());
  assert(store.value == 42);
  assert(Storage.exists("/.crosspoint/demo.json"));

  // 2. PER-09: Power cut leaves BOTH newer live file and older .bak -> newer live file wins, stale .bak removed
  fake_storage::clear();
  Storage.writeFile("/.crosspoint/demo.json", String("{\"value\":99}"));
  Storage.writeFile("/.crosspoint/demo.json.bak", String("{\"value\":10}"));
  store.value = 0;
  assert(store.loadFromFile());
  assert(store.value == 99);
  assert(!Storage.exists("/.crosspoint/demo.json.bak"));

  // 3. SET-14 / PER-02: Corrupt live file with no valid .bak -> load fails and saveToFile() refuses to overwrite
  fake_storage::clear();
  Storage.writeFile("/.crosspoint/demo.json", String("{not-valid-json"));
  assert(!store.loadFromFile());
  assert(store.loadFailed());
  store.value = 123;
  assert(!store.saveToFile());
  assert(Storage.readFile("/.crosspoint/demo.json") == String("{not-valid-json"));
  store.clearLoadFailed();

  // 4. APP-11: QR wallet with 30 large (500-byte) items (>16 KB) survives save + upsert + reload
  fake_storage::clear();
  std::vector<qrwallet::QrItem> bigWallet;
  for (int i = 0; i < 30; ++i) {
    qrwallet::QrItem it;
    it.id = "item_" + std::to_string(i);
    it.label = "Wallet Item " + std::to_string(i);
    it.category = "text";
    it.payload = std::string(500, static_cast<char>('a' + (i % 26)));
    bigWallet.push_back(it);
  }
  assert(qrwallet::saveItems(bigWallet));
  qrwallet::QrItem extra;
  extra.id = "extra_31";
  extra.label = "Extra 31";
  extra.category = "link";
  extra.payload = "https://example.org/31";
  assert(qrwallet::upsertItem(extra));
  std::vector<qrwallet::QrItem> reloaded;
  assert(qrwallet::loadItems(reloaded));
  assert(reloaded.size() == 31);

  // 5. PER-02: Corrupt QR wallet file on disk -> upsertItem refuses instead of wiping
  fake_storage::clear();
  Storage.writeFile(qrwallet::QR_WALLET_FILE, String("{corrupt-wallet"));
  assert(!qrwallet::upsertItem(extra));
  assert(Storage.readFile(qrwallet::QR_WALLET_FILE) == String("{corrupt-wallet"));

  // 6. PER-02: Corrupt To-Do file on disk -> addItem & merge syncList refuse instead of wiping
  fake_storage::clear();
  Storage.writeFile(todo::TODOS_FILE, String("{corrupt-todos"));
  assert(!todo::addItem("Buy milk", 1));
  todo::TodoList incoming;
  assert(!todo::syncList(incoming, /*replaceAll=*/false));
  assert(Storage.readFile(todo::TODOS_FILE) == String("{corrupt-todos"));

  // 7. PER-09: sanitizeKvKey never ends with .bak or .tmp
  const std::string k1 = apps::sanitizeKvKey("state.bak");
  const std::string k2 = apps::sanitizeKvKey("state.tmp");
  assert(k1.size() < 4 || k1.substr(k1.size() - 4) != ".bak");
  assert(k2.size() < 4 || k2.substr(k2.size() - 4) != ".tmp");

  // 8. PER-04: Moving SD card from Device A to Device B preserves Device A's Wi-Fi credentials
  fake_storage::clear();
  obfuscation::g_devicePrefix = "devA:";
  assert(WIFI_STORE.addCredential("HomeNet", "supersecret"));
  assert(WIFI_STORE.findCredential("HomeNet").has_value());

  // Boot Device B with same SD card -> HomeNet fails CRC on B, is NOT erased, and adding CafeNet keeps HomeNet!
  obfuscation::g_devicePrefix = "devB:";
  assert(WIFI_STORE.loadFromFile());
  assert(!WIFI_STORE.findCredential("HomeNet").has_value());
  assert(WIFI_STORE.addCredential("CafeNet", "cafepass"));

  // Move SD card back to Device A -> HomeNet is still intact!
  obfuscation::g_devicePrefix = "devA:";
  assert(WIFI_STORE.loadFromFile());
  const auto recovered = WIFI_STORE.findCredential("HomeNet");
  assert(recovered.has_value());
  assert(recovered->password == "supersecret");

  return 0;
}
"""


def main() -> None:
    # Verify build-time SDCardManager patch against real freeink-sdk source
    pio_ini = (ROOT / "platformio.ini").read_text(encoding="utf-8")
    assert "pre:scripts/patch_sdcard_recovery.py" in pio_ini
    sdk_sd = ROOT / "freeink-sdk/libs/hardware/SDCardManager/src/SDCardManager.cpp"
    spec = importlib.util.spec_from_file_location("patch_sdcard_recovery", ROOT / "scripts/patch_sdcard_recovery.py")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    patched = mod.patch_source(sdk_sd.read_text(encoding="utf-8"))
    assert "if (vol().exists(path))" in patched and "vol().remove(backup.c_str())" in patched

    with tempfile.TemporaryDirectory() as tmp:
        tmp_path = Path(tmp)
        stub_dir = tmp_path / "stubs"
        stub_dir.mkdir()
        (stub_dir / "HalStorage.h").write_text(STUB_HAL_STORAGE_H, encoding="utf-8")
        (stub_dir / "ObfuscationUtils.h").write_text(STUB_OBFUSCATION_H, encoding="utf-8")

        src = tmp_path / "test_saved_data_recovery.cpp"
        exe = tmp_path / "test_saved_data_recovery"
        src.write_text(CPP_HARNESS, encoding="utf-8")
        subprocess.run(
            [
                "c++",
                "-std=c++17",
                "-O1",
                "-g",
                "-fsanitize=address,undefined",
                "-fno-omit-frame-pointer",
                f"-I{stub_dir}",
                f"-I{ROOT / 'test/weather_anki_store/stubs'}",
                f"-I{ROOT / 'lib/Serialization'}",
                f"-I{ROOT / 'src'}",
                f"-I{find_arduinojson_include()}",
                str(src),
                str(ROOT / "lib/Serialization/PersistableStore.cpp"),
                str(ROOT / "src/WifiCredentialStore.cpp"),
                str(ROOT / "src/util/QrWalletStore.cpp"),
                str(ROOT / "src/util/TodoStore.cpp"),
                str(ROOT / "src/apps/AppStore.cpp"),
                "-o",
                str(exe),
            ],
            check=True,
        )
        subprocess.run([str(exe)], check=True)

    print("ALL saved-data recovery tests PASSED (8/8 scenarios under ASan/UBSan).")


if __name__ == "__main__":
    main()
