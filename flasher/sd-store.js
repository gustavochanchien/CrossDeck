// CrossDeck SD Card App & Data Store
// Pure client-side storage layer compatible with the browser File System Access API
// (window.showDirectoryPicker), WebSerial USB-C bridge (WebSerialFsAdapter), and an
// in-memory adapter (for demo mode and Node unit tests).
// Every path and JSON schema matches the CrossDeck C++ firmware exactly.

import { UsbProtocolError, UsbSerialClient, WebSerialFsAdapter } from "./usb-serial-fs.js";
export { UsbProtocolError, UsbSerialClient, WebSerialFsAdapter };

export const WASM_MIN_BYTES = 8;
export const WASM_MAX_BYTES = 65536;
export const WASM_MAX_KV_BYTES = 4096;
export const MAX_TODO_ITEMS = 64;
export const MAX_QR_ITEMS = 40;
export const MAX_QR_PAYLOAD_BYTES = 512;
export const BACKUP_FORMAT_V1 = "crossdeck-sd-backup-v1";
export const BACKUP_FORMAT_V2 = "crossdeck-sd-backup-v2";
export const BACKUP_FORMAT = BACKUP_FORMAT_V2;
export const SUPPORTED_BACKUP_FORMATS = new Set([BACKUP_FORMAT_V1, BACKUP_FORMAT_V2]);

export const XTAPP_LOCKSCREEN_PATH = "/.crosspoint/xtapp_lockscreen.json";
export const SLEEP_SCREEN_DASHBOARD = 9;
export const LICORICE_BASE_URL =
  "https://raw.githubusercontent.com/omer-faruq-xteink/touch-licorice-apps/main/apps/";
export const CROSSDECK_APPS_BASE_URL =
  "https://raw.githubusercontent.com/gustavochanchien/crossdeck-apps/main/apps/";

export const CROSSDECK_XTAPPS = [
  {
    id: "magic8ball",
    name: "Magic 8-Ball",
    category: "CrossDeck",
    subtitle: "Shake or tap to ask fate (classic 20 answers)",
    lockscreen: false,
    baseUrl: CROSSDECK_APPS_BASE_URL,
    files: ["manifest.json", "index.lua"],
  },
];

const LITCLOCK_HOUR_FILES = Array.from({ length: 24 }, (_, h) => `data/h${String(h).padStart(2, "0")}.txt`);

export const LICORICE_XTAPPS = [
  {
    id: "game2048",
    name: "2048",
    category: "Games",
    subtitle: "Classic 4x4 sliding tile puzzle",
    lockscreen: false,
    files: ["manifest.json", "index.lua"],
  },
  {
    id: "minesweeper",
    name: "Minesweeper",
    category: "Games",
    subtitle: "Minefield logic puzzle",
    lockscreen: false,
    files: ["manifest.json", "index.lua"],
  },
  {
    id: "lightsout",
    name: "Lights Out",
    category: "Games",
    subtitle: "5x5 toggle grid puzzle",
    lockscreen: false,
    files: ["manifest.json", "index.lua"],
  },
  {
    id: "slidepuzzle",
    name: "Slide Puzzle",
    category: "Games",
    subtitle: "15-tile sliding puzzle",
    lockscreen: false,
    files: ["manifest.json", "index.lua"],
  },
  {
    id: "sudoku",
    name: "Sudoku",
    category: "Games",
    subtitle: "4 difficulty packs included",
    lockscreen: false,
    files: ["manifest.json", "index.lua", "data/easy.txt", "data/medium.txt", "data/hard.txt", "data/diabolical.txt"],
  },
  {
    id: "chess",
    name: "Chess",
    category: "Games",
    subtitle: "Mate puzzles & chess engine",
    lockscreen: false,
    files: [
      "manifest.json",
      "index.lua",
      "data/mate1.txt",
      "data/mate2.txt",
      "data/easy.txt",
      "data/medium.txt",
      "data/hard.txt",
      "data/expert.txt",
    ],
  },
  {
    id: "wordclock",
    name: "Word Clock",
    category: "Lockscreen",
    subtitle: "Typographic word clock",
    lockscreen: true,
    files: ["manifest.json", "index.lua", "lockscreen.lua"],
  },
  {
    id: "litclock",
    name: "Literary Clock",
    category: "Lockscreen",
    subtitle: "Book quotes for every minute of the day",
    lockscreen: true,
    files: ["manifest.json", "index.lua", "lockscreen.lua", ...LITCLOCK_HOUR_FILES],
  },
  {
    id: "weather",
    name: "Weather",
    category: "Lockscreen",
    subtitle: "Forecast & live weather lockscreen",
    lockscreen: true,
    files: ["manifest.json", "index.lua", "lockscreen.lua"],
  },
  {
    id: "notes",
    name: "Notes",
    category: "Lockscreen",
    subtitle: "Quick notes & lockscreen sticky",
    lockscreen: true,
    files: ["manifest.json", "index.lua", "lockscreen.lua"],
  },
  {
    id: "tasks",
    name: "Tasks",
    category: "Lockscreen",
    subtitle: "Checklist & lockscreen tasks",
    lockscreen: true,
    files: ["manifest.json", "index.lua", "lockscreen.lua", "lib/remote.lua"],
  },
  {
    id: "xkcd",
    name: "XKCD",
    category: "Lockscreen",
    subtitle: "Daily XKCD comic viewer & lockscreen",
    lockscreen: true,
    files: ["manifest.json", "index.lua", "lockscreen.lua"],
  },
];

export class CorruptStoreError extends Error {
  constructor(path, reason) {
    super(`Refusing to overwrite unreadable file ${path}: ${reason}`);
    this.name = "CorruptStoreError";
    this.path = path;
    this.reason = reason;
  }
}

function isNotFoundError(err) {
  return Boolean(err && (err.name === "NotFoundError" || err.code === "ENOENT"));
}

export const BUILTIN_APPS = [
  { id: "anki", name: "Anki", subtitle: "Spaced-repetition flashcards", category: "study" },
  { id: "todo", name: "To-Do List", subtitle: "Tasks synced with your phone", category: "tools" },
  { id: "qr_wallet", name: "QR Wallet", subtitle: "Saved links, Wi-Fi & passes", category: "tools" },
  { id: "daily_quotes", name: "Daily Quotes", subtitle: "Quotes, words & med terms", category: "study" },
  { id: "neko_lite", name: "Neko-Lite", subtitle: "MangaDex downloader & reader", category: "study" },
  { id: "calculator", name: "Calculator", subtitle: "Scientific math & history tape", category: "tools" },
  { id: "magic_8ball", name: "Magic 8-Ball", subtitle: "Shake X3 or tap to ask fate", category: "games" },
  { id: "display_bench", name: "Display Bench", subtitle: "Refresh, grayscale & diagnostics", category: "tools" },
  { id: "minesweeper", name: "Minesweeper", subtitle: "Classic puzzle with best times", category: "games" },
  { id: "zmachine", name: "Interactive Fiction", subtitle: "Hitchhiker's & /games .z3/.z5", category: "games" },
  { id: "tictactoe", name: "Tic-Tac-Toe", subtitle: "Solo AI, Pass & Play & P2P", category: "games" },
  { id: "mastermind", name: "Code Breaker", subtitle: "Guess the 4-symbol sequence", category: "games" },
  { id: "battleship", name: "Battleship", subtitle: "8x8 naval duel · AI & P2P", category: "games" },
  { id: "chess", name: "Chess", subtitle: "Full rules · 2-ply AI & P2P", category: "games" },
];

export const BUILTIN_APP_IDS = new Set(BUILTIN_APPS.map((a) => a.id));

// Matches CrossPointSettings::FRONT_BUTTON_PRESET in src/CrossPointSettings.h
export const FRONT_BUTTON_PRESETS = [
  { id: 0, label: "Left / Sel / Back / Right (CrossDeck Default)", left: 0, confirm: 1, back: 2, right: 3 },
  { id: 1, label: "Left / Back / Sel / Right", left: 0, back: 1, confirm: 2, right: 3 },
  { id: 2, label: "Back / Sel / Left / Right (CrossPoint Classic)", back: 0, confirm: 1, left: 2, right: 3 },
  { id: 3, label: "Left / Right / Back / Sel", left: 0, right: 1, back: 2, confirm: 3 },
  { id: 4, label: "Back / Sel / Right / Left", back: 0, confirm: 1, right: 2, left: 3 },
];

export const MENU_NAV_AXIS_OPTIONS = [
  { value: 0, label: "Auto (L/R on X3, U/D on X4)" },
  { value: 1, label: "Left / Right" },
  { value: 2, label: "Up / Down" },
];

