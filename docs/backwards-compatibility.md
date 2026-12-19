# Backwards Compatibility & Non-Destructive Migration

CrossDeck is designed as a **safe, reversible drop-in firmware** for Xteink (X3, X4, X4 Pro) microSD cards that already contain libraries and data from **stock Licorice**, **upstream CrossPoint**, **CrossInk**, or other CrossPoint-based forks.

Flashing CrossDeck onto an existing SD card preserves books, reading positions, reading stats/streaks, bookmarks, clippings, custom fonts, sleep screens, plugins, and Wi-Fi/sync credentials — and lets you flash back to CrossPoint or Licorice without finding shared metadata stripped or broken.

---

## Pre-Migration Safety Snapshot

Before CrossDeck loads or upgrades any pre-existing `/.crosspoint/` files on first boot, `migrationBackup::ensurePreMigrationBackup()` (`src/util/MigrationBackup.cpp`) detects whether the SD card already holds upstream CrossPoint or fork metadata without a `crossdeckNavVersion` marker.

If so, CrossDeck creates a **one-time, verbatim snapshot** under `/.crossink/pre_migration_backup/` before modifying a single byte:

- `/.crosspoint/settings.json` → `/.crossink/pre_migration_backup/settings.json`
- `/.crosspoint/settings.bin` → `/.crossink/pre_migration_backup/settings.bin` (if present)
- `/.crosspoint/state.json` → `/.crossink/pre_migration_backup/state.json`
- `/.crosspoint/recent.json` → `/.crossink/pre_migration_backup/recent.json`
- `/.crosspoint/favorites.json` → `/.crossink/pre_migration_backup/favorites.json`
- `/.crosspoint/reading_sessions.jsonl` → `/.crossink/pre_migration_backup/reading_sessions.jsonl`
- `/.crossink/pre_migration_backup/manifest.json` + `.done` marker

Credential files (`wifi.json`, `koreader.json`, `opds.json`, `opds_tokens.json`, `lcp_passphrases.json`) are intentionally **not** duplicated into the backup folder and are never destructively overwritten.

Once `.done` is written, CrossDeck never overwrites your original pre-migration snapshot on subsequent boots.

---

## Compatibility Matrix

