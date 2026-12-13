# CrossDeck WASM App SDK (Host ABI v1)

CrossDeck (unified `[env:default]` X3/X4 firmware and ESP32-S3 targets) includes a sandboxed **WebAssembly (`wasm3`)** runtime so developers can build lightweight e-ink tools, utilities, and mini-games and install them directly onto the SD card **without recompiling or reflashing firmware**.

> **ABI Compatibility:** Host ABI v1 keeps the SD card path `/.crossink/apps/<id>/` and import module name `"crossink"` so existing apps remain 100% compatible across firmware updates.
>
> Building a **native C++ app** or want the full OS storage/persistence rules? See **[App Development & Persistence Guide](./app-development.md)**.

---

## 1. App Directory Layout & Manifest (`app.json`)

Every WASM app lives in its own folder under `/.crossink/apps/<id>/` on the SD card:

```text
/.crossink/apps/hello_counter/
├── app.json        # Manifest metadata
├── app.wasm        # Standard WebAssembly 1.0 binary (max 64 KB)
└── data/           # Sandboxed per-app KV storage on SD (created automatically)
```

### `app.json` Schema

```json
{
  "id": "hello_counter",
  "name": "Hello Counter",
  "subtitle": "Starter WASM counter with KV & QR export",
  "author": "CrossDeck",
  "version": "1.0",
  "category": "tools",
  "entry": "app.wasm"
}
```

- **`id`**: Lowercase `[a-z0-9_-]`, max 36 chars. Must not collide with a built-in native app (`anki`, etc.).
- **`name`**: Display title in the App Drawer (max 36 chars).
- **`subtitle`**: Short description (max 64 chars).
- **`category`**: One of `"study"`, `"tools"`, `"games"`, `"wasm"`.
- **`entry`**: Relative `.wasm` filename inside the app folder (default `"app.wasm"`).

---

## 2. Resource Limits & Safety

To keep ESP32-C3 (400 KB SRAM, no PSRAM) rock-solid:

| Resource | Limit |
| :--- | :--- |
| `.wasm` binary size | **64 KB** max |
| Linear memory | **1 page (64 KB)** max (`(memory 1 1)`) |
| Evaluation stack | **4 KB** |
| KV value size | **4 KB** per key (stored atomically on SD card) |
| Emergency exit | **Hold `Back` for 1.2 s** always exits even if the guest ignores `Back` |

Any WASM trap (out-of-bounds memory access, unreachable, divide-by-zero) is caught cleanly and shown on an error card without crashing the e-reader.

---

## 3. Guest Exports (Lifecycle Callbacks)

Export these WebAssembly functions from your module:

| Export | Signature | Required? | Description |
| :--- | :--- | :---: | :--- |
| `memory` | `(memory 1)` | Yes (if passing strings/buffers) | Default linear memory 0 |
| `on_render` | `() -> ()` | **Required** | Draw the current frame using `crossink.*` drawing calls. If you do not call `flush()`, the host automatically calls `FAST_REFRESH` when `on_render` returns. |
| `on_init` | `() -> ()` | Optional | Called once right after the module loads (load saved SD KV state here). |
| `on_input` | `(btn: i32, pressed: i32) -> i32` | Optional | Called on button press. Return `0` = no redraw, `1` = redraw, `2` = exit app. Returning `0` on `btn == 5` (`Back`) exits by default. |
| `on_tick` | `(dt_ms: i32) -> i32` | Optional | Called roughly every 100 ms. Return `0` = no redraw, `1` = redraw, `2` = exit app. |
| `on_exit` | `() -> ()` | Optional | Called before tearing down the runtime (flush any final SD KV state). |

### Canonical Button IDs (`btn`)

Host button IDs automatically follow the user's **Settings → Controls → Front Button Layout** and **Menu Side Keys** preferences via `MappedInputManager::menuButton()`:

| ID | Logical Action | CrossDeck X3 Default |
| :-: | :--- | :--- |
| `0` | Up | Bottom #1 (`Up` / `Left`) |
| `1` | Down | Bottom #4 (`Down` / `Right`) |
| `2` | Left | Left side edge (`<`) |
| `3` | Right | Right side edge (`>`) |
| `4` | Confirm / Select | Bottom #2 (`Select`) |
| `5` | Back | Bottom #3 (`Back`) |

---

## 4. Host Imports (`"crossink"` Module)

All host functions live in the `"crossink"` import module and are optional (only import what you use).

### Display & Drawing (valid inside `on_render`)

| Import | Signature | Description |
| :--- | :--- | :--- |
| `screen_w` | `() -> i32` | Screen width in pixels (`528` on X3, `480` on X4) |
| `screen_h` | `() -> i32` | Screen height in pixels (`792` on X3, `800` on X4) |
| `clear` | `(white: i32) -> ()` | Clear framebuffer (`1` = white, `0` = black) |
| `pixel` | `(x: i32, y: i32, black: i32) -> ()` | Set pixel (`1` = black, `0` = white) |
| `rect` | `(x: i32, y: i32, w: i32, h: i32, fill: i32, black: i32) -> ()` | Draw outline (`fill=0`) or filled rectangle (`fill=1`) |
| `line` | `(x0: i32, y0: i32, x1: i32, y1: i32, black: i32) -> ()` | Draw a 1px line |
| `text` | `(x: i32, y: i32, ptr: i32, len: i32, size: i32, bold: i32) -> i32` | Draw UTF-8 string (`size`: `0`=small, `1`=medium, `2`=large; `bold`: `0`/`1`). Returns pixel width (also works outside `on_render` to measure text). |
| `qr` | `(x: i32, y: i32, size: i32, ptr: i32, len: i32) -> ()` | Draw a QR code in `(x, y, size, size)` (`size >= 64`) |
| `flush` | `(fast: i32) -> ()` | Push framebuffer to e-ink (`1` = `FAST_REFRESH`, `0` = `HALF_REFRESH`) |

