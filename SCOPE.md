# Project Vision & Scope: CrossDeck

CrossDeck is an open-source **Pocket E-Ink OS** distributed downstream of [CrossInk](https://github.com/uxjulia/CrossInk) and [CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader).

Where CrossPoint and CrossInk focus strictly on being pure, minimalist e-readers, **CrossDeck** intentionally embraces the **"calm pocket computer / everyday-carry e-ink hub"** mission — without sacrificing reading quality or battery life on constrained ESP32-C3 hardware.

---

## 1. Core Mission

Turn affordable, pocket-sized e-paper hardware (starting with the ESP32-C3 Xteink X3/X4) into a **fast, distraction-free, offline-first personal deck**:

1. **Reading stays first-class:** Never degrade typography, book loading reliability, or reading comfort.
2. **Respect 400 KB SRAM:** Every built-in feature and app runtime must coexist safely on PSRAM-less ESP32-C3 devices without heap instability.
3. **Zero-cloud & offline-first:** Books, Anki decks, 14-day weather caches, daily tools, WASM apps, and P2P multiplayer must work cleanly with Wi-Fi off — using quick on-demand sync or zero-Wi-Fi QR handoff only when needed.
4. **Stay good upstream citizens:** Keep low-level display, power, memory, and core reader fixes modular so they can be shared upstream with CrossInk, CrossPoint, and FreeInk SDK.

---

## 2. Scope

### In-Scope

- **Flagship E-Ink Reading:** Full CrossInk/CrossPoint EPUB, XTC/XTCH, TXT, custom font, dictionary, and reading stats support.
- **Personal Hub & Daily Dashboard:** Quick-glance weather (with AQI/UV/Pollen), quotes/vocabulary snippets, reading stats, and standby sleep dashboards.
- **Spaced-Repetition Study:** Native offline Anki flashcard review (`.apkg` via Companion, `/flashcards` auto-sync, CJK/Hanzi legibility).
- **Sandboxed WebAssembly App Platform:** Extensible SD-card `.wasm` apps via `wasm3` with strict memory/stack isolation and a stable Host ABI.
- **Calm Utilities & Turn-Based Games:** E-ink-friendly everyday tools (Calculator, To-Do, QR Wallet) and contemplative or local P2P games (Interactive Fiction, Minesweeper, Chess, Battleship, Mastermind, Tic-Tac-Toe, IMU toys).
- **Offline-First Companion PWA:** Browser-based phone/desktop companion for heavy lifting (PDF/CBZ/EPUB conversion, SQLite `.apkg` extraction, weather caching, app installation) so the microcontroller stays lean.
- **Deep Power & Refresh Engineering:** Tickless light sleep, idle panel POF, partial-window Fast UI Refresh, and aggressive DRAM discipline.

### Out-of-Scope

- **Always-On Background Networking:** No persistent background Wi-Fi daemons, push notifications, or social media feeds that drain battery and break the calm-tech ethos.
- **Full Web Browsers or Video Playback:** Unsuitable for monochrome e-ink panels and microcontroller RAM budgets.
- **Cloud Accounts / Telemetry / Lock-In:** CrossDeck must never require an account, subscription, or proprietary cloud service.
- **Unsandboxed Native SD Binaries:** Third-party SD-card apps belong in the sandboxed WASM runtime so a buggy app cannot crash or corrupt the OS.

---

## 3. Evaluating New Ideas

When proposing a new feature or built-in app, ask:

1. **Does it feel natural on monochrome e-ink with physical buttons?**
2. **Can it live cleanly as a sandboxed `.wasm` app instead of bloating core flash?** *(When in doubt, prefer a WASM app!)*
3. **Does it keep ESP32-C3 memory headroom and idle battery life intact?**
