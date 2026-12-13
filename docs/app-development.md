# Building Apps for CrossDeck

CrossDeck is an open-source pocket E-Ink OS designed for 400 KB SRAM ESP32-C3 devices (Xteink X3 / X4) as well as ESP32-S3 hardware. You can extend CrossDeck in three ways:

| Extension Type | Best For | Where It Lives | Firmware Rebuild? |
| :--- | :--- | :--- | :---: |
| **WASM App** ([`docs/WASM_APP_SDK.md`](./WASM_APP_SDK.md)) | Tools, mini-games, trackers, utilities (C, Rust, Zig, TinyGo) | `/.crossink/apps/<id>/` on SD | No |
| **Native C++ App** (`src/apps/`) | High-throughput UI, IMU physics, ESP-NOW P2P multiplayer, deep OS integration | Compiled into firmware (`src/apps/` + `AppRegistry.cpp`) | Yes |
| **SD Plugin** ([`docs/sd-plugins.md`](./sd-plugins.md)) | External web/book services, catalogs, browser automations (`plugin.js` / `device.json`) | `/.crosspoint/plugins/<name>/` or `/plugins/<name>/` on SD | No |

---

## 1. Golden Rule: Persistent Storage Must Live on the SD Card

**Any data that should survive a firmware update, factory reflash, Web Flasher reinstall, or SD card move between devices MUST be stored on the SD card.**

Internal ESP32 flash partitions (NVS / `Preferences`, LittleFS, SPIFFS, EEPROM) and `RTC_DATA_ATTR` are **forbidden** for user preferences, app state, saved games, high scores, credentials, decks, or content. Full flashes wipe internal flash, and moving an SD card to a new device leaves internal flash behind.

> **CI Enforcement:** [`test/scripts/test_sd_persistence_policy.py`](../test/scripts/test_sd_persistence_policy.py) runs on every commit and pull request. Adding `<Preferences.h>`, `nvs_*`, `LittleFS`, `SPIFFS`, or `EEPROM` anywhere in `src/` or `lib/` outside the narrow system allowlist fails CI automatically.

### SD Card Storage Map

| Directory / Path | Owner | What Lives Here |
| :--- | :--- | :--- |
| `/.crosspoint/*.json` | Core OS (`PersistableStore`) | Settings (`settings.json`), resume state (`state.json`), recents (`recent.json`), Wi-Fi (`wifi.json`), KOReader (`koreader.json`), OPDS (`opds.json`, `opds_tokens.json`), LCP metadata |
| `/.crosspoint/bookmarks/`, `clippings/`, `epub_<hash>/` | Reader & Sync | Bookmarks, clippings, per-book reading progress & layout caches |
| `/.crosspoint/plugins/<name>/` (or `/plugins/<name>/`) | SD Plugins | Plugin manifests, scripts, and per-plugin state |
| `/.crossink/apps.json` | App Manager (`AppStore`) | Pinned/disabled app list & drawer layout preferences |
| `/.crossink/apps/<id>/` | WASM Apps | `app.json`, `<entry>.wasm`, and sandboxed `data/<key>` KV storage |
| `/.crossink/anki/` | Native Anki (`AnkiStore`) | Deck index, card `.jsonl` files, SM-2 review history, study stats |
| `/.crossink/*.json` & `zmachine_saves/` | Built-in Hub Apps | `todos.json`, `weather.json`, `qr_wallet.json`, `daily_quotes.json`, `minesweeper_best.json`, Z-Machine save snapshots |
| `/Books/`, `/flashcards/`, `/quotes/`, `/games/`, `/sleep/` | User Content | User-visible files copied from a computer or Companion App |

*(CrossDeck intentionally retains the `/.crosspoint/` and `/.crossink/` directory names on SD so users upgrading from CrossPoint or earlier CrossDeck/CrossInk builds keep 100% of their settings, progress, apps, and decks.)*

### Allowed Internal-Flash Exceptions (System-Only)

Only hardware-bound, security-bound, or purely regenerable caches may touch internal flash — never app/user data:

1. **Hardware identity & panel calibration** (`lib/hal/HalGPIO.cpp` `"cphw"`, SDK `UcVcom.cpp` `"epd_vcom"`, `XteinkDetect.cpp` `"hw_calib"`): tied to the physical board/glass; auto-redetected if erased and must *not* follow an SD card between an X3 and X4.
2. **Chip-bound DRM security primitives** (`lib/DeviceSecret/DeviceSecret.cpp` `"devid"`, `lib/TrustedTime/TrustedTime.cpp` `"cptime"`): key-wrapping secret and anti-rollback clock floor; intentionally off the removable SD card and preserved by normal app-slot (`0x10000`) updates.
3. **BLE radio link bonds** (SDK `BleKeyboardHost.cpp` `"freeink-hid"`): NimBLE controller pairing state (user BLE page-turner preferences still live in `/.crosspoint/settings.json`).
4. **Regenerable font mmap cache** (`lib/EpdFont/FlashBlobCache.cpp`): read-through cache of SD card fonts on non-PSRAM boards; source fonts remain on the SD card.

---

## 2. Crash-Safe Atomic SD Writes

SD cards on battery-powered handhelds can lose power or reset mid-write. **Never truncate a persistent file in place (`O_TRUNC` directly on the target path) and never `Storage.remove(dst)` before `Storage.rename(tmp, dst)`.**

### Option A: WASM Apps (`kv_read` / `kv_write`)