### Input, Time, Sensors & Entropy

| Import | Signature | Description |
| :--- | :--- | :--- |
| `btn_down` | `(btn: i32) -> i32` | Returns `1` if button `btn` is currently held, else `0` |
| `millis` | `() -> i32` | Milliseconds since boot |
| `epoch_utc` | `() -> i64` | Current Unix epoch seconds (`0` if clock not synced) |
| `imu_accel` | `(out_ptr: i32) -> i32` | Lazily powers up the X3 accelerometer and writes 3× `i32` (`ax_mg, ay_mg, az_mg` in milli-g, 12 bytes) to `out_ptr`. Returns `1` on success, `0` on failure. Automatically released when the app exits. |
| `rand_u32` | `() -> i32` | Hardware RNG 32-bit value |

### Sandboxed SD Storage, Zero-Wi-Fi QR Export & Lifecycle

| Import | Signature | Description |
| :--- | :--- | :--- |
| `kv_read` | `(key_ptr: i32, key_len: i32, dst_ptr: i32, dst_cap: i32) -> i32` | Read key from `/.crossink/apps/<id>/data/<key>` on SD (auto-recovers `.bak` if a previous write was interrupted). Returns bytes read, or `-1` if missing/error. |
| `kv_write` | `(key_ptr: i32, key_len: i32, src_ptr: i32, src_len: i32) -> i32` | Atomically write up to 4 KB to `/.crossink/apps/<id>/data/<key>` on SD (`.tmp` + flush + `replaceFile()`). Returns bytes written, or `-1` on error. |
| `qr_export` | `(title_ptr: i32, title_len: i32, payload_ptr: i32, payload_len: i32) -> ()` | Opens CrossDeck's built-in **Zero-Wi-Fi QR Export** pager (auto-chunks payloads > 320 B with `CIQR:1/N` headers). |
| `app_exit` | `() -> ()` | Requests clean exit back to the App Drawer. |

---

## 5. Persistent Storage (SD Card Only — Survives Updates)

CrossDeck stores **100% of WASM app binaries, manifests, and saved app data on the SD card** (`/.crossink/apps/<id>/`). Nothing is kept in ESP32 internal flash:

- **Survives firmware updates & full reflashes:** Reflashing CrossDeck via OTA or the Web Flasher never erases your app or its `data/` directory. Moving the SD card to another CrossDeck device carries your app and saved state with it.
- **Survives app updates:** Reinstalling a newer `app.wasm` / `app.json` with the same `id` atomically swaps the binary and manifest while leaving `/.crossink/apps/<id>/data/` untouched.
- **Crash-safe atomic writes:** Every `kv_write` stages to `<key>.tmp`, flushes, and replaces `<key>` atomically with `.bak` recovery — power loss mid-write never truncates an existing key.

### Storage Best Practices for WASM Authors

1. **Always use `kv_read` / `kv_write`** for anything that must persist across sessions or updates — WASM linear memory is reset on every launch.
2. **Version your saved payloads:** Prefix binary structs with a magic + version byte (or store compact versioned JSON) and validate length/bounds on load so future updates to your app migrate old user data gracefully.
3. **Treat missing keys (`kv_read < 0`) as a fresh install:** Initialize clean defaults in `on_init()`.
4. **Debounce writes:** Only call `kv_write` when user state actually changes or inside `on_exit()` — never write on every `on_tick()` or `on_render()`.
5. **Keep keys clean & compact:** Key names are sanitized to `[a-z0-9_.-]` (max 32 chars) and values are capped at **4 KB** per key.

---

## 6. Building a C App to `.wasm`

See [`examples/wasm-hello-counter/`](../examples/wasm-hello-counter/) for a complete starter app (`hello.c`, `app.json`, and prebuilt `app.wasm`).

With LLVM `clang` (with `wasm32` target & `lld`):

```bash
clang --target=wasm32 -Os -nostdlib \
  -Wl,--no-entry \
  -Wl,--allow-undefined \
  -Wl,--initial-memory=65536 \
  -Wl,--max-memory=65536 \
  -Wl,--export=on_init \
  -Wl,--export=on_input \
  -Wl,--export=on_render \
  -o app.wasm hello.c
```

---

## 7. Installing onto Your CrossDeck Device

1. Open the **CrossDeck Companion App** (on your phone or laptop) while connected to your device's Hotspot (`CrossDeck-XXXX`, named in Settings > Connectivity > Hotspot Name) or home Wi-Fi.
2. Open the **Apps** tab.
3. Tap **Pick `.wasm` Binary** (and optionally **Load `app.json`**), then tap **Install WASM App**.
4. On your device, open **Apps** from the Home screen (a tile on the Deck theme, a menu entry on the others) to launch it immediately!

You can also install via HTTP API (`POST /api/apps/install`) or by copying `app.json` + `app.wasm` directly onto the SD card under `/.crossink/apps/<id>/`.
