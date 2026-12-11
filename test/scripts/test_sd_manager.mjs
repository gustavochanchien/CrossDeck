// Automated Node unit tests for CrossDeck Web Studio's Apps & SD Data Manager (flasher/sd-store.js).

import assert from "node:assert/strict";
import {
  BACKUP_FORMAT,
  CrossDeckSdStore,
  FRONT_BUTTON_PRESETS,
  MemoryDirectoryAdapter,
  WASM_MAX_BYTES,
  WASM_MAX_KV_BYTES,
  applyFrontButtonPreset,
  createDemoSdStore,
  detectFrontButtonPreset,
  formatWifiQrPayload,
  normalizePath,
  sanitizeAppId,
  sanitizeKvKey,
  validateWasmBinary,
} from "../../flasher/sd-store.js";

// 1. Path traversal & sanitization guards
assert.throws(() => normalizePath("/.crossink/../secret"), /traversal/);
assert.equal(normalizePath("/.crossink//apps/./hello"), "/.crossink/apps/hello");
assert.equal(sanitizeAppId("Hello World!! v2"), "hello_world_v2");
assert.equal(sanitizeKvKey("..My Key/1.json"), "mykey1.json");
assert.equal(
  formatWifiQrPayload("My;Cafe:WiFi", "p\\ss,1"),
  "WIFI:T:WPA;S:My\\;Cafe\\:WiFi;P:p\\\\ss\\,1;;"
);
console.log("PASS: Path normalization, ID/KV sanitization, and Wi-Fi QR escaping");

// 2. WASM binary validation
const validWasm = new Uint8Array([0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00]);
assert.equal(validateWasmBinary(validWasm).ok, true);
assert.equal(validateWasmBinary(new Uint8Array([0xde, 0xad, 0xbe, 0xef, 0, 0, 0, 0])).ok, false);
assert.equal(validateWasmBinary(new Uint8Array([0x00, 0x61, 0x73, 0x6d])).ok, false);
assert.equal(validateWasmBinary(new Uint8Array(WASM_MAX_BYTES + 1)).ok, false);
console.log("PASS: WASM magic header and size cap validation");

// 3. Settings & Front Button Layout presets (preserving unknown keys)
const mem = new MemoryDirectoryAdapter("UnitTest-SD");
const store = new CrossDeckSdStore(mem);
await store.writeJson("/.crosspoint/settings.json", {
  customUnknownKey: "preserve-me",
  frontButtonLeft: 2,
  frontButtonBack: 0,
  frontButtonConfirm: 1,
  frontButtonRight: 3,
});
let loadedSettings = await store.loadSettings();
assert.equal(loadedSettings.exists, true);
assert.equal(detectFrontButtonPreset(loadedSettings.data), 2); // CrossPoint Classic

for (const preset of FRONT_BUTTON_PRESETS) {
  const updated = applyFrontButtonPreset(loadedSettings.data, preset.id);
  assert.equal(detectFrontButtonPreset(updated), preset.id);
  assert.equal(updated.crossdeckNavVersion, 2);
}

const savedSettings = await store.saveSettings(applyFrontButtonPreset(loadedSettings.data, 0));
assert.equal(savedSettings.frontButtonLeft, 0);
assert.equal(savedSettings.frontButtonConfirm, 1);
assert.equal(savedSettings.frontButtonBack, 2);
assert.equal(savedSettings.frontButtonRight, 3);
assert.equal(savedSettings.customUnknownKey, "preserve-me");
assert.equal(savedSettings.crossdeckNavVersion, 2);
console.log("PASS: Settings & Front Button Layout preset persistence");

// 4. WASM app install, KV storage, upgrade preserving data/, and reserved built-in ID check
await assert.rejects(
  () => store.installWasmApp({ id: "anki", manifest: { name: "Fake Anki" }, wasmBytes: validWasm }),
  /reserved/
);

const installed = await store.installWasmApp({
  id: "Pocket Timer",
  manifest: { name: "Pocket Timer", subtitle: "Pomodoro", category: "tools", version: "1.0" },
  wasmBytes: validWasm,
});
assert.equal(installed.id, "pocket_timer");

await store.writeAppKv("pocket_timer", "sessions", "17");
const kvRead = await store.readAppKv("pocket_timer", "sessions");
assert.equal(kvRead?.text, "17");
await assert.rejects(
  () => store.writeAppKv("pocket_timer", "huge", new Uint8Array(WASM_MAX_KV_BYTES + 1)),
  /4 KB/
);