export const UI_THEME_OPTIONS = [
  { value: 5, label: "Personal Hub (CrossDeck Default)" },
  { value: 0, label: "Classic" },
  { value: 1, label: "Lyra" },
  { value: 2, label: "Lyra 3 Covers" },
  { value: 3, label: "RoundedRaff" },
  { value: 4, label: "Cover Grid (PSRAM)" },
];

export const REFRESH_FREQ_OPTIONS = [
  { value: 0, label: "Every 1 page" },
  { value: 1, label: "Every 5 pages" },
  { value: 2, label: "Every 10 pages" },
  { value: 3, label: "Every 15 pages (Default)" },
  { value: 4, label: "Every 30 pages" },
  { value: 5, label: "Never" },
];

const CORE_JSON_BACKUP_PATHS = [
  "/.crosspoint/settings.json",
  "/.crosspoint/state.json",
  "/.crosspoint/recent.json",
  "/.crosspoint/favorites.json",
  "/.crosspoint/xtapp_lockscreen.json",
  "/.crossink/apps.json",
  "/.crossink/app_controls.json",
  "/.crossink/todos.json",
  "/.crossink/qr_wallet.json",
  "/.crossink/daily_quotes.json",
  "/.crossink/minesweeper_best.json",
  "/.crossink/weather.json",
  "/.crossink/freebooks/starred.json",
  "/.crossink/anki/decks.json",
  "/.crossink/anki/stats.json",
  "/.crossink/anki/sd_imports.json",
];

const READING_HISTORY_EXACT_PATHS = [
  "/.crosspoint/reading_sessions.jsonl",
  "/.crosspoint/reading_sessions_sync.json",
];

const CREDENTIAL_BACKUP_PATHS = [
  "/.crosspoint/wifi.json",
  "/.crosspoint/koreader.json",
  "/.crosspoint/opds.json",
  "/.crosspoint/opds_tokens.json",
  "/.crosspoint/lcp_passphrases.json",
  "/.crosspoint/lcp_device.json",
  "/.crossink/freebooks/config.json",
];

const PLUGIN_ROOT_DIRS = ["/.crosspoint/plugins", "/plugins", "/.plugins"];
const ALLOWED_EXACT_BACKUP_PATHS = new Set([
  ...CORE_JSON_BACKUP_PATHS,
  ...READING_HISTORY_EXACT_PATHS,
  ...CREDENTIAL_BACKUP_PATHS,
]);
const CREDENTIAL_EXACT_SET = new Set(CREDENTIAL_BACKUP_PATHS);

export function isPluginCredentialPath(path) {
  const norm = normalizePath(path);
  if (!/^\/(?:\.crosspoint\/plugins|plugins|\.plugins)\/.+/.test(norm)) return false;
  const base = norm.split("/").pop() || "";
  return /(?:token|secret|cred|password|key)/i.test(base) || /^auth\.json$/i.test(base);
}

export function classifyBackupFilePath(path) {
  const norm = normalizePath(path);
  if (CREDENTIAL_EXACT_SET.has(norm) || isPluginCredentialPath(norm)) return "credentials";
  if (norm === "/.crosspoint/reading_sessions.jsonl" || norm === "/.crosspoint/reading_sessions_sync.json") {
    return "readingSessions";
  }
  if (/^\/\.crosspoint\/bookmarks\/.+/.test(norm)) return "bookmarks";
  if (/^\/\.crosspoint\/clippings\/.+/.test(norm)) return "clippings";
  if (/^\/\.crosspoint\/(?:epub|xtc|txt|fb2)_[^/]+\/progress\.bin$/.test(norm)) return "progress";
  if (/^\/(?:\.crosspoint\/plugins|plugins|\.plugins)\/.+/.test(norm)) return "plugins";
  if (/^\/(?!\.crosspoint\/|\.crossink\/).+\.meta\.json$/i.test(norm)) return "sidecars";
  if (ALLOWED_EXACT_BACKUP_PATHS.has(norm) || /^\/\.crossink\/anki\/[^/]+\.(?:json|jsonl)$/.test(norm)) {
    return "core";
  }
  return null;
}

export function isAllowedBackupFilePath(path) {
  return classifyBackupFilePath(path) !== null;
}

function isLikelyTextBackupPath(path) {
  return /\.(?:json|jsonl|txt|lua|md|cfg|ini|toml|yaml|yml|xml|html|css|js|csv|tsv)$/i.test(path);
}

// --- Path & ID sanitization (matches C++ AppStore / TodoStore / QrWalletStore) ---

export function normalizePath(path) {
  const parts = String(path || "")
    .replace(/\\/g, "/")
    .split("/")
    .filter((seg) => seg.length > 0 && seg !== ".");
  for (const seg of parts) {
    if (seg === "..") {
      throw new Error(`Invalid path traversal segment in "${path}"`);
    }
  }
  return "/" + parts.join("/");
}

export function splitPath(path) {
  const norm = normalizePath(path);
  return norm === "/" ? [] : norm.slice(1).split("/");
}

export function sanitizeAppId(raw) {
  let out = "";
  let lastSep = false;
  for (const ch of String(raw || "")) {
    if (/^[a-zA-Z0-9]$/.test(ch)) {
      out += ch.toLowerCase();
      lastSep = false;
    } else if (ch === "-" || ch === "_") {
      if (out.length > 0 && !lastSep) {
        out += ch;
        lastSep = true;
      }
    } else if (out.length > 0 && !lastSep) {
      out += "_";
      lastSep = true;
    }
    if (out.length >= 36) break;
  }
  out = out.replace(/[_-]+$/, "");
  return out || "app";
}

export function sanitizeXtAppId(raw) {
  let out = "";
  for (const ch of String(raw || "")) {
    if (/^[a-zA-Z0-9._-]$/.test(ch)) {
      if (out.length === 0 && ch === ".") continue;
      out += ch.toLowerCase();
    }
    if (out.length >= 48) break;
  }
  out = out.replace(/\.+$/, "");
  return out;
}

export function isSafeXtRelativePath(relPath) {
  if (typeof relPath !== "string" || relPath.length === 0 || relPath.length > 160) return false;
  if (relPath.startsWith("/") || relPath.startsWith("\\")) return false;
  const segments = relPath.split("/");
  for (const seg of segments) {
    if (!seg || seg === "." || seg === "..") return false;
    for (let i = 0; i < seg.length; i++) {
      const code = seg.charCodeAt(i);
      if (code < 0x20 || code === 0x7f || seg[i] === "\\" || seg[i] === ":") return false;
    }
  }
  return true;
}

export function sanitizeKvKey(rawKey) {
  let out = "";
  for (const ch of String(rawKey || "")) {
    if (/^[a-zA-Z0-9_.-]$/.test(ch)) {
      if (out.length === 0 && ch === ".") continue;
      out += ch.toLowerCase();
    }
    if (out.length >= 32) break;
  }
  return out || "state";
}

export function sanitizeTodoId(raw) {
  let out = "";
  for (const ch of String(raw || "")) {
    if (/^[a-zA-Z0-9_-]$/.test(ch)) out += ch.toLowerCase();
    if (out.length >= 32) break;
  }
  return out || `t_${Date.now().toString(36)}`;
}

export function sanitizeQrId(raw) {
  let out = "";
  let lastSep = false;
  for (const ch of String(raw || "")) {
    if (/^[a-zA-Z0-9]$/.test(ch)) {
      out += ch.toLowerCase();
      lastSep = false;
    } else if (ch === "-" || ch === "_") {
      if (out.length > 0 && !lastSep) {
        out += ch;
        lastSep = true;
      }
    } else if (out.length > 0 && !lastSep) {
      out += "_";
      lastSep = true;
    }
    if (out.length >= 32) break;
  }
  out = out.replace(/[_-]+$/, "");
  return out || "qr";
}

export function isSafeRelativeFile(name) {
  if (typeof name !== "string" || name.length === 0 || name.length > 64) return false;
  if (name[0] === "/" || name[0] === ".") return false;
  for (let i = 0; i < name.length; i++) {
    const code = name.charCodeAt(i);
    if (name[i] === "/" || name[i] === "\\" || name[i] === ":" || code < 0x20) return false;
  }
  return true;
}

