# Changelog

All notable changes to **CrossDeck** are documented below. Upstream [CrossInk](https://github.com/uxjulia/CrossInk) history is preserved beneath the initial distro launch for lineage clarity.

---

## [CrossDeck v0.1.0] — Initial Distro Release (based on CrossInk v2.0.0)

### Security — Verified TLS, OTA, Device Portal & WASM Sandbox
- **Enabled TLS certificate & hostname verification for all HTTPS requests:** Removed `http.setInsecure()` across `HttpDownloader`, `OtaUpdater`, `WeatherSync`, `MangaDexClient`, `PluginHttp`, `CrossPointWebServer`, `SyncRequest`, `KOReaderSyncClient`, `FreeBooksClient`, and (via build middleware `scripts/patch_opds_tls.py` without touching the `freeink-sdk` submodule) `OpdsImplicitAuth`. All HTTPS connections now verify peer certificates and hostnames via wolfSSL (`WOLFSSL_ALT_CERT_CHAINS` enabled for cross-signed chains) against a curated 28-root Mozilla NSS CA bundle (`lib/TlsTrust/`, covering Let's Encrypt, DigiCert, Sectigo/USERTrust/COMODO, Google Trust Services, Amazon/Starfield, GlobalSign, Microsoft, SSL.com, and GoDaddy), syncing the clock via `TrustedTime` SNTP once per boot when not yet synced.
- **Hardened OTA updates and sync credentials:** OTA manifest and asset URLs must use `https://` on allow-listed GitHub release hosts, a valid SHA-256 digest from the release manifest is mandatory before flashing, scheme-less sync server URLs default to `https://`, and HTTP Basic authentication is suppressed on plain `http://` connections.
- **Blocked cross-site file uploads and WebSocket writes:** Host, Origin, Referer, and Fetch Metadata (`Sec-Fetch-Site`, `Sec-Fetch-Mode`) checks now run *before* multipart or WebDAV `PUT` bodies are streamed, and port-81 WebSocket uploads validate handshake `Host`, `Origin`, and Fetch Metadata headers while keeping Calibre working.
- **Fixed script injection (XSS) in the device portal and Web Flasher:** Rewrote the EPUB optimizer log, batch header, and image picker grid (`FilesPage.html`, `epub-optimizer.js`) to build DOM nodes with `textContent` instead of `innerHTML`, and escaped release asset names and validation errors in `flasher/flasher.js`.
- **Protected all credential stores & unified file-API guards:** Added `opds_tokens.json`, `lcp_passphrases.json`, `lcp_device.json`, and `freebooks/config.json` to `protectedpaths::SENSITIVE_FILES`, upgraded `ObfuscationUtils` to a `DeviceSecret`-derived SHA-256 keystream with per-entry nonces (`v2:` format with automatic migration), unified `isProtectedUserPath()` across all HTTP/WebSocket/WebDAV endpoints, fixed 403/404/413 status codes, redacted Wi-Fi passwords from `/api/qr`, and lengthened the per-session hotspot WPA2 passphrase from 8 to 12 characters.
- **Bounded WASM app sandbox:** Added `m3_SetYieldCallback()` + `op_Loop` yields so infinite loops trap cleanly on wall-clock budgets and live hold-Back; capped call depth and block nesting at 32 with a 2 KB eval stack; serialized `WasmAppActivity` under `RenderLock`; added per-app KV quotas (32 keys / 32 KB / 16 writes/sec) and `AppRegistry::generation()` tracking.

### Fixed — HTTPS to Gutendex and MangaDex
- **FreeBooks and Neko-Lite connect again:** With certificate checks turned on, every connection to `gutendex.com` and `api.mangadex.org` failed, because their certificates are signed with SHA-384, which the firmware could not check. SHA-384 (and SHA-512) are now built in (`scripts/patch_wolfssl.py`).
- **MangaDex no longer drops the connection after the handshake:** MangaDex's servers close any connection that hasn't finished its TLS handshake within about 5 seconds, and checking its P-384 (ECDSA) certificate chain took the Xteink X3 about 9 seconds. P-384 signatures are now checked with wolfSSL's faster fixed-size math (`WOLFSSL_SP_384`), as P-256 already was, which brings the X3's MangaDex handshake down to about 4 seconds.

### Added — FreeBooks
- **FreeBooks native app:** `Apps > FreeBooks` lets you search, browse **Popular & Charts** and tabbed **Categories**, star titles, and download public-domain EPUBs across **Project Gutenberg (Gutendex)**, **Internet Archive**, **Wikisource**, and optional **Standard Ebooks OPDS**, with resumable `.part` downloads, 16 MB free-space reserve, full ZIP/EPUB validation before atomic swap, and verified TLS.

### Fixed — Reliability, Storage, Reader & Companion Pipeline
- **Crisp 1-bit text when Text Anti-Aliasing is Off:** Updated 2-bit glyph B/W rendering (`lib/GfxRenderer/GlyphBitmap.h`, `GfxRenderer::CrispBwTextScope`) to drop faint 25% anti-alias fringe pixels (`>=50%` coverage threshold `0x0C` instead of `0x0E`) whenever `Text Anti-Aliasing` is turned off in `EpubReaderActivity`, `EpubReaderFootnoteSelectActivity`, and `TextSettingsPreview`, eliminating bloated 1-bit stems while keeping `Text Anti-Aliasing = On` unchanged.
- **Debounced, crash-safe reading progress & reader locking fixes (`#81`, `#80`):** Debounced EPUB and XTC progress writes to every 10 pages, 30 s, chapter change, exit, and sleep; replaced remove+rename with atomic `Storage.replaceFile()` and `.tmp`/`.bak` recovery on load. Serialized clip selection, footnotes, QR text, bookmarks, skips, toolbar overlays, and link taps under `RenderLock`; cleared stale `pendingPageJump` on end-of-book return and chapter jumps; clamped end-of-book progress/sync positions; preserved `currentPage` on page-load retry; aligned **Go to %** with the reader header; added an on-screen error dialog when a book fails to open; and let Back exit cleanly from the end-of-book screen of empty-spine books.
- **Web Studio SD Manager, device portal & network sync bounds (`#78`, `#77`, `#73`):** Blocked Web Studio SD Manager from silently overwriting corrupt JSON stores (with `.bak` recovery), raised its QR Wallet cap to match firmware (40 items, no silent truncation), deleted WASM apps by exact `dirPath` with result checks, wrapped all handlers for ejected-card/permission errors, moved `opds.json` to credential backups, and validated full restore plans before the first write. Fixed double-decoded `?path=` in `FilesPage.html`, device-index tracking and Wi-Fi load error cards in `SettingsPage.html`, HTTP 400 reporting for rejected settings and oversize OPDS/Wi-Fi fields, WebSocket `START > 512 B` HTTP fallback, and post-partial-delete reload. Bounded `BookmarkSync` pagination by page count and 15 s time budget, capped KOSync progress (4 KB) and LCP license (32 KB) streaming buffers, applied upper-bound and 1-year lead validation to `TrustedTime` and `/api/time` with explicit `resetFloor()`, and replaced bare `new` / 4 KB stack copy buffers in network code.
- **Clearer FreeBooks & Neko-Lite download failures:** A redirect loop now stops after 5 hops with "Too many redirects" instead of retrying every attempt (up to 72 HTTPS requests) and then reporting a network error; a server whose complete EPUB is missing its ZIP directory now gets "EPUB download incomplete (truncated ZIP)" and the bad `.part` is removed, instead of "HTTP 416" with the `.part` kept; and a connection that drops mid-reply is reported as a TLS/network failure instead of "failed (HTTP 200)". Added host download tests that run the real downloaders against a fake HTTPS server (`test/scripts/test_free_books_download.py`, `test/scripts/test_neko_lite_download.py`).
- **Saved data backup recovery & integrity:** Patched `SDCardManager::recoverWrittenFile` at build time (`scripts/patch_sdcard_recovery.py`, without modifying `freeink-sdk`) so a newer live file beats a stale `.bak`; added automatic `.bak` recovery and `loadFailed_` write-guards across `HalStorage`, `PersistableStore`, QR Wallet, To-Do, Neko, Daily Snippet, and Anki stores; preserved unreadable `settings.json` as `.corrupt` without looping setup; preserved cross-device Wi-Fi credentials; cleaned `epub_<hash>_*` siblings; guarded KV `.bak`/`.tmp` keys; and trimmed `reading_sessions.jsonl` cleanly at 128 KB.
- **Backwards compatibility & non-destructive migration (`#106`):** Preserved unrecognized upstream/fork JSON keys across save round-trips in `PersistableStore` (`settings.json`, `state.json`, `recent.json`, `favorites.json`) while cleanly removing explicitly cleared optional keys and clamping out-of-range foreign enum/font-size values without triggering `.corrupt` resets; added a one-time atomic pre-migration metadata snapshot (`/.crossink/pre_migration_backup/`) before first CrossDeck migration; skipped first-boot Setup Wizard on pre-existing CrossPoint SD cards; documented the full Licorice / CrossPoint / CrossInk compatibility matrix (`docs/backwards-compatibility.md`); and added fixture-based CI compatibility tests (`test/scripts/test_backwards_compat.py`).
- **SD Card self-healing, health diagnostics & safe cache clearing (`#60`):** Added boot-time SD self-healing (`src/util/SdSelfHeal.{h,cpp}`) to repair stray `/.crosspoint` or `/.crossink` regular files into valid directories, detect read-only/failing SD cards via an early write/verify probe with a clear warning banner, and sweep orphaned `.tmp`/recover orphaned `.bak` files; upgraded Display Bench SD diagnostics to run a 256 KB integrity, throughput, and worst-stall latency check with Healthy/Slow/Error verdicts; and hardened `ClearCacheActivity` to preserve per-book `progress.bin` alongside settings, bookmarks, clippings, reading sessions, and plugins.
- **Resumable Wi-Fi / WebSocket uploads, IP-first transfer UX & idle timeout (`#62`):** Added byte-offset resumable WebSocket uploads (`RESUME:<name>:<size>:<path>:<crc32_prefix>` -> `READY:<offset>`) with 4 KB prefix CRC32 verification, contiguous FAT32 pre-allocation (`HalFile::preAllocate`), `.part` preservation across transient disconnects, atomic `Storage.replaceFile()` commit on completion, and automatic exponential-backoff reconnect (up to 3 attempts) in `companion-app/uploader.js`; promoted the numeric IP (`http://192.168.4.1/`) to the primary URL and QR code in Hotspot mode; added a `"2.4 GHz Wi-Fi only"` hint on Wi-Fi scan and empty-list screens; and auto-exited idle File Transfer sessions after 5 minutes of inactivity while keeping active transfers awake.
- **Touch word-selection guard & bezel palm rejection (`#64`):** Added touch-only `Touch Word Selection` (`Off` / `Long Press` / `Standard`) and `Bezel Palm Margin` (`Off` / `12 px` / `24 px`) settings under **Settings → Controls** (persisted in `settings.json`, hidden on non-touch X3/X4 boards) with a 600 ms / `< 12 px` stationary-hold guard (`src/activities/reader/TouchWordGuard.h`) in `EpubReaderActivity` so resting a thumb on the bezel or brushing the screen no longer triggers accidental dictionary/clipping popups.
- **File Browser sorting (`#100`):** Added persisted sorting by `Name`, `Modified Date`, `Size`, and `File Type` (ascending/descending toggle via the File Browser actions menu with header sort badge) while keeping folders grouped above files and capturing FAT `mtime` and `fileSize` during the single directory scan pass with zero extra SD opens (`src/util/FileBrowserSort.h`).
- **Separate horizontal & vertical reader margins (`#99`):** Split `Screen Margin` into independent `Horizontal Margin` (Left/Right) and `Vertical Margin` (Top/Bottom) controls in Text Settings, live `TextSettingsPreview`, Web Settings, and all `EpubReaderActivity` layout, clipping, dictionary-lookup, and footnote hit-test coordinates, with automatic migration from legacy `screenMargin` in `settings.json`.
- **Collapsible nested EPUB Table of Contents (`#101`):** Upgraded `EpubReaderChapterSelectionActivity` with a compact bitset-backed tree model (`src/activities/reader/CollapsibleToc.h`, capped at 2,048 entries with flat fallback) that shows `>`/`v` disclosure indicators on nested parent headings, auto-expands the ancestor branch of the current chapter on open, collapses/expands via Left/Right buttons or touch long-press, toggles container-only (`spineIndex == -1`) parents on Confirm/tap, and leaves flat single-level TOCs visually unchanged with zero overhead.
- **Inline EPUB footnote preview (`#97`):** Added a bounded streaming plain-text footnote extractor (`lib/Epub/Epub/FootnotePreviewExtractor.{h,cpp}`) and upgraded `EpubReaderFootnoteSelectActivity` to show an inline preview card over the current page (automatically repositioning to the top if the highlighted reference sits near the bottom), supporting single- and multi-footnote stepping, touch tap-to-preview / tap-card-to-open, clean Back dismissal without chapter reload, and automatic jump fallback for unextractable or truncated notes.
- **Smarter dictionary lookup (`#98`):** Added internal apostrophe normalization (`U+2019` ↔ ASCII `'`) with exact-match priority, French/Italian elision-prefix fallback (`l'`, `d'`, `m'`, `t'`, `s'`, `n'`, `c'`, `j'`, `qu'`, `un'`), and single-session 2–3 word phrase probing (`src/util/DictionarySmartLookup.h`, `Dictionary::lookupWithContext`) with an interactive candidate switcher bar in `DictionaryDefinitionActivity` while preserving manual multi-word selections and 8 KB heap headroom guards.
- **WebDAV & File Browser delete/rename safety:** Added FAT32 canonicalization (`WebDavPathUtils.h`) so case-only and trailing-dot MOVE/COPY operations never delete destinations and fail-safe stage overwrites; sized File Browser name buffers to 768 B, rejected blank/invalid entries and protected firmware folders (`FileBrowserSafety.h`), added folder-delete item/hidden counts and failure popups, fixed root long-Back, and fixed X3 bottom path-bar row clearance.
- **Image viewer responsiveness, bounded folder lists & task watchdog:** Enabled a 30 s ESP-IDF task watchdog (`TaskWatchdog.h`) on `loopTask` and `ActivityManagerRender` (unsubscribed before deep sleep); moved `BmpViewerActivity` decoding into `render()` with coalesced try-locked stepping; capped sibling lists (256 / 16 KB) and File Browser listings (512 / 32 KB).
- **No more crash opening an illustrated book straight after a download:** Reading a just-downloaded FreeBooks EPUB with a large cover (e.g. Project Gutenberg's illustrated *Pride and Prejudice*) restarts into the reader, and that first page took about 5 s on the X3 while the task watchdog was still at its 5 s boot default, so the device reset to the System Crash screen. The 30 s watchdog budget now applies from the start of boot.
- **Activity stack, Library & power-management robustness (`#83`, `#85`):** Quarantined held buttons and cleared pending render notifications on pop-to-Home transitions so Back on the crash screen no longer opens the last book; guarded Library row/search/popup state mutations under `RenderLock`, fixed degraded-mode initial focus, kept hidden-folder books in Recents, and cached Title-tab fold keys; kept idle polling responsive (<= 50 ms) while tilt sensing is awake, preserved armed midnight Dashboard wake timers across rejected-wake and USB-power boots using DST-aware local offsets, serialized `SleepActivity` drawing under `RenderLock` without polarity clobbering, evicted stale custom sleep BMP caches, bounded the serial command reader, made `HalStorage` opens fallible, and cleared stale `panicMessage` buffers.
- **Settings, Setup Wizard & timezone accuracy (`#84`):** Updated `Timezones.cpp` for Vancouver, Edmonton, Winnipeg, and Almaty (preserving append-only indices) with an automated tzdata verification script (`test_timezones_tzdata.py`); saved Setup Wizard edits on every exit path and preserved custom front-button mappings; reset font-download retry state on delete failure; guarded `KeyboardEntryActivity` text/cursor mutations under `RenderLock`; stopped pre-filling saved OPDS/KOReader passwords and added confirmation before deleting an OPDS server; guarded OTA zero-size division, widened `VALUE` setting stepping, and moved hotspot ID initialization off the render task.
- **Companion app conversions, Hub tools & ESP-NOW P2P games (`#74`, `#75`, `#82`):** Skipped and reported unreadable CBZ/image pages instead of aborting the archive, rewrote EPUB optimizer image links by resolved full archive path, stripped XML 1.0 control chars, truncated XTC UTF-8 metadata on codepoint boundaries, wired `cMapUrl`, and released temporary canvases; fixed `/quotes` upload parameters, added deletion tombstones to To-Do sync on both firmware and Companion app, validated and carried to-dos in PWA handoff links, aligned WASM/QR/To-Do limits with firmware, cleared/confirmed WASM app installs, reset Send view on failed loads, and improved dropzone/tab keyboard accessibility; added ESP-NOW handshake retries/timeouts, a multi-packet reliable TX queue, heartbeat peer-lost and exit Resign reporting, lobby pairing confirmation, and strict turn/phase/rematch validation across Battleship, Tic-Tac-Toe, Chess, and Mastermind.
- **KoSync-safe EPUB optimization (`#61`):** Added exact KOReader partial-MD5 calculation (`computeKosyncPartialMd5`) and an enabled-by-default **Preserve KOReader Sync ID** option to the Companion App EPUB optimizer that writes a sibling `<book>.meta.json` sidecar with `kosync_doc_id`; updated `syncEngine::documentId()` (`src/sync/SyncEngine.cpp`, `src/util/KosyncSidecar.h`) to honor valid 32-hex `kosync_doc_id` overrides for binary matching and `removeBookFile()` to clean up `.meta.json` alongside deleted books, with cross-language Node + C++ parity tests (`test/scripts/test_kosync_sidecar.py`).
- **X3 UI layout & Z-Machine branding fixes (`#108`):** Measured Anki deck due/new badge and study-header counter widths before truncating deck titles so long titles never overlap counts; increased FreeBooks outer margin to `34 px` and centered/fitted `LyraTheme` edge side-key pills inside viewable screen bounds; removed empty bottom button-hint pill stubs in `LyraTheme` and empty hint group borders in `RoundedRaffTheme`; and updated the bundled *Dont Panic* Z-Machine starter story intro string from `CrossInk Z-Machine v3` to `CrossDeck Z-Machine v3` with automatic non-destructive refresh of unmodified legacy copies on SD.
- **Hardened EPUB/FB2 parsers, image decoders, crop limits & fonts:** Bounded binary cache string reads and validated `book.bin` LUT offsets; ignored duplicate `<manifest>` elements; capped HTML/FB2 nesting depth at 64; fixed zero-dimension PNG divide-by-zero, capped Crop BMP output at 3072 px / 4 MP with Fit fallback, moved large PNG/FontDecompressor/SdCardFont buffers off stack, checked `.cpfont` 64-bit spans, and clipped `DirectPixelWriter` X coordinates.
- **QR codes, Interactive Fiction & ESP32-S3 builds:** Fixed `QrUtils::drawQrCode()` byte-mode version selection and `ricmoo/QRCode` stack/bounds safety (`scripts/patch_qrcode.py`); bounded `ZMachine` string decoding/memory and sliced long turns in `ZMachineActivity` with immediate Back cancel; fixed ESP32-S3 (`x4pro`, `sticky`) builds (`chess::Piece` macro collision) and added CI build + 64 KB flash headroom checks.
- **Web portal `/api/status`, Companion uploads, Service Worker & Anki pipeline:** Fixed dangling stack pointers corrupting `/api/status` JSON; lowered Companion WebSocket chunks to 4 KB with HTTP fallback, `.part` staging, timeouts, and cancel preservation; stamped content-hashed Service Worker cache versions at deploy time (`prepare_hosting.py`), switched `/app/*` to stale-while-revalidate without `ignoreSearch`, added a 2.5 s navigation timeout and root-only shell caching, and added CSP/`nosniff`/frame security headers in `firebase/firebase.json` (dropping `immutable` from unversioned vendor files); raised Anki card line cap to 4096 B, preserved over-long/unparsable lines verbatim on review, batched session review writes, staged multi-chunk uploads atomically in `.part`, compacted `/flashcards` progress to a flat hash vector, added unique deterministic C++/JS deck IDs for non-Latin & long names, detected modern `collection.anki21b` + stub exports, fixed quote-aware multi-line CSV / `#` fronts, and added a 512 KB pre-upload check.

- **Web Flasher integrity, board-tag stop, backup checks & offline esptool-js:** Full ESP32 app image validation now walks all segments and verifies both the trailing XOR checksum and appended SHA-256 digest before enabling Flash (rejecting truncated or header-only `.bin` files); board-tag mismatches are now a hard stop with an explicit override checkbox while untagged builds warn clearly; partition table parsing verifies the `0xEB 0xEB` MD5 entry and bounds and refuses silent dual-slot fallback when `otadata` cannot be read; `Restore Full Backup` verifies chip and detected flash size (`readFlashId()`) and every `writeFlash()` call passes `calculateMD5Hash` for post-write verification; vendored `esptool-js@0.7.1` same-origin (`flasher/vendor/esptool-js.bundle.js`) so `--offline` builds have zero CDN dependencies, and verified mirrored release `.bin` files against `SHA256SUMS.txt` in `scripts/build_flasher_pages.py`.

### Added — USB-C File Transfer for ESP32-C3
- **USB Transfer mode on Xteink X3 & X4:** Added `File Transfer > USB Transfer` on Xteink X3 & X4 (and other non-USB-MSC builds), exposing a framed, CRC32-checked USB-Serial SD bridge (`XUSB` v1) that writes to `<path>.tmp` and commits via `Storage.replaceFile()`, so unplugging mid-transfer discards incomplete `.tmp` writes and leaves existing files intact.
- **Browser drag-and-drop in CrossDeck Web Studio:** Added **Connect via USB-C** (`WebSerialFsAdapter`) to Web Studio's SD Manager along with multi-file and folder drag-and-drop and live transfer progress, unlocking Books, WASM apps, settings, Anki decks, Hub data, and backups without ejecting the microSD card.
- **Web Studio Lossless Backup v2 (`#63`):** Upgraded portable SD backups to `crossdeck-sd-backup-v2` (100% backward-compatible with `v1` archives) with category toggles for Core/Hub data, Bookmarks/Clippings/Reading Sessions (`reading_sessions.jsonl`), per-book `progress.bin` & `*.meta.json` sidecars, WASM apps + KV, and CrossPoint SD plugins (`/.crosspoint/plugins`, `/plugins`, `/.plugins`), excluding plugin auth tokens and LCP/Wi-Fi/OPDS/KOReader credentials unless explicitly opted in, with categorized dry-run restore summaries.
- **Desktop CLI & experimental WebDAV bridge:** Added `scripts/crossdeck_usb_mount.py` for direct CLI transfers (`ls`, `push`, `pull`, `mkdir`, `rm`, `mv`), throughput benchmarking (`bench`), and an experimental loopback-only WebDAV server (`mount`, `http://127.0.0.1:8089/`) for local WebDAV clients.

### Changed — Home Screen
- **Deck Home now opens File Transfer directly:** Replaced the old instant-Hotspot tile on the Deck home screen with **File Transfer**, giving two-press access to **Join a Network**, **Calibre**, **Create Hotspot**, **OPDS Browser**, and (on ESP32-S3) **USB Drive** — and kept **OPDS Browser** visible in File Transfer whenever Deck is the active home theme.
- **Apps in every theme:** Classic, Lyra, Lyra Extended, RoundedRaff and Cover Grid now have an **Apps** entry on Home (after Library) that opens the App Drawer, so Anki, Reading Stats, games and WASM apps are reachable without switching to the CrossDeck home. Leaving the App Drawer returns to that entry.
- **The CrossDeck home theme is now called "Deck"** in `Settings > Display > UI Theme` (it was "Hub").
- **Each device's hotspot has its own name:** the Wi-Fi hotspot is now `CrossDeck-XXXX`, with a random four-character id made on first use, instead of `CrossDeck-Hub` on every unit. Change the id in `Settings > Connectivity > Hotspot Name` (letters, digits, `-` and `_`, up to 12). Settings text fields like this one can now be edited on the device with the on-screen keyboard.
- **Home menus fit the screen:** when a theme's menu has more entries than fit above the button hints (for example Apps plus Plugins or OPDS), its rows shrink to fit instead of running into the hints.

### Fixed — Firmware Updates
- **Check for Updates now follows CrossDeck releases:** The over-the-air updater still pointed at upstream CrossPoint Reader's releases, so once upstream published a higher version number, a CrossDeck device would have been offered (and installed) stock CrossPoint firmware. It now checks `gustavochanchien/CrossDeck` and matches the `crossdeck-<board>-v<version>.bin` assets the release workflow publishes. Version tags with a leading `v` (such as `v2.2.0`) are now compared correctly too.
- **Broken updates roll back on their own:** A newly installed firmware stays on probation until it mounts the SD card, draws its first screen, and runs the main loop. If it crashes or restarts before then, the device returns to the previous firmware.
- **Safer downloads:** Updates check for enough free memory before connecting, and each download is verified against the release's published size and SHA-256 before it can boot. The update screen explains low-memory and failed-check errors.
- **Stock microSD recovery:** Releases now include an `update.bin` copy of the X3/X4 image for installing CrossDeck from a stock unit's microSD recovery.

### Fixed — X3 Display Reliability
- **Cleaner refreshes on newer X3 units (UC8279):** Fast page turns no longer reuse a narrow refresh window left behind by grayscale image passes, and an interrupted grayscale pass can no longer leave the next page refreshing against stale data.
- **No more silent refresh failures on slow panels:** The X3 now waits up to 3 seconds for the panel to start a refresh, retries once, and resets the display controller if it never starts. Previously it gave up after 50 ms, and on some units that left the screen out of sync.
- **Night mode residue:** On UC8279 X3 units, fast refreshes in night mode now re-drive every pixel, so faint light trails no longer build up in the black background.
- **Full refresh after idle (UC8253):** A requested full refresh after the screen has idled now runs as a full refresh instead of a lighter one.
- **Efficient Mode no longer ghosts or lags (UC8253):** Efficient Mode no longer switches on the Turbo UI waveform behind your back, so cursor moves are clean straight away instead of leaving a grey ghost for about a second. Turbo stays available through **Fast UI Refresh**. With Fast UI Refresh on, its delayed clean-up pass now runs in the background and waits while a button is held, so it no longer delays or swallows the next button press.

### Added — Field Diagnostics
- **Boot diagnostics log:** Each boot appends one line to `/.crosspoint/diag.log` saying how the previous session ended: a normal sleep, a restart, or an unexpected shutdown (power loss, crash, or watchdog), along with the screen or WASM app that was open and the battery level.
- **E-ink trace build (`device_qa`):** A QA-only firmware build logs one line per screen refresh (controller, mode, duration, and refresh-start timing) to serial and `/.crosspoint/epd.log`. Regular builds don't include it.

### Changed — Consistent Button Behavior
- **Apps respond when you let go:** Calculator, Chess, Battleship, Mastermind, Tic-Tac-Toe, To-Do, Daily Quotes, Magic 8-Ball, QR Wallet, QR Export and Interactive Fiction now act on button release, like the Home, Library, Settings and reader screens.
- **No more "double presses" when opening or closing screens:** A button still held while a new screen opens is ignored when you release it. The press that opens an app or menu can no longer trigger an action on the new screen.

### Added — Reading Stats
- **Reading Stats app:** `Apps > Reading Stats` summarizes the reading sessions CrossDeck already records in `/.crosspoint/reading_sessions.jsonl`: time read today and this week (Monday to today, by the local day each session started), current and best daily streak, total time, sessions, pages read, the book you are reading with an estimate of the time left in it, and your most-read recent books. The log is read one line at a time, so long histories stay within ESP32-C3 memory; damaged lines are skipped. Ideas adapted from [InkPointX](https://github.com/yokki-vans/InkPointX) (MIT); its achievements are not included.
- **Daily reading goal:** `Settings > Reader > Daily Reading Goal` (Off, 10, 20, 30, 45 or 60 minutes), also changed with Select on the Reading Stats screen. With a goal set, a streak counts the days that met it, and the Daily Dashboard sleep screen shows today's minutes against the goal and the streak.
- **Pages read in the session log:** each new session line records the pages it read (`pages`); older lines show a dash until new sessions are logged.

### Added — Manga end of chapter
- **One button through a series:** finishing an offline manga chapter (an `.xtc` in `/Manga/<series>/`) now shows **End of chapter**, and the side button that turns pages forward opens the highlighted entry, the next chapter by default. If the chapter ended zoomed in (right-to-left turns), that is the other side button, the one that was turning forward. The other side button returns to the last page; both are labelled. The front buttons move the selection (Up / Down), Confirm opens it, a short Back returns to the last page, and a page turner's Next continues. A **Reading Labels** row under Home cycles the manga reader's control labels (Off, Compact, Bottom Row, Full), as on Neko-Lite's home. The press that turned the final page never skips the screen: Continue acts on a release whose press was seen on the screen.
- **Chapter summary:** above the next-chapter list, the time spent reading the chapter (earlier sittings included, from the session log), its page count, the time and pages read this session (carried from chapter to chapter while you continue from this screen), your pace per page, and how many of the series' chapters on the card are read. Time counts only pages read forward, as the session log does, and needs no clock.
- **Neko-Lite streamed chapters:** the last page of a streamed chapter now leads to the same summary with **Next chapter** (the side button that was turning pages forward continues, fetching the next page of the chapter list when needed and skipping other groups' copies of the same chapter) and **Back to chapters**, instead of dropping straight back to the chapter list.

### Fixed — Book progress
- **A finished book no longer stops one page short:** Home, Library, the Daily Dashboard and the reader menu measured EPUB progress from the top of the page on screen, so a short book's last page could read 99 % while the status bar read 100 %. Every percentage now counts the page on screen as read, reads 100 % exactly on the last page, and never rounds up to 100 % before it.

### Added — Library & Sleep Screen
- **Sleep Screen Refresh (Fast / Complete):** New `Settings > Display > Sleep Screen Refresh` option. **Fast** (default) keeps today's single-pass clean; **Complete** paints the sleep screen with the panel's full waveform so it lands on clean white without faint residue of the previous screen (battery indicator, last page). Offered on X4-class panels; hidden on the X3, whose sleep clean is already a full resync.
- **Set as Sleep Image (on device):** Hold Confirm on a JPEG, PNG, or BMP in the File Browser and choose `Set as Sleep Image` to install it as `/sleep.bmp`. JPEG/PNG are converted on the device with the existing cover converters (Fit/Crop follows `Sleep Screen Cover Mode`), written beside the old image and swapped in atomically so a failed conversion keeps the previous one, and the sleep screen switches to `Custom` if it would not show the image. The image viewer's `Set Cover` now accepts PNG too.
- **Favorites:** Star books from the File Browser (hold Confirm → `Add to Favorites`) or from the Library's options menu, and find them in a new **Favorites** tab next to Recent / Title / Author (newest first; hold the tab to flip the order). Up to 50 favorites are saved in `/.crosspoint/favorites.json` with crash-safe writes, follow a book when it is renamed or auto-moved to `/Read`, and drop out when the book is deleted. The list is only loaded while the Library or File Browser is open.
- **Move to Folder (on device):** Hold Confirm on a file in the File Browser and choose `Move to Folder` to pick a destination in a folders-only browser (`Select This Folder` or open a subfolder; Back goes up, and cancels at the SD root). The move carries everything keyed by the book's path — reading cache and progress, bookmarks, clippings, DRM/metadata sidecars, Recents, Favorites, and the open-book pointer — and rolls back if any step fails. Rename now shares the same logic, so renamed books also keep their sidecars, and both mark the Library index for a rebuild on the next visit.

### Added — FB2 Books
- **Native FB2 (FictionBook 2) support:** `.fb2` books show up in the file browser and library and open in the regular reader. On first open the book is converted, streaming, into an EPUB package cached on the SD card (`.crosspoint/fb2_<hash>/`), so FB2 gets everything EPUB has: layout, SD fonts, images, cover thumbnails, table of contents, footnotes, bookmarks, progress, clippings and dictionary lookups. UTF-8, Windows-1251, KOI8-R, CP866, ISO-8859-5 and Windows-1252 books are supported. Replacing a book with an edited copy, even one of the same size, rebuilds its cache. FB2 conversion adapted from [InkPointX](https://github.com/yokki-vans/InkPointX) (MIT).

### Added — Personal Hub, App Platform & Companion PWA
- **Reader Status Bar Presets & Compact Button Guides:** Accessible directly inside a book from the Reader Menu (`Status Bar`) and `Settings > Reader > Customise Status Bar` with live preview. Adds one-tap layout presets (**Standard**, **Button Guides**, **Clean** — battery, book %, and thin bottom progress bar, **Progress Bar**, and **Hide**) plus a **Button Guides** option (`Compact` single-row pill/aligned icons or `Bottom Row` directly above the 4 physical front buttons) that automatically follows your configured front-button mapping and orientation.
- **CrossDeck Identity & Flat Chinese Junk Boat Icon:** New vector brand kit (`assets/branding/`), 120×120 1-bit monochrome boot/sleep splash (`Logo120.h`), light/dark web portal mark, and rounded PWA home screen icon.
- **Hub Home Screen & Controls:** 1-tap Hotspot, custom 6-button navigation, compact App List default, 2D grid wrap, and bottom-4 key order (`Up`, `Select`, `Back`, `Down`).
- **Native Anki Flashcards:** SQLite `.apkg` import via Companion App, auto-sync `/flashcards` SD folder (`.tsv`/`.csv`/`.txt`/`.jsonl`), SM-2 spaced repetition, large Hanzi bitmap rendering, and a built-in **Beginner Chinese** starter deck.
- **14-Day Offline Weather (Opt-In) & Daily Dashboard:** Opt-in **Weather** toggle in `Settings > Connectivity` (off by default on clean installs; preserved on upgrade when `/.crossink/weather.json` already exists on SD). When disabled, hides all weather UI from Hub Home and omits the Weather card from the Daily Dashboard sleep screen while stopping background Wi-Fi/IP-geolocation weather sync and Companion weather pushes. When enabled, provides cached Open-Meteo forecasts with **AQI, UV, and Pollen** plus IP geolocation and timezone fallback on home Wi-Fi. The Daily Dashboard sleep screen also renders currently reading progress, Anki stats, and `/quotes` SD quotes & vocabulary/medical dictionaries independently of weather.
- **Sandboxed WebAssembly (`wasm3`) App Platform:** Run SD-card `.wasm` apps (64 KB binary / 64 KB linear memory sandbox) from the **App Drawer** & **App Manager** without reflashing, complete with Host ABI v1 (`docs/WASM_APP_SDK.md`), lazy IMU access, KV storage, Zero-Wi-Fi chunked `CIQR:1/N` QR export, and a starter app in `examples/wasm-hello-counter/`.
- **App List Overflow Indicators & Display Bench Diagnostics:** Added proportional vertical scrollbars and bottom `"N more below"` / `"N above"` chevron pills to both the **App Drawer** (Compact List and Card Grid layouts) and **App Manager** whenever apps extend past the current view. Removed the ESP32-C3-heavy **IMU Fluid Lab** and replaced it with **Display Bench** — a 5-tab e-ink benchmark and hardware diagnostic suite (**Diag** automated pass/warn scorecard for Turbo/Fast/Half/Full/Grayscale refresh, CPU draw speed, 16 KB SD card I/O integrity, heap fragmentation, battery, RTC & IMU; **Refresh** live Hz & ghosting lab; **Gray** true 4-level hardware grayscale & 17-step Bayer halftone color scales; **Pixels** edge-to-edge alignment, gratings, dead-pixel white/black & ghosting recovery screens; and **Inputs** lock-in 6-key tester, IMU spirit level, frontlight & touch probe).
- **Utilities & Offline Games:** Calculator, To-Do List, QR Wallet (with Companion `jsQR` cleaner), Display Bench, Minesweeper, Z-Machine Interactive Fiction, and Magic 8-Ball.
- **ESP-NOW P2P Multiplayer:** Zero-router, zero-internet device-to-device wireless play for **Chess**, **Battleship**, **Mastermind**, and **Tic-Tac-Toe**.
- **Offline-First Companion PWA:** Service-Worker precached web app (`companion-app/`) with Firebase Hosting deploy script (`firebase/`), PDF/CBZ/EPUB/photo conversion, `.apkg` parser, Hotspot weather + clock handoff, and WASM app installer.

### Performance & Hardware Fixes (ESP32-C3 / Xteink X3)
- **Efficient Mode (Low-Ink UI, Adaptive Transitions, Setup Prompt & Frame Telemetry):** Opt-in **Efficient Mode** toggle in `Settings > Display` (`efficientMode` on SD) and featured as the recommended UI display step in the on-device **Setup Wizard** (`Settings > General > Setup Wizard` and first-boot). Cuts per-step e-ink pixel flips by **~89%** across Home, lists, tabs, popups, keyboards, and native apps by switching FreeInkUI lists to the low-ink `Triangle` indicator, replacing solid/dithered fills with crisp hollow outlines + left accent bars, caching Hub covers & Neko-Lite chapter offline status in RAM, eliminating App Drawer SD rescans on tab switches, pairing X3's ~85 ms Turbo UI LUT on small cursor moves with automatic clean ~260 ms `_fast` waveforms on screen/menu/page transitions, and emitting per-frame `[UIBENCH]` timing logs (`scripts/analyze_uibench.py`).
- **Efficiency Pack:** Idle e-ink panel power-off (`POF`), adaptive ADC poll backoff, ESP-IDF tickless auto light sleep (`CONFIG_PM_ENABLE`), and busy-wait CPU scaling.
- **Speed Pack:** Inspired by Bo (*Bo Made It*)'s [InkBoy](https://github.com/kuslota/InkBoy) e-ink work ([video](https://www.youtube.com/watch?v=XiZmM6hwwAU)) — opt-in **Fast UI Refresh** in Display settings with a shortened 6-frame single-phase Turbo UI LUT (~80–95 ms), 16 MHz display SPI, partial-window UI updates, and automatic idle settle.
- **C3 Stability:** Streaming `/api/settings` to prevent ESP32-C3 OOM crashes, light-sleep ADC stall fix, UC8253 keyboard refresh stall fix, X3 528 px XTCH thumbnail fix, and automated unit + `.apkg` + simulator-X3 E2E suites.
- **Consistent Button Mapping, Simplified Controls & Per-App SD Overrides:** Routed the on-screen Keyboard, tabbed OS lists (`Text Settings`, `Library`), Wi-Fi Selection, Percent/Interval pickers, Reader Toolbar, Cover Grid Home, Settings lists, and all built-in apps through `MappedInputManager::menuButton()` and shared `mapMenuHints()`/`mapDirectionalMenuHints()` helpers. Flattened `Settings > Controls` so **Front Buttons (All)**, **Side Keys (All)**, **Remap Front Buttons**, and **Per-App Controls** (`/.crossink/app_controls.json` on SD with atomic replace + `.bak` recovery) sit directly at the top.
- **Malformed Book & SD Error Hardening:** A new ASan/UBSan format fuzzer (`test/format_fuzz/`, run in CI) found and fixed four parser bugs: an EPUB whose directory claims a 4 GB file no longer overflows the heap when it is loaded, an SD card read error while an EPUB is being indexed no longer hangs the device, XTC page streaming no longer reports a garbage length after a read error, and the EPUB end-of-directory record is read without misaligned memory access. The Vietnamese plugin uninstall prompt now names the plugin; `scripts/validate_i18n.py` checks translations and built-in font glyph coverage in CI.
- **High-Resolution Progressive JPEG & Wide Manga PNG Support:** Added a streaming progressive JPEG decoder so standard progressive JPEGs—including MangaDex `/data-saver/` pages and progressive EPUB/TXT covers—render at full resolution (up to 2048×3072, or crisp 1/2 resolution up to 4096×6144) instead of falling back to blurry 1/8 downscaling. Widened streaming PNG support to cover standard B4/A4 manga pages (`2150×3035`, up to `4608×6144` within the 16 KB row budget) with a zero-copy 8-bit grayscale path, added early header-prefix abort when a page's header fits in the first 256 bytes (such as PNG, WebP, or compact JPEG) to skip oversized or unsupported primary downloads before wasting megabytes, and added chapter-level sticky fallback in Neko-Lite for print-master PNG chapters.
- **Neko-Lite TLS Reliability & Hosted-Chapter Discovery:** Enabled proactive 16.7 KB wolfSSL full-record buffer reservation (`setReserveFullRecord`), SD font cache release before Wi-Fi/TLS, single-session keep-alive chapter downloads (`PageSession`), automatic transient TLS retries, RFC 3986 `%5B`/`%5D` query encoding, **Latest Readable (EN)** browse (guaranteed directly hosted English chapters), and clear notices for licensed/external-only titles on MangaDex.
- **First-Boot Setup Wizard & Multilanguage E-Ink Optimized Keyboards:** Added an on-device **Setup Wizard** (`Language → Front Buttons → Keyboard Style`, re-openable anytime from `Settings > System > Setup Wizard`) so users can pick their language, front-button layout (with live 4-key preview), and keyboard style right out of the box while keeping **Standard** as the default keyboard. Rebuilt **4-Key Huffman** around a static horizontal 4-group reference map above a single 74 px live 4-key action row directly over physical buttons `1..4` (~0.2–0.35% screen pixels flipped per tap, zero mental rotation) and added full multilanguage support across all 10 CrossDeck keyboard layouts (`EN, FR, DE, ES, RU, UK, BE, KK, HE, AR`) with live layout switching, UTF-8 uppercasing, and script-appropriate font fallbacks. Switched **D-Pad QWERTY** selection from solid-black tile inversion to a 3 px hollow focus frame with bottom-anchored tips, and eliminated mid-typing `HALF_REFRESH` flashes.

---

## Upstream CrossInk History

## [v2.0.0] - 2026-11-24

### Added

- Support BOOX Picco and EEGO Reader A4 with touch, frontlight controls, and USB Drive support. Picco also supports its slide switch and tilt page turns.
- Connect a reader to a computer running a compatible version of Inky to sync reading progress over USB. Reading stats and clippings can also sync using the computer’s internet connection.
- Sync a selected EPUB’s progress or XTC’s reading stats from Library or File Browser. Sync Books under File Transfer covers the entire SD card. Both folder and whole-card sync include XTC stats, and compatible servers batch folder requests.
- Use `Sync Reading Stats` or `Sync Clippings` to sync those independently of reading progress. After the initial catch-up, stats uploads send only changed books. Clippings sync both ways across local EPUBs.
- Configure the sync server type and custom authentication headers. Compatible servers can receive ISBN, ASIN, and series metadata when sharing is enabled.
- Track active reading time by local day and see today’s total and a 7-day average under This Device. CrossPoint Sync can combine daily reading and streaks from multiple devices while keeping local totals separate.
- Browse OPDS 2 JSON catalogs, groups, facets, descriptions, and indirect EPUB links alongside Atom feeds. OAuth and LCP fulfillment are outside the supported subset (CrossPoint #3629).
- Preview scrollable OPDS book descriptions before downloading and discover searches through linked OpenSearch descriptions. Search can use Basic authentication when requested, with credentials withheld from the initial request.
- Set each OPDS server’s download folder and optionally use its filenames to match reading progress across devices. Downloads fall back to the chosen filename format when the option is off or the server supplies an unsafe or missing name.
- Enable SD card plugins in `Settings > System` and open Plugins from Home. Plugins support browser interfaces, on-device catalogs, sign-in, and download folders. The optional Plugin Hub discovers, installs, and updates compatible plugins. Hold Confirm or long-press an installed plugin to open its uninstall prompt (CrossPoint #4100).
- Install and edit interface language packs from SD. Missing strings fall back to English. Browser editors and release downloads use a versioned English template and compatibility catalog.
- Download Azerbaijani, Bosnian, Bulgarian, Indonesian, Norwegian Bokmål, and Persian for the interface. Only English is built in.
- Install, update, or remove EPUB hyphenation packs. English is built in, and affected book layouts rebuild after a pack changes.
- On your first upgrade to v2.0.0, What’s New explains how to install interface languages and hyphenation packs. It also shows where to enable SD card plugins and sync reading stats and clippings with CrossPoint Sync. Reopen the screen from `Settings > System > Release Notes`.
- On ESP32-S3 readers, install static OpenType fonts from SD or the web uploader, including CFF fonts with .otf or .ttf extensions. EPUBs can also use embedded publisher fonts, including Adobe-obfuscated fonts, through `Off`, `Ignore Body Font`, and `All Text` modes. Variable fonts and collections remain unsupported (CrossPoint #3646, #3717).
- Render EPUB drop caps, borders, shading, fieldsets that span pages, preserved whitespace, and more CSS selectors. Scalable fonts support mixed sizes within a line, and X3/X4 scale their loaded bitmap fonts for larger publisher text (CrossPoint #3891).
- Choose grayscale or black-and-white EPUB images independently of text smoothing, globally or per book. EPUBs also display non-interlaced GIFs, using the first frame of an animation. The web uploader can keep embedded fonts when optimizing an EPUB.
- Choose Normal, Dark, or Darker text with smooth edges and add ruled lines in three shades to EPUB and plain-text books. EEGO has a two-tone text option.
- Adjust word spacing from −4 to +4 and character spacing from −5 to +5, with live previews in Reader settings and the in-book Font menu. When `All Text` is set for Publisher Fonts, the font name is displayed as the reader Font Family.
- Drag EPUB text selection handles on touch devices and use the floating Look Up and Clip toolbar.
- StarDict dictionaries can be read directly from compressed files with a matching uncompressed index, including alternate spellings and long definitions.
- Open chapter selection from a shortcut, Quick Action, or touch gesture in EPUB and XTC. See the current chapter in the button reader menu and X4 Pro drawer, jump to a percentage in XTC/XTCH, and quickly see finished EPUBs and XTCs by their checkmarked icons in the File Browser.
- Set text size and choose Icon + %, Icon Only, or % Only for each status bar. Hide either reader bar while keeping its slots, or center its items in one row with a separator. Chapter Progress Percentage is available for either bar on-device and in web settings.
- Calibrate screen edges in `Settings > Display > Screen Calibration` to keep content clear of the bezel. Calibration stays with the device when changing SD cards.
- Use Home/Reader shortcuts on touch devices, assign separate long-press actions to the front Left and Right buttons, and assign Rotate Page 180° to more buttons and chords. Existing shared long-press assignments carry over.
- Option to toggle menu navigation to the old legacy mode vs. the new directional mode.
- On supported devices, adjust Tilt Sensitivity or use either tilt direction to advance one page.
- Swipe left on File Browser, Library, or bookmark rows to reveal Delete. The reader asks before removing an item (adapted from CrossPoint #3712).
- Use a UI Fallback Font for missing menu and dialog characters, independently of the reading font.
- Layer a transparent sleep image over the current book cover with Cover Overlay (CrossPoint #3770).
- See hardware, display, firmware, FreeInk SDK revision, storage, and memory details in About. Export local support JSON with selected diagnostics and preferences. Optional EPUB overrides are anonymized, and identifiers, credentials, and reading history are excluded.
- Choose whether holding a word opens its definition, saves a clipping, or shows the action toolbar. Dictionary lookup tries other installed dictionaries when the selected one has no match (#966).

### Changed

- `Settings > System > KOReader Sync` is now `Sync Server`. Reading Stats and Clippings are opt-in under `What to Sync` and require server support.
- English is the only built-in interface language. Download other languages through Language settings. On PSRAM-equipped devices with small factory data partitions, including X4 Pro, language and hyphenation packs can use an SD cache without repartitioning.
- Battery display is now set per status bar and carries over the old Hide Battery % preference.
- Page buttons act on press when they have no long-press action. The reader’s long-press threshold is now 600 ms (down from 700 ms).
- Home appears with fewer refreshes after wake, closing a book, or leaving a menu. Cover grids use less temporary memory and refresh once after missing covers are prepared. Home, Library, and sleep screens avoid unnecessary reading-progress cache writes (adapted from CrossPoint #3848).
- Large EPUBs index, open, and resume faster through fewer SD reads, larger writes, quicker stylesheet and font preparation, and smaller chapter-cache directories. CJK books benefit from faster SD-font preparation. Percentage jumps skip preceding-chapter scans, and S3 defaults to Incremental indexing while honoring saved choices.
- EPUB layout reuses CSS and font data and uses less temporary memory for parsing, line breaks, and chapter anchors. X3/X4 read fewer glyphs from SD, S3 can prepare upcoming text while idle, and TXT indexing releases its scratch memory when done (CrossPoint #3948, #4040, #4118, #4126).
- Decode monochrome covers, boot images, and sleep images faster. Lyra Carousel can reuse one cover decode for both background thumbnails. EPUB pages without text skip text smoothing, and display-sized optimized images skip a redundant copy. PSRAM devices can decode JPEGs and PNGs without temporary SD extraction when memory permits.
- Save EPUB progress with fewer SD writes. Periodic reading-stat checkpoints run after five minutes of active reading and wait for a one-second pause after page input and rendering. Session-end, sleep, and restart saves still run.
- Move OPDS Browser into File Transfer. Refresh Calibre upload progress every four seconds and reserve two WebSocket connections for File Transfer.
- Use clearer web dialogs, dropdowns, and upload feedback. Plugin files skip redundant transfers through ETags, and plugin automation waits until a job starts to allocate job storage (CrossPoint #3984, #4090, #4193, adapted from CrossPoint #4085 and #4288).
- Make dictionary lookups quicker, move definition pagination to the bottom right, and add a close button on touch devices. Use side-by-side number pads in landscape and consistent labels for covers, time sync, shortcuts, and loading.
- Reduce font lookup and kerning memory use and validate TTFs faster. Tuned firmware builds omit unused Arduino, Bluetooth, and Zigbee components (adapted from serialx and CrossPoint #3831, #3838, #3857).
- Reopen EPUBs with many chapters faster by reading cached chapter offsets together.

### Fixed

- Fix an occasional reboot when putting an X3 or X4 to sleep with plugins enabled (#973).
- Index EPUBs faster when many table-of-contents entries point to the same chapter file or chapter files are stored out of reading order.
- Credit EPUB and XTC reading to the correct local day across midnight. Preserve live stats if a save fails, retry updates after SD errors, and finish pending saves before sleep, reader restart, or USB Drive handoff.
- Preserve unreadable stats and offer to restore them from a verified backup. Keep daily, manual, and clockless backups separate and prune numbered backups in the correct order beyond 999.
- Sync EPUB positions more accurately in bare body text, nested markup, deep chapters, and the first chapter. Use the configured Document Matching method and each book’s render-mode cache, accept percentage-only positions, and skip uploads when a position cannot be mapped. Return to the original Library or File Browser view after context-menu sync (CrossPoint #3923 and #4472, CrossInk #853).
- Keep highlights tied to the original EPUB passage after changing font, spacing, orientation, or layout, including tight line spacing. Sync stable source positions, upgrade verifiable older clippings, and preserve nearby text and ruled lines (#893, #931).
- Preserve words split across styles at high character spacing and keep authored hyphens in partial EPUB clippings (#968).
- Use less temporary memory when assembling EPUB clippings, with no change to saved text.
- Preserve clippings and bookmarks across failed loads and interrupted rewrites. Open long bookmark lists with less memory and recover missing book titles and authors after moving EPUBs to Read (#892, #945).
- Keep publisher CSS working in low memory. Preserve spacing in long paragraphs, center chapter ornaments and image-only paragraphs as intended, align grouped headings and subtitles, and honor hidden section breaks (CrossPoint #3875 and #4032, CrossInk #856 and #940).
- Fix EPUB drop caps with nested spans or mixed-case selectors and keep words intact as text returns to full width. Honor body text size, align fallback glyphs, and draw image-backed dividers (adapted from CrossPoint #4173, and CrossInk #962).
- Keep words intact across EPUB text chunks and nested quotes or headings, with the latter adapted from yassine-cc (CrossInk #844 and #886). Wrap at dashes without splitting dash runs (adapted from Phạm Bình An, CrossPoint #3883) and render thin, hair, and other Unicode spaces without missing-character boxes.
- Match TrueType, OpenType, and SD-font measurements to the drawn text and preserve CrossPoint’s normal word spacing on import. Honor more publisher heading sizes within the SD-font memory budget and avoid repeated reads when indexing mixed-size text. Affected EPUB layouts rebuild automatically (CrossPoint #3985 and #4431, the latter adapted from gkaindl, and CrossInk #952 and #954).
- Keep the selected SD font after temporary load failures, retry font downloads by touch or button, and report incomplete lists. Damaged glyphs display as blanks with a reinstall warning. Builds without a custom font host download from GitHub Releases (CrossPoint #4091 and #4101, CrossInk #855).
- Include more currency and letterlike symbols, the minus sign, and combining accents in generated Latin-ext SD fonts (Stefan VanBuren, CrossPoint #3801, and CrossPoint #4358).
- Prevent page-turn crashes while EPUB chapters load or at the end of a book. Open EPUB Contents at the current subchapter, resolve links to chapters with duplicate filenames, and keep protected EPUBs readable after moving or renaming (adapted from CrossPoint #3946, #4472).
- Keep EPUB images detailed in Dark Mode and on redraw. Preserve pale artwork, inline PNGs, and text edges on illustrated pages, and use portrait dimensions in the web uploader. Retry image sizing with a lower-memory fallback, discard failed image cache writes, and regenerate affected progressive JPEG covers (YACP 4bfcfb4, CrossPoint #3918, and CrossInk #907).
- Fit and crop custom sleep BMPs correctly, including small images on X3, and preserve detail when scaling large sleep and boot images. The sleep shuffle picks up new files after SD or USB copies and cycles through the entire set without immediate repeats, including across sleep and restart (adapted from CrossPoint #4185 for CrossInk #925).
- Preserve Dark Mode in Page Overlay sleep and suppress the extra shortcut it could trigger. Clear retained sleep images when X3 wakes without a Quick Resume frame, limit Sunlight Fading Fix to supported X3/X4 panels, and fall back to a full refresh on SSD2677 Sticky displays when previous-frame memory is unavailable.
- Avoid an X4 Pro startup crash after KOReader sync and stabilize X4 battery readings across page turns (#904, #938).
- Restore bottom-edge Home swipes outside books, allow page-turn taps near reader screen edges, and carry a touch selection onto the next page when a held finger drifts slightly. Add a touch Select button to the Nearby File Transfer folder picker (#850).
- Recognize French contractions and distinguish dictionary words or alternate spellings that share long prefixes. Honor page-turn power shortcuts in definitions and keep book text clear of button hints.
- Keep reader previews usable in landscape and on touch devices, measure top margins from the header, and keep settings clear of the version footer.
- Show Sleeping and slow-open Loading feedback, keep the reader awake for slow OPDS download results, and prevent redraw races during Calibre naming, OPDS navigation, and settings popups.
- Keep device and web settings in sync for Cover Grid availability and show complete web shortcut lists. Confirm Reset TTF Defaults and report save failures. Ask before setting a sleep cover from the image viewer and show complete translated prompts (CrossPoint #3994, #4097).
- Keep system resource folders out of Library regardless of name casing while retaining ordinary TXT and Markdown books.
- Make large and interrupted book, font, and WebDAV transfers more reliable. Resume or restart safely, use less memory during HTTPS and OPDS downloads, and restore the X3/X4 catalog position after completion or cancellation. OPDS releases partial catalogs on errors and explains authentication, cross-origin, server, and connection failures (adapted from FreeInk SDK #154 and #155 via CrossPoint #4167, and CrossPoint #3872).
- Connect to TLS 1.3 servers using SHA-384 certificate signatures.
- Keep File Transfer responsive when uploads or browser requests stall or fail. Remove incomplete uploads, preserve files after failed WebDAV replacements, report failed copies and web settings saves, and route captive-portal probes without intercepting WebDAV writes (CrossPoint #4472).
- Keep web dialogs open when a selection drag ends outside them, keep font notifications visible while scrolling, and normalize accented filenames on upload and duplicate checks (adapted from CrossPoint #3931, #3961, #3984).
- Retry saved Wi-Fi after scanning, and show clear Forget and Cancel choices on button devices.
- Keep multibyte network names and masked password previews intact (CrossPoint #4079, #4106).
- Keep Nearby and firmware transfers responsive during storage checks and let USB waits yield to other tasks. Preserve serial screenshots and pre-crash logs, including after low-power USB interruptions (CrossPoint #3737).
- Hide tilt controls when the sensor cannot support page turning or fails its startup check, while keeping saved preferences (CrossPoint 8fc2b66 and #4078).
- Make EPUB highlight handles easier to grab and keep them following your finger across lines during e-ink refreshes, including when you lift to look up or clip the selection.
- Reduce repeated SD card reads when indexing EPUBs with ruled lines and a custom reader font.
- Dither EPUB illustrations only after resizing, with separate output for Gray and B&W (including Night Mode).
- Readest and other plugins can send several queued reading sessions on one sleep instead of one per sleep.
- Preserve existing books, fonts, settings, and reading positions when SD saves or transfers are interrupted. Keep USB Drive mounted while the computer sleeps and finish pending writes before ejecting.
- Explain SD card startup errors and show how to reconnect the card or check its filesystem.
- Make reading progress sync more reliable on large SD libraries. Reuse saved book paths to avoid repeatedly scanning the card.
- Keep large EPUB drop caps sharp by drawing them at their intended size.
- Show the Back button hint while viewing EPUB footnotes on button-only readers.
- Releasing Power after starting Picco no longer selects a menu item on the first screen.

## [v1.6.1] - 2026-10-03

### Added

- Assign a physical-button-only Home/Reader shortcut that returns from nested reader menus directly to the open book, and otherwise returns Home.
- Turn reading stats tracking on or off for the whole device or individual EPUB and XTC books, while keeping saved history and Time Left estimates.
- Assign separate short-press and long-press actions to the Left/Up and Right/Down side buttons; existing side-button layouts migrate to matching individual actions.
- Assign a side-button shortcut to flip the reading screen 180°, alongside clockwise and counterclockwise turns.
- TTF font support on ESP32-S3 devices. Whole-point sizes from 8pt to 22pt will be automatically available.
- Library replaces Recent Books with a searchable book list, and adds various book metadata sort options.
- Assign Library to power, long-press, button-chord, Home-button, or Quick Actions shortcuts to open the book list directly.
- Customize the top and bottom reader status bars separately, including item positions and progress bars, in EPUB, TXT, and XTC books. Each bar can be previewed where it appears while reading.
- Assign actions to upward and downward slides along either screen edge on touch devices.
- View a selected book's reading stats from its Library or File Browser action menu.
- Reset a book's reader settings from the in-reader Settings tab.
- View chapter pages and book progress in the X4 Pro frontlight drawer while reading.
- Add a Cover Grid Home theme on devices with PSRAM, showing the current book and six recently opened books.
- Show small EPUB images within the surrounding text line instead of separating them from the paragraph.
- Sort web portal files by name or size, browse folder images from the preview, and control file dialogs with Enter and Escape.
- OPDS catalogs show category book counts and clearer folder names.
- EPUB headings and whole text blocks can use different font sizes with built-in scalable fonts and TTF fonts on ESP32-S3 devices.
- Add a Display toggle to swap Library and File Browser on the Minimal and Dashboard home screens.
- Choose Clock, Date, Battery, or Empty for the left, center, and right of the Display status bar; dates are also available in reader status bars and follow the selected date format.

### Changed

- Set Power short-press and long-press to Sleep, Wake, or Sleep/Wake separately; holding Power can always wake the device. Chord shortcuts and the home button can also now sleep the device.
- Brightness and warmth gestures now respond while you drag, with longer swipes allowing finer one-point adjustments.
- Text drawing resolves clipping and screen rotation once per glyph, reducing work when painting menus and book pages.
- Library reuses its index on return visits and after waking from sleep, and refreshes after file changes instead of scanning the card every time.
- Home reads saved EPUB progress and chapter metadata without opening or indexing the book, and stops saved-item checks after the first file.
- Optional EPUB background work yields immediately when rendering is busy, keeping input polling responsive.
- SD-card fonts share identical character lookup tables across styles, reducing memory use and repeated card reads.
- EPUB reader menus now share five tabs across devices. X3, X4, and X4 Classic gain live font and margin previews, Reading Stats, and in-book transfer options.
- The on-screen keyboard now uses wider outlined keys with clearer spacing on touch and button devices.
- Long status titles shorten faster when they do not fit the screen.
- Leaving an EPUB or TXT reader releases rebuildable font buffers for other screens.
- Global reader spacing and margin controls now show a live text preview on touch and button devices; the font preview also includes the Latin sample text.
- Font previews now separate the sample text from the font name with a horizontal line.
- Menu buttons now follow the device layout: Left/Right switch tabs and Up/Down select rows in reader menus and global settings.
- The KOReader Sync progress choice now shows remote and local progress as clear cards with large percentages, progress bars, and an "Ahead" marker on the further position.
- Saving unchanged reading statistics and session state avoids unnecessary SD card writes.
- Large secure downloads reuse their receive buffer to reduce repeated allocations.
- The web portal uses less firmware space when the pinned esbuild minifier is available.
- Built-in fonts use less firmware space while preserving their supported characters, ligatures, kerning, and rendered appearance.
- SD-card reads keep filesystem metadata cached separately from book and font data to reduce repeated card access.
- Repeated EPUB progress saves avoid rewriting identical positions and Home percentages.
- Restoring a position in a long EPUB chapter reads its page lookup table in small batches.
- Library searches skip reading completion history for books that do not match the search.
- Library scans count the books found so far and can be cancelled with Back or a tap, keeping the previous Library. A card with more books than the Library can hold now says so instead of reporting a generic failure.
- Library keeps book metadata as each EPUB is read, so a cancelled or interrupted scan resumes where it stopped instead of starting over.

### Fixed

- Touch keyboards keep up with faster typing by polling during screen updates and avoiding extra key-highlight redraws.
- File Transfer choices no longer appear preselected when opened on a touch device.
- EPUB paragraphs now inherit first-line indentation from HTML and body styles while retaining paragraph-level overrides.
- Saved clipping lists now show a scrollbar when more clippings are available below the visible rows.
- EPUB Safe Mode no longer pins inherited fonts and page layout as personal book settings.
- The X4 Pro Home button now steps back through dictionary lookup, chapter selection, and nested settings instead of jumping to Home.
- OPDS downloads now use the first listed author for filename templates when a catalog also lists translators or other contributors.
- Retain the CSS spacing supplied by empty inline spans.
- Improve stability when connecting to Wi-Fi for update checks and KOReader authentication on X4 Pro.
- Crash reports now identify the primary CPU core, show task names when available, preserve both cores' backtraces, and include the firmware ELF hash needed to decode them.
- Release clipping index memory after closing a book or clearing its clippings.
- Keep clipped text, exported excerpts, and chapter titles on complete characters when shortened.
- Keep clipping-selection button hints from covering book text.
- Changing a reader font with incremental indexing now returns after the current reading position is ready, instead of waiting for the whole chapter to be re-indexed.
- Release builds use the pinned PlatformIO core during nested ESP-IDF configuration.
- Adding the sleep moon to the last screen no longer flashes white in night mode.
- Waking the reader skips the intermediate loading icon refresh.
- Screenshot folder names keep complete non-English characters when shortened.
- Longer power-on instructions wrap on the finished update screen.
- Sticky now records periodic heap and PSRAM statistics over its ROM logging path.
- RTL EPUBs use reading-order swipe and tap directions.
- Korean text keeps natural syllable spacing when justified and wraps by word.
- Footnote choices can be selected directly on the reading page, with a list fallback for links without a visible target.
- Changing global font or page layout settings from the pull-down panel on touch devices now updates the open book when it inherits those settings.
- KOReader authentication now rejects unexpectedly large server responses to avoid crashes.
- EPUBs rewritten with alternate XML namespace prefixes now open normally instead of jumping straight to End of Book.
- Global font previews load all letters and punctuation in the Latin sample instead of showing missing-character diamonds.
- Touch keyboard key hit-testing no longer waits for a screen refresh on devices with TTF support.
- Touch keyboards show consistent brief key feedback while keeping fast typing responsive.
- Server connection errors during manual stats uploads no longer appear as Wi-Fi failures.
- Folder progress sync follows the global Smart or Ask setting and rebuilds missing book metadata instead of silently skipping saved progress.
- Skip a failed book during folder sync and continue with the remaining books, with failed books counted in the summary.
- Carousel Home screen reuses cached cover artwork after reading and prepares other positions only when viewed, while keeping progress, reading time, and menu choices current.
- Sleep entry skips unnecessary pauses. PSRAM devices show independent sleep screens before saving reader progress, and Direct grayscale images skip an unused decode.
- Renaming books in the web portal preserves reading progress, stats, bookmarks, clippings, reader settings, and cached content.
- Side-button Orientation Aware, optional keyboard layouts, and the XTC reader's touchscreen and reading stats settings now show toggle switches instead of Yes/No or On/Off labels.
- In-book setting choices now open with the current value highlighted and visible, including fonts and font sizes.
- Changing the Home theme or UI scale through the frontlight drawer no longer leaves overlapping covers or stale controls.
- Fix filename-based KOReader sync failing at split-chapter boundaries in optimized EPUBs that already contain sync mapping data.
- Quick Resume wakes without a full-screen clearing flash when the saved page can be restored.
- Discard stale SD-card cache contents after a failed read to prevent incorrect reads or later writes.
- Back and Home can cancel an active HTTP book or font upload and remove its incomplete file.
- BMP images with extended headers now use the correct palette colors, and incomplete palettes are rejected.
- Touch gestures remain responsive while File Transfer is serving requests.
- Closing a settings submenu restores its row and scroll position.
- The image viewer redraws correctly after menus and the frontlight panel close.
- Previous-page and chapter shortcuts do nothing when already at the beginning of an EPUB or XTC book.
- Reader shortcuts and the frontlight panel save the current reading position before flows that can restart the device.
- Short upscaled images are cached after decoding instead of being repeatedly decoded on refresh.
- OPDS asks before replacing books, validates completed downloads, checks available space, and preserves the old book if a transfer or replacement fails.
- Holding Power to wake from sleep no longer also opens Quick Actions or runs a reader shortcut.
- Recently opened Library books appear without waiting for a full scan, and books with saved history remain in the recent list.
- USB Drive restarts preserve the frontlight state.
- German date-setting labels are translated.
- EPUB metadata indexing uses bounded scratch memory for books with very large chapter counts.
- OPDS pagination returns to the parent catalog correctly, and rename dialogs keep file extensions outside the initial selection.
- Correct X3 battery capacity calibration when the fuel gauge still uses its factory default or an oversized learned capacity.
- Reopen EPUBs on the last page read after following in-book links, and retain the three most recent Back destinations across closing, sleep, and KOReader sync. Transient footnote previews still return to their immediate reading page.
- On X4 Pro and Sticky, Library indexes up to 32,767 books instead of failing on cards with more than 4,096.
- On X3 and X4, Library also indexes up to 32,767 books. Sorting uses the SD card once a library outgrows a fixed memory buffer, so a large library uses no more memory than a small one.
- Keep EPUB text visible after changing TTF rendering options through the frontlight drawer settings.
- Preserve reading time already accumulated when turning off EPUB or XTC reading stats.
- Editing reading stats dates from the frontlight drawer or the XTC reader menu no longer counts the current session's reading time twice, and closing the drawer keeps this session's page turns and reading pace.
- EPUB text re-lays out after changing TTF rendering options from the frontlight drawer even when leaving with the Home/Reader shortcut.
- Support the second X4 Classic display panel variant.
- The frontlight drawer stays within the screen at large UI scales.
- Nested EPUB paragraphs and blocks keep inherited bold and italic styles.
- Sync Progress from the File Browser shows one loading notice and returns to the same folder and selection.
- Keep saved clock and date status-bar positions when the clock is temporarily unavailable at startup.
- Stay in Settings if there is not enough memory to open TTF Rendering.
- Translate month names in Library date headings and device dates.

### Security

- OPDS and download logs hide URL tokens, fragments, and embedded credentials.

## [v1.6.0] - 2026-09-21

### Added

- EPUBs with stable page numbers can jump directly to a specific stable page from the reader menu.
- Hidden folders can be created using the web file manager now when prefixed with a dot.
- Choose whole numbers, one decimal, or two decimals for the book progress percentage in status bar settings.
- Two-finger Screen Rotation can be turned off in Settings > Controls > Taps & Gestures on multi-touch devices.
- Go to % and Go to Stable Page use a numeric keypad for typing an exact destination, including decimal percentages. Touch devices use the keypad exclusively; button-only devices keep the slider by default and hold Confirm/Select to switch to the keypad.
- Files can be renamed from the File Browser action menu while keeping reading progress, bookmarks, clippings, and recent-book entries linked to the new name.
- Firmware builds can include only selected UI languages to reduce flash usage while preserving English fallback.

### Changed

- PNG, XTC, and image-dithering scratch buffers use fewer heap allocations to reduce fragmentation.
- The shared settings catalog keeps its initial allocation instead of retaining unused vector capacity.
- SPI SD-card transfers are batched through the ESP32 hardware FIFO for faster reads.
- SD-card font prewarming releases temporary lookup buffers before allocating large glyph bitmaps.
- UC8179 grayscale images use a slightly longer waveform for stronger midtone separation.
- EPUB image preparation writes extracted data in chunks and reuses two cached images on PSRAM readers.
- Font menus and the web portal use a persistent catalog that loads one family's details at a time, preventing crashes with larger font collections.
- Web portal pages reuse browser-cached content after checking for firmware updates.
- Rapid queued EPUB page turns defer text anti-aliasing and image loading until the final page, making intermediate turns faster.
- Grayscale sleep screen images use the panel's direct grayscale waveform where supported, which folds the base frame into the grayscale pass instead of refreshing the screen separately first.

### Fixed

- The web EPUB optimizer now accepts books that use standard Adobe or IDPF font obfuscation, while leaving DRM-protected books unchanged.
- Frontlight schedule time pickers now use the compact number keypad from Go To screens.
- X4 Classic's left/right tilt direction labels now match the physical page-turn direction.
- Touch keyboards no longer show button-only hold and navigation hints.
- The web settings page no longer offers the Up + Down shortcut on devices that cannot use it.
- OPDS Wi-Fi selection and search entry stay awake while the user is actively choosing or typing.
- USB Drive exits cleanly when a connected host is unplugged without ejecting first.
- EPUB ordered lists show numbers, respect marker-free styles, and retain their container indentation.
- EPUB chapter layout releases rebuildable font caches first, reducing low-memory failures on X3/X4.
- KOReader Sync uploads retain exact text-node positions, including zero offsets and UTF-8 text.
- Saved clipping highlights now retain Focus Reading's custom-font glyphs instead of showing replacement characters.
- EPUB dictionary lookup can select an individual part of a hyphenated word.
- Short Power-button frontlight and touchscreen shortcuts in EPUB books no longer run the configured long-press action.
- Silent restarts now preserve the frontlight state instead of applying wake or schedule settings.
- The Home button now returns from Status Bars to the previous menu instead of leaving the reader.
- OPDS book downloads can follow secure redirects without sharing catalog credentials with the download host.
- Larger EPUB stylesheets work on PSRAM readers, including rules that hide duplicate images.
- JPEG-heavy EPUBs can use PSRAM for decoding on supported readers, leaving internal memory available for reading.
- Importing CrossPoint settings preserves tap and swipe modes without carrying over a stale reader touchscreen lock.
- Saved clippings no longer highlight unrelated single words at page boundaries when matching text after a layout change.
- Quick Lock sleep now respects the configured short Power-button wake behavior.
- Quick Lock now clears when the device wakes after an automatic sleep timeout.
- EPUB content marked with the HTML hidden attribute no longer appears in the reader.
- EPUB paragraphs without source indentation no longer gain a synthetic first-line indent.
- End-of-book selection remains consistent during concurrent redraws.
- Image dithering reports low-memory failures instead of aborting during buffer allocation.
- The debugging monitor plots CrossInk heap and PSRAM logs separately; ZIP failures identify the affected EPUB entry.
- Many progressive JPEG images that store brightness and color in separate scans now render instead of appearing blank.
- PNG sleep overlays preserve four evenly spaced grayscale levels on supported displays.
- Exiting Calibre Wireless on X4 now returns Home with one clean screen refresh instead of repeated blank flashes.
- Manage Fonts no longer crashes after Wi-Fi connects on ESP32-S3 readers.
- Editing font settings from the top drawer's global settings within a book now applies those changes when no per-book font settings exist.
- Per-book reading stats now write to a backup file first.
- Paragraph-alignment previews remain available on text-heavy pages instead of disappearing when the preview sample is full.
- Quick Actions assignments stay visible in button-combo settings, and X4 Classic can use the Up + Down shortcut.
- Sync Progress from the reader menu opens KOReader setup when credentials have not been configured.
- Button-combo settings no longer offer Sleep because the same combo cannot wake the reader.
- EPUB variation selectors no longer appear as missing-glyph boxes after otherwise supported symbols.
- Cancelling Word Spacing on button readers no longer briefly changes the slider value.
- The File Browser now displays decomposed Hangul and accented filenames copied from macOS correctly.

## [v1.5.1] - 2026-09-10

### Added

- Xteink X4 Pro and X4 Classic support, including device-specific firmware and USB Drive access; X4 Pro also supports direct USB file transfers.
- The built-in EPUB optimizer can keep cover art in color while still resizing it to a reader-safe baseline JPEG.
- Custom BMP boot screens, selected in the File Browser or rotated from `/bootscreen` or `/.bootscreen`; sleep screens can also be selected from any folder.
- Quick Lock, assignable button combinations, and shortcuts for Previous Page and Nearby Position Sync. Quick Actions can also be assigned to Power + Up and X4 Pro Home-button gestures.
- Configurable touch page-turn gestures, pinch-to-resize text, two-finger rotation and swipe actions, and a tap-to-hide reader status bar.
- Selectable keyboard layouts, switchable from the keyboard's language key.
- Clippings from dictionary lookups on touch devices, plus selection of text inside EPUB tables.

### Changed

- Touch EPUB readers use a half-height, five-tab menu. Sticky opens the menu with a swipe up and book details with a swipe down; X4 Pro frontlight controls include reading stats and reader shortcuts.
- Screen margins have separate Top/Bottom and Left/Right controls, adjustable up to 200 pixels.
- Night Mode applies system-wide on ESP32-S3 devices; frontlit readers can disable periodic full-screen refreshes.
- Waking keeps the sleep screen visible until the reader or Home is ready, unless a custom boot screen is enabled.
- Font choices show available point sizes, Download Fonts replaces the font-manager label, and Wi-Fi passwords are visible during entry.
- Reader controls, shortcut pickers, touch targets, and File Browser settings are easier to reach; Book Options is last in the button reader menu.
- EPUB indexing, image decoding, fonts, and reading-state updates use fewer resources; the web optimizer prefers natural boundaries when splitting chapters.

### Removed

- The undocumented X4 Pro power-button double-click frontlight toggle.
- Built-in reader-font emoticons and hand gestures; SD-card fonts retain emoji fallback support.

### Fixed

- Clipping highlights stay aligned after font changes, retain multi-paragraph text, and remain readable in Dark Mode. Selection stays on its final page, and browsing saved clippings responds reliably.
- Dictionary lookup respects landscape controls and selected fonts, handles repeated lookups more reliably, and returns to the reader cleanly when dismissed.
- EPUB tables retain column widths and wrap long labels; mixed-direction text, Arabic/Persian shaping, ruby annotations, and footnote styling render correctly.
- EPUB contents links, split-chapter navigation, footnote resumes, and end-of-book exits preserve the intended reading position.
- Large EPUBs, image pages, and SD-font preparation recover more safely from limited memory and SD read errors.
- XTC/XTCH page turns no longer overlap, tables of contents show all entries, and covers retain their grayscale detail. TXT font-size controls and Home progress work reliably.
- Quick Resume, custom sleep images, transparent overlays, and X3/X4 wake refreshes avoid blank screens, grid artifacts, and lingering images.
- Long-press shortcuts no longer trigger an extra action on release; Quick Actions, Quick Lock, and Dark Mode shortcuts respond consistently.
- Touch scrolling, page gestures, font-download cancellation, and reader settings behave reliably across orientations and UI scales.
- KOReader Sync preserves orientation and settings, handles missing remote positions, and avoids repeated screen flashes during network transitions.
- Nearby sync, OPDS search, file listings, and image actions handle input and errors more reliably; Calibre Wireless shows the full IP address.
- S3 sleep, charger detection, and power-button wake behavior are more reliable. USB Drive recovers from storage failures, USB transfers avoid watchdog errors, and updates reject firmware for a different board.
- Book-specific settings stay separate from global defaults, and Recent Books and KOReader credentials survive network restarts.

## [v1.5.0] - 2026-08-08

### Added

- X4 Pro readers can lock the Home button while reading, with a Power-button shortcut to toggle it.
- End-of-book suggestions can now be opened directly by tapping their rows on touch devices.
- Quick Actions lets readers assign up to five favorite reader commands to one Power, Back, or Menu shortcut.

### Fixed

- EPUB tables now lay out a row at a time in both Incremental and Full Section indexing, keeping regular tables readable without whole-table buffering.
- Touch support for Seeed Studio Sticky
- Nearby File Transfer can send EPUB, TXT, XTC, XTCH, PNG, and BMP files directly between two CrossInk devices without a Wi-Fi network.
- Recent Books and image-file long-press actions can send files directly to a nearby CrossInk device.
- Dictionary lookup and lookup history
- EPUB books can use a dedicated SD-card dictionary font while keeping a different reader font.
- EPUB books can set a dedicated dictionary font size independently of the reader font size.
- Dictionary font and size defaults can be set globally from Settings > Reader > Font Options, with per-book choices still taking precedence.
- Reusable dictionary SD-font builder with IPA coverage and per-family ZIP packaging
- RTC-enabled devices can now choose the date format and numeric separator shown in headers from Settings > System > Device.
- The web EPUB optimizer now splits oversized chapters into memory-friendlier sections before sending them to the reader.
- Reader indexing can now use `Incremental` or `Full Section` mode globally or per book; changing modes keeps the current chapter readable and applies when the next chapter needs indexing.
- Look Up Word can now be assigned to short- and long-press Power button shortcuts.
- EPUB readers can now choose from five word-spacing levels, from normal through extra-wide.
- EPUB inline-image pages on X3 now use the grayscale-aware display base before the image grayscale overlay, reducing the moment where images appear too dark before settling.
- EPUB publisher small-caps styling now renders ASCII lowercase text as smaller capital letters without needing extra font files.
- When incremental EPUB indexing runs out of memory at the first unindexed page, the reader now silently restarts once and resumes the book with a fresh heap.

### Changed

- PSRAM-equipped readers now keep EPUB grayscale and image-cache working buffers in external memory, preserving more internal RAM for layout and reducing repeated SD reads on image pages.
- Reader font sizes now persist as actual point sizes, keeping the closest matching size when font families or installed files change.
- SD-card fonts now include the built-in reader fallback stack for common symbols, emoji, and selected CJK glyphs while retaining Noto Sans fallback coverage.
- Downloadable SD-card fonts are now rendered with the same darker anti-aliasing as the built-in reading fonts.
- Full-section EPUB indexing now prepares one-page chapters and direct jumps to a chapter's last page, while avoiding repeated checks after the next chapter is ready.
- EPUB grayscale rendering now reuses its 8 KB strip buffer across stable pages, reducing repeated heap allocation and release during long reading sessions.
- Reading progress is now saved in batches during ordinary page turns, immediately after layout changes, and when leaving a book, reducing repeated SD-card writes without carrying stale pagination into the next session.
- SD-card font discovery now waits until a custom font is selected or font settings are opened, reducing SD-card work during normal startup with built-in fonts.
- EPUB page turns using SD-card fonts now prepare the next page's glyphs while the reader is idle.
- Dictionary lookups now reuse open index files for stem matching, reducing repeated SD-card work after a miss.
- The web file manager now batches directory listings into fewer network packets, improving large-folder response time.
- Firmware releases now identify the supported device type: X3/X4 or Seeed Sticky.
- Image-heavy EPUB chapters now index by reading image headers first and extract each full image only when its page is shown.
- EPUB books with repeated byte-identical stylesheets now parse each unique stylesheet only once when building caches.
- SD-card fonts now reuse their page-sized glyph buffers, reducing heap fragmentation during long reading sessions.
- Firmware builds now prioritize usable heap over oversized system timer stacks and maximum WiFi throughput, leaving more memory for reading and network operations.
- Downloaded-font size range options now show their actual point-size ranges instead of firmware build names.
- KOReader Sync and authentication, OTA updates, and OPDS browsing now restart into a lightweight network mode that leaves reader and Home data unloaded, providing more contiguous memory for WiFi and secure connections.
- The web file manager can now delete non-empty folders recursively and, when hidden files are shown, remove hidden or system-managed SD card items after confirmation.
- SD-font, OPDS catalogs, and other unneeded settings now stay out of memory while reading unless their settings are open.
- EPUB books can now keep more saved clippings without loading every clipping's text into memory while reading.

### Removed

- The font download manager no longer offers a Download All action; fonts can still be downloaded individually or updated together.

### Fixed

- Book menu tab navigation, popup scrolling, customized Reading Stats hints, and short button presses after low-power mode now work reliably.
- Sleep screens now honor the current orientation, avoid X4 transition flashes, fall back to a valid wallpaper when needed, and handle low-memory image decoding without rebooting.
- Choosing Set Cover uses the selected image in place, and Home no longer repeatedly generates missing EPUB covers.
- Finished-book suggestions are now collected before an EPUB is moved to `/Read`.
- Manage Fonts now opens and scans large catalogs more safely on X3/X4, reports low-memory failures instead of restarting, and returns to Font Options when cancelled.
- Network screens refresh cleanly on X4; long errors wrap correctly; saved Wi-Fi networks and KOReader connections recover more reliably after restart or a missing address.
- Translated Wi-Fi and clock labels no longer truncate text or time values, and clock sync no longer risks a reboot while saving settings on memory-constrained X3/X4 devices.
- KOReader Sync no longer crashes during time setup, re-triggers while connecting, or loses precise EPUB positions; CrossPoint-only data stays on the official CrossPoint Sync server.
- Firmware updates reject images for the wrong chip family, and saved Wi-Fi settings safely handle concurrent access and corrupted values.
- EPUB opening, reflow, and background indexing now handle fragmented memory more safely, retry recoverable work, remain responsive to input and setting changes, and show useful errors instead of rebooting or silently returning Home.
- Low-memory EPUB grayscale and sleep rendering now fall back safely without leaving stale display content.
- Full-section indexing preserves more memory for large chapters and cancels speculative work on page turns, keeping the reader responsive.
- SD-card font and clipping work now release temporary data at the right time, preserving memory for reflow, dictionary use, covers, and thumbnails on X3/X4.
- EPUBs with book-specific built-in fonts no longer load an unnecessary global SD-card font, and custom fonts retain ligatures.
- EPUB styling choices apply before style caches load; CSS-heavy books use less temporary memory; and disabling Embedded Style consistently skips unused stylesheet work.
- EPUB layout now keeps CJK ruby and spaces, Russian paragraph continuations, Focus Reading, underline/strikethrough runs, and right-to-left text correct.
- EPUBs with flowing `<br> ` elements, image-led or decorative chapter headings, unsupported images, and dense final pages now lay out without excess gaps, clipping, dropped images, or misleading low-memory warnings.
- EPUB footnote and cross-reference previews now show complete notes, including targets in the middle of a paragraph.
- Saved EPUB positions, clipping highlights, and selections now stay accurate after font, orientation, or indexing changes; selections also remain readable in dark mode and on memory-tight pages.
- Dictionary misses can switch dictionaries without leaving the reader, and dictionary read failures now report an error instead of a false “not found.”
- Reader popups, KOReader Wi-Fi labels, Lyra battery headers, and the sleep message now remain correctly oriented and positioned.
- Manual refreshes preserve EPUB and TXT text anti-aliasing; XTC and XTCH status bars show the configured time-left estimate.
- Watchdog panics with captured diagnostics open crash reporting, while reset-only events return normally; power-button wake timing no longer depends on SD-card startup.
- The web file manager and uploads now handle simulator/device ports and stalled connections safely; unsupported settings stay hidden, and the optimizer removes empty chapter stubs without breaking table-of-contents links.

## [v1.4.0.1] - 2026-07-28

### Added

- Updates to support Xteink device detection so the correct display panel driver is used.

## [v1.4.0] - 2026-07-10

### Added

- Dashboard UI theme for the Home screen, showing the current book cover and reading stats.
- Nearby Position Sync for sending or applying the current EPUB position between two CrossInk devices over ESP-NOW.
- Web EPUB optimizer support for CrossInk location metadata, so optimized EPUBs can keep better progress and stable page numbers.
- Reading Stats support for XTC and XTCH books, including reader menus, Home and sleep screen stats, mark finished, delete stats, and preserving stats when clearing book caches.
- Web file manager image previews, so PNG, JPEG, BMP, GIF, and WebP files can be viewed inline before downloading.

### Changed

- Large EPUBs, SD-card font-heavy books, and cover thumbnails now open, index, and generate more reliably under low-memory conditions.
- Home and sleep screens now load more cover and thumbnail data only when needed, reducing reader startup work and reusing cached cover data where possible.
- Built-in reader font choices have been reduced to Lexend Deca and Bitter, reducing firmware size while keeping fallback glyph coverage.

### Removed

- Teensy firmware builds are no longer produced for releases or release candidates.

### Fixed

- EPUB render-mode and Safe Mode toast messages now clear reliably, even when the reader is low on memory.
- EPUB Reading Stats no longer drops unsaved page-turn counts after viewing the stats screen mid-session.
- KOSync is more reliable with many SD-card fonts installed, reducing low-memory failures during secure sync requests and uploads.
- Web file manager actions now handle filenames with special characters safely and reject unsafe rename characters before saving.
- Auto Turn interval settings and related action prompts opened from long-press shortcuts now stay open after releasing the shortcut button.
- EPUB footnote previews no longer show clipped status-bar labels or misleading reader progress indicators, and clipping selection now works from footnote previews.
- Font selection no longer reopens the font preview after choosing a font.
- EPUB chapters with stale publisher style data now rebuild it instead of opening without the book's styling.
- Large SD-card font EPUBs no longer overlap characters after font or line-spacing changes, and clipping selection can fall back to a built-in UI font when needed.
- EPUB cover and thumbnail generation is more reliable with custom SD-card fonts selected and optimized books under low-memory conditions.
- Web EPUB optimizer now preserves more PNG and SVG artwork on-device, including transparent PNGs, dividers, and images in malformed or XML-declared chapters.
- Unsupported SVG images in EPUB chapters are now skipped silently instead of triggering low-memory image warnings.
- Nearby Position Sync now silently restarts back into the reader after using ESP-NOW, matching other WiFi sync flows and reducing post-sync memory fragmentation.
- EPUB page cache loading now uses fewer small heap allocations, reducing fragmentation-related reader failures.
- EPUB grayscale page turns on X3 now use the grayscale-aware display base, reducing the moment where new text appears too dark before the anti-aliased overlay finishes.
- EPUB chapters with many inline anchors, footnote links, malformed XHTML, large publisher styles, or SD-card fonts are less likely to fail or get stuck on the indexing screen.
- EPUB opening and image rendering now recover from more low-memory conditions instead of rebooting, including landscape image pages and books that need lighter render modes.
- EPUB clipping selection now follows right-to-left line order when selecting Hebrew and other RTL text.
- Lyra Carousel no longer shows a blank carousel after returning from WiFi-related File Transfer screens and moving between the menu row and book row.
- Generated SD-card font packages now include the same core glyph coverage as built-in reader fonts.
- Manage Fonts no longer crashes while loading or reloading large SD-card font lists.
- Minimal Home no longer swaps to another recent book when returning from Settings when Back button is mapped to the first button.
- Cancelling a font download now stops on the first Cancel button press instead of needing several presses.
- The `Inverted` sleep cover filter now keeps book covers unchanged on Minimal and Dashboard sleep screens while switching the background to white.
- Rare EPUB open or thumbnail crashes during ZIP decompression are fixed.

## [v1.3.4] - 2026-06-24

### Added

- File Browser now indexes large SD-card folders so directories with many books can be browsed without loading every filename into memory at once.
- EPUB text clipping with saved highlights, clipping lists, and Kindle-style `/My Clippings.txt` export.
- `Create Clipping` is now available as a reader shortcut for short/long Power, long-press Menu, and long-press Back actions.
- Per-book EPUB options for font, layout, styling, reading aids, and render modes, including `CrossInk Default`, `Balanced`, and `Light` modes for difficult books.
- Arena allocator (`lib/Memory/Arena.h`) for burst-then-discard allocation patterns - reduces heap fragmentation during EPUB parsing and page layout over long reading sessions.
- Optimized EPUBs now store location metadata at `META-INF/x-locations.json`.
- X3 SD-card writes now use the RTC for file timestamps when the clock is available.

### Changed

- The EPUB reader menu now splits the growing menu into 3 screens, labels per-book settings as `Book Options`, and avoids showing duplicate `Orientation` controls.
- The `Inverted` sleep cover filter now flips Minimal and Reading Stats sleep screens to black text on a white background.

### Fixed

- Quick Resume no longer shows a blank page after EPUB next-chapter indexing.
- Calibre Wireless transfer status no longer stacks the last received-file message on top of the upload percentage.
- X3 Tilt Direction now labels left/right choices as `Left-Right` and `Right-Left`, with existing left/right preferences migrated to keep the same physical tilt behavior.
- EPUB layout now honors publisher page-break CSS, avoids stretching justified spaces before closing punctuation, and keeps large CSS rule sets in a smaller disk-backed lookup cache.
- EPUB first-open conversion now uses more compact OPF manifest lookups and streams cover-wrapper parsing to avoid large temporary heap buffers on books with huge manifests.
- EPUB chapters that run out of memory now retry with `Balanced`, `Light`, and final `Safe Mode` rendering before showing an error, apply the same fallbacks during next-chapter pre-indexing, and let book action menus reset a book's reader settings if Safe Mode still cannot open it.
- EPUB reader font-size changes now restore the current chapter position by content instead of jumping far backward after re-indexing.
- Reading Stats now use the reader's last live book time-left estimate instead of showing a separate fallback estimate.
- Per-book reading stats now migrate compatible legacy `stats.bin` files into the `stats_v5.bin` flow instead of resetting when only the old filename exists.
- Lyra Carousel Home menu rendering now avoids extra label allocations that could crash builds under low memory.
- Lyra Carousel Home cover refresh no longer risks a reboot when memory is tight after returning to or selecting a recent book.
- EPUB image-heavy chapters no longer risk a reboot while saving their reading cache under low memory.
- TXT readers now stay open when pressing a page-turn button at the end of the file.
- Long-press reader shortcuts that open another screen no longer close or confirm it again when releasing the shortcut button.
- RoundedRaff's header battery icon and percentage now sit lower to avoid clipping at the top edge.
- Lyra Carousel now keeps the Home header current when rendering the menu or restoring cached carousel frames, preventing stale battery and clock values while navigating between books.
- Web file manager multi-delete now handles larger selections without failing after a small batch.
- Portuguese EPUBs now use Portuguese hyphenation rules instead of leaving long words unhyphenated when Hyphenation is enabled.
- Progressive JPEG EPUB covers now render more smoothly in generated cover and thumbnail BMP assets.
- EPUB section layout now flushes long text runs earlier when Focus Reading or Guide Dots are enabled, reducing low-memory failures on difficult books.
- Footnotes in EPUBs with very large shared notes sections no longer cause long stalls when opened.
- Firmware updates now follow GitHub asset redirects before streaming the install.
- Tiled grayscale rendering now serializes display transfers on the shared SPI bus to avoid display glitches during SD activity.

## [v1.3.3] - 2026-06-13

### Added

- `File Browser Display` in `Settings >  System >  Files & Cache` for choosing one-line or two-line file browser rows across all themes, while preserving Minimal users' existing two-line display on upgrade.
- `Hide File Extension` in `Settings >  System >  Files & Cache` for expanding file-browser filenames by hiding the right-side extension label.
- Device Name in Settings > System > Device for customizing the KOReader Sync and Nearby Stats Sync device label.
- Additional shortcut options and new ability to add custom shortcuts for Long-press Back Action.
- Delete Reading Stats actions in the EPUB reader and book action menus for clearing one book's stats without deleting its cache.

### Changed

- CrossInk settings now save to `/.crosspoint/crossink-settings.json`, with a one-time fallback migration from `/.crosspoint/settings.json`, so switching between firmware builds is less likely to reset preferences.
- The X3 clock visibility setting is now phrased as `Hide Clock`, with existing `Show Clock` preferences migrated to the matching hide behavior.

### Fixed

- RoundedRaff's date shown in settings now sits lower on X3 devices instead of overlapping the battery.
- Clear Bookmark List now asks for confirmation before deleting a book's bookmarks.
- Clear Reading Cache now preserves per-book reading stats while continuing to leave all-time reading stats untouched.
- Moving finished EPUBs to `/Read` now consistently preserves reading progress, per-book stats, bookmarks, and resume state.
- Book settings option lists now return to the submenu they were opened from when pressing Back.
- Lyra Carousel now refreshes its cached Home icon row after OPDS, Reading Stats, or Bookmarks icons appear or disappear.
- KOReader Sync failure screens now wrap long error messages and shut down WiFi cleanly before returning to the book.
- Sleep Screen > Cover now generates the current book cover on demand instead of falling back to the dark sleep screen when the setting is changed after opening a book.
- File Browser now previews PNG images instead of trying to open them as EPUBs, and hides common macOS and Windows metadata files.
- File Browser now refreshes immediately after falling back to the root folder from a stale saved path.
- File Browser now stops loading oversized folders before low memory can crash the device and shows a memory error instead.
- TXT reader long-press Power page turns now work when Long Power Button is set to Page Turn.
- SD-card font read failures no longer risk a reboot while cleaning up the failed file read.
- Page Overlay sleep screens no longer force EPUB chapters to re-index after waking.
- Page Overlay sleep screens now use the current screen as the overlay background outside the reader instead of trying to rebuild a stale book page.

## [v1.3.2] - 2026-06-10

### Added

- Current date in the top-right Settings header on X3 devices.
- Dark Reader Mode for EPUB and TXT reading screens, plus shortcut actions for the power button and front-button long press.
- File Browser long-press folder action for choosing a custom sleep-image folder instead of only `/.sleep` or `/sleep`.
- Expanded X3 Reading Stats, including streaks, time charts, editable dates, all-time backups, reset controls, an idle-time threshold, and the `Minimal Stats` sleep screen.
- `Reset Reading Pace` in the EPUB reader menu when Time Left is enabled, for clearing only the time-left pace estimate while keeping book reading stats.

### Changed

- Display, Reader, and Controls settings now open list menus instead of cycling through options one by one.
- The X3 clock visibility setting is now phrased as `Hide Clock`, with existing `Show Clock` preferences migrated to the matching hide behavior.
- Reading time and time-left pace tracking now ignore page intervals longer than the configured idle-time threshold.
- Web portal pages now use shared templates, stylesheet, and logo assets, reducing on-device page size and improving browser caching.
- Already-cached EPUBs now open directly to the first page without an extra book-loading popup refresh.
- Reader font-size choices now show point sizes like `10 pt` instead of names like `Tiny`.

### Fixed

- Inverted reader menus now honor orientation-aware side-button navigation.
- EPUB book time-left estimates now wait for more session pace samples and use a progress-based floor after pace data exists, reducing swings from unusually short or long pages.
- Deleting an EPUB book cache now preserves that book's reading stats and pace data.
- X3 clock settings now have clearer UTC offset editing, and `Sync Date/Time` can use saved WiFi networks automatically.
- Home, Lyra Carousel, WiFi setup, and SD-card font flows now release memory more aggressively to avoid freezes or crashes on constrained builds.
- Vietnamese settings labels no longer show replacement diamonds after generated translation offsets shifted.
- KOReader Sync now lands correctly at chapter starts and shows more specific connection guidance.
- EPUB bookmarks saved under the old unstable path hash now show up again, including for books moved to `/Read`.
- SD-card font downloads now use versioned direct S3-hosted HTTP endpoints with CRC validation, avoiding GitHub release redirects and ESP32-C3 TLS stalls when loading the font catalog.
- EPUB text blocks now keep the book's alignment style when an inline image appears before the text.

## [v1.3.1] - 2026-05-28

### Added

- EPUB reading-position improvements, including bookmark anchors, bookmark preview snippets, and optional chapter/book time-left estimates.
- Nearby Reading Stats sync with separate totals for this device and all synced CrossInk readers.
- Per-server OPDS filename settings so downloaded books can use either Author - Title or Title - Author.
- EPUB render heap diagnostics that include the largest allocatable block, not just total free heap.

### Changed

- Moved the X3 reader clock into a new top-centered status bar and moved clock settings to Settings > System > Device.
- Reworked Display, Reader, Controls, in-reader options, and larger System settings groups so related options open as submenus.
- Improved OPDS and font download responsiveness by reducing progress-update overhead and temporarily disabling WiFi power saving during transfers.
- Book selection now shows a loading popup before EPUB indexing or cache loading begins.
- Delayed the automatic finished-book prompt until the reader leaves the chapter where they reach 99%.

### Fixed

- WiFi settings screen now keeps the displayed MAC address consistent with the router-visible WiFi address.
- Reader UI issues with inverted menu button hints, Lyra Carousel popups, and Auto Page Turn interval persistence.
- Web uploads and KOReader Sync progress saves now preserve progress, stats, settings, and valid resume data for refreshed book files.
- OPDS low-memory handling now shows a specific parser-buffer memory message and releases SD-card fonts before catalog loading.
- EPUB cache, CSS, table, SD-card font, and allocation failure paths now recover, retry, or stop cleanly under low memory instead of opening unstyled pages, failing unnecessarily, or risking a reboot.
- EPUB text with invisible word-joiner characters no longer shows replacement diamonds for missing font glyphs.
- Clarified the low-memory EPUB image warning so it says some or all images may be missing.

## [v1.3.0] - 2026-05-21

### Added

- Back/Cancel support while downloading books from OPDS catalogs.
- Recent Books long-press menu in both List and Grid views with delete, cache delete, completion, and remove-from-recents actions.
- Minimal sleep screen option that shows the current book cover and reading progress on a dark background.
- More detailed WiFi connection debug logs for scans, selected networks, status changes, disconnect reasons, and timeouts.
- 9pt `Itty Bitty` reader font size, plus build flags for omitting Itty Bitty and Large reader font assets in size-constrained firmware variants.
- In-reader confirmation message when a shortcut turns tilt-to-turn on or off.

### Fixed

- WiFi and OPDS connection-flow edge cases: manual Settings connections now show the connected status before continuing, copied or corrupted saved-password files are rejected before use, OPDS retries show loading before requests, and large OPDS feeds fail safely under low memory instead of rebooting.
- Reader and Home UI polish issues, including landscape status-bar settings, missing Vietnamese labels, File Browser and Lyra Carousel icon alignment, cover thumbnail artifacts, and duplicate Home progress/stat loading.
- EPUB cache and low-memory handling now use stable cache folder keys, migrate older cache folders where possible, rebuild stale section caches, lay out very long text blocks earlier, stream table fallback content when heap is tight, and clarify the warning text.
- Sleep-entry, network, and SD-card font download reliability improvements: cached sleep-screen assets are reused, OPDS pages idle normally after load, the X3 tilt sensor sleeps outside the reader, WiFi power saving is disabled during transfers, WebDAV stack usage is lower, longer stalls are tolerated, interrupted font files are retried, and active reader fonts are freed when needed.
- Remaining reader service edge cases, including an XTC chapter selector crash on memory-constrained builds, SD-card font size selection, SD-card font-size shortcuts skipping manually installed sizes, and KOReader Sync login compatibility with self-hosted servers that return valid JSON on success.

### Changed

- Modified upstream "page-as-sleep" behavior into a new `Sleep Screen >  Quick Resume` option, which also keeps `Quick Resume on Timeout` on, and renamed the timeout-only toggle.
- Improved reader and browser menu behavior by moving the Footnotes shortcut above Select Chapter, wrapping long book titles in action menus, and reducing progress-screen repaint work during OPDS and SD font downloads.

## [v1.2.11.1] - 2026-05-15

### Changed

- Removed Medium font size from `xlarge` build to get it below the size limit

### Fixed

- Lyra Carousel is now included by activating the build flag `DCROSSINK_ENABLE_LYRA_CAROUSEL=1`

---

## [v1.2.11] - 2026-05-14

### Added

- New personal theme: "Minimal"
- Custom sleep timer picker so `Time to Sleep` can be set from 1 to 30 minutes instead of cycling fixed presets.
- In-reader Controls shortcut for customizing buttons without leaving the book.
- Bookmark cleanup shortcuts: hold Select on a bookmark to delete it, or hold Open on a book in Bookmarks to clear that book's bookmark list.
- Confirmation message after deleting a book's cache from the reader or File Browser.
- File Browser long-press action for deleting an EPUB or XTC book's cache.
- Downloaded-font size range setting so SD-card fonts can use compact, default, or large point-size sets.
- File Browser long-press action for marking EPUB books as finished or unfinished.

### Changed

- Hardened deep sleep entry by shutting WiFi down before waiting for the power button to be released.
- Raised the web file-transfer filename limit from 100 to 150 bytes so longer uploaded filenames are preserved.
- Made the in-reader Reader Options menu include the same Reader settings and actions as Settings > Reader.
- Split SD-card font descriptions and supported languages into separate lines in the font download screen.

### Fixed

- Inline EPUB images no longer disappear in landscape when their bottom edge slightly overlaps the screen margin.
- Reduced unnecessary low-memory image suppression for JPEG-heavy EPUB chapters and added CSS heap diagnostics during chapter rebuilds.
- Allowed wider inline JPEG images in EPUBs to render when they still fit the total pixel and heap safety limits.
- SD-card font picker no longer reopens immediately after selecting a font from Settings > Reader > Font Family.
- In-reader font-size changes now work for SD-card fonts.
- In-reader SD-card font changes now rebuild the current EPUB page layout consistently.

## [v1.2.10] - 2026-05-11

### Added

- `Recent Books View` setting so the dedicated Recent Books screen can switch between the classic list and a 3x3 cover grid.
- More flexible reader controls, including orientation-aware front/side button settings, nav-only or all-button front inversion, tilt page turn shortcuts, and side-button long-press rotation actions.
- Per-session auto page turn interval picker with values from 5 to 120 seconds.
- File Browser Home/Back long-press action for toggling hidden files and folders.
- EPUB rendering and diagnostics improvements, including visible `<hr> ` separators and heap logs around section rebuilds, image extraction, page serialization, and sleep-cache rebuilds.
- Reader font coverage for block redactions, black-square ornaments, Greek category letters, and turned-comma punctuation (PR #104).
- Simulator tools for testing sleep/wake behavior and smoke-testing common screens and EPUB reader menus.

### Changed

- Reduced Controls settings section spacing so the grouped controls fit better on X3 screens.
- Made front reader long-press actions trigger when the hold delay is reached while normal page turns still trigger on release.
- Used the fast EPUB spine/TOC indexing path for books with 300+ spine entries so heavily split books build `book.bin` faster on first open.
- Allowed the web file manager and WebDAV to browse dot-prefixed hidden files when hidden files are enabled, matching the device file browser.

### Fixed

- Reader button and shortcut behavior, including X3 power-button wake filtering, folder delete long-press timing, and WiFi scan/connect screens that could not be exited while work was in progress.
- RoundedRaff home-menu, keyboard, and button-hint rendering issues so Settings remains reachable and compact labels no longer overlap or disappear.
- Font and glyph handling now reduces persistent SD-card font advance-cache memory, releases optional font caches before image extraction only when heap is tight, and shows a visible replacement symbol when compact UI fonts lack `U+FFFD`.
- KOReader Sync authentication diagnostics and an in-reader sync crash, including clearer handling when a server or proxy returns non-JSON content.
- EPUB text rendering for redactions, whitespace-only XHTML text nodes, simple black CSS span backgrounds, list bullets in `<li> <p> ...</p> </li> ` items, and very long base64-like text runs.
- EPUB image, thumbnail, and section-rebuild stability so image-heavy chapters use less temporary memory, scale images more reliably, avoid stale dimensions, and suppress optional image work earlier under heap pressure.
- EPUB low-memory and cache safety now skips optional next-chapter indexing and sleep-page cache rebuilds when heap is tight, fails safely with a malformed-book warning and Home exit path, rebuilds incompatible fork-written caches, and handles low-memory CSS parsing, truncated SD writes, invalid serialized strings, and failed temp-cache promotion.
- Home no longer crashes after clearing reading cache when the source EPUB cache is missing.
- Reader prewarm behavior now skips image decoding, keeps mixed-style font glyphs cached together, and avoids section rebuilds for render-quality-only option changes.
- Concurrent render/storage crashes are avoided by serializing `GfxRenderer` scratch-buffer access, shared SPI bus access, and failed SPI lock cleanup.
- Recent Books, EPUB/XTC thumbnail caches, deleted-folder metadata, and XTC cover scaling now keep cached book data in sync and grid covers fill their slots correctly.
- Simulator build configuration now lets SDL2 and simulator-provided network/OTA shims compile cleanly.

---

## [v1.2.9.1] - 2026-05-03

### Changed

- Cleaned up EPUB table rendering by removing synthetic row/cell labels and defaulting table cells to readable left alignment
- Allow simple EPUB tables with full-width note rows so a single `colspan` cell spanning the whole table no longer forces the entire table back to paragraph fallback

### Fixed

- Power-button shortcut conflicts outside the reader so reader-only actions fall back to `Confirm` while Sleep, Refresh, Screenshot, Sync Progress, and File Transfer remain real power actions.
- Potential crash when using `Go to %` in EPUBs.
- Potential crash when entering sleep with Page Overlay enabled if the cached EPUB page data is invalid.