// Upgrade the same WASM app to v2.0 -> existing KV data MUST survive!
const upgradedWasm = new Uint8Array([0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00, 0x00]);
await store.installWasmApp({
  id: "pocket_timer",
  manifest: { name: "Pocket Timer", subtitle: "Pomodoro v2", category: "tools", version: "2.0" },
  wasmBytes: upgradedWasm,
});
assert.equal((await store.readAppKv("pocket_timer", "sessions"))?.text, "17");
const appsList = await store.listWasmApps();
assert.equal(appsList.length, 1);
assert.equal(appsList[0].version, "2.0");
assert.equal(appsList[0].kvCount, 1);
console.log("PASS: WASM install, KV storage, 4 KB limit, and upgrade preserving data/");

// 5. Todos, QR Wallet, App Config & Folder Uploads
await store.saveAppConfig({ pinned: ["anki", "pocket_timer"], disabled: ["magic_8ball"], compactDrawer: false });
const cfg = await store.loadAppConfig();
assert.deepEqual(cfg.pinned, ["anki", "pocket_timer"]);
assert.deepEqual(cfg.disabled, ["magic_8ball"]);
assert.equal(cfg.compactDrawer, false);

await store.saveTodos([
  { id: "done1", text: "Completed task", done: true, priority: 0 },
  { id: "high1", text: "Urgent task", done: false, priority: 1 },
  { id: "norm1", text: "Normal task", done: false, priority: 0 },
]);
const todos = await store.loadTodos();
assert.equal(todos.items[0].id, "high1");
assert.equal(todos.items[2].id, "done1");

await store.saveQrWallet([
  { id: "link", label: "Site", category: "url", payload: "https://example.com", pinned: false },
  { id: "wifi", label: "Home", category: "wifi", payload: formatWifiQrPayload("Home", "pass"), pinned: true },
]);
const qrItems = await store.loadQrWallet();
assert.equal(qrItems[0].id, "wifi");
assert.equal(qrItems[0].pinned, true);

await store.uploadFileToFolder("/Books", "Dune.epub", new Uint8Array([1, 2, 3, 4]));
assert.equal((await store.listFolderFiles("/Books")).length, 1);
console.log("PASS: App config, To-Do sorting, QR Wallet pinning, and Books upload");

// 6. Portable SD Backup & Restore (credentials excluded by default, opt-in supported, unsafe paths blocked)
await store.writeJson("/.crosspoint/wifi.json", { networks: [{ ssid: "SecretNet" }] });
const backupNoCreds = await store.exportBackup({ includeCredentials: false });
assert.equal(backupNoCreds.format, BACKUP_FORMAT);
assert.equal(backupNoCreds.files["/.crosspoint/wifi.json"], undefined);
assert.ok(backupNoCreds.files["/.crosspoint/settings.json"]);
assert.equal(backupNoCreds.wasmApps.length, 1);

const backupWithCreds = await store.exportBackup({ includeCredentials: true });
assert.ok(backupWithCreds.files["/.crosspoint/wifi.json"]);

// Restore onto a brand-new blank SD card!
const freshStore = new CrossDeckSdStore(new MemoryDirectoryAdapter("Fresh-SD"));
const restored = await freshStore.restoreBackup(backupNoCreds);
assert.ok(restored.restoredFiles >= 4);
assert.equal(restored.restoredApps, 1);
assert.equal(restored.restoredKv, 1);
assert.equal((await freshStore.readAppKv("pocket_timer", "sessions"))?.text, "17");
assert.equal((await freshStore.loadSettings()).data.customUnknownKey, "preserve-me");
assert.equal(await freshStore.fs.exists("/.crosspoint/wifi.json"), false);

// Reject malicious backup writing outside /.crosspoint or /.crossink
await assert.rejects(
  () =>
    freshStore.restoreBackup({
      format: BACKUP_FORMAT,
      files: { "/Books/evil.txt": { encoding: "utf8", data: "nope" } },
      wasmApps: [],
    }),
  /unsafe path/
);
console.log("PASS: Portable SD backup/restore round-trip & security checks");

// 7. Demo SD store smoke test
const demo = await createDemoSdStore();
const demoSummary = await demo.summarize();
assert.equal(demoSummary.isDemo, true);
assert.equal(demoSummary.wasmAppCount, 1);
assert.equal(demoSummary.openTodos, 2);
assert.equal(demoSummary.qrCount, 2);
assert.equal(demoSummary.ankiDeckCount, 1);
console.log("PASS: Interactive Demo SD store initialization");
console.log("ALL CrossDeck SD Manager tests PASSED.");