export function sanitizeUploadFilename(name) {
  const base = String(name || "")
    .replace(/\\/g, "/")
    .split("/")
    .pop()
    .replace(/[\x00-\x1f<>:"|?*]/g, "_")
    .trim();
  if (!base || base === "." || base === "..") return "file.bin";
  return base.slice(0, 120);
}

export function formatWifiQrPayload(ssid, password = "", auth = "WPA") {
  const esc = (s) => String(s || "").replace(/([\\;,:"])/g, "\\$1");
  const sec = password ? (auth || "WPA") : "nopass";
  return `WIFI:T:${sec};S:${esc(ssid)};P:${esc(password)};;`;
}

export function validateWasmBinary(bytes) {
  if (!(bytes instanceof Uint8Array)) {
    return { ok: false, error: "WASM binary must be a Uint8Array." };
  }
  if (bytes.length < WASM_MIN_BYTES) {
    return { ok: false, error: `WASM binary is too small (${bytes.length} bytes; min ${WASM_MIN_BYTES} bytes).` };
  }
  if (bytes.length > WASM_MAX_BYTES) {
    return { ok: false, error: `WASM binary exceeds CrossDeck's 64 KB limit (${bytes.length} bytes).` };
  }
  if (bytes[0] !== 0x00 || bytes[1] !== 0x61 || bytes[2] !== 0x73 || bytes[3] !== 0x6d) {
    return { ok: false, error: "Invalid WebAssembly file: missing \\0asm magic header." };
  }
  return { ok: true };
}

export function detectFrontButtonPreset(settings) {
  const left = settings?.frontButtonLeft ?? 0;
  const confirm = settings?.frontButtonConfirm ?? 1;
  const back = settings?.frontButtonBack ?? 2;
  const right = settings?.frontButtonRight ?? 3;
  const found = FRONT_BUTTON_PRESETS.find(
    (p) => p.left === left && p.back === back && p.confirm === confirm && p.right === right
  );
  return found ? found.id : 5; // 5 = PRESET_CUSTOM
}

export function applyFrontButtonPreset(settings, presetId) {
  const preset = FRONT_BUTTON_PRESETS.find((p) => p.id === Number(presetId));
  const next = { ...(settings || {}) };
  if (preset) {
    next.frontButtonLeft = preset.left;
    next.frontButtonBack = preset.back;
    next.frontButtonConfirm = preset.confirm;
    next.frontButtonRight = preset.right;
  }
  next.crossdeckNavVersion = 2;
  return next;
}

// --- Base64 helpers (works in both Browser and Node without Buffer assumptions) ---

export function bytesToBase64(bytes) {
  let binary = "";
  const chunk = 0x8000;
  for (let i = 0; i < bytes.length; i += chunk) {
    binary += String.fromCharCode(...bytes.subarray(i, i + chunk));
  }
  return btoa(binary);
}

export function base64ToBytes(b64) {
  const binary = atob(String(b64 || ""));
  const out = new Uint8Array(binary.length);
  for (let i = 0; i < binary.length; i++) out[i] = binary.charCodeAt(i);
  return out;
}

// --- Filesystem Adapters ---

export class MemoryDirectoryAdapter {
  constructor(name = "CrossDeck-Demo-SD") {
    this.name = name;
    this.isDemo = true;
    this.files = new Map(); // normalized path -> Uint8Array
    this.dirs = new Set(["/"]);
  }

  _ensureParents(normPath) {
    const parts = splitPath(normPath);
    let cur = "";
    for (let i = 0; i < parts.length - 1; i++) {
      cur += "/" + parts[i];
      this.dirs.add(cur);
    }
  }

  async ensureDir(dirPath) {
    const norm = normalizePath(dirPath);
    const parts = splitPath(norm);
    let cur = "";
    for (const part of parts) {
      cur += "/" + part;
      this.dirs.add(cur);
    }
  }

  async exists(path) {
    const norm = normalizePath(path);
    return this.files.has(norm) || this.dirs.has(norm);
  }

  async readBytes(path) {
    const norm = normalizePath(path);
    const data = this.files.get(norm);
    return data ? new Uint8Array(data) : null;
  }

  async readText(path) {
    const bytes = await this.readBytes(path);
    if (!bytes) return null;
    return new TextDecoder().decode(bytes);
  }

  async writeBytes(path, bytes) {
    const norm = normalizePath(path);
    this._ensureParents(norm);
    this.files.set(norm, new Uint8Array(bytes));
  }

  async writeText(path, text) {
    await this.writeBytes(path, new TextEncoder().encode(String(text)));
  }

  async listDir(dirPath) {
    const norm = normalizePath(dirPath);
    if (!this.dirs.has(norm)) return [];
    const prefix = norm === "/" ? "/" : norm + "/";
    const seen = new Map();
    for (const d of this.dirs) {
      if (d === norm || !d.startsWith(prefix)) continue;
      const rest = d.slice(prefix.length);
      if (!rest.includes("/")) {
        seen.set(rest, { name: rest, kind: "directory", path: d, size: 0 });
      }
    }
    for (const [f, bytes] of this.files.entries()) {
      if (!f.startsWith(prefix)) continue;
      const rest = f.slice(prefix.length);
      if (!rest.includes("/")) {
        seen.set(rest, { name: rest, kind: "file", path: f, size: bytes.length });
      }
    }
    return Array.from(seen.values()).sort((a, b) => a.name.localeCompare(b.name));
  }

  async removeFile(path) {
    return this.files.delete(normalizePath(path));
  }

  async removeDir(dirPath) {
    const norm = normalizePath(dirPath);
    if (norm === "/") throw new Error("Refusing to remove SD root.");
    const prefix = norm + "/";
    for (const f of Array.from(this.files.keys())) {
      if (f.startsWith(prefix)) this.files.delete(f);
    }
    for (const d of Array.from(this.dirs.values())) {
      if (d === norm || d.startsWith(prefix)) this.dirs.delete(d);
    }
    return true;
  }
}

export class BrowserFsAdapter {
  constructor(rootHandle) {
    this.root = rootHandle;
    this.name = rootHandle?.name || "SD Card";
    this.isDemo = false;
  }

  async _resolveDir(segments, create = false) {
    let cur = this.root;
    for (const seg of segments) {
      try {
        cur = await cur.getDirectoryHandle(seg, { create });
      } catch (err) {
        if (!create && isNotFoundError(err)) return null;
        throw err;
      }
    }
    return cur;
  }

  async ensureDir(dirPath) {
    const parts = splitPath(dirPath);
    const dir = await this._resolveDir(parts, true);
    if (!dir) throw new Error(`Could not create directory ${dirPath}`);
  }

  async exists(path) {
    const parts = splitPath(path);
    if (parts.length === 0) return true;
    const parent = await this._resolveDir(parts.slice(0, -1), false);
    if (!parent) return false;
    const leaf = parts[parts.length - 1];
    try {
      await parent.getFileHandle(leaf);
      return true;
    } catch (err) {
      if (!isNotFoundError(err) && err?.name !== "TypeMismatchError") throw err;
      try {
        await parent.getDirectoryHandle(leaf);
        return true;
      } catch (err2) {
        if (isNotFoundError(err2) || err2?.name === "TypeMismatchError") return false;
        throw err2;
      }
    }
  }

  async readBytes(path) {
    const parts = splitPath(path);
    if (parts.length === 0) return null;
    const parent = await this._resolveDir(parts.slice(0, -1), false);
    if (!parent) return null;
    try {
      const fh = await parent.getFileHandle(parts[parts.length - 1]);
      const file = await fh.getFile();
      return new Uint8Array(await file.arrayBuffer());
    } catch (err) {
      if (isNotFoundError(err)) return null;
      throw err;
    }
  }

  async readText(path) {
    const bytes = await this.readBytes(path);
    if (!bytes) return null;
    return new TextDecoder().decode(bytes);
  }

  async writeBytes(path, bytes) {
    const parts = splitPath(path);
    if (parts.length === 0) throw new Error("Cannot write to SD root.");
    const parent = await this._resolveDir(parts.slice(0, -1), true);
    const fh = await parent.getFileHandle(parts[parts.length - 1], { create: true });
    const writable = await fh.createWritable();
    try {
      await writable.write(bytes);
      await writable.close();
    } catch (err) {
      try {
        await writable.abort();
      } catch {}
      throw err;
    }
  }

  async writeText(path, text) {
    await this.writeBytes(path, new TextEncoder().encode(String(text)));
  }

  async listDir(dirPath) {
    const norm = normalizePath(dirPath);
    const parts = splitPath(norm);
    const dir = await this._resolveDir(parts, false);
    if (!dir) return [];
    const entries = [];
    for await (const [name, handle] of dir.entries()) {
      const fullPath = norm === "/" ? `/${name}` : `${norm}/${name}`;
      if (handle.kind === "file") {
        let size = 0;
        try {
          const f = await handle.getFile();
          size = f.size;
        } catch {}
        entries.push({ name, kind: "file", path: fullPath, size });
      } else {
        entries.push({ name, kind: "directory", path: fullPath, size: 0 });
      }
    }
    return entries.sort((a, b) => a.name.localeCompare(b.name));
  }

  async removeFile(path) {
    const parts = splitPath(path);
    if (parts.length === 0) return false;
    const parent = await this._resolveDir(parts.slice(0, -1), false);
    if (!parent) return false;
    try {
      await parent.removeEntry(parts[parts.length - 1]);
      return true;
    } catch (err) {
      if (isNotFoundError(err)) return false;
      throw err;
    }
  }

  async removeDir(dirPath) {
    const norm = normalizePath(dirPath);
    if (norm === "/") throw new Error("Refusing to remove SD root.");
    const parts = splitPath(norm);
    const parent = await this._resolveDir(parts.slice(0, -1), false);
    if (!parent) return false;
    try {
      await parent.removeEntry(parts[parts.length - 1], { recursive: true });
      return true;
    } catch (err) {
      if (isNotFoundError(err)) return false;
      throw err;
    }
  }
}

// --- High-Level CrossDeck SD Data Manager ---

export class CrossDeckSdStore {
  constructor(fs) {
    this.fs = fs;
    this.corruptFiles = new Map();
  }

  async readJsonDetailed(path) {
    const text = await this.fs.readText(path);
    if (text === null) {
      this.corruptFiles.delete(path);
      return { status: "missing", value: null, error: null, rawText: null };
    }
    try {
      const value = JSON.parse(text);
      this.corruptFiles.delete(path);
      return { status: "ok", value, error: null, rawText: text };
    } catch (err) {
      const reason = err?.message || "Invalid JSON";
      this.corruptFiles.set(path, { reason, rawText: text });
      return { status: "corrupt", value: null, error: reason, rawText: text };
    }
  }

  async readJson(path, fallback = null) {
    const res = await this.readJsonDetailed(path);
    if (res.status === "ok") return res.value;
    return fallback;
  }

  async _assertJsonWritable(path, { forceBackupAndReplace = false } = {}) {
    const res = await this.readJsonDetailed(path);
    if (res.status === "corrupt") {
      if (!forceBackupAndReplace) {
        throw new CorruptStoreError(path, res.error);
      }
      await this.backupCorruptFile(path, res.rawText);
      this.corruptFiles.delete(path);
      return null;
    }
    return res.value;
  }

  async backupCorruptFile(path, rawText = null) {
    const norm = normalizePath(path);
    const text = rawText !== null ? rawText : await this.fs.readText(norm);
    if (text === null) return null;
    const bakPath = `${norm}.bak`;
    await this.fs.writeText(bakPath, text);
    return bakPath;
  }

  async writeJson(path, obj, pretty = true) {
    const text = pretty ? JSON.stringify(obj, null, 2) + "\n" : JSON.stringify(obj);
    await this.fs.writeText(path, text);
    this.corruptFiles.delete(path);
  }

  // --- Settings (/.crosspoint/settings.json) ---

  async loadSettings() {
    const res = await this.readJsonDetailed("/.crosspoint/settings.json");
    const raw = res.status === "ok" ? res.value : null;
    const validObj = raw !== null && typeof raw === "object" && !Array.isArray(raw);
    const corrupt = res.status === "corrupt" || (res.status === "ok" && !validObj);
    if (res.status === "ok" && !validObj) {
      this.corruptFiles.set("/.crosspoint/settings.json", {
        reason: "Expected a JSON object",
        rawText: res.rawText,
      });
    }
    const defaults = {
      frontButtonLeft: 0,
      frontButtonConfirm: 1,
      frontButtonBack: 2,
      frontButtonRight: 3,
      menuNavAxis: 0,
      crossdeckNavVersion: 2,
      uiTheme: 5,
      fastUiRefresh: 0,
      screenInverted: 0,
      sleepTimeoutMinutes: 10,
      refreshFrequency: 3,
      pluginsEnabled: 0,
    };
    return {
      exists: validObj,
      corrupt,
      corruptError: corrupt ? (res.error || "Expected a JSON object") : null,
      data: validObj ? { ...defaults, ...raw } : defaults,
      raw: validObj ? raw : null,
    };
  }

  async saveSettings(settingsObj, opts = {}) {
    if (!settingsObj || typeof settingsObj !== "object" || Array.isArray(settingsObj)) {
      throw new Error("Settings must be a JSON object.");
    }
    const existing = await this._assertJsonWritable("/.crosspoint/settings.json", opts);
    if (existing !== null && (typeof existing !== "object" || Array.isArray(existing))) {
      if (!opts.forceBackupAndReplace) {
        throw new CorruptStoreError("/.crosspoint/settings.json", "Expected a JSON object");
      }
      await this.backupCorruptFile("/.crosspoint/settings.json");
    }
    const merged = {
      ...(existing && typeof existing === "object" && !Array.isArray(existing) ? existing : {}),
      ...settingsObj,
    };
    await this.fs.ensureDir("/.crosspoint");
    await this.writeJson("/.crosspoint/settings.json", merged, true);
    return merged;
  }

  // --- App Manager Config (/.crossink/apps.json) ---

  async loadAppConfig() {
    const res = await this.readJsonDetailed("/.crossink/apps.json");
    const raw = res.status === "ok" ? res.value : null;
    const validObj = raw !== null && typeof raw === "object" && !Array.isArray(raw);
    const corrupt = res.status === "corrupt" || (res.status === "ok" && !validObj);
    if (res.status === "ok" && !validObj) {
      this.corruptFiles.set("/.crossink/apps.json", { reason: "Expected a JSON object", rawText: res.rawText });
    }
    return {
      disabled: Array.isArray(raw?.disabled) ? raw.disabled.filter((s) => typeof s === "string" && s) : [],
      pinned: Array.isArray(raw?.pinned) ? raw.pinned.filter((s) => typeof s === "string" && s) : [],
      activeWidget: typeof raw?.activeWidget === "string" ? raw.activeWidget : "",
      compactDrawer: typeof raw?.compactDrawer === "boolean" ? raw.compactDrawer : true,
      corrupt,
      corruptError: corrupt ? (res.error || "Expected a JSON object") : null,
    };
  }

  async saveAppConfig(cfg, opts = {}) {
    await this._assertJsonWritable("/.crossink/apps.json", opts);
    await this.fs.ensureDir("/.crossink");
    const out = {
      disabled: Array.from(new Set((cfg.disabled || []).map(String).filter(Boolean))),
      pinned: Array.from(new Set((cfg.pinned || []).map(String).filter(Boolean))),
      compactDrawer: cfg.compactDrawer !== false,
    };
    if (cfg.activeWidget) out.activeWidget = String(cfg.activeWidget);
    await this.writeJson("/.crossink/apps.json", out, true);
    return out;
  }

  // --- WASM Apps (/.crossink/apps/<id>/) ---

  async listWasmApps() {
    const dirs = await this.fs.listDir("/.crossink/apps");
    const apps = [];
    for (const d of dirs) {
      if (d.kind !== "directory" || d.name.startsWith(".")) continue;
      const folderId = sanitizeAppId(d.name);
      const manifestPath = `${d.path}/app.json`;
      const manifest = await this.readJson(manifestPath, null);
      if (!manifest || typeof manifest !== "object") continue;
      const entry = typeof manifest.entry === "string" && isSafeRelativeFile(manifest.entry) ? manifest.entry : "app.wasm";
      const wasmPath = `${d.path}/${entry}`;
      const wasmBytes = await this.fs.readBytes(wasmPath);
      if (!wasmBytes) continue;
      const kvEntries = await this.listAppKv(folderId, d.path);
      apps.push({
        id: folderId,
        folderName: d.name,
        dirPath: d.path,
        name: String(manifest.name || folderId).slice(0, 36),
        subtitle: String(manifest.subtitle || manifest.description || "WASM App").slice(0, 64),
        author: String(manifest.author || "").slice(0, 36),
        version: String(manifest.version || "1.0").slice(0, 16),
        category: String(manifest.category || "wasm"),
        entry,
        wasmPath,
        wasmBytes: wasmBytes.length,
        kvCount: kvEntries.length,
        kvTotalBytes: kvEntries.reduce((sum, k) => sum + k.size, 0),
      });
    }
    return apps.sort((a, b) => a.name.localeCompare(b.name));
  }

  async installWasmApp({ id, manifest, wasmBytes }) {
    const check = validateWasmBinary(wasmBytes);
    if (!check.ok) throw new Error(check.error);

    const cleanId = sanitizeAppId(id || manifest?.id || manifest?.name || "app");
    if (BUILTIN_APP_IDS.has(cleanId)) {
      throw new Error(`App ID "${cleanId}" is reserved for a built-in CrossDeck app.`);
    }

    const entry = manifest?.entry ? String(manifest.entry) : "app.wasm";
    if (!isSafeRelativeFile(entry)) {
      throw new Error(`Unsafe entry filename "${entry}".`);
    }

    const cleanManifest = {
      id: cleanId,
      name: String(manifest?.name || cleanId).slice(0, 36),
      subtitle: String(manifest?.subtitle || manifest?.description || "WASM App").slice(0, 64),
      author: String(manifest?.author || "").slice(0, 36),
      version: String(manifest?.version || "1.0").slice(0, 16),
      category: ["study", "tools", "games", "wasm"].includes(manifest?.category) ? manifest.category : "wasm",
      entry,
    };

    const appDir = `/.crossink/apps/${cleanId}`;
    await this.fs.ensureDir(appDir);
    // Write binary first, then manifest — preserving existing data/ folder across upgrades.
    await this.fs.writeBytes(`${appDir}/${entry}`, wasmBytes);
    await this.writeJson(`${appDir}/app.json`, cleanManifest, true);
    return { ...cleanManifest, dirPath: appDir, wasmPath: `${appDir}/${entry}`, wasmBytes: wasmBytes.length };
  }

  async uninstallWasmApp(appIdOrDirPath) {
    const raw = String(appIdOrDirPath || "");
    if (raw.startsWith("/")) {
      const norm = normalizePath(raw);
      const parts = splitPath(norm);
      if (parts.length !== 3 || parts[0] !== ".crossink" || parts[1] !== "apps" || !parts[2]) {
        throw new Error(`Refusing to uninstall invalid app directory "${raw}".`);
      }
      return this.fs.removeDir(norm);
    }
    const cleanId = sanitizeAppId(raw);
    return this.fs.removeDir(`/.crossink/apps/${cleanId}`);
  }

  async listAppKv(appId, dirOverride = null) {
    const base = dirOverride || `/.crossink/apps/${sanitizeAppId(appId)}`;
    const entries = await this.fs.listDir(`${base}/data`);
    return entries
      .filter((e) => e.kind === "file" && !e.name.endsWith(".tmp") && !e.name.endsWith(".bak"))
      .map((e) => ({ key: e.name, path: e.path, size: e.size }));
  }

  async readAppKv(appId, rawKey) {
    const key = sanitizeKvKey(rawKey);
    const bytes = await this.fs.readBytes(`/.crossink/apps/${sanitizeAppId(appId)}/data/${key}`);
    if (!bytes) return null;
    let text = null;
    try {
      text = new TextDecoder("utf-8", { fatal: true }).decode(bytes);
    } catch {
      text = null;
    }
    return { key, bytes, text, size: bytes.length };
  }

  async writeAppKv(appId, rawKey, value) {
    const key = sanitizeKvKey(rawKey);
    const bytes = value instanceof Uint8Array ? value : new TextEncoder().encode(String(value ?? ""));
    if (bytes.length > WASM_MAX_KV_BYTES) {
      throw new Error(`KV value exceeds 4 KB limit (${bytes.length} bytes).`);
    }
    const dir = `/.crossink/apps/${sanitizeAppId(appId)}/data`;
    await this.fs.ensureDir(dir);
    await this.fs.writeBytes(`${dir}/${key}`, bytes);
    return { key, size: bytes.length };
  }

  async deleteAppKv(appId, rawKey) {
    const key = sanitizeKvKey(rawKey);
    return this.fs.removeFile(`/.crossink/apps/${sanitizeAppId(appId)}/data/${key}`);
  }

  // --- Licorice Lua XTApps (/xtapps/<id>/ & /.crosspoint/xtapp_lockscreen.json) ---

  async loadXtLockscreen() {
    const raw = await this.readJson(XTAPP_LOCKSCREEN_PATH, null);
    const appId = typeof raw?.app_id === "string" ? sanitizeXtAppId(raw.app_id) : "";
    const intervalSec = Math.max(10, Math.min(86400, Number(raw?.interval_sec) || 60));
    return { appId, intervalSec };
  }

  async saveXtLockscreen(appId, intervalSec = 60) {
    const cleanId = sanitizeXtAppId(appId);
    if (!cleanId) throw new Error("Invalid XTApp ID for lockscreen.");
    const clampedInterval = Math.max(10, Math.min(86400, Number(intervalSec) || 60));
    await this.fs.ensureDir("/.crosspoint");
    await this.writeJson(XTAPP_LOCKSCREEN_PATH, { app_id: cleanId, interval_sec: clampedInterval }, true);
    // Activate Dashboard Sleep mode so the XTApp lockscreen runs on the very next sleep.
    const settingsInfo = await this.loadSettings();
    if (!settingsInfo.corrupt) {
      await this.saveSettings({ sleepScreen: SLEEP_SCREEN_DASHBOARD });
    }
    return { appId: cleanId, intervalSec: clampedInterval };
  }

  async clearXtLockscreen() {
    await this.fs.ensureDir("/.crosspoint");
    await this.writeJson(XTAPP_LOCKSCREEN_PATH, { app_id: "", interval_sec: 60 }, true);
    return { appId: "", intervalSec: 60 };
  }

  async listXtApps() {
    const lockCfg = await this.loadXtLockscreen();
    const seenIds = new Set();
    const apps = [];
    for (const rootDir of ["/xtapps", "/.xtapps"]) {
      const entries = await this.fs.listDir(rootDir);
      for (const d of entries) {
        if (d.kind !== "directory" || d.name.startsWith(".")) continue;
        const manifest = await this.readJson(`${d.path}/manifest.json`, null);
        if (!manifest || typeof manifest !== "object" || Array.isArray(manifest)) continue;
        const id = sanitizeXtAppId(manifest.app_id || d.name);
        if (!id || seenIds.has(id)) continue;
        const entry =
          typeof manifest.entry === "string" && isSafeXtRelativePath(manifest.entry) ? manifest.entry : "index.lua";
        const hasLua = await this.fs.exists(`${d.path}/${entry}`);
        const hasLuac = entry.endsWith(".lua") ? await this.fs.exists(`${d.path}/${entry}c`) : false;
        if (!hasLua && !hasLuac) continue;
        seenIds.add(id);
        const ls = manifest.lockscreen && typeof manifest.lockscreen === "object" ? manifest.lockscreen : {};
        const lockscreenEnabled = Boolean(ls.enabled);
        const lockscreenEntry =
          typeof ls.entry === "string" && isSafeXtRelativePath(ls.entry) ? ls.entry : "lockscreen.lua";
        const lockscreenIntervalSec = Math.max(10, Math.min(86400, Number(ls.interval_sec) || 60));
        apps.push({
          id,
          folderName: d.name,
          dirPath: d.path,
          name: String(manifest.display_name || manifest.name || id).slice(0, 48),
          version: String(manifest.version || "1.0").slice(0, 24),
          author: String(manifest.author || "").slice(0, 48),
          description: String(manifest.description || "").slice(0, 120),
          entry,
          lockscreenEnabled,
          lockscreenEntry,
          lockscreenIntervalSec,
          activeLockscreen: Boolean(lockCfg.appId && lockCfg.appId === id),
        });
      }
    }
    return apps.sort((a, b) => a.name.localeCompare(b.name));
  }

  async installXtApp({ id, manifest = null, files = [], onProgress = null }) {
    const cleanId = sanitizeXtAppId(id || manifest?.app_id || manifest?.display_name || manifest?.name || "");
    if (!cleanId) {
      throw new Error("XTApp ID must contain letters or digits.");
    }
    const writeList = [];
    const seenPaths = new Set();
    for (const item of files) {
      const rel = String(item?.path || "").replace(/\\/g, "/");
      if (!isSafeXtRelativePath(rel)) {
        throw new Error(`Unsafe XTApp file path "${rel}".`);
      }
      if (seenPaths.has(rel)) continue;
      seenPaths.add(rel);
      const bytes =
        item.data instanceof Uint8Array ? item.data : new TextEncoder().encode(String(item.data ?? ""));
      writeList.push({ path: rel, bytes });
    }
    if (manifest && typeof manifest === "object" && !seenPaths.has("manifest.json")) {
      const jsonText = JSON.stringify(manifest, null, 2) + "\n";
      writeList.unshift({ path: "manifest.json", bytes: new TextEncoder().encode(jsonText) });
      seenPaths.add("manifest.json");
    }
    if (!seenPaths.has("manifest.json")) {
      throw new Error("XTApp installation requires manifest.json.");
    }

    const appDir = `/xtapps/${cleanId}`;
    await this.fs.ensureDir(appDir);
    for (let i = 0; i < writeList.length; i++) {
      const { path: rel, bytes } = writeList[i];
      if (onProgress) onProgress({ index: i, total: writeList.length, path: rel });
      const dst = `${appDir}/${rel}`;
      const lastSlash = dst.lastIndexOf("/");
      if (lastSlash > 0) {
        await this.fs.ensureDir(dst.slice(0, lastSlash));
      }
      await this.fs.writeBytes(dst, bytes);
    }
    return { id: cleanId, dirPath: appDir, fileCount: writeList.length };
  }

  async uninstallXtApp(appIdOrDirPath) {
    const raw = String(appIdOrDirPath || "");
    let targetDir = "";
    let matchedIds = new Set();

    if (raw.startsWith("/")) {
      const norm = normalizePath(raw);
      const parts = splitPath(norm);
      if (parts.length !== 2 || (parts[0] !== "xtapps" && parts[0] !== ".xtapps") || !parts[1]) {
        throw new Error(`Refusing to uninstall invalid XTApp directory "${raw}".`);
      }
      targetDir = norm;
      matchedIds.add(sanitizeXtAppId(parts[1]));
      const manifest = await this.readJson(`${norm}/manifest.json`, null);
      if (manifest?.app_id) matchedIds.add(sanitizeXtAppId(manifest.app_id));
    } else {
      const cleanId = sanitizeXtAppId(raw);
      if (!cleanId) throw new Error(`Invalid XTApp ID "${raw}".`);
      matchedIds.add(cleanId);
      const installed = await this.listXtApps();
      const found = installed.find((a) => a.id === cleanId || sanitizeXtAppId(a.folderName) === cleanId);
      if (found) {
        targetDir = found.dirPath;
        matchedIds.add(found.id);
      } else if (await this.fs.exists(`/xtapps/${cleanId}`)) {
        targetDir = `/xtapps/${cleanId}`;
      } else if (await this.fs.exists(`/.xtapps/${cleanId}`)) {
        targetDir = `/.xtapps/${cleanId}`;
      } else {
        return false;
      }
    }

    const removed = await this.fs.removeDir(targetDir);
    if (removed) {
      const lockCfg = await this.loadXtLockscreen();
      if (lockCfg.appId && matchedIds.has(lockCfg.appId)) {
        await this.clearXtLockscreen();
      }
    }
    return removed;
  }

  // --- To-Do List (/.crossink/todos.json) ---

  async loadTodos() {
    const res = await this.readJsonDetailed("/.crossink/todos.json");
    const raw = res.status === "ok" ? res.value : null;
    const validDoc = raw !== null && typeof raw === "object" && !Array.isArray(raw);
    const corrupt = res.status === "corrupt" || (res.status === "ok" && !validDoc);
    if (res.status === "ok" && !validDoc) {
      this.corruptFiles.set("/.crossink/todos.json", { reason: "Expected a JSON object", rawText: res.rawText });
    }
    const items = Array.isArray(raw?.items)
      ? raw.items
          .map((o) => ({
            id: sanitizeTodoId(o?.id),
            text: String(o?.text || "").trim().slice(0, 120),
            done: Boolean(o?.done),
            priority: o?.priority ? 1 : 0,
            updatedAt: Number(o?.updatedAt) || Number(raw?.updatedAt) || Math.floor(Date.now() / 1000),
          }))
          .filter((i) => i.text.length > 0)
      : [];
    return {
      updatedAt: Number(raw?.updatedAt) || 0,
      items,
      corrupt,
      corruptError: corrupt ? (res.error || "Expected a JSON object") : null,
    };
  }

  async saveTodos(items, opts = {}) {
    await this._assertJsonWritable("/.crossink/todos.json", opts);
    const now = Math.floor(Date.now() / 1000);
    const clean = (items || [])
      .slice(0, MAX_TODO_ITEMS)
      .map((i) => {
        const obj = {
          id: sanitizeTodoId(i.id),
          text: String(i.text || "").trim().slice(0, 120),
          done: Boolean(i.done),
          updatedAt: Number(i.updatedAt) || now,
        };
        if (i.priority) obj.priority = 1;
        return obj;
      })
      .filter((i) => i.text.length > 0);
    clean.sort((a, b) => {
      if (a.done !== b.done) return a.done ? 1 : -1;
      if (!a.done && (a.priority || 0) !== (b.priority || 0)) return (b.priority || 0) - (a.priority || 0);
      return 0;
    });
    await this.fs.ensureDir("/.crossink");
    const doc = { updatedAt: now, items: clean };
    await this.writeJson("/.crossink/todos.json", doc, true);
    return doc;
  }

  // --- QR Wallet (/.crossink/qr_wallet.json) ---

  async loadQrWallet() {
    const res = await this.readJsonDetailed("/.crossink/qr_wallet.json");
    const raw = res.status === "ok" ? res.value : null;
    if (res.status === "ok" && !Array.isArray(raw)) {
      this.corruptFiles.set("/.crossink/qr_wallet.json", { reason: "Expected a JSON array", rawText: res.rawText });
    }
    if (!Array.isArray(raw)) return [];
    // Never truncate on load: preserve all entries present on the SD card.
    return raw
      .map((o) => ({
        id: sanitizeQrId(o?.id || o?.label || "qr"),
        label: String(o?.label || o?.id || "Saved QR").slice(0, 40),
        category: String(o?.category || "text").slice(0, 16),
        payload: String(o?.payload || "").slice(0, MAX_QR_PAYLOAD_BYTES),
        pinned: Boolean(o?.pinned),
      }))
      .filter((i) => i.payload.length > 0);
  }

  async saveQrWallet(items, opts = {}) {
    const existing = await this._assertJsonWritable("/.crossink/qr_wallet.json", opts);
    if (existing !== null && !Array.isArray(existing)) {
      if (!opts.forceBackupAndReplace) {
        throw new CorruptStoreError("/.crossink/qr_wallet.json", "Expected a JSON array");
      }
      await this.backupCorruptFile("/.crossink/qr_wallet.json");
    }
    const existingCount = Array.isArray(existing) ? existing.length : 0;
    const clean = (items || [])
      .map((i) => {
        const obj = {
          id: sanitizeQrId(i.id || i.label || "qr"),
          label: String(i.label || "Saved QR").slice(0, 40),
          category: String(i.category || "text").slice(0, 16),
          payload: String(i.payload || "").slice(0, MAX_QR_PAYLOAD_BYTES),
        };
        if (i.pinned) obj.pinned = true;
        return obj;
      })
      .filter((i) => i.payload.length > 0);
    if (clean.length > MAX_QR_ITEMS && clean.length > existingCount) {
      throw new Error(`QR Wallet limit is ${MAX_QR_ITEMS} items (cannot save ${clean.length}).`);
    }
    clean.sort((a, b) => (b.pinned ? 1 : 0) - (a.pinned ? 1 : 0));
    await this.fs.ensureDir("/.crossink");
    await this.writeJson("/.crossink/qr_wallet.json", clean, true);
    return clean;
  }

  // --- Anki Decks, Quotes, Books & General Folder Uploads ---

  async listAnkiDecks() {
    const raw = await this.readJson("/.crossink/anki/decks.json", null);
    const decks = Array.isArray(raw?.decks) ? raw.decks : Array.isArray(raw) ? raw : [];
    const sdDropFiles = (await this.fs.listDir("/flashcards")).filter((e) => e.kind === "file");
    return { decks, sdDropFiles };
  }

  async listFolderFiles(folderPath) {
    const entries = await this.fs.listDir(folderPath);
    return entries.filter((e) => e.kind === "file" && !e.name.startsWith("."));
  }

  async listFolderEntries(folderPath) {
    const entries = await this.fs.listDir(folderPath);
    return entries.filter((e) => !e.name.startsWith("."));
  }

  async uploadFileToFolder(folderPath, fileName, bytes, onProgress = null) {
    const cleanName = sanitizeUploadFilename(fileName);
    const normFolder = normalizePath(folderPath);
    if (normFolder !== "/") await this.fs.ensureDir(normFolder);
    const dst = normFolder === "/" ? `/${cleanName}` : `${normFolder}/${cleanName}`;
    await this.fs.writeBytes(dst, bytes, onProgress);
    return { path: dst, name: cleanName, size: bytes.length };
  }

  async uploadRelativeFileToFolder(folderPath, relativePath, bytes, onProgress = null) {
    const rawSegs = String(relativePath || "")
      .replace(/\\/g, "/")
      .split("/")
      .filter((s) => s.length > 0 && s !== "." && s !== "..");
    if (rawSegs.length === 0) {
      throw new Error("Empty upload filename.");
    }
    const cleanSegs = rawSegs.map((seg) => sanitizeUploadFilename(seg));
    const normFolder = normalizePath(folderPath);
    const dirSegs = cleanSegs.slice(0, -1);
    const targetDir =
      dirSegs.length === 0
        ? normFolder
        : normFolder === "/"
          ? `/${dirSegs.join("/")}`
          : `${normFolder}/${dirSegs.join("/")}`;
    if (targetDir !== "/") await this.fs.ensureDir(targetDir);
    const fileName = cleanSegs[cleanSegs.length - 1];
    const dst = targetDir === "/" ? `/${fileName}` : `${targetDir}/${fileName}`;
    await this.fs.writeBytes(dst, bytes, onProgress);
    return { path: dst, name: cleanSegs.join("/"), size: bytes.length };
  }

  async deleteFile(path) {
    return this.fs.removeFile(path);
  }

  async deleteDir(path) {
    return this.fs.removeDir(path);
  }

  // --- Summary ---

  async summarize() {
    const [settingsInfo, wasmApps, xtApps, todos, qrItems, ankiInfo, books, quotes, hasCompanion] = await Promise.all([
      this.loadSettings(),
      this.listWasmApps(),
      this.listXtApps(),
      this.loadTodos(),
      this.loadQrWallet(),
      this.listAnkiDecks(),
      this.listFolderEntries("/Books"),
      this.listFolderFiles("/quotes"),
      this.fs.exists("/.crossink/app/index.html"),
    ]);
    const presetId = detectFrontButtonPreset(settingsInfo.data);
    const presetObj = FRONT_BUTTON_PRESETS.find((p) => p.id === presetId);
    return {
      name: this.fs.name,
      isDemo: Boolean(this.fs.isDemo),
      isUsbSerial: Boolean(this.fs.isUsbSerial),
      deviceInfo: this.fs.deviceInfo || null,
      hasSettings: settingsInfo.exists,
      buttonLayoutLabel: presetObj ? presetObj.label.replace(/\s*\([^)]*\)/, "") : "Custom",
      wasmAppCount: wasmApps.length,
      xtAppCount: xtApps.length,
      ankiDeckCount: ankiInfo.decks.length,
      flashcardDropCount: ankiInfo.sdDropFiles.length,
      openTodos: todos.items.filter((t) => !t.done).length,
      totalTodos: todos.items.length,
      qrCount: qrItems.length,
      bookCount: books.length,
      quoteFileCount: quotes.length,
      hasCompanion,
    };
  }

  // --- Portable SD Data Backup & Restore (v2, backward-compatible with v1) ---

  async _walkFiles(dirPath, { maxDepth = 6, maxFiles = 1000, skipDirs = null, out = [] } = {}) {
    if (maxDepth < 0 || out.length >= maxFiles) return out;
    const entries = await this.fs.listDir(dirPath);
    for (const e of entries) {
      if (out.length >= maxFiles) break;
      if (e.kind === "directory" || e.kind === "dir") {
        if (skipDirs && skipDirs.has(e.path)) continue;
        await this._walkFiles(e.path, { maxDepth: maxDepth - 1, maxFiles, skipDirs, out });
      } else if (e.kind === "file") {
        out.push(e);
      }
    }
    return out;
  }

  async _addFileToBackup(files, path) {
    const norm = normalizePath(path);
    if (files[norm]) return;
    if (isLikelyTextBackupPath(norm)) {
      const text = await this.fs.readText(norm);
      if (text !== null) {
        files[norm] = { encoding: "utf8", data: text };
      }
      return;
    }
    const bytes = await this.fs.readBytes(norm);
    if (bytes !== null) {
      files[norm] = { encoding: "base64", data: bytesToBase64(bytes) };
    }
  }

  async exportBackup({
    includeCore = true,
    includeReadingHistory = true,
    includeProgress = true,
    includeWasmApps = true,
    includePlugins = true,
    includeCredentials = false,
  } = {}) {
    const files = {};

    if (includeCore) {
      for (const p of CORE_JSON_BACKUP_PATHS) {
        await this._addFileToBackup(files, p);
      }
      const ankiEntries = await this.fs.listDir("/.crossink/anki");
      for (const e of ankiEntries) {
        if (e.kind === "file" && (e.name.endsWith(".jsonl") || e.name.endsWith(".json"))) {
          await this._addFileToBackup(files, e.path);
        }
      }
    }

    if (includeReadingHistory) {
      for (const p of READING_HISTORY_EXACT_PATHS) {
        await this._addFileToBackup(files, p);
      }
      for (const dir of ["/.crosspoint/bookmarks", "/.crosspoint/clippings"]) {
        const entries = await this._walkFiles(dir, { maxDepth: 4, maxFiles: 500 });
        for (const e of entries) {
          if (e.name.endsWith(".tmp") || e.name.endsWith(".bak")) continue;
          await this._addFileToBackup(files, e.path);
        }
      }
    }

    if (includeProgress) {
      // Per-book progress.bin files under /.crosspoint/{epub,xtc,txt,fb2}_*
      const cpEntries = await this.fs.listDir("/.crosspoint");
      for (const e of cpEntries) {
        if ((e.kind === "directory" || e.kind === "dir") && /^(?:epub|xtc|txt|fb2)_/.test(e.name)) {
          await this._addFileToBackup(files, `${e.path}/progress.bin`);
        }
      }
      // Per-book *.meta.json sidecars across user library folders
      const skipDirs = new Set(["/.crosspoint", "/.crossink", "/plugins", "/.plugins", "/.Trashes", "/System Volume Information"]);
      const userFiles = await this._walkFiles("/", { maxDepth: 5, maxFiles: 1500, skipDirs });
      for (const e of userFiles) {
        if (e.name.toLowerCase().endsWith(".meta.json")) {
          await this._addFileToBackup(files, e.path);
        }
      }
    }

    if (includePlugins) {
      for (const root of PLUGIN_ROOT_DIRS) {
        const pluginFiles = await this._walkFiles(root, { maxDepth: 6, maxFiles: 500 });
        for (const e of pluginFiles) {
          if (e.name.endsWith(".tmp") || e.name.endsWith(".bak")) continue;
          if (!includeCredentials && isPluginCredentialPath(e.path)) continue;
          await this._addFileToBackup(files, e.path);
        }
      }
    }

    if (includeCredentials) {
      for (const p of CREDENTIAL_BACKUP_PATHS) {
        await this._addFileToBackup(files, p);
      }
    }

    // Include all installed WASM apps (app.json, .wasm binary, and data/* KV files)
    const wasmAppsBackup = [];
    if (includeWasmApps) {
      const apps = await this.listWasmApps();
      for (const app of apps) {
        const manifestText = await this.fs.readText(`${app.dirPath}/app.json`);
        const wasmBytes = await this.fs.readBytes(app.wasmPath);
        if (!manifestText || !wasmBytes) continue;
        const kvList = await this.listAppKv(app.id, app.dirPath);
        const kv = {};
        for (const item of kvList) {
          const bytes = await this.fs.readBytes(item.path);
          if (bytes) kv[item.key] = bytesToBase64(bytes);
        }
        wasmAppsBackup.push({
          id: app.id,
          entry: app.entry,
          manifestJson: manifestText,
          wasmBase64: bytesToBase64(wasmBytes),
          kv,
        });
      }
    }

    return {
      format: BACKUP_FORMAT_V2,
      exportedAt: new Date().toISOString(),
      includeCredentials: Boolean(includeCredentials),
      options: {
        includeCore: Boolean(includeCore),
        includeReadingHistory: Boolean(includeReadingHistory),
        includeProgress: Boolean(includeProgress),
        includeWasmApps: Boolean(includeWasmApps),
        includePlugins: Boolean(includePlugins),
        includeCredentials: Boolean(includeCredentials),
      },
      files,
      wasmApps: wasmAppsBackup,
    };
  }

  inspectBackup(backupObj) {
    if (!backupObj || typeof backupObj !== "object" || !SUPPORTED_BACKUP_FORMATS.has(backupObj.format)) {
      throw new Error(
        `Unsupported backup file format (expected ${BACKUP_FORMAT_V2} or ${BACKUP_FORMAT_V1}).`
      );
    }
    if (backupObj.files !== undefined && (backupObj.files === null || typeof backupObj.files !== "object" || Array.isArray(backupObj.files))) {
      throw new Error("Invalid backup: files must be an object.");
    }
    if (backupObj.wasmApps !== undefined && !Array.isArray(backupObj.wasmApps)) {
      throw new Error("Invalid backup: wasmApps must be an array.");
    }
    const rawFiles = backupObj.files || {};
    const validatedFiles = [];
    const categories = {
      core: 0,
      bookmarks: 0,
      clippings: 0,
      readingSessions: 0,
      progress: 0,
      sidecars: 0,
      plugins: 0,
      credentials: 0,
    };
    for (const [rawPath, entry] of Object.entries(rawFiles)) {
      const norm = normalizePath(rawPath);
      const category = classifyBackupFilePath(norm);
      if (!category) {
        throw new Error(`Refusing to restore unsafe path "${rawPath}" (not in CrossDeck backup allow-list).`);
      }
      if (!entry || typeof entry !== "object") {
        throw new Error(`Invalid backup entry for "${norm}".`);
      }
      const enc = entry.encoding || "utf8";
      if (enc !== "utf8" && enc !== "base64") {
        throw new Error(`Unsupported encoding "${enc}" for "${norm}".`);
      }
      if (typeof entry.data !== "string") {
        throw new Error(`Invalid backup data for "${norm}" (expected string).`);
      }
      const decodedBytes = enc === "base64" ? base64ToBytes(entry.data) : null;
      validatedFiles.push({ path: norm, encoding: enc, data: entry.data, bytes: decodedBytes, category });
      categories[category]++;
    }

    const apps = Array.isArray(backupObj.wasmApps) ? backupObj.wasmApps : [];
    const validatedApps = [];
    let kvCount = 0;
    for (const app of apps) {
      if (!app || typeof app !== "object") {
        throw new Error("Invalid backup: malformed WASM app entry.");
      }
      const cleanId = sanitizeAppId(app.id);
      if (BUILTIN_APP_IDS.has(cleanId)) {
        throw new Error(`Invalid backup: WASM app ID "${cleanId}" is reserved.`);
      }
      let manifest;
      try {
        manifest = JSON.parse(app.manifestJson);
      } catch (err) {
        throw new Error(`Invalid backup: corrupt manifest for app "${cleanId}": ${err?.message || err}`);
      }
      if (!manifest || typeof manifest !== "object" || Array.isArray(manifest)) {
        throw new Error(`Invalid backup: manifest for app "${cleanId}" must be a JSON object.`);
      }
      const entry = manifest.entry ? String(manifest.entry) : "app.wasm";
      if (!isSafeRelativeFile(entry)) {
        throw new Error(`Invalid backup: unsafe entry "${entry}" for app "${cleanId}".`);
      }
      if (typeof app.wasmBase64 !== "string") {
        throw new Error(`Invalid backup: missing WASM payload for app "${cleanId}".`);
      }
      const wasmBytes = base64ToBytes(app.wasmBase64);
      const check = validateWasmBinary(wasmBytes);
      if (!check.ok) {
        throw new Error(`Invalid backup: WASM binary for "${cleanId}" failed validation: ${check.error}`);
      }
      const kvEntries = [];
      for (const [k, b64] of Object.entries(app.kv || {})) {
        if (typeof b64 !== "string") {
          throw new Error(`Invalid backup: KV "${k}" for "${cleanId}" must be base64 string.`);
        }
        const bytes = base64ToBytes(b64);
        if (bytes.length > WASM_MAX_KV_BYTES) {
          throw new Error(`Invalid backup: KV "${k}" for "${cleanId}" exceeds ${WASM_MAX_KV_BYTES} bytes.`);
        }
        kvEntries.push({ key: sanitizeKvKey(k), bytes });
        kvCount++;
      }
      validatedApps.push({ id: cleanId, manifest, wasmBytes, kvEntries });
    }

    return {
      format: backupObj.format,
      exportedAt: backupObj.exportedAt || "Unknown",
      fileCount: validatedFiles.length,
      wasmAppCount: validatedApps.length,
      kvCount,
      categories,
      includesCredentials: Boolean(backupObj.includeCredentials) || categories.credentials > 0,
      filePaths: validatedFiles.map((f) => f.path),
      _validatedFiles: validatedFiles,
      _validatedApps: validatedApps,
    };
  }

  async restoreBackup(backupObj) {
    // Validate the entire backup before performing a single write.
    const plan = this.inspectBackup(backupObj);
    let restoredFiles = 0;
    let restoredApps = 0;
    let restoredKv = 0;

    for (const file of plan._validatedFiles) {
      if (file.encoding === "base64") {
        await this.fs.writeBytes(file.path, file.bytes);
      } else {
        await this.fs.writeText(file.path, file.data);
      }
      this.corruptFiles.delete(file.path);
      restoredFiles++;
    }

    for (const app of plan._validatedApps) {
      await this.installWasmApp({ id: app.id, manifest: app.manifest, wasmBytes: app.wasmBytes });
      restoredApps++;
      for (const kv of app.kvEntries) {
        await this.writeAppKv(app.id, kv.key, kv.bytes);
        restoredKv++;
      }
    }

    return {
      format: plan.format,
      restoredFiles,
      restoredApps,
      restoredKv,
      categories: plan.categories,
    };
  }
}

// --- Demo SD Builder (lets users preview the App & Data Manager with zero hardware) ---

export async function createDemoSdStore() {
  const mem = new MemoryDirectoryAdapter("Demo CrossDeck SD (In-Memory)");
  const store = new CrossDeckSdStore(mem);

  await store.saveSettings({
    frontButtonLeft: 0,
    frontButtonConfirm: 1,
    frontButtonBack: 2,
    frontButtonRight: 3,
    menuNavAxis: 0,
    crossdeckNavVersion: 2,
    uiTheme: 5,
    fastUiRefresh: 0,
    screenInverted: 0,
    sleepTimeoutMinutes: 10,
    refreshFrequency: 3,
    pluginsEnabled: 0,
  });

  await store.saveAppConfig({
    pinned: ["anki", "todo", "hello_counter"],
    disabled: [],
    compactDrawer: true,
  });

  // Minimal valid WASM module header (\0asm v1) for demo preview
  const sampleWasm = new Uint8Array([0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00]);
  await store.installWasmApp({
    id: "hello_counter",
    manifest: {
      id: "hello_counter",
      name: "Hello Counter",
      subtitle: "Starter WASM counter with SD KV & QR export",
      author: "CrossDeck",
      version: "1.0",
      category: "tools",
      entry: "app.wasm",
    },
    wasmBytes: sampleWasm,
  });
  await store.writeAppKv("hello_counter", "count", "42");
  await store.writeAppKv("hello_counter", "note", "Saved safely on SD!");

  // Sample Licorice Lua XTApps for Demo SD preview
  await store.installXtApp({
    id: "wordclock",
    manifest: {
      app_id: "wordclock",
      display_name: "Word Clock",
      version: "1.0.0",
      author: "Licorice Community",
      description: "Typographic word clock with live e-ink lockscreen",
      entry: "index.lua",
      api: "2.9",
      lockscreen: { enabled: true, entry: "lockscreen.lua", interval_sec: 60 },
    },
    files: [
      { path: "index.lua", data: "function on_draw(c, g) g:clear(0) g:text(40, 80, 'Word Clock') end\n" },
      { path: "lockscreen.lua", data: "function on_draw(c, g) g:clear(0) g:text(40, 80, 'IT IS TWELVE') end\n" },
    ],
  });
  await store.installXtApp({
    id: "game2048",
    manifest: {
      app_id: "game2048",
      display_name: "2048",
      version: "1.0.0",
      author: "Licorice Community",
      description: "Classic 4x4 sliding tile puzzle",
      entry: "index.lua",
      api: "2.2",
    },
    files: [{ path: "index.lua", data: "function on_draw(c, g) g:clear(0) g:text(40, 80, '2048') end\n" }],
  });
  await store.saveXtLockscreen("wordclock", 60);

  await store.saveTodos([
    { id: "t_demo1", text: "Flash CrossDeck via Web Flasher", done: true, priority: 1 },
    { id: "t_demo2", text: "Drop EPUBs into /Books/ and decks into /flashcards/", done: false, priority: 1 },
    { id: "t_demo3", text: "Try building a custom WASM app", done: false, priority: 0 },
  ]);

  await store.saveQrWallet([
    {
      id: "home_wifi",
      label: "Guest Wi-Fi",
      category: "wifi",
      payload: formatWifiQrPayload("CrossDeck-Guest", "eink-reading"),
      pinned: true,
    },
    {
      id: "docs",
      label: "CrossDeck GitHub",
      category: "url",
      payload: "https://github.com/gustavochanchien/CrossDeck",
      pinned: false,
    },
  ]);

  await mem.ensureDir("/.crossink/anki");
  await store.writeJson("/.crossink/anki/decks.json", {
    decks: [{ id: "beginner_chinese", name: "Beginner Chinese", total: 35, due: 12, newCount: 23 }],
  });
  await mem.ensureDir("/Books");
  await mem.writeText("/Books/Welcome_to_CrossDeck.txt", "Welcome to CrossDeck!\n");
  await mem.ensureDir("/quotes");
  await mem.writeText("/quotes/Quotes.txt", "Simplicity is prerequisite for reliability. — Edsger W. Dijkstra\n");

  return store;
}
