# CrossDeck — Shared Agent Guide

This is the single canonical repository instruction file for all AI coding agents
(Antigravity, Codex, Claude, Cursor, etc.) and human collaborators.

Project: Open-source Pocket E-Ink OS (built directly on CrossPoint Reader + FreeInk SDK) for ESP32-C3 and ESP32-S3 devices — combining EPUB reading with a Personal Hub, native Anki flashcards, 14-day Weather, sandboxed `wasm3` apps, ESP-NOW P2P games, and an offline Companion PWA.

## Architecture And Fast Navigation

Start narrow. Read the named entry point and its direct collaborators before
scanning a whole subsystem; `rg` exact symbols and `rg --files <directory>`
are the default discovery tools. The repository is intentionally split between
application policy here and reusable hardware/UI implementation in the nested
SDK.

| Area | Read first | Owns |
| --- | --- | --- |
| Boot/runtime | `src/main.cpp`, `src/CrossPointSettings.h`, `src/CrossPointState.h` | Hardware startup, app singletons, global input/power routing, resume and sleep policy. |
| Screen flow | `src/activities/Activity.h`, `src/activities/ActivityManager.{h,cpp}` | The activity stack, lifecycle, result callbacks, render scheduling, and top-level navigation factories. |
| Reading | `src/activities/reader/ReaderActivity.h`, the matching `EpubReaderActivity`, `TxtReaderActivity`, or `XtcReaderActivity` | Reader UI, controls, progress, dictionary/clipping flows, and format dispatch. |
| EPUB engine | `lib/Epub/Epub.{h,cpp}`, `lib/Epub/Epub/` | ZIP/OPF/HTML/CSS parsing, layout, page model, hyphenation, images, and SD cache serialization. |
| UI and input | `src/components/UITheme.{h,cpp}`, `src/MappedInputManager.{h,cpp}` | App theme policy, logical buttons/gestures, and app-specific touch components. |
| Apps & Hub | `src/apps/AppRegistry.{h,cpp}`, `src/apps/AppDrawerActivity.{h,cpp}`, `src/apps/WasmAppActivity.{h,cpp}`, `src/components/HubHomeUi.{h,cpp}` | Deck Home, built-in native apps/games, ESP-NOW P2P games, and sandboxed `wasm3` SD-card apps. |
| Hardware boundary | `lib/hal/` then `freeink-sdk/` | CrossPoint HAL wrappers; display, storage, input, power, and board drivers live in `freeink-sdk`. |
| Network and transfers | `src/activities/network/`, `src/network/CrossPointWebServer.{h,cpp}` | Wi-Fi flow, web/WebDAV/WebSocket transfer, OTA, Calibre, Nearby, and USB Drive activities. |
| Persistence | `lib/Serialization/`, `src/*Store.*`, `src/clippings/`, `docs/app-development.md` | Settings/session data plus per-feature SD stores (all update-persistent state lives on SD, never NVS/LittleFS); EPUB cache is a separate layout/cache concern. |

### Runtime Boundaries

- `main.cpp` owns the global `renderer`, `mappedInputManager`, and `activityManager`; it initializes the device and calls the activity loop.
- `ActivityManager` owns activities with `std::unique_ptr`, applies push/pop/replace changes on the main loop, and renders on a dedicated FreeRTOS task. Do not mutate activity stack or renderer state from arbitrary tasks; use its request/navigation APIs and `RenderLock` contract.
- Activities are foreground-only screen controllers. Put durable setup in `onEnter()`, release resources in `onExit()`, and use `startActivityForResult()`/`setResult()` for nested flows rather than hand-rolled global state.
- The app uses `SETTINGS` for persisted preferences and `APP_STATE` for persisted session/runtime context. Before adding another store or global, search these and the existing `*Store` classes.
- Readers own reader interaction and persistence coordination; `lib/Epub` owns content parsing/layout/cache data. Keep UI policy out of the EPUB library and reusable device behavior out of app activities.
- App code should use `lib/hal` and FreeInkUI-facing abstractions. Change `freeink-sdk` only when behavior is broadly hardware/UI reusable; a parent-repo change must also advance the submodule gitlink to integrate an SDK fix.

### Directory And Generated-Asset Map

