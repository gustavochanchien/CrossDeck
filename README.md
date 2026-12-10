<div align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="./assets/branding/crossdeck-banner-dark.svg" />
    <source media="(prefers-color-scheme: light)" srcset="./assets/branding/crossdeck-banner-light.svg" />
    <img alt="CrossDeck — Open-Source Pocket E-Ink OS" src="./assets/branding/crossdeck-banner-light.svg" width="680" />
  </picture>

  <br /><br />

  <p>
    <a href="https://gustavochanchien.github.io/CrossDeck/"><img src="https://img.shields.io/badge/Web%20Flasher-Install%20via%20USB-4E7A64.svg?style=flat-square" alt="CrossDeck Web Flasher" /></a>
    <a href="./LICENSE"><img src="https://img.shields.io/badge/License-MIT-4E7A64.svg?style=flat-square" alt="License: MIT" /></a>
    <a href="https://github.com/gustavochanchien/CrossDeck/actions/workflows/ci.yml"><img src="https://github.com/gustavochanchien/CrossDeck/actions/workflows/ci.yml/badge.svg" alt="CI" /></a>
    <img src="https://img.shields.io/badge/Hardware-ESP32--C3%20%7C%20ESP32--S3-111317.svg?style=flat-square" alt="Hardware: ESP32-C3 & ESP32-S3" />
    <a href="./docs/WASM_APP_SDK.md"><img src="https://img.shields.io/badge/App%20Runtime-WebAssembly%20(wasm3)-4E7A64.svg?style=flat-square" alt="WebAssembly App Runtime" /></a>
    <img src="https://img.shields.io/badge/Lineage-CrossInk%20%E2%86%92%20CrossPoint-525866.svg?style=flat-square" alt="Built on CrossInk & CrossPoint" />
  </p>

  <p>
    <strong>An open-source pocket E-Ink OS for Xteink &amp; ESP32 e-readers.</strong><br />
    Flagship EPUB reading, native Anki flashcards, a 14-day daily weather dashboard, sandboxed WebAssembly apps,<br />
    zero-router ESP-NOW multiplayer, and an offline-first Companion PWA — engineered to run inside <strong>400 KB SRAM</strong>.
  </p>

  <p>
    <a href="https://gustavochanchien.github.io/CrossDeck/"><strong>⚡ Web Flasher</strong></a> &bull;
    <a href="#features">Features</a> &bull;
    <a href="#supported-devices">Devices</a> &bull;
    <a href="#quick-start">Quick Start</a> &bull;
    <a href="#wasm-app-platform">WASM SDK</a> &bull;
    <a href="#companion-pwa">Companion PWA</a> &bull;
    <a href="#upstream-lineage--credits">Credits</a>
  </p>
</div>

---

## Why CrossDeck?

[CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader) and [CrossInk](https://github.com/uxjulia/CrossInk) deliver best-in-class typography and reading ergonomics on pocket e-paper hardware, while intentionally staying strictly *reader-only*.

**CrossDeck** is a downstream distribution of CrossInk that keeps the entire calm reading engine intact and turns the device into a **distraction-free pocket e-ink hub** — with a sandboxed WebAssembly app runtime, native spaced-repetition flashcards, an offline daily dashboard, peer-to-peer multiplayer games, and deep ESP32-C3 power & refresh optimizations.

---

## Features

### 📖 Core Reading Engine *(CrossInk & CrossPoint Heritage)*
- **Crisp E-Ink Typography:** Built-in **Lexend Deca**, **Bitter**, and **Inter** UI fonts, plus SD-card font packs (and scalable 8–22 pt fonts on ESP32-S3 devices).
- **Formats & Layout:** EPUB 2/3, XTC/XTCH, TXT, BMP, bookmarks, footnotes, tables, `<hr>` breaks, Focus Reading, Guide Dots, StarDict offline dictionaries, and Force Paragraph Indents.
- **Reading Stats & Sync:** Session tracking, reading streaks, finished-book tracking, OPDS catalogs, and device-to-device progress/stats sync.

### 🧭 Personal Hub & Daily Dashboard
- **Hub Home Screen:** Clean 6-button navigation, compact app launcher, and **1-tap Hotspot** for instant wireless companion pairing.
- **14-Day Offline Weather:** Cached Open-Meteo forecasts including **AQI, UV Index, and Pollen**, with automatic IP geolocation + timezone fallback on home Wi-Fi or instant handoff from the Companion PWA.
- **Daily Dashboard Sleep Screen:** Wake-ready standby screen combining weather, reading stats, and daily quotes/vocabulary pulled from `/quotes` on your SD card (includes starter quotes, English vocabulary, and medical terms).

### 🧠 Native Anki Flashcards
- **Zero-Toolchain Study:** Drop `.apkg` SQLite decks (via Companion App) or plain `.tsv` / `.csv` / `.txt` / `.jsonl` files into `/flashcards` on your SD card — auto-synced on device.
- **Built-In Starter Deck:** Ships with a **Beginner Chinese** deck featuring large, legible Hanzi bitmap rendering.
- **SM-2 Spaced Repetition:** Full offline review scheduling with JSONL review export.

### 🧩 Sandboxed WebAssembly (`wasm3`) App Platform
- **No Reflashing Required:** Drop compiled `.wasm` apps + `app.json` into `/.crossink/apps/<id>/` on your SD card and launch them from the **App Drawer** or manage them in the **App Manager**.
- **Hardened for 400 KB SRAM:** 64 KB binary limit, 64 KB linear memory sandbox, 4 KB stack, per-app KV storage, hardware RNG, lazy IMU accelerometer access, and an un-overrideable **hold `Back` for 1.2 s** emergency exit.
- **Zero-Wi-Fi QR Export:** Any native or WASM app can export payloads to your phone by auto-chunking data into scannable `CIQR:1/N` QR pages.
- See the full **[WASM App SDK Reference](./docs/WASM_APP_SDK.md)** and starter project in **[examples/wasm-hello-counter](./examples/wasm-hello-counter)**.

### 🛠️ Built-In Utilities & Offline Games
- **Daily Tools:** Scientific **Calculator**, **To-Do List**, **QR Wallet** (with Companion `jsQR` cleaner for crisp scannable tickets/passes), and `/quotes` daily reader.
- **Solo Games & Toys:** **Minesweeper**, **Z-Machine Interactive Fiction** (`.z3`/`.z5` text adventures), **400p Fixed-Point IMU Fluid Lab** (tilt-driven particle physics on e-ink!), and **Magic 8-Ball**.
- **ESP-NOW P2P Multiplayer *(Zero Router / Zero Internet)*:** Direct device-to-device wireless play between two CrossDeck handhelds for **Chess**, **Battleship**, **Mastermind**, and **Tic-Tac-Toe**.

### ⚡ Hardware Efficiency & Speed Packs *(Inspired by Bo's InkBoy)*
- **Speed Pack (E-Ink Waveform & Bus Optimizations):** Inspired by **Bo (*Bo Made It*)**'s high-refresh e-ink research on [**InkBoy**](https://github.com/kuslota/InkBoy) ([video breakdown](https://www.youtube.com/watch?v=XiZmM6hwwAU)):
  - **Shortened 6-Frame Single-Phase Turbo UI LUT (`_ultra`):** Pure HOLD on unchanged pixels with direct single-phase BW/WB drive (**~80–95 ms** vs. ~260 ms standard fast refresh) when opt-in **Fast UI Refresh** is enabled in Display settings (also powering the tilt-driven IMU Fluid Lab).
  - **Automatic Idle Settle:** Runs a clean half-refresh settle pass ~1.2 s after turbo updates so rapid menu navigation stays razor-sharp without constant full-screen flashes.
  - **16 MHz Display SPI & Partial-Window (`PTL`) Updates:** Cuts frame transfer latency across menus and interactive apps.
- **Efficiency Pack (ESP32-C3 / X3):** Idle e-ink panel power-off (`POF`) to park the high-voltage booster while the screen is static, adaptive ADC button-poll backoff, ESP-IDF tickless auto light sleep (`CONFIG_PM_ENABLE`), busy-wait CPU frequency scaling, and streaming `/api/settings` to eliminate C3 OOM crashes.
- *(Standalone low-level efficiency, speed, and OOM fixes are also maintained on separate clean PR branches so they can be shared upstream with CrossInk/CrossPoint.)*

---

## Supported Devices

| Device | MCU & RAM | PlatformIO Env | Status |
| :--- | :--- | :--- | :--- |
| **Xteink X3** | ESP32-C3 · 400 KB SRAM · 528×792 + IMU | `x3` *(recommended)* / `default` | Primary Flagship (WASM + Hub + P2P) |
| **Xteink X4** | ESP32-C3 · 400 KB SRAM · 480×800 | `default` | Supported |
| **Xteink X4 Classic** | ESP32-S3R8 · 8 MB PSRAM · 800×480 | `x4-classic` | Supported (inherited from CrossInk) |
| **Xteink X4 Pro** | ESP32-S3R8 · 8 MB PSRAM · Touch + Frontlight | `x4-pro` | Supported (inherited from CrossInk) |
| **Seeed Studio Sticky** | ESP32-S3R8 · 8 MB PSRAM · Touch | `sticky` | Supported (inherited from CrossInk) |
| **EEGO Reader A4** | ESP32-S3 · Touch + Frontlight | `eego_a4` | Supported (inherited from CrossInk) |
| **BOOX Picco** | ESP32-S3 · Touch + Slide Switch | `picco` | Supported (inherited from CrossInk) |

---

## Quick Start

### Option A — 1-Click Browser Web Flasher *(Recommended)*

Flash CrossDeck directly over USB-C in **Google Chrome** or **Microsoft Edge** (supports safe dual-slot OTA flashing, chip/board-tag verification, 1-click slot switching back to stock, and full flash backup):

👉 **[Open the CrossDeck Web Flasher](https://gustavochanchien.github.io/CrossDeck/)**

*(The flasher source lives in [`flasher/`](./flasher) and automatically mirrors published GitHub Release binaries via GitHub Pages.)*

### Option B — Build & Flash from Source (PlatformIO)

#### 1. Clone with Submodules

```bash
git clone --recursive https://github.com/gustavochanchien/CrossDeck.git
cd CrossDeck
```

If you already cloned without `--recursive`:

```bash
git submodule update --init --recursive
```

#### 2. Build & Flash Firmware

CrossDeck uses [PlatformIO](https://platformio.org/). Connect your reader via USB and flash the matching environment:

```bash
# Xteink X3 (flagship CrossDeck build with WASM App Runtime)
pio run -e x3 --target upload

# Unified Xteink X3 / X4 build
pio run -e default --target upload

# ESP32-S3 targets
pio run -e x4-pro --target upload
pio run -e x4-classic --target upload
```

#### 3. Run the Desktop Simulator (SDL2)

Develop and test UI, Hub apps, and WASM modules without hardware:

```bash
pio run -e simulator-X3 -t run_simulator
```

See [docs/simulator.md](./docs/simulator.md) and [docs/development/getting-started.md](./docs/development/getting-started.md) for prerequisites and debugging tools.

---

## Companion PWA

The **[companion-app/](./companion-app)** directory ships an **offline-first Progressive Web App** (with Service Worker precaching) that works both directly from your device's local Hotspot (`http://192.168.4.1/`) and hosted over HTTPS via **[firebase/](./firebase)**:

- **Convert & Send:** Convert PDFs, CBZ/ZIP manga, and photos to crisp dithered XTCH / BMP / optimized EPUB right on your phone before fast WebSocket upload.
- **Anki & Weather Sync:** Parse `.apkg` SQLite decks in-browser (`sql.js`), push flashcards, and hand off cached 14-day weather + local clock to your X3 over Hotspot.
- **WASM App Installer & Hub Tools:** Install `.wasm` apps, clean QR codes into the QR Wallet (`jsQR`), and manage To-Do items.

To stage or deploy the standalone HTTPS PWA on Firebase Hosting, see [firebase/README.md](./firebase/README.md).

---

## SD Card Directory Layout

```text
/
├── Books/                   # EPUB, XTC/XTCH, TXT books
├── flashcards/              # Auto-synced Anki decks (.tsv, .csv, .txt, .jsonl)
├── quotes/                  # Daily Dashboard quotes & vocab lists
├── sleep/                   # Custom sleep screen BMPs
├── .crosspoint/             # Shared reading caches & settings (CrossPoint compatible)
└── .crossink/
    ├── app/                 # On-device Companion PWA assets
    └── apps/<app-id>/       # Installed WASM apps (app.json + app.wasm + data/)
```

---

## WASM App Platform

Write apps in **C, Rust, Zig, TinyGo, or AssemblyScript** targeting `wasm32-unknown-unknown` and run them directly off the SD card:

1. Read the complete Host ABI specification in **[docs/WASM_APP_SDK.md](./docs/WASM_APP_SDK.md)**.
2. Explore the starter app in **[examples/wasm-hello-counter/](./examples/wasm-hello-counter)**.
3. Upload the folder via the Companion App's **Apps** tab or copy it to `/.crossink/apps/<your-app>/`.

---

## Repository Structure

| Path | Description |
| :--- | :--- |
| [`src/`](./src) | Firmware entry point, Activities, Hub, Anki, Weather, Games, P2P, and `wasm3` App Platform |
| [`lib/`](./lib) | Core libraries (`Epub`, `GfxRenderer`, `EpdFont`, `I18n`, `Xtc`, `Txt`, `Serialization`) |
| [`freeink-sdk/`](./freeink-sdk) | Hardware abstraction & e-ink panel driver submodule (includes X3 Speed & Efficiency patches) |
| [`flasher/`](./flasher) | Browser WebSerial Flasher webpage (deployed to GitHub Pages with safe dual-slot OTA & full flash backup) |
| [`companion-app/`](./companion-app) | Offline-first Companion PWA (PDF/CBZ/EPUB/Anki/Weather/Apps/QR) |
| [`firebase/`](./firebase) | Firebase Hosting staging & deploy scripts for HTTPS PWA distribution |
| [`web/`](./web) | Built-in flash-served fallback web portal sources (`scripts/build_web.py`) |
| [`docs/`](./docs) | User guides, hardware references, and the [WASM App SDK](./docs/WASM_APP_SDK.md) |
| [`examples/`](./examples) | Starter WebAssembly app examples |
| [`test/`](./test) | Native CMake/CTest suites, Companion Node tests, and Simulator E2E tests |

---

## Upstream Lineage & Credits

CrossDeck stands on the shoulders of an extraordinary open-source e-ink community:

- **[CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader)** by Dave Allie and the CrossPoint Reader organization — the foundational ESP32 e-reader firmware.
- **[CrossInk](https://github.com/uxjulia/CrossInk)** by uxjulia — the typography, reading stats, and UX-refined fork that CrossDeck builds directly on top of.
- **[FreeInk SDK](https://github.com/Free-Ink/freeink-sdk)** — shared hardware, display, and UI abstractions.
- **[InkBoy](https://github.com/kuslota/InkBoy)** by **Bo (*Bo Made It*)** ([30 FPS E-Paper YouTube breakdown](https://www.youtube.com/watch?v=XiZmM6hwwAU)) — inspiration for CrossDeck's shortened single-phase differential Turbo UI waveform (`_ultra`), idle panel power-off (`POF`), and fast e-ink refresh techniques.
- **[wasm3](https://github.com/wasm3/wasm3)** — the ultra-compact WebAssembly interpreter powering CrossDeck's sandboxed SD-card apps on ESP32-C3.

See [SCOPE.md](./SCOPE.md) for CrossDeck's mission and [CONTRIBUTING.md](./CONTRIBUTING.md) if you'd like to contribute apps, fixes, or hardware support.

## License

Released under the **[MIT License](./LICENSE)**.
