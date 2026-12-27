// Automated Node unit tests for CrossDeck Web Studio's Apps & SD Data Manager (flasher/sd-store.js).

import assert from "node:assert/strict";
import {
  BACKUP_FORMAT,
  BACKUP_FORMAT_V1,
  BACKUP_FORMAT_V2,
  BrowserFsAdapter,
  CorruptStoreError,
  CrossDeckSdStore,
  FRONT_BUTTON_PRESETS,
  LICORICE_XTAPPS,
  MAX_QR_ITEMS,
  MemoryDirectoryAdapter,
  SLEEP_SCREEN_DASHBOARD,
  WASM_MAX_BYTES,
  WASM_MAX_KV_BYTES,
  applyFrontButtonPreset,
  createDemoSdStore,
  detectFrontButtonPreset,
  formatWifiQrPayload,
  normalizePath,
  sanitizeAppId,
  sanitizeKvKey,
  sanitizeXtAppId,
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

// 8. Audit #78: Corrupt JSON protection (refuse overwrite, preserve raw file, allow opt-in backup)
{
  const corruptFs = new MemoryDirectoryAdapter("Corrupt-SD");
  const corruptStore = new CrossDeckSdStore(corruptFs);
  await corruptFs.writeText("/.crossink/todos.json", "{ broken json");
  await corruptFs.writeText("/.crosspoint/settings.json", "{ broken settings");

  const loadedTodos = await corruptStore.loadTodos();
  assert.equal(loadedTodos.corrupt, true);
  assert.equal(loadedTodos.items.length, 0);
  await assert.rejects(() => corruptStore.saveTodos([{ id: "t1", text: "New task", done: false }]), CorruptStoreError);
  assert.equal(await corruptFs.readText("/.crossink/todos.json"), "{ broken json");

  const loadedSettings2 = await corruptStore.loadSettings();
  assert.equal(loadedSettings2.corrupt, true);
  await assert.rejects(() => corruptStore.saveSettings({ uiTheme: 1 }), CorruptStoreError);
  assert.equal(await corruptFs.readText("/.crosspoint/settings.json"), "{ broken settings");

  // Explicit forceBackupAndReplace preserves .bak copy before writing
  await corruptStore.saveTodos([{ id: "t1", text: "Recovered", done: false }], { forceBackupAndReplace: true });
  assert.equal(await corruptFs.readText("/.crossink/todos.json.bak"), "{ broken json");
  assert.equal((await corruptStore.loadTodos()).items.length, 1);
}
console.log("PASS: Corrupt JSON files refuse overwrite and support .bak recovery");

// 9. Audit #78: QR wallet 40-item firmware parity & no silent truncation
{
  assert.equal(MAX_QR_ITEMS, 40);
  const qrFs = new MemoryDirectoryAdapter("QR-SD");
  const qrStore = new CrossDeckSdStore(qrFs);
  const fortyItems = Array.from({ length: 40 }, (_, i) => ({
    id: `qr_${i}`,
    label: `Pass ${i}`,
    category: "text",
    payload: `payload-${i}`,
    pinned: i === 0,
  }));
  await qrStore.saveQrWallet(fortyItems);
  const loaded40 = await qrStore.loadQrWallet();
  assert.equal(loaded40.length, 40);

  // Editing an item at 40 keeps all 40
  loaded40[39].pinned = true;
  await qrStore.saveQrWallet(loaded40);
  assert.equal((await qrStore.loadQrWallet()).length, 40);

  // Attempting to add a 41st item rejects instead of silently truncating
  await assert.rejects(
    () => qrStore.saveQrWallet([...loaded40, { id: "qr_40", label: "Overflow", category: "text", payload: "x" }]),
    /40 items/
  );
  assert.equal((await qrStore.loadQrWallet()).length, 40);
}
console.log("PASS: QR wallet supports 40 items and rejects overflow without truncation");

// 10. Audit #78: Exact dirPath app uninstall & BrowserFsAdapter non-NotFound error propagation
{
  const appFs = new MemoryDirectoryAdapter("Apps-SD");
  const appStore = new CrossDeckSdStore(appFs);
  await appFs.ensureDir("/.crossink/apps/My App!");
  await appFs.writeBytes("/.crossink/apps/My App!/app.wasm", validWasm);
  await appFs.writeText("/.crossink/apps/My App!/app.json", JSON.stringify({ name: "My App" }));
  await appFs.ensureDir("/.crossink/apps/my_app");
  await appFs.writeBytes("/.crossink/apps/my_app/app.wasm", validWasm);
  await appFs.writeText("/.crossink/apps/my_app/app.json", JSON.stringify({ name: "Sanitized Sibling" }));

  const removed = await appStore.uninstallWasmApp("/.crossink/apps/My App!");
  assert.equal(removed, true);
  assert.equal(await appFs.exists("/.crossink/apps/My App!"), false);
  assert.equal(await appFs.exists("/.crossink/apps/my_app"), true);

  const permErr = Object.assign(new Error("Permission revoked"), { name: "NotAllowedError" });
  const fakeRoot = {
    name: "Ejected",
    async getDirectoryHandle() {
      throw permErr;
    },
  };
  const browserAdapter = new BrowserFsAdapter(fakeRoot);
  await assert.rejects(() => browserAdapter.readBytes("/.crosspoint/settings.json"), /Permission revoked/);
}
console.log("PASS: Exact dirPath uninstall and non-NotFound error propagation");

// 11. Audit #78: opds.json excluded from no-credentials backup & atomic pre-write restore validation
{
  const bFs = new MemoryDirectoryAdapter("Backup-SD");
  const bStore = new CrossDeckSdStore(bFs);
  await bStore.writeJson("/.crosspoint/settings.json", { uiTheme: 5 });
  await bStore.writeJson("/.crosspoint/opds.json", { servers: [{ url: "https://opds.example", password: "secret" }] });

  const noCreds = await bStore.exportBackup({ includeCredentials: false });
  assert.equal(noCreds.files["/.crosspoint/opds.json"], undefined);
  const withCreds = await bStore.exportBackup({ includeCredentials: true });
  assert.ok(withCreds.files["/.crosspoint/opds.json"]);

  // Restore with one valid file and one disallowed path must reject BEFORE writing the first file
  const targetFs = new MemoryDirectoryAdapter("Restore-Target");
  const targetStore = new CrossDeckSdStore(targetFs);
  await assert.rejects(
    () =>
      targetStore.restoreBackup({
        format: BACKUP_FORMAT,
        files: {
          "/.crosspoint/settings.json": { encoding: "utf8", data: '{"uiTheme":2}' },
          "/.crosspoint/unlisted_arbitrary.bin": { encoding: "utf8", data: "nope" },
        },
        wasmApps: [],
      }),
    /unsafe path/
  );
  assert.equal(await targetFs.exists("/.crosspoint/settings.json"), false);
}
console.log("PASS: opds.json credential exclusion and pre-write restore validation");

// 12. Issue #63: Lossless Backup v2 (bookmarks, clippings, reading_sessions.jsonl, progress.bin,
//     *.meta.json sidecars, SD plugins w/ token exclusion, category toggles, and v1 compatibility)
{
  const v2Fs = new MemoryDirectoryAdapter("Lossless-V2-SD");
  const v2Store = new CrossDeckSdStore(v2Fs);
  await v2Store.writeJson("/.crosspoint/settings.json", { uiTheme: 5, fontSize: 16 });
  await v2Store.writeJson("/.crosspoint/favorites.json", { books: [{ path: "/Books/Dune.epub", title: "Dune" }] });
  await v2Fs.writeText("/.crosspoint/reading_sessions.jsonl", '{"doc":"0123456789abcdef0123456789abcdef","secs":600}\n');
  await v2Fs.writeText("/.crosspoint/bookmarks/dune.json", '{"bookmarks":[12,45]}');
  await v2Fs.writeText("/.crosspoint/clippings/dune.json", '{"clippings":[{"text":"Fear is the mind-killer"}]}');
  const progressBytes = new Uint8Array([0x03, 0x00, 0x11, 0x00, 0x20, 0x00]);
  await v2Fs.writeBytes("/.crosspoint/epub_12345/progress.bin", progressBytes);
  await v2Fs.writeText("/Books/Dune.epub.meta.json", '{"kosync_doc_id":"0123456789abcdef0123456789abcdef"}');
  await v2Fs.writeText("/.crosspoint/plugins/sync/plugin.lua", "return { name = 'sync' }");
  await v2Fs.writeText("/.crosspoint/plugins/sync/auth_token.json", '{"token":"top-secret"}');
  await v2Fs.writeText("/plugins/custom/config.json", '{"enabled":true}');
  await v2Fs.writeText("/.crosspoint/lcp_passphrases.json", '{"entries":[]}');

  const expNoCreds = await v2Store.exportBackup({ includeCredentials: false });
  assert.equal(expNoCreds.format, BACKUP_FORMAT_V2);
  assert.ok(expNoCreds.files["/.crosspoint/favorites.json"]);
  assert.ok(expNoCreds.files["/.crosspoint/reading_sessions.jsonl"]);
  assert.ok(expNoCreds.files["/.crosspoint/bookmarks/dune.json"]);
  assert.ok(expNoCreds.files["/.crosspoint/clippings/dune.json"]);
  assert.equal(expNoCreds.files["/.crosspoint/epub_12345/progress.bin"]?.encoding, "base64");
  assert.ok(expNoCreds.files["/Books/Dune.epub.meta.json"]);
  assert.ok(expNoCreds.files["/.crosspoint/plugins/sync/plugin.lua"]);
  assert.ok(expNoCreds.files["/plugins/custom/config.json"]);
  assert.equal(expNoCreds.files["/.crosspoint/plugins/sync/auth_token.json"], undefined);
  assert.equal(expNoCreds.files["/.crosspoint/lcp_passphrases.json"], undefined);

  const summary = v2Store.inspectBackup(expNoCreds);
  assert.equal(summary.format, BACKUP_FORMAT_V2);
  assert.equal(summary.categories.bookmarks, 1);
  assert.equal(summary.categories.clippings, 1);
  assert.equal(summary.categories.readingSessions, 1);
  assert.equal(summary.categories.progress, 1);
  assert.equal(summary.categories.sidecars, 1);
  assert.equal(summary.categories.plugins, 2);
  assert.equal(summary.categories.credentials, 0);

  // Restore onto a fresh FAT32 SD card and verify lossless byte-for-byte round-trip
  const freshV2Fs = new MemoryDirectoryAdapter("Fresh-V2-SD");
  const freshV2Store = new CrossDeckSdStore(freshV2Fs);
  const resV2 = await freshV2Store.restoreBackup(expNoCreds);
  assert.equal(resV2.format, BACKUP_FORMAT_V2);
  assert.deepEqual(await freshV2Fs.readBytes("/.crosspoint/epub_12345/progress.bin"), progressBytes);
  assert.equal(await freshV2Fs.readText("/Books/Dune.epub.meta.json"), '{"kosync_doc_id":"0123456789abcdef0123456789abcdef"}');
  assert.equal(await freshV2Fs.readText("/.crosspoint/plugins/sync/plugin.lua"), "return { name = 'sync' }");
  assert.equal(await freshV2Fs.exists("/.crosspoint/plugins/sync/auth_token.json"), false);

  // With includeCredentials: true, plugin token and lcp_passphrases are included
  const expWithCreds = await v2Store.exportBackup({ includeCredentials: true });
  assert.ok(expWithCreds.files["/.crosspoint/plugins/sync/auth_token.json"]);
  assert.ok(expWithCreds.files["/.crosspoint/lcp_passphrases.json"]);
  assert.equal(v2Store.inspectBackup(expWithCreds).categories.credentials, 2);

  // Category toggles exclude disabled groups
  const coreOnly = await v2Store.exportBackup({
    includeCore: true,
    includeReadingHistory: false,
    includeProgress: false,
    includeWasmApps: false,
    includePlugins: false,
    includeCredentials: false,
  });
  assert.equal(coreOnly.files["/.crosspoint/bookmarks/dune.json"], undefined);
  assert.equal(coreOnly.files["/.crosspoint/plugins/sync/plugin.lua"], undefined);
  assert.ok(coreOnly.files["/.crosspoint/settings.json"]);

  // Legacy v1 archives remain 100% restorable
  const v1Archive = {
    format: BACKUP_FORMAT_V1,
    exportedAt: "2026-12-01T00:00:00.000Z",
    includeCredentials: false,
    files: { "/.crosspoint/settings.json": { encoding: "utf8", data: '{"uiTheme":1}' } },
    wasmApps: [],
  };
  const v1Fs = new MemoryDirectoryAdapter("V1-Target");
  const v1Store = new CrossDeckSdStore(v1Fs);
  const v1Res = await v1Store.restoreBackup(v1Archive);
  assert.equal(v1Res.format, BACKUP_FORMAT_V1);
  assert.equal(v1Res.restoredFiles, 1);
  assert.equal((await v1Store.loadSettings()).data.uiTheme, 1);
}
console.log("PASS: Lossless Backup v2 export/restore, token exclusion, toggles, and v1 backward compatibility");

// 13. Licorice Lua XTApps catalog, install, lockscreen activation, and uninstall
{
  assert.equal(LICORICE_XTAPPS.length, 12);
  const litclockEntry = LICORICE_XTAPPS.find((a) => a.id === "litclock");
  assert.ok(litclockEntry);
  assert.equal(litclockEntry.files.length, 27); // manifest.json, index.lua, lockscreen.lua + data/h00..h23.txt
  assert.equal(sanitizeXtAppId("..Word_Clock-1."), "word_clock-1");

  const xtFs = new MemoryDirectoryAdapter("XTApps-SD");
  const xtStore = new CrossDeckSdStore(xtFs);

  // Reject path traversal in XTApp files
  await assert.rejects(
    () =>
      xtStore.installXtApp({
        id: "badapp",
        manifest: { app_id: "badapp", display_name: "Bad" },
        files: [{ path: "../escape.lua", data: "x" }],
      }),
    /Unsafe XTApp file path/
  );

  // Install a lockscreen XTApp with nested files (data/ & lib/)
  const inst = await xtStore.installXtApp({
    id: "tasks",
    manifest: {
      app_id: "tasks",
      display_name: "Tasks",
      version: "1.2",
      author: "Licorice",
      entry: "index.lua",
      lockscreen: { enabled: true, entry: "lockscreen.lua", interval_sec: 120 },
    },
    files: [
      { path: "index.lua", data: "function on_draw() end" },
      { path: "lockscreen.lua", data: "function on_draw() end" },
      { path: "lib/remote.lua", data: "return {}" },
    ],
  });
  assert.equal(inst.dirPath, "/xtapps/tasks");
  assert.equal(inst.fileCount, 4);
  assert.equal(await xtFs.exists("/xtapps/tasks/lib/remote.lua"), true);

  let listed = await xtStore.listXtApps();
  assert.equal(listed.length, 1);
  assert.equal(listed[0].lockscreenEnabled, true);
  assert.equal(listed[0].activeLockscreen, false);

  // Activating lockscreen writes xtapp_lockscreen.json and sets sleepScreen = DASHBOARD_SLEEP (9)
  await xtStore.saveXtLockscreen("tasks", 120);
  assert.equal((await xtStore.loadXtLockscreen()).appId, "tasks");
  assert.equal((await xtStore.loadSettings()).data.sleepScreen, SLEEP_SCREEN_DASHBOARD);
  listed = await xtStore.listXtApps();
  assert.equal(listed[0].activeLockscreen, true);

  // Uninstalling active lockscreen app removes directory and clears xtapp_lockscreen.json
  assert.equal(await xtStore.uninstallXtApp("tasks"), true);
  assert.equal(await xtFs.exists("/xtapps/tasks"), false);
  assert.equal((await xtStore.loadXtLockscreen()).appId, "");
  assert.equal((await xtStore.listXtApps()).length, 0);

  // Reject uninstall outside /xtapps or /.xtapps
  await assert.rejects(() => xtStore.uninstallXtApp("/Books"), /invalid XTApp directory/i);
}
console.log("PASS: Licorice XTApps catalog, install, lockscreen activation, and uninstall");
console.log("ALL CrossDeck SD Manager tests PASSED.");
