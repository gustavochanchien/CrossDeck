<div align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="./assets/branding/crossdeck-banner-dark.svg" />
    <source media="(prefers-color-scheme: light)" srcset="./assets/branding/crossdeck-banner-light.svg" />
    <img alt="CrossDeck OS for E-Inks" src="./assets/branding/crossdeck-banner-light.svg" width="680" />
  </picture>

  <h1>CrossDeck v1.2 for E-Inks</h1>

  <p>
    <a href="https://gustavochanchien.github.io/CrossDeck/"><img src="https://img.shields.io/badge/Web%20Flasher-Install%20via%20USB-4E7A64.svg?style=flat-square" alt="CrossDeck Web Flasher" /></a>
    <a href="https://gustavochanchien.github.io/crossdeck-apps/"><img src="https://img.shields.io/badge/CrossDeck%20Apps-Catalog%20%26%20Downloads-4E7A64.svg?style=flat-square" alt="CrossDeck Apps Catalog" /></a>
    <a href="./LICENSE"><img src="https://img.shields.io/badge/License-MIT-4E7A64.svg?style=flat-square" alt="License: MIT" /></a>
    <a href="https://github.com/gustavochanchien/CrossDeck/actions/workflows/ci.yml"><img src="https://github.com/gustavochanchien/CrossDeck/actions/workflows/ci.yml/badge.svg" alt="CI" /></a>
    <img src="https://img.shields.io/badge/Hardware-ESP32--C3%20%7C%20ESP32--S3-111317.svg?style=flat-square" alt="Hardware: ESP32-C3 & ESP32-S3" />
    <img src="https://img.shields.io/badge/Runtime-Lua%205.4%20XTApps%20%2B%20Plugins-525866.svg?style=flat-square" alt="Lua 5.4 XTApps and CrossPoint Plugins" />
    <img src="https://img.shields.io/badge/Lineage-CrossPoint%20%2B%20FreeInk%20SDK-525866.svg?style=flat-square" alt="Built on CrossPoint Reader & FreeInk SDK" />
  </p>

  <p>
    <strong>An optimized CrossPoint distro with extra features for pocket e-ink readers.</strong><br />
    Lean, fast, distraction-free reading firmware at the core — with native Lua 5.4 <strong>XTApps</strong>, live <strong>XTApp Lockscreens</strong>,<br />
    a 1-click <strong>Unified App &amp; Plugin Store</strong>, and deep ESP32-C3 speed &amp; battery optimizations engineered inside <strong>400 KB SRAM</strong>.
  </p>

  <p>
    <a href="https://gustavochanchien.github.io/CrossDeck/"><strong>⚡ Web Flasher</strong></a> &bull;
    <a href="https://gustavochanchien.github.io/crossdeck-apps/"><strong>📦 App Catalog</strong></a> &bull;
    <a href="#features--optimizations">Features</a> &bull;
    <a href="#hardware--software-tests">Tests</a> &bull;
    <a href="#crossdeck-apps-ecosystem">XTApps</a> &bull;
    <a href="#supported-devices">Devices</a> &bull;
    <a href="#quick-start">Quick Start</a> &bull;
    <a href="#upstream-lineage--credits">Credits</a>
  </p>

  <br />

  <table>
    <tr>
      <td align="center">
        <img src="./docs/images/crossdeck-dashboard.gif" alt="CrossDeck Home Screen transitioning to the Lockscreen on an Xteink X3" width="280" />
        <br />
        <sub><em>Personal Hub &amp; Live Lockscreen</em></sub>
      </td>
      <td align="center">
        <img src="./docs/images/crossdeck-manga-demo.gif" alt="Fast manga reading and panning outdoors on an Xteink X3 running CrossDeck" width="280" />
        <br />
        <sub><em>Fast Manga Reading &amp; Panning in Sunlight</em></sub>
      </td>
    </tr>
    <tr>
      <td align="center">
        <img src="./docs/images/crossdeck-apps.jpg" alt="CrossDeck Apps Hub running on an Xteink X3 e-reader" width="280" />
        <br />
        <sub><em>Unified Apps &amp; Plugin Store (Lua XTApps + Plugins)</em></sub>
      </td>
      <td align="center">
        <img src="./docs/images/crossdeck-manga.jpg" alt="Close-up of crisp manga rendering on an Xteink X3 running CrossDeck" width="280" />
        <br />
        <sub><em>Crisp E-Ink Manga Rendering (Xteink X3)</em></sub>
      </td>
    </tr>
  </table>