Use the built-in `"crossink"` host imports (`kv_read` and `kv_write`). CrossDeck automatically:
- Sandboxes keys inside `/.crossink/apps/<id>/data/<sanitized-key>`.
- Stages writes to `<key>.tmp`, flushes, closes, and atomically swaps via `Storage.replaceFile()` (with automatic `<key>.bak` recovery on read).
- Preserves `/.crossink/apps/<id>/data/` intact whenever the user installs a newer version of your `.wasm` app.

See [`docs/WASM_APP_SDK.md`](./WASM_APP_SDK.md#5-persistent-storage-sd-card-only--survives-updates) for the full WASM storage contract and examples.

### Option B: Native C++ Apps — JSON Stores (Recommended)

For JSON configuration or small structured state (< 16 KB), use **`PersistableStore`** (for core `/.crosspoint/` singletons) or **`Storage.writeFile(path, encoded)`** (which internally writes `<path>.tmp`, syncs, and calls `replaceFile()` with `.bak` recovery):

```cpp
bool saveMyAppState(const MyAppState& state) {
  Storage.ensureDirectoryExists("/.crossink");
  JsonDocument doc;
  doc["version"] = 1;
  doc["highScore"] = state.highScore;

  String encoded;
  serializeJson(doc, encoded);
  return Storage.writeFile("/.crossink/my_app.json", encoded);
}
```

### Option C: Native C++ Apps — Binary or Streaming Files

For binary snapshots (like savegames) or streamed JSONL files, write to a `.tmp` sibling, verify every write + `flush()` + `close()`, and swap with `Storage.replaceFile()`:

```cpp
bool saveBinaryState(const std::string& path, const uint8_t* data, size_t len) {
  Storage.ensureDirectoryExists("/.crossink");
  const std::string tmpPath = path + ".tmp";

  HalFile f;
  if (!Storage.openFileForWrite("MYAPP", tmpPath, f)) return false;
  const size_t written = f.write(data, len);
  f.flush();
  const bool closed = f.close();

  if (written != len || !closed || !Storage.replaceFile(tmpPath.c_str(), path.c_str())) {
    Storage.remove(tmpPath.c_str());
    return false;
  }
  return true;
}
```

And before opening `path` for read, recover an interrupted swap if `.bak` was left behind:

```cpp
const std::string bakPath = path + ".bak";
if (!Storage.exists(path.c_str()) && Storage.exists(bakPath.c_str())) {
  Storage.rename(bakPath.c_str(), path.c_str());
}
```

### Persistence Hygiene Rules

1. **Always handle missing or partial files gracefully:** First boot (or a freshly formatted SD card) has no save files yet. Fall back to safe defaults without logging an error cascade or crashing.
2. **Version your schema:** Include a `"version"` integer (or fixed magic + version byte in binary blobs) and use defaults when reading new fields (`doc["newField"] | defaultVal`) so older SD cards upgrade cleanly across firmware updates.
3. **Debounce writes:** Never write to SD inside `render()` or on every `loop()` / `on_tick()` frame. Write only when state actually changes (e.g., on move/completion, user action, or `onExit()`).
4. **Always use `HalStorage` (`Storage`) and `HalFile`:** Never touch `SdFat`, `FsFile`, or `SDCardManager` directly from app code — `HalStorage` serializes SD/SPI access with `storageMutex`. Close handles promptly when done.
5. **Respect SD limits & paths:** Keep persistent app filenames lowercase ASCII `[a-z0-9_.-]` and sanitize any user/network-supplied IDs before building paths (see `apps::sanitizeAppId` / `apps::sanitizeKvKey` in `src/apps/AppStore.cpp`).

---

## 3. Native C++ App Architecture Checklist

When adding a built-in app under `src/apps/`:

1. **Lifecycle & Memory:**
   - Inherit from `Activity` (`src/activities/Activity.h`), register in `src/apps/AppRegistry.cpp`, and keep stack frames `< 256 B`.
   - Allocate buffers in `onEnter()` with `makeUniqueNoThrow<T>()` and release in `onExit()`. Never assume PSRAM exists (must run cleanly on ESP32-C3 with ~110–140 KB free heap).
2. **Respect User Button Layouts:**
   - Never hardcode physical button indices (`HalGPIO::BTN_*`).
   - Use `mappedInput.menuButton(Button::Up / Down / Left / Right)` for 2D/tabbed navigation so the user's **Settings → Controls → Front Button Layout** and **Menu Side Keys** choices work seamlessly across X3, X4, and future boards.
   - Render bottom hints through `mappedInput.mapLabels(back, confirm, prev, next)` and adapt side hints using `mappedInput.usesHorizontalSideButtonsInMenus()` and `mappedInput.hasEdgeSideButtons()`.
   - Act on `wasReleased(Button::Confirm / Back)`, like the core screens, and leave with `finish()` (`finishAfterBackPress()` is only for screens that still act on the press). Keys held while a screen opens are quarantined by `ActivityManager`, so the press that launched your app never reaches it as a release.
   - Use `hold_gestures::SHORT_MS` (400 ms) or `LONG_MS` (1000 ms) from `src/util/HoldGestures.h` for new hold actions.
   - `python3 test/scripts/test_input_contract.py` (run in CI) enforces these rules for `src/apps/`.
3. **E-Ink Etiquette:**
   - Use `renderer.getScreenWidth()` / `getScreenHeight()` and `UITheme::getInstance().getScreenSafeArea(...)` (never hardcode `528x792` or `480x800`).
   - Only call `requestUpdate()` when visual state changes so the idle e-ink power-off (`POF`) and CPU DFS savings stay active.
4. **Testing:**
   - Add host tests under `test/` (unit test any store/engine logic and verify SD persistence with the `HalStorage` stubs).
   - Run `python3 test/scripts/test_sd_persistence_policy.py` and `pio run -e default` (checking flash/RAM budget) before opening a PR.