| Data Category | SD Card Path(s) | Stock Licorice | Upstream CrossPoint | CrossInk / Forks | Round-Trip & Rollback Guarantee |
|---|---|---|---|---|---|
| **Books & Comics** | `/`, `/Books`, `/Manga`, `/Documents`, arbitrary user folders (`.epub`, `.xtc`, `.xtch`, `.txt`, `.fb2`) | Indexed verbatim (excluding dotfolders & CrossDeck app folders `/quotes`, `/flashcards`, `/games`) | Indexed verbatim | Indexed verbatim | Original book files are never moved, renamed, or modified. |
| **Per-Book Progress** | `/.crosspoint/epub_<hash>/progress.bin`, `/.crosspoint/xtc_<hash>/progress.bin` | N/A (CrossDeck starts clean without touching Licorice files) | Compatible 4/6/10-byte EPUB & 4-byte XTC binary formats (`src/util/BookProgress.cpp`) | Compatible | Atomic `Storage.replaceFile()` writes + `.bak` fallback; readable by upstream CrossPoint. |
| **Settings** | `/.crosspoint/settings.json` | No file on card; first-boot wizard configures language & controls without touching books | Loaded, migrated, and **unknown upstream keys preserved** on save (`PersistableStore::preserveUnknownKeys`) | Loaded, unknown fork keys preserved, out-of-range enums safely clamped without `.corrupt` reset | Saving settings in CrossDeck preloads the existing JSON object before overlaying known keys, so unrecognized upstream/fork keys survive round-trips intact. |
| **App State** | `/.crosspoint/state.json` | N/A | Compatible; unknown top-level keys preserved on save | Compatible; unknown top-level keys preserved on save | Safe to revert to CrossPoint. |
| **Recents & Favorites** | `/.crosspoint/recent.json`, `/.crosspoint/favorites.json` | N/A | Compatible; unknown top-level keys preserved; hidden-folder books kept | Compatible | Atomic saves with `.bak` recovery. |
| **Reading Stats & Streaks** | `/.crosspoint/reading_sessions.jsonl`, `/.crosspoint/reading_sessions_sync.json` | N/A (can sync via CrossPoint Sync if linked) | Append-only JSONL streamed directly by `ReadingStats` without altering existing lines | Compatible | Original log snapshotted to `pre_migration_backup/`; existing history & streaks preserved verbatim. |
| **Bookmarks & Clippings** | `/.crosspoint/bookmarks/`, `/.crosspoint/clippings/` | N/A | Preserved & compatible | Preserved & compatible | Untouched unless edited by user. |
| **SD Fonts & Sleep Screens** | `/fonts`, `/.crosspoint/fonts`, `/sleep`, `/.crosspoint/sleep` | Discovered & preserved | Discovered & preserved | Discovered & preserved | Untouched on boot. |
| **CrossPoint SD Plugins** | `/plugins`, `/.crosspoint/plugins` (`src/util/PluginLocations.h`) | N/A | Auto-enabled when existing plugins are detected (`pluginsEnabled`) | Auto-enabled when detected | Untouched; never deleted. |
| **Credentials** | `/.crosspoint/wifi.json`, `koreader.json`, `opds.json`, `opds_tokens.json`, `lcp_passphrases.json` | N/A | Read & preserved; legacy plaintext/v1 secrets auto-upgrade cleanly on save without losing entries | Read & preserved | Protected from HTTP/WebDAV access (`ProtectedPaths`); never wiped on failed load (`loadFailed_` guard). |
| **CrossDeck App Data** | `/.crossink/*` (`todo.json`, `qr_wallet.json`, `anki/`, `freebooks/`, `neko/`, `wasm_kv/`, `pre_migration_backup/`) | Isolated from root library | Isolated from `/.crosspoint/` | Compatible with CrossInk v2.0 stores | Stored under `/.crossink/` so reverting to CrossPoint or Licorice simply ignores it. |

---

## First-Boot Behavior on Existing Cards

1. **Upstream CrossPoint / CrossInk SD card with `/.crosspoint/settings.json`:**
   - Pre-migration snapshot is captured once to `/.crossink/pre_migration_backup/`.
   - `setupCompleted` defaults to `1` when absent from upstream `settings.json`, so CrossDeck skips the first-boot Setup Wizard and boots straight into Home with your existing language, font, reader, Wi-Fi, and sync settings intact.
   - Out-of-range enum values or unknown keys from other forks clamp cleanly to safe defaults without triggering `.corrupt` quarantine.
   - Unknown upstream/fork keys are retained on every subsequent save.
2. **Existing CrossPoint SD card with `recent.json` / `state.json` / `reading_sessions.jsonl` (but no `settings.json`):**
   - Pre-migration snapshot is captured and `setupCompleted` is set to `1` so you land directly on Home with your library and history ready.
3. **Stock Licorice or fresh SD card (no `/.crosspoint/` metadata):**
   - No `pre_migration_backup/` clutter is created.
   - All existing books on the card are preserved and indexed cleanly.
   - The first-boot Setup Wizard runs once to pick language, button layout, keyboard style, and display mode without modifying any existing books or folders.

---

## Reverting to CrossPoint or Licorice

1. Flash your previous CrossPoint or stock Licorice firmware image as normal.
2. Because CrossDeck keeps its own app stores under `/.crossink/` and preserves unknown keys in `/.crosspoint/settings.json`, `state.json`, `recent.json`, and `favorites.json`, upstream CrossPoint can boot directly off the same SD card.
3. If you ever want to restore the exact pre-CrossDeck byte-for-byte metadata files, copy the files from `/.crossink/pre_migration_backup/` back into `/.crosspoint/`.