- `src/activities/{boot_sleep,home,library,network,plugins,reader,settings,util}` and `src/activities/anki/`: screen controllers grouped by user flow.
- `src/apps/`: built-in CrossDeck apps, solo & ESP-NOW P2P games, App Drawer/Manager, and the `wasm3` WASM app runtime.
- `src/components/`: shared app UI, themes, touch helpers, and generated icon headers. `src/util/` holds app-domain helpers such as dictionaries, cache utilities, navigation, and string/layout helpers.
- `lib/EpdFont`, `lib/GfxRenderer`, `lib/FsHelpers`, `lib/Memory`, `lib/I18n`, `lib/Serialization`, `lib/TlsTrust`, `lib/Txt`, and `lib/Xtc` are focused local libraries. Prefer extending the closest existing library over adding a cross-cutting helper.
- `freeink-sdk/` is a submodule providing the FreeInkUI, HAL-backed device drivers, board profiles, and network primitives. Check its pinned SHA with `git submodule status` before diagnosing or claiming an SDK integration.
- `test/` is a native CMake/CTest suite with isolated unit-test folders plus `test/scripts/` Python and Node host regression tests (security hardening, portal XSS/pages, Companion PWA, Web Flasher, USB-Serial transfer, SD persistence policy).
- `src/network/html/` holds the editable flash-served web portal sources (`HomePage.html`, `FilesPage.html`, `SettingsPage.html`, `FontsPage.html`, `PluginsPage.html`, `RunnerPage.html`, `shared/Header.html.inc`, `shared/Footer.html.inc`, `assets/`, `js/`). `companion-app/` holds the offline Companion PWA, and `flasher/` holds the GitHub Pages Web Studio (Flasher + SD Manager).
- Do not edit generated outputs: `src/network/html/**/*.generated.h` (built at PlatformIO build time by `pre:scripts/build_html.py`), `lib/I18n/I18nKeys.h`, `I18nStrings.h`, and `I18nStrings.cpp` (from `pre:scripts/gen_i18n.py`), icon headers listed by `src/components/icons/*.manifest` (from `freeink-sdk/libs/assets/Icons/tools/gen_icons.py`), or EPUB hyphenation tries under `lib/Epub/Epub/hyphenation/generated/` (from `scripts/generate_hyphenation_trie.py`).

### Target Selection