</div>

---

## What is CrossDeck?

Built directly on [**CrossPoint Reader**](https://github.com/crosspoint-reader/crosspoint-reader) and the [**FreeInk SDK**](https://github.com/Free-Ink/freeink-sdk), **CrossDeck** is an **optimized CrossPoint distro with extra features** designed for pocket e-ink readers like the Xteink X3 and X4.

It keeps the core firmware fast, lean, and focused on reading — pairing CrossPoint's typography and display engine with hardware speed/battery optimizations, built-in manga reading (`Neko-Lite`), detailed reading stats, hardware/battery diagnostics (`Display Bench`), and an expandable ecosystem of **Lua 5.4 XTApps**, **live custom lockscreens**, and **CrossPoint Plugins** stored on your microSD card.

---

## Features & Optimizations

### 📖 Core CrossPoint Reading Engine + X3 Enhancements
- **Formats & Crisp 1-Bit Typography:** EPUB 2/3 (including LCP DRM), XTC/XTCH, TXT, FB2, and BMP with packed built-in Noto Sans fonts, SD-card `.cpfont` packs, footnotes, tables, clippings, bookmarks, and StarDict offline dictionaries.
- **Smooth View (3×3 Optical Edge Smoothing):** Live in-reader **Text** menu picker applies 3×3 optical edge smoothing for cleaner anti-aliased reading on high-contrast e-ink panels.
- **Efficient Mode:** Streamlined high-contrast monochrome UI layout with cached hero cover blits and minimal redraw overhead for faster navigation and lower e-ink power draw.
- **Detailed 2-Page Reading Stats:** Tracks page words, live WPM, reading pace, streaks, daily goals, and a 7-day reading chart.
- **Sync & Peripherals:** OPDS catalogs, KOReader progress sync, Calibre Wireless, WebDAV, and Bluetooth LE page-turner support.
- **Neko-Lite Manga Reader:** Built-in MangaDex downloader and reader featuring live download throughput and dynamic voltage-based battery cost estimation (`PowerEstimator`).

### ✨ Extra Features: Lua XTApps, Live Lockscreens & Unified Store
- **Native Lua 5.4.7 XTApp Runtime (`XtAppHost`):** Clean-room sandboxed Lua runtime supporting both full physical button/keypress navigation (`Up`/`Down`/`Left`/`Right`/`OK`/`Back`) on X3/X4 and touch input on touchscreen devices, plus IMU shake/tilt, QR encoding, HTTP/Wi-Fi, reader stats, and sandboxed SD storage.
- **Live XTApp Lockscreens:** Run Lua lockscreens (such as **Lockscreen Studio**, **Word Clock**, **Literary Clock**, **Weather**, **Daily Quotes**, **Notes**, **Tasks**, **QR Wallet**, and **xkcd**) with configurable RTC timer wakes (hourly, 3h, 6h, or midnight) and clean/fast refresh cadence.
- **Unified App & Plugin Store:** Clean 2-tab **Installed | Store** Hub with 1-click Wi-Fi install of curated **CrossDeck XTApps**, keypress-native **`X3 PORT`** Licorice apps, and **CrossPoint Plugins** (with constant-RAM streaming catalog parsing safe on ESP32-C3).
- **Personal Hub Home Screen:** Continue Reading hero card paired with a 6-tile quick-access grid (**Library**, **Apps**, **File Transfer**, **Files**, **Reading Stats**, **Settings**) for fast, high-density navigation.

### ⚡ Performance & Power Optimizations
- **Fast, Low-Memory App Runtime:** Automatic `.luac` bytecode caching on SD, `-O2` hot paths, lazy `ctx.*` module loading, and automatic font/cache reclamation so Lua apps launch fast and run reliably inside 400 KB SRAM.
- **Speed Pack *(Inspired by Bo's [InkBoy](https://github.com/kuslota/InkBoy))*:** Shortened 6-frame single-phase Turbo UI LUT (`_ultra`, pure HOLD on unchanged pixels) with automatic idle settle pass, 16 MHz display SPI, and partial-window (`PTL`) updates for snappy menus and interactive apps.
- **Power & Stability Pack:** Idle e-ink panel power-off (`POF`) to park the high-voltage booster while static, ISR-driven async display waits, adaptive button-poll backoff, deadline-driven idle sleep, live voltage-based download battery cost estimation (`PowerEstimator`), and constant-RAM streaming JSON parsing.

---

## Hardware & Software Tests

### 🔬 On-Device Hardware Tests (`Display Bench`)
Built directly into CrossDeck under **Apps → Display Bench**, providing a 6-tab hardware verification and battery endurance suite:

| Tab | What It Tests |
| :--- | :--- |
| **Diag** | Automated hardware diagnostic: display waveform timings & pixel throughput, CPU/RAM free heap & fragmentation, SD card write/read-back integrity & stall latency, IMU 1g magnitude check, RTC clock check, and battery/power health. |
| **Refresh** | Live **Turbo / Fast / Half / Full** refresh sweep measuring per-frame milliseconds and effective Hz. |
| **Gray** | Native 4-level grayscale ramp and 16-step (0–16) 4×4 ordered Bayer halftone gradients. |
| **Pixels** | Dead-pixel, optical sharpness, and e-ink ghosting inspection test patterns. |
| **Inputs** | 6-key matrix tester (`Back`, `Select`, `Left`, `Right`, `Up`, `Down`), touch probe, live hardware **IMU spirit level**, and frontlight brightness step tester. |
| **Battery** | Automated **Full Power Study (Auto)** (5 sequential stages: **Idle**, **Page Turns**, **BLE Radio**, **Wi-Fi Idle + voltage sag**, and **Wi-Fi Download** with `KB/s` & `%/10 MB`) plus standalone single-stage tests — with USB plug-in & 20% floor guards, baseline-compared **Battery Health** tracking, and SD-persisted device calibration (`/.crossink/power_profile.json`) that feeds directly into `PowerEstimator`. |

### 🧪 Host Software Test Suite
CrossDeck ships an automated host test suite covering C++ core logic, the Lua XTApp VM, and firmware/web regressions:

- **Native CMake / CTest C++ Unit Tests (GoogleTest):**
  ```bash
  cmake -S test -B build-test
  cmake --build build-test -j
  ctest --test-dir build-test --output-on-failure
  ```
  Includes `XtAppRuntimeTest` (Lua 5.4 VM, sandboxing, lazy `ctx` tables, and lockscreens), `BenchmarkSuiteTest` (battery drain math, stop guards, IMU bullseye mapping, Bayer/grayscale, SD JSON checkpoints), `app_platform` / `UnifiedStore` catalog & streaming parser tests, plus EPUB/FB2/XTC/TXT/font/layout/BLE/reader-stats suites.
- **Python & Node Host Regression Scripts (`test/scripts/`):**
  Covers security hardening (`test_security_hardening.py`), SD-only persistence policy (`test_sd_persistence_policy.py`), Web Portal XSS protection (`test_portal_xss.mjs`), Efficient Mode (`test_efficient_mode.py`), SD card self-heal (`test_sd_self_heal.py`), Web Flasher (`test_web_flasher.mjs`), OTA firmware size checks (`test_firmware_size_check.py`), Neko-Lite (`test_neko_lite.py`), USB serial transfer, and i18n validation.

---

## CrossDeck Apps Ecosystem

All games, utilities, and custom lockscreens live in our MIT-licensed companion repository:

- **GitHub Repository:** **[`github.com/gustavochanchien/crossdeck-apps`](https://github.com/gustavochanchien/crossdeck-apps)**
- **App Catalog & 1-Click ZIP Downloads:** **[`gustavochanchien.github.io/crossdeck-apps`](https://gustavochanchien.github.io/crossdeck-apps/)**

### Installing & Building Apps
1. **On-Device Store (Recommended):** Open **Apps → Store → CrossDeck Apps** on your reader for 1-click Wi-Fi install directly to `/xtapps/<app_id>/`.
2. **Offline SD Sideload / Web Studio:** Download any individual app ZIP from the [App Catalog](https://gustavochanchien.github.io/crossdeck-apps/) and extract it into `/xtapps/<app_id>/` on your microSD card (or upload via [CrossDeck Web Studio](https://gustavochanchien.github.io/CrossDeck/) over USB-C).
3. **Build Your Own Lua XTApp:** Write a lightweight `manifest.json` + `index.lua` (and optional `lockscreen.lua`), test it locally with `XtAppRuntimeTest`, and open a PR to `crossdeck-apps`. See the **[XTApp Developer Guide](https://github.com/gustavochanchien/crossdeck-apps/blob/main/DEVELOPING.md)** for starter templates and the complete `ctx` API reference.

---

## Supported Devices

| Device | MCU & RAM | PlatformIO Env | Status |
| :--- | :--- | :--- | :--- |
| **Xteink X3** | ESP32-C3 · 400 KB SRAM · 528×792 + IMU | `default` *(unified X3/X4)* | Primary Flagship (Lua XTApps + Hub + Optimizations) |
| **Xteink X4** | ESP32-C3 · 400 KB SRAM · 480×800 | `default` *(unified X3/X4)* | Supported |
| **Xteink X4 Classic** | ESP32-S3R8 · 8 MB PSRAM · 800×480 | `x4c` | Supported (inherited from CrossPoint) |
| **Xteink X4 Pro** | ESP32-S3R8 · 8 MB PSRAM · Touch + Frontlight | `x4pro` | Supported (inherited from CrossPoint) |
| **Seeed Studio Sticky** | ESP32-S3R8 · 8 MB PSRAM · Touch | `sticky` | Supported (inherited from CrossPoint) |
| **EEGO Reader A4** | ESP32-S3 · Touch + Frontlight | `eego_a4` | Supported (inherited from CrossPoint) |
| **BOOX Picco** | ESP32-S3 · Touch + Slide Switch | `picco` | Supported (inherited from CrossPoint) |

---

## Quick Start

### Option A — 1-Click Browser Web Studio: Flasher + Apps & SD Data Manager *(Recommended)*

Flash CrossDeck directly over USB-C **and** manage your SD card's Lua XTApps (`/xtapps/`), button layouts, books, Companion PWA, and portable backups right in **Google Chrome** or **Microsoft Edge** — either by opening your microSD card directly or connecting your Xteink X3/X4 over **USB-C** via **File Transfer → USB Transfer** (no microSD ejection required; see [docs/usb-serial-transfer.md](./docs/usb-serial-transfer.md)):

👉 **[Open CrossDeck Web Studio (Flasher & SD Manager)](https://gustavochanchien.github.io/CrossDeck/)**

*(The source lives in [`flasher/`](./flasher) and automatically mirrors published GitHub Release binaries and Companion PWA assets via GitHub Pages.)*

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
# Unified Xteink X3 / X4 flagship build (auto-detects X3 vs X4 at boot)
pio run -e default --target upload

# ESP32-S3 targets
pio run -e x4pro --target upload
pio run -e x4c --target upload
```

#### 3. Run Host Verification Tests (CMake / CTest)

Run the native C++ unit & Lua XTApp runtime test suite on your desktop without hardware:

```bash
cmake -S test -B build/test -G Ninja
cmake --build build/test -j
ctest --test-dir build/test --output-on-failure -LE fuzz -j
```

---

## Companion PWA

The **[companion-app/](./companion-app)** directory ships an **offline-first Progressive Web App** (with Service Worker precaching) that works both directly from your device's local Hotspot (`http://192.168.4.1/`) and hosted over HTTPS via **[firebase/](./firebase)**:

- **Convert & Send:** Convert PDFs, CBZ/ZIP manga, and photos to crisp dithered XTCH / BMP / optimized EPUB right on your phone before fast WebSocket upload.
- **Wireless File & Clock Handoff:** Transfer books, push wallpapers/photos, and sync local time over Hotspot without internet access.

To stage or deploy the standalone HTTPS PWA on Firebase Hosting, see [firebase/README.md](./firebase/README.md).

---

## SD Card Directory Layout

All CrossDeck settings, reading progress, credentials, Lua XTApps, and CrossPoint Plugins live on the SD card so everything survives firmware updates and reflashes:

```text
/
├── Books/                            # EPUB, XTC/XTCH, TXT, FB2 books
├── sleep/                            # Custom sleep screen BMP/PNG/JPG images
├── xtapps/                           # Installed Lua 5.4 XTApps (also scans /.xtapps/)
│   └── <app-id>/
│       ├── manifest.json             # App metadata, permissions & optional lockscreen
│       ├── favicon.ico               # 32x32 icon for Installed & Store views
│       ├── index.lua                 # Main Lua entry (auto-cached as .luac on SD)
│       ├── lockscreen.lua            # Optional live lockscreen entry
│       ├── lib/                      # Optional lazy-loaded Lua modules
│       ├── data/                     # Optional read-only bundled assets (ctx.package)
│       └── files/                    # Per-app sandboxed persistent storage (ctx.storage)
├── plugins/                          # User-friendly CrossPoint Plugin root (or /.crosspoint/plugins/)
├── .crosspoint/                      # Core OS settings, state, Wi-Fi, recents, bookmarks, caches
│   ├── plugins/                      # Default Store-installed CrossPoint Plugins
│   ├── pluginhub_catalog_cache.json  # Cached Plugin Hub catalog
│   └── xtapp_lockscreen.json         # Active XTApp lockscreen selection & wake interval
└── .crossink/
    ├── apps.json                     # App Hub pinned/hidden preferences
    ├── power_profile.json            # Per-device Display Bench power & battery health profile
    ├── battery_bench.json            # Latest standalone Display Bench battery run checkpoint
    └── app/                          # On-device Companion PWA assets
```

---

## Repository Structure

| Path | Description |
| :--- | :--- |
| [`src/`](./src) | Firmware entry point, Activities, Hub, `XtAppHost` (Lua 5.4), `UnifiedStore`, `Neko-Lite`, and `Display Bench` |
| [`lib/`](./lib) | Core libraries (`Epub`, `GfxRenderer`, `EpdFont`, `I18n`, `Xtc`, `Txt`, `BlePageTurner`, `lua`) |
| [`freeink-sdk/`](./freeink-sdk) | Hardware abstraction & e-ink panel driver submodule (includes X3 Speed & Efficiency patches) |
| [`flasher/`](./flasher) | Browser Web Studio (WebSerial Flasher + USB-C / File System Access Apps & SD Data Manager) |
| [`companion-app/`](./companion-app) | Offline-first Companion PWA (PDF/CBZ/EPUB/Wallpaper wireless transfer) |
| [`firebase/`](./firebase) | Firebase Hosting staging & deploy scripts for HTTPS PWA distribution |
| [`src/network/html/`](./src/network/html) | Built-in flash-served web portal sources (`scripts/build_html.py`) |
| [`docs/`](./docs) | User guides, controls, plugin docs, and hardware references |
| [`test/`](./test) | Native CMake/CTest suites (`XtAppRuntimeTest`, `BenchmarkSuiteTest`, etc.) and host regression scripts |

---

## Upstream Lineage & Credits

CrossDeck stands on the shoulders of an extraordinary open-source e-ink community:

- **[CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader)** by Dave Allie and the CrossPoint Reader organization — the foundational ESP32 e-reader firmware that CrossDeck builds directly on top of.
- **[FreeInk SDK](https://github.com/Free-Ink/freeink-sdk)** — shared hardware, display, and UI abstractions.
- **[InkBoy](https://github.com/kuslota/InkBoy)** by **Bo (*Bo Made It*)** ([30 FPS E-Paper YouTube breakdown](https://www.youtube.com/watch?v=XiZmM6hwwAU)) — inspiration for CrossDeck's shortened single-phase differential Turbo UI waveform (`_ultra`), idle panel power-off (`POF`), and fast e-ink refresh techniques.
- **[touch-licorice-apps](https://github.com/omer-faruq-xteink/touch-licorice-apps)** by **Omer Faruk Inel** — inspiration for the Lua XTApp format and the upstream MIT-licensed apps adapted into CrossDeck's keypress-native `X3 PORT` catalog.
- **[Lua 5.4](https://www.lua.org/)** — the lightweight scripting engine powering CrossDeck's sandboxed SD-card XTApps and live lockscreens.

See [SCOPE.md](./SCOPE.md) for CrossDeck's mission and [CONTRIBUTING.md](./CONTRIBUTING.md) if you'd like to contribute apps, fixes, or hardware support.

## License

Maintained by [Gustavo Chanchien](https://github.com/gustavochanchien). Released under the **[MIT License](./LICENSE)**.