- `default`: Xteink X3/X4 (unified), ESP32-C3, buttons, SPI SD, no touch/PSRAM/USB-MSC (uses `XUSB` USB-Serial transfer). Also `device_qa`, `slim`, `gh_release`, `gh_release_rc`.
- `sticky`: Seeed reTerminal Sticky, ESP32-S3, touch, SPI SD, PSRAM framebuffer.
- `x4pro`: Xteink X4 Pro, ESP32-S3, touch, frontlight, 1-bit SDMMC, PSRAM framebuffer, and USB Drive (`FREEINK_CAP_USB_MSC`).
- `x4c`: Xteink X4 Classic, ESP32-S3, buttons-only, 1-bit SDMMC, PSRAM framebuffer, USB Drive.
- Additional board environments in `platformio.ini`: `ws397` (Waveshare 3.97"), `metalio_eink4`, `papermono` (M5Stack Paper Mono), `eego_a4`, `picco` (BOOX Picco, uses `partitions_picco.csv`), and `onepage` (ESP32-C61, 2 MB PSRAM), each with `-gh_release` / `-gh_release_rc` variants.
- There are no PlatformIO simulator environments in `platformio.ini`; run host verification via the CMake/CTest suite in `test/` and host scripts in `test/scripts/`.
- `platformio.ini` is the capability-source build matrix. Read the matching environment's flags before adding `#if` branches; use `BoardConfig`/device capability helpers rather than duplicating macro checks in activities.

## Core Rules

- Role: Senior Embedded Systems Engineer for ESP-IDF / Arduino-ESP32 work.
- Support both constrained ESP32-C3 devices and PSRAM-equipped ESP32-S3 devices. Keep shared code safe for the C3 unless it is explicitly capability-gated; stability beats features.
- Cite file paths and line numbers before proposing non-trivial changes.
- Do not assume ESP-IDF or SDK API availability. Verify in `freeink-sdk/` or the live code.
- Do not claim performance or memory wins without explaining the mechanism, such as reduced heap churn, flash vs DRAM placement, or smaller stack use.
- Justify new heap allocations or explain why stack/static storage is not suitable.
- Explain fixes in plain language where possible, ideally in terms a Node / React developer would follow.
- After proposing or making a fix, say how to verify it on hardware.

## Repo Rules & Skills

- Detailed topic rules live under `.agents/rules/*.md` (indexed in `.agents/README.md`).
- Do not read every `.agents/skills/*/SKILL.md` at session start. Use this section as an index and read a local skill only when the task clearly matches its folder name or purpose.
- Current local skills under `.agents/skills/`:
  - `control-flow-clarity`: simplify confusing logic without behavior changes.
  - `firmware-handoff`: multi-axis review workflow after implementation and self-review.
  - `hal-and-abstractions`: HAL boundaries and platform abstraction work.
  - `heap-discipline`: memory allocation, lifetime, and fragmentation-sensitive work.
  - `refactor-for-review`: small refactors intended to reduce review risk.
  - `review-architecture`, `review-correctness`, `review-embedded`, `review-i18n-docs`: read-only review axes used by `firmware-handoff`.
  - `scope-discipline`: keep changes narrow and avoid unrelated cleanup.
- Treat these as task-specific playbooks layered on top of this guide. If a skill conflicts with this file, prefer `AGENTS.md` and note the conflict.

## Hardware Constraints

- ESP32-C3 targets (Xteink X3/X4): single-core RISC-V at 160 MHz, no PSRAM, and about 380 KB usable internal RAM.
- ESP32-S3R8 targets (Seeed reTerminal Sticky/Xteink X4 Pro): dual-core Xtensa at up to 240 MHz with 8 MB PSRAM. PSRAM is slower than internal DRAM and is not suitable for every DMA, ISR, or latency-sensitive buffer.
- Current displays use an 800x480 1-bit e-ink framebuffer: `800 * 480 / 8 = 48000` bytes. Use runtime renderer dimensions because orientation and future device profiles may differ.
- Use one framebuffer only. C3 targets keep it in internal RAM; current S3 targets place it in PSRAM via `FREEINK_FB_PSRAM`.
- Storage is exposed through SdFat, but the transport is device-specific (SPI SD on X3/X4/Sticky and SDMMC on X4 Pro). On real hardware, only one reader can hold a file open at a time.

## Resource Rules

1. Keep local stack usage small. Anything meaningfully larger than 256 bytes should be justified.
2. Avoid repeated heap churn in loops. Allocate once in `onEnter()`, reuse, and free in `onExit()`.
3. Large constant tables should be `static const` so they live in flash, not DRAM.
4. Avoid `std::string` and Arduino `String` in hot paths. Prefer `string_view`, `char[]`, and `snprintf`.
5. All user-facing UI strings must use `tr(STR_*)`. Logs may be hardcoded.
6. Prefer `constexpr` for compile-time constants.
7. Reserve `std::vector` capacity before push loops.
8. Debounce persistent writes. Do not write progress on every page turn.
9. `new` is not nothrow on ESP32. With exceptions disabled, bare `new` calls `abort()` on allocation failure instead of returning `nullptr`. Use `new (std::nothrow)` or `makeUniqueNoThrow<T>()` from `lib/Memory/Memory.h` for fallible allocations.
10. Prefer `makeUniqueNoThrow<T>()` / `makeUniqueNoThrow<T[]>()` for owned heap allocations so cleanup is automatic on early returns.
11. Use raw `malloc` or `new (std::nothrow)` only when a C or SDK API takes ownership; add a short comment explaining that ownership transfer.
12. Treat PSRAM as a device capability, not a universal assumption. Keep shared paths within C3 limits or gate S3-only allocations behind the relevant board/capability macro, and handle PSRAM allocation failure.

## HAL And Platform Rules

- Use HAL classes, not SDK classes, in app code.
- File I/O uses `HalFile` / `Storage` (`HalStorage`), not raw SdFat or Arduino `File`.
- Always close files explicitly before renaming, removing, or reopening the same path.
- Use `MappedInputManager::Button::*` enums (and `menuButton()` for 2D/tabbed app UIs) for button logic.

## Persistent Storage Policy (SD Card Only)

- **All user-facing and app state that must survive a firmware update, factory flash, or SD card move MUST live on the SD card** (`/.crosspoint/` for core OS/reader stores via `PersistableStore`, `/.crossink/` for Hub/native apps, `/.crossink/apps/<id>/data/` for WASM apps).
- **Never store user or app data in internal flash** (`Preferences`, `nvs_*`, `LittleFS`, `SPIFFS`, `EEPROM`, or `RTC_DATA_ATTR`). Internal flash is reserved strictly for the CI-allowlisted hardware-local/security/mmap-cache primitives (`HalGPIO`, `DeviceSecret`, `TrustedTime`, `FlashBlobCache`). Enforced by `test/scripts/test_sd_persistence_policy.py`.
- **Use crash-safe atomic writes:** `Storage.writeFile()` for JSON/text, or write `<path>.tmp` + `flush()` + `close()` + `Storage.replaceFile(tmp, dst)` (with `.bak` recovery on read) for binary/streamed files. See `docs/app-development.md`.

## C++ / Embedded Gotchas

- `string_view::data()` is not null-terminated. Do not pass it directly to C APIs.
- ISR handlers need `IRAM_ATTR`, and ISR-read data must be in DRAM, not flash-only storage.
- Never call `xSemaphoreTake()` from an ISR. Use ISR-safe give APIs.
- Do not cast unaligned `uint8_t*` data to wider pointer types. Use `memcpy`.
- No exceptions. No `abort()`. Log before returning failure.
- Avoid `std::function` in hot paths and library code; prefer function pointers or a small context/callback struct.
- Keep template use deliberate. If a template is needed in shared code, consider explicit instantiation in a `.cpp` file to avoid repeated binary growth.

## Error Handling

- Prefer `LOG_ERR(...)` plus `return false` for recoverable failures.
- Prefer `LOG_ERR(...)` plus a known fallback when the app can continue safely.
- Use `assert(false)` only for truly impossible fatal states.
- Use `ESP.restart()` only for intentional recovery flows, such as completing OTA.
- Always log before returning failure from allocation, file, parse, network, or hardware paths.

## Activity Lifecycle

- Activities are heap-allocated but owned by `ActivityManager` `std::unique_ptr`s; do not manually delete them.
- Allocate long-lived buffers and tasks in `onEnter()`.
- Free resources in reverse order in `onExit()`.
- Delete FreeRTOS tasks before the activity is destroyed.
- Close open file handles in `onExit()`.
- Typical task stacks:
  - 2048 bytes for simple rendering work
  - 4096 bytes for network or EPUB parsing work

## UI And Input

- Do not hardcode screen dimensions like `800` or `480`; use renderer dimensions and orientation helpers.
- Use `renderer.getOrientedViewableTRBL()` for layout that must stay inside usable bezel-safe bounds.
- Use logical `MappedInputManager::Button::*` values in activities; raw hardware button indices belong only in button-mapping code.
- Route UI drawing through `UITheme` / `GUI` where practical so fonts, spacing, and orientation behavior stay consistent.
- User-facing text must be translated with `tr(STR_*)`; logs can remain hardcoded.

## Build And Verification

- PlatformIO is the source of truth. Personal overrides belong in `platformio.local.ini`.
- Host environment may be macOS, Linux, WSL, or Windows Git Bash. Check `uname -s` before recommending platform-specific shell commands.
- Logging uses `LOG_INF`, `LOG_DBG`, and `LOG_ERR`.
- **Flash headroom budget (`default` / ESP32-C3):** `partitions.csv` allocates `0x640000` (6,553,600 B) per OTA app slot (`app0`/`app1`). `platformio.ini` sets `custom_firmware_min_free_bytes = 64K` (`65,536 B` minimum free headroom), enforced automatically by `post:scripts/check_firmware_size.py` (currently ~71 KB free on `main` for `default`). Watch binary size closely on C3 before adding code or assets.
- Common validation commands:
  - `pio run -e default` for the unified ESP32-C3 X3/X4 firmware.
  - `pio run -e sticky` for the ESP32-S3 Sticky firmware.
  - `pio run -e x4pro` for the ESP32-S3 X4 Pro firmware.
  - `cmake -S test -B build/test -G Ninja && cmake --build build/test && ctest --test-dir build/test --output-on-failure -LE fuzz -j` for native C++ unit tests.
  - `python3 test/scripts/test_security_hardening.py`, `node test/scripts/test_portal_xss.mjs`, `node test/scripts/test_portal_pages.mjs` (and sibling `test/scripts/*.{py,mjs}` checks run in `.github/workflows/ci.yml`).
  - `pio check -e default --fail-on-defect low --fail-on-defect medium --fail-on-defect high` for static analysis.
  - `find src lib include test -name "*.cpp" -o -name "*.h" | xargs clang-format -i` for formatting touched C++ files.
- For crash debugging, check serial logs, internal heap with `ESP.getFreeHeap()` and `ESP.getMaxAllocHeap()`, task stack high-water marks, and whether cache files need clearing. On S3 targets, also inspect PSRAM free space and largest allocatable block; abundant PSRAM does not prove that internal-RAM or DMA-capable allocations can succeed.
- Hardware verification should mention the concrete device path to test, expected UI/log behavior, and any cache reset needed.

## Generated Files

- Do not edit generated files directly.
- Web portal headers under `src/network/html/**/*.generated.h` are built automatically by `pre:scripts/build_html.py` from sources in `src/network/html/`: `HomePage.html`, `FilesPage.html`, `SettingsPage.html`, `FontsPage.html`, `PluginsPage.html`, `RunnerPage.html` (which inline `shared/Header.html.inc` and `shared/Footer.html.inc`), plus assets in `src/network/html/assets/` and scripts in `src/network/html/js/`. Edit the `src/network/html/` sources, never the generated headers.
- I18n generated files under `lib/I18n/` (`I18nKeys.h`, `I18nStrings.h`, `I18nStrings.cpp`) are built automatically by `pre:scripts/gen_i18n.py` from the per-language YAML files in `lib/I18n/translations/*.yaml` (with `english.yaml` as the reference). New English keys do not require community translations; missing keys fall back to English. See `docs/i18n.md`.
- Icon headers under `src/components/icons/` are generated from their `*.manifest` files with `freeink-sdk/libs/assets/Icons/tools/gen_icons.py` (see the command comment at the top of each `.manifest`; `scripts/convert_icon.py` converts single custom PNG/SVG icons). Hyphenation trie headers under `lib/Epub/Epub/hyphenation/generated/` are built via `scripts/generate_hyphenation_trie.py` / `scripts/update_hyphenation.sh`. Edit their source manifests/data and regenerate.

## Cache Format

- EPUB cache lives under `.crosspoint/epub_<hash>/`.
- If you change binary cache layouts, bump the format version first and document it in `docs/file-formats.md`.
- Cache identity is tied to the book path hash; moving or renaming a book creates a different cache.
- Clear the relevant `.crosspoint/epub_<hash>/` cache when testing EPUB parser, layout, image, or binary cache format changes that may otherwise reuse stale output.

## Multi-Agent & Collaborator Workflow

CrossDeck is actively developed by multiple collaborators running multiple parallel AI agents. Follow these rules on every task so humans and agents never overwrite each other's work or break `main`.

### 1. Trunk-Based Branching & Protected `main`

- **Never push directly to `main`** (except explicit maintainer hotfixes). Every change goes through a short-lived feature branch and Pull Request.
- **Branch naming:** `<owner>/<type>-<short-topic>` where `<type>` is `feat`, `fix`, `docs`, `refactor`, `test`, `perf`, `security`, or `chore`.
  - Examples: `scott/fix-wifi-reconnect`, `danny/feat-sim-p2p-udp`.
- **Commit messages:** `<type>: <short summary>` (or `<type>(<scope>): <short summary>`).
- **Merge strategy:** Rebase onto `origin/main` before marking a PR ready, ensure all `CrossDeck CI` jobs pass (including `default`, `x4pro`, and `sticky` builds plus the `scripts/check_firmware_size.py` OTA partition check), and **Squash and merge** into `main`. Delete merged branches immediately.
- **Do not commit** unless the user explicitly asks or committing is part of the workflow being run.
- Before staging, check `git status --short` and ensure ignored/local artifacts (`.pio/`, `compile_commands.json`, `platformio.local.ini`) are not staged.

### 2. Git Worktrees for Parallel Agents (1 Agent = 1 Worktree)

- **Never run two agents in the same working directory.** Concurrent agents sharing a checkout will collide on `git checkout`, staged hunks, and `.pio/` build directories.
- Keep your primary checkout (`CrossDeck/`) clean and parked on `main` (pull-only).
- Spawn an isolated sibling worktree per agent task using the helper script:
  ```bash
  ./scripts/new_worktree.sh <owner> <type> <short-topic>
  # Example: ./scripts/new_worktree.sh scott fix chess-cursor
  # Creates ../CrossDeck-wt/chess-cursor on branch scott/fix-chess-cursor
  ```
- **Submodule gotcha (`freeink-sdk/`):** `git worktree add` does **not** populate nested submodules automatically. `scripts/new_worktree.sh` runs `git submodule update --init --recursive --reference <main-repo>/freeink-sdk` for you; if creating a worktree manually, always run `git submodule update --init --recursive` before building.
- **Worktree lifecycle:** Do not switch branches inside an active agent worktree. Once the PR merges, remove the worktree to reclaim `.pio/` disk space (~0.5–1 GB each):
  ```bash
  git worktree remove ../CrossDeck-wt/<short-topic>
  git worktree prune
  ```

### 3. Live Coordination Between Collaborators & Agents

- **Check open PRs before editing:** At the start of a task, inspect open PRs (`gh pr list --state open --json number,title,headRefName,author`) so you do not refactor files another collaborator or agent is already modifying.
- **Open a Draft PR early:** For any task larger than a quick fix, push an initial commit and open a **Draft PR** right away. GitHub's open PR list acts as the shared ownership board across machines.
- **Keep scope tight:** One PR = one logical change. Avoid opportunistic formatting or unrelated cleanups outside the files your task owns.
- **Coordinate before touching "Hot Files":**
  - `platformio.ini` — `[env:default]` (`0x640000` OTA app slot, currently ~71 KB free on `main`) plus S3 envs (`x4pro`, `sticky`, etc.) enforce `custom_firmware_min_free_bytes = 64K` (`65,536 B` minimum headroom) via `post:scripts/check_firmware_size.py`. Check CI binary size before merging any feature that adds code or assets.
  - `src/SettingsList.h` & `src/SettingsList.cpp` — uses the streaming visitor `forEachBaseSetting()` / `countBaseSettings()` (verified by `test/scripts/test_web_settings_streaming.py`); keep board conditions fixed before settings load and put runtime hardware probes in `isHiddenOnDevice()`.
  - `src/CrossPointSettings.{h,cpp}` & `src/network/CrossPointWebServer.cpp` — high-traffic central files; prefer adding new self-contained helpers in `src/network/` or `src/util/` rather than growing monoliths.
  - `lib/I18n/translations/english.yaml` & `CHANGELOG.md` — add entries cleanly and expect to rebase if another PR merges first.
  - `freeink-sdk` submodule gitlink — only one PR at a time should advance the submodule pointer.
- **Generated files:** Edit source files only (`src/network/html/`, `lib/I18n/translations/`, `src/components/icons/`). Build-time headers (`scripts/build_html.py`, `scripts/gen_i18n.py`) are regenerated automatically during PlatformIO builds; for tracked/hosted outputs (`firebase/prepare_hosting.py`, icon headers, hyphenation tries), regenerate **after** rebasing onto `origin/main` so merge conflicts never happen in generated blobs.

### 4. Upstream & Conflict Resolution Hygiene

- Check `git status --short` before edits and before reporting results. Preserve unrelated user changes.
- When resolving merge, rebase, or cherry-pick conflicts, inspect the relevant commit messages for upstream PR references such as `#2608`. Open the PR in its source repository and read its description and changed files before resolving the conflict so the intended behavior is understood.
- Do not resolve conflicts by automatically keeping CrossDeck's current implementation or by discarding the upstream change wholesale. Preserve or adapt the upstream intent unless it is already fully implemented, would introduce a regression, or would substantially and unjustifiably change CrossDeck's UX or behavior. When rejecting an upstream change, state the concrete reason.
- If a referenced PR cannot be accessed, inspect the source commit diff and nearby history, then report that the PR intent could not be verified instead of guessing.

## Changelog

When new features are added or issues are fixed, make sure to add an entry to `CHANGELOG.md` with the user-facing description of the change. Types of changes should have their own section.

### Changelog Guiding Principles

- Changelogs are _for humans_, not machines.
- There should be an entry for every single version.
- The same types of changes should be grouped.
- Versions and sections should be linkable.
- The latest version comes first.
- The release date of each version is displayed.

### Types of Changelog Changes

- Added - for new features.
- Changed - for changes in existing functionality.
- Deprecated - for soon-to-be removed features.
- Removed - for now removed features.
- Fixed - for any bug fixes.
- Security - in case of vulnerabilities.
