// CrossDeck Apps & SD Data Manager UI Controller
// Runs 100% client-side in Chrome/Edge via the File System Access API (showDirectoryPicker),
// with an in-memory Demo SD mode so any visitor can explore the workspace immediately.

import { formatBytes } from "./esp-partition.js";
import {
  BUILTIN_APPS,
  BrowserFsAdapter,
  CrossDeckSdStore,
  FRONT_BUTTON_PRESETS,
  MENU_NAV_AXIS_OPTIONS,
  REFRESH_FREQ_OPTIONS,
  UI_THEME_OPTIONS,
  WASM_MAX_BYTES,
  WASM_MAX_KV_BYTES,
  applyFrontButtonPreset,
  createDemoSdStore,
  detectFrontButtonPreset,
  formatWifiQrPayload,
  sanitizeAppId,
  validateWasmBinary,
} from "./sd-store.js";

const state = {
  mode: "flasher", // "flasher" | "manager"
  subTab: "apps", // "apps" | "settings" | "hub" | "files"
  store: null,
  busy: false,
  selectedKvAppId: null,
  pendingWasmFile: null,
  pendingWasmBytes: null,
  pendingManifestObj: null,
  pendingBackupObj: null,
  starterCatalog: [],
  companionFiles: [],
};

const $ = (id) => document.getElementById(id);

function escapeHtml(str) {
  return String(str ?? "")
    .replace(/&/g, "&amp;")
    .replace(/</g, "&lt;")
    .replace(/>/g, "&gt;")
    .replace(/"/g, "&quot;")
    .replace(/'/g, "&#39;");
}

function showSdBanner(message, tone = "ok") {
  const box = $("sdBanner");
  if (!box) return;
  if (!message) {
    box.className = "callout hidden";
    box.textContent = "";
    return;
  }
  box.className = `callout ${tone}`;
  box.innerHTML = `<div>${escapeHtml(message)}</div>`;
}

// --- Top-Level Workspace Switcher (Flasher vs Apps & SD Manager) ---

function setWorkspaceMode(mode, updateHash = true) {
  state.mode = mode === "manager" ? "manager" : "flasher";
  const isMgr = state.mode === "manager";
  $("workspaceFlasher")?.classList.toggle("hidden", isMgr);
  $("workspaceManager")?.classList.toggle("hidden", !isMgr);
  $("modeBtnFlasher")?.classList.toggle("active", !isMgr);
  $("modeBtnManager")?.classList.toggle("active", isMgr);
  $("modeBtnFlasher")?.setAttribute("aria-selected", String(!isMgr));
  $("modeBtnManager")?.setAttribute("aria-selected", String(isMgr));
  $("navLinkFlasher")?.classList.toggle("active", !isMgr);
  $("navLinkManager")?.classList.toggle("active", isMgr);
  if (updateHash) {
    const targetHash = isMgr ? "#manager" : "#flasher";
    if (window.location.hash !== targetHash) {
      history.replaceState(null, "", targetHash);
    }
  }
}

function setManagerSubTab(tab) {
  state.subTab = tab;
  const tabs = ["apps", "settings", "hub", "files"];
  for (const t of tabs) {
    const active = t === tab;
    $(`sdTabBtn_${t}`)?.classList.toggle("active", active);
    $(`sdTabBtn_${t}`)?.setAttribute("aria-selected", String(active));
    $(`sdPanel_${t}`)?.classList.toggle("hidden", !active);
  }
}

// --- Static Catalogs (mirrored same-origin by build_flasher_pages.py) ---

async function loadOptionalCatalogs() {
  try {
    const res = await fetch("./starter-apps/catalog.json", { cache: "no-store" });
    if (res.ok) {
      const data = await res.json();
      if (Array.isArray(data?.apps)) state.starterCatalog = data.apps;
    }
  } catch {}
  try {
    const res = await fetch("./companion-bundle/manifest-files.json", { cache: "no-store" });
    if (res.ok) {
      const data = await res.json();
      if (Array.isArray(data?.files)) state.companionFiles = data.files;
    }
  } catch {}
  renderStarterCatalog();
}

function renderStarterCatalog() {
  const wrap = $("starterAppsList");
  if (!wrap) return;
  if (state.starterCatalog.length === 0) {
    wrap.innerHTML = `<div class="muted-note">Starter WASM bundles are staged automatically when built with <code>scripts/build_flasher_pages.py</code> (or drop any <code>.wasm</code> file above).</div>`;
    return;
  }
  wrap.innerHTML = state.starterCatalog
    .map(
      (app) => `
      <div class="item-row">
        <div class="item-main">
          <strong>${escapeHtml(app.name)}</strong>
          <span class="badge">${escapeHtml(app.category || "wasm")}</span>
          <span class="mono muted-inline">${escapeHtml(app.id)} · ${formatBytes(app.wasmBytes || 0)}</span>
          <div class="item-sub">${escapeHtml(app.subtitle || "")}</div>
        </div>
        <div class="item-actions">
          <button class="btn btn-sm btn-primary" type="button" data-starter-install="${escapeHtml(app.id)}" ${state.store ? "" : "disabled"}>
            1-Click Install to SD
          </button>
        </div>
      </div>`
    )
    .join("");
}

// --- Open / Demo / Disconnect SD Card ---

async function openRealSdCard() {
  if (!("showDirectoryPicker" in window)) {
    showSdBanner("This browser does not support the File System Access API. Use Chrome, Edge, or Brave — or click Try Demo SD.", "warn");
    return;
  }
  try {
    const handle = await window.showDirectoryPicker({ id: "crossdeck-sd", mode: "readwrite" });
    state.store = new CrossDeckSdStore(new BrowserFsAdapter(handle));
    state.selectedKvAppId = null;
    showSdBanner(`Opened SD card folder "${handle.name}". All changes write directly to the SD card.`, "ok");
    await refreshAll();
  } catch (err) {
    if (err?.name !== "AbortError") {
      showSdBanner(`Could not open SD folder: ${err?.message || err}`, "error");
    }
  }
}

async function openDemoSd() {
  state.store = await createDemoSdStore();
  state.selectedKvAppId = "hello_counter";
  showSdBanner("Demo SD Card loaded in memory — explore apps, KV data, button layouts, todos, QR wallet, and backups safely.", "ok");
  await refreshAll();
}

function closeSd() {
  state.store = null;
  state.selectedKvAppId = null;
  state.pendingBackupObj = null;
  showSdBanner("");
  renderConnectionState(null);
}

function renderConnectionState(summary) {
  const connected = Boolean(state.store);
  const dot = $("sdConnDot");
  if (dot) dot.className = connected ? "dot connected" : "dot";
  if ($("sdConnHeadline")) {
    $("sdConnHeadline").textContent = connected
      ? summary?.isDemo
        ? `Demo SD Active (${summary.name})`
        : `SD Card Connected: ${summary?.name || "SD"}`
      : "No SD card folder opened";
  }
  if ($("sdConnDetail")) {
    $("sdConnDetail").innerHTML = connected
      ? summary?.isDemo
        ? "In-memory preview — plug in your CrossDeck microSD card and click <strong>Open SD Card Folder</strong> to edit real files."
        : "Reading and writing directly to <code>/.crosspoint/</code>, <code>/.crossink/</code>, and user folders on your SD card."
      : "Insert your CrossDeck microSD card (or enable USB Drive on X4 Pro), then click <strong>Open SD Card Folder</strong>.";
  }

  $("sdRefreshBtn")?.classList.toggle("hidden", !connected);
  $("sdCloseBtn")?.classList.toggle("hidden", !connected);
  $("sdWorkspaceBody")?.classList.toggle("hidden", !connected);
  $("sdEmptyPrompt")?.classList.toggle("hidden", connected);
  renderStarterCatalog();
}

// --- Full Refresh ---

async function refreshAll() {
  if (!state.store) {
    renderConnectionState(null);
    return;
  }
  const summary = await state.store.summarize();
  renderConnectionState(summary);
  renderSummaryStrip(summary);
  await Promise.all([renderAppsTab(), renderSettingsTab(), renderHubTab(), renderFilesTab()]);
}

function renderSummaryStrip(s) {
  const setText = (id, val) => {
    const el = $(id);
    if (el) el.textContent = val;
  };
  setText("statWasmApps", `${s.wasmAppCount} installed`);
  setText("statButtonLayout", s.buttonLayoutLabel);
  setText(
    "statAnkiDecks",
    `${s.ankiDeckCount} ${s.ankiDeckCount === 1 ? "deck" : "decks"}${s.flashcardDropCount ? ` (+${s.flashcardDropCount} queued)` : ""}`
  );
  setText("statTodos", `${s.openTodos} open / ${s.totalTodos} total`);
  setText("statQrItems", `${s.qrCount} saved`);
  setText("statBooks", `${s.bookCount} in /Books`);
  const compEl = $("statCompanion");
  if (compEl) {
    compEl.textContent = s.hasCompanion ? "Installed on SD" : "Not installed";
    compEl.className = s.hasCompanion ? "stat-val ok-text" : "stat-val";
  }
  const compBtn = $("installCompanionBtn");
  if (compBtn) {
    compBtn.textContent = s.hasCompanion ? "Update Companion PWA on SD" : "Install Companion PWA to SD";
    compBtn.disabled = state.companionFiles.length === 0;
  }
}

// --- Sub-Tab 1: Apps & KV Data ---

async function renderAppsTab() {
  if (!state.store) return;
  const [wasmApps, appCfg] = await Promise.all([state.store.listWasmApps(), state.store.loadAppConfig()]);
  const pinnedSet = new Set(appCfg.pinned);
  const disabledSet = new Set(appCfg.disabled);

  const compactEl = $("compactDrawerToggle");
  if (compactEl) compactEl.checked = appCfg.compactDrawer !== false;

  const wasmList = $("installedWasmList");
  if (wasmList) {
    if (wasmApps.length === 0) {
      wasmList.innerHTML = `<div class="muted-note">No WASM apps installed under <code>/.crossink/apps/</code> yet. Drop a <code>.wasm</code> file below or install a starter app.</div>`;
    } else {
      wasmList.innerHTML = wasmApps
        .map((app) => {
          const isPinned = pinnedSet.has(app.id);
          const isDisabled = disabledSet.has(app.id);
          const isInspecting = state.selectedKvAppId === app.id;
          return `
          <div class="item-row ${isInspecting ? "selected-row" : ""}">
            <div class="item-main">
              <strong>${escapeHtml(app.name)}</strong>
              <span class="badge">${escapeHtml(app.category)}</span>
              ${isPinned ? `<span class="badge accent">Pinned</span>` : ""}
              ${isDisabled ? `<span class="badge warn">Hidden</span>` : ""}
              <span class="mono muted-inline">${escapeHtml(app.id)} · v${escapeHtml(app.version)} · ${formatBytes(app.wasmBytes)} · ${app.kvCount} KV keys</span>
              <div class="item-sub">${escapeHtml(app.subtitle)}</div>
            </div>
            <div class="item-actions">
              <button class="btn btn-sm" type="button" data-toggle-pin="${escapeHtml(app.id)}">${isPinned ? "Unpin" : "Pin"}</button>
              <button class="btn btn-sm" type="button" data-toggle-hide="${escapeHtml(app.id)}">${isDisabled ? "Show" : "Hide"}</button>
              <button class="btn btn-sm btn-primary" type="button" data-inspect-kv="${escapeHtml(app.id)}">${isInspecting ? "Close Data" : "KV Data"}</button>
              <button class="btn btn-sm btn-danger" type="button" data-uninstall-app="${escapeHtml(app.id)}">Uninstall</button>
            </div>
          </div>`;
        })
        .join("");
    }
  }

  await renderKvInspector();

  const builtinList = $("builtinAppsList");
  if (builtinList) {
    builtinList.innerHTML = BUILTIN_APPS.map((app) => {
      const isPinned = pinnedSet.has(app.id);
      const isDisabled = disabledSet.has(app.id);
      return `
        <div class="compact-app-chip ${isDisabled ? "is-hidden" : ""}">
          <div class="chip-info">
            <strong>${escapeHtml(app.name)}</strong>
            <span>${escapeHtml(app.subtitle)}</span>
          </div>
          <div class="chip-actions">
            <button class="mini-btn ${isPinned ? "active" : ""}" type="button" data-toggle-pin="${escapeHtml(app.id)}" title="Pin to top">${isPinned ? "★ Pinned" : "☆ Pin"}</button>
            <button class="mini-btn ${isDisabled ? "warn" : ""}" type="button" data-toggle-hide="${escapeHtml(app.id)}" title="Show or hide in App Drawer">${isDisabled ? "Hidden" : "Shown"}</button>
          </div>
        </div>`;
    }).join("");
  }
}

async function renderKvInspector() {
  const card = $("kvInspectorCard");
  if (!card) return;
  if (!state.store || !state.selectedKvAppId) {
    card.classList.add("hidden");
    return;
  }
  const appId = state.selectedKvAppId;
  card.classList.remove("hidden");
  $("kvInspectorTitle").textContent = `SD KV Storage: /.crossink/apps/${appId}/data/`;

  const keys = await state.store.listAppKv(appId);
  const tbody = $("kvKeysList");
  if (keys.length === 0) {
    tbody.innerHTML = `<div class="muted-note">No saved keys yet. Add a key below or run this app on your CrossDeck device.</div>`;
    return;
  }
  const rows = [];
  for (const item of keys) {
    const detail = await state.store.readAppKv(appId, item.key);
    const preview =
      detail?.text !== null && detail?.text !== undefined
        ? detail.text.slice(0, 120)
        : `[binary ${detail?.size || 0} bytes]`;
    rows.push(`
      <div class="item-row">
        <div class="item-main">
          <code class="kv-key-name">${escapeHtml(item.key)}</code>
          <span class="mono muted-inline">${formatBytes(item.size)} / ${formatBytes(WASM_MAX_KV_BYTES)}</span>
          <div class="item-sub mono">${escapeHtml(preview)}</div>
        </div>
        <div class="item-actions">
          <button class="btn btn-sm" type="button" data-kv-edit="${escapeHtml(item.key)}">Edit</button>
          <button class="btn btn-sm" type="button" data-kv-download="${escapeHtml(item.key)}">Export</button>
          <button class="btn btn-sm btn-danger" type="button" data-kv-delete="${escapeHtml(item.key)}">Delete</button>
        </div>
      </div>`);
  }
  tbody.innerHTML = rows.join("");
}

// --- Sub-Tab 2: Settings & Controls ---

async function renderSettingsTab() {
  if (!state.store) return;
  const { exists, data } = await state.store.loadSettings();

  const populateSelect = (id, options, selectedVal) => {
    const sel = $(id);
    if (!sel) return;
    sel.innerHTML = options
      .map((o) => `<option value="${escapeHtml(o.value ?? o.id)}">${escapeHtml(o.label)}</option>`)
      .join("");
    sel.value = String(selectedVal);
  };

  const presetId = detectFrontButtonPreset(data);
  const presetOpts = [
    ...FRONT_BUTTON_PRESETS.map((p) => ({ value: p.id, label: p.label })),
    ...(presetId === 5 ? [{ value: 5, label: "Custom (from Remap Front Buttons)" }] : []),
  ];
  populateSelect("setFrontLayout", presetOpts, presetId);
  populateSelect("setMenuSideKeys", MENU_NAV_AXIS_OPTIONS, data.menuNavAxis ?? 0);
  populateSelect("setUiTheme", UI_THEME_OPTIONS, data.uiTheme ?? 5);
  populateSelect("setRefreshFreq", REFRESH_FREQ_OPTIONS, data.refreshFrequency ?? 3);

  if ($("setSleepMinutes")) $("setSleepMinutes").value = String(data.sleepTimeoutMinutes ?? 10);
  if ($("setFastUi")) $("setFastUi").checked = Boolean(data.fastUiRefresh);
  if ($("setNightMode")) $("setNightMode").checked = Boolean(data.screenInverted);
  if ($("setPluginsEnabled")) $("setPluginsEnabled").checked = Boolean(data.pluginsEnabled);
  if ($("settingsFileNote")) {
    $("settingsFileNote").textContent = exists
      ? "Loaded from /.crosspoint/settings.json on SD card. Unknown keys are preserved when saving."
      : "No /.crosspoint/settings.json found yet — saving will create one with CrossDeck defaults.";
  }
  if ($("rawSettingsJson")) {
    $("rawSettingsJson").value = JSON.stringify(data, null, 2);
  }
}

// --- Sub-Tab 3: Hub Data (To-Do, QR Wallet, Anki & Quotes) ---

async function renderHubTab() {
  if (!state.store) return;
  const [todos, qrItems, ankiInfo, quoteFiles] = await Promise.all([
    state.store.loadTodos(),
    state.store.loadQrWallet(),
    state.store.listAnkiDecks(),
    state.store.listFolderFiles("/quotes"),
  ]);

  const todoWrap = $("todoItemsList");
  if (todoWrap) {
    if (todos.items.length === 0) {
      todoWrap.innerHTML = `<div class="muted-note">No tasks in <code>/.crossink/todos.json</code> yet.</div>`;
    } else {
      todoWrap.innerHTML = todos.items
        .map(
          (t) => `
          <div class="item-row ${t.done ? "is-done" : ""}">
            <label class="todo-check-label">
              <input type="checkbox" data-todo-toggle="${escapeHtml(t.id)}" ${t.done ? "checked" : ""} />
              <span>${escapeHtml(t.text)}</span>
              ${t.priority ? `<span class="badge warn">High</span>` : ""}
            </label>
            <button class="btn btn-sm btn-danger" type="button" data-todo-delete="${escapeHtml(t.id)}">Delete</button>
          </div>`
        )
        .join("");
    }
  }

  const qrWrap = $("qrItemsList");
  if (qrWrap) {
    if (qrItems.length === 0) {
      qrWrap.innerHTML = `<div class="muted-note">No QR Wallet passes in <code>/.crossink/qr_wallet.json</code> yet.</div>`;
    } else {
      qrWrap.innerHTML = qrItems
        .map(
          (q) => `
          <div class="item-row">
            <div class="item-main">
              <strong>${escapeHtml(q.label)}</strong>
              <span class="badge">${escapeHtml(q.category)}</span>
              ${q.pinned ? `<span class="badge accent">Pinned</span>` : ""}
              <div class="item-sub mono">${escapeHtml(q.payload.slice(0, 96))}</div>
            </div>
            <div class="item-actions">
              <button class="btn btn-sm" type="button" data-qr-pin="${escapeHtml(q.id)}">${q.pinned ? "Unpin" : "Pin"}</button>
              <button class="btn btn-sm btn-danger" type="button" data-qr-delete="${escapeHtml(q.id)}">Delete</button>
            </div>
          </div>`
        )
        .join("");
    }
  }

  const ankiWrap = $("ankiDecksList");
  if (ankiWrap) {
    const parts = [];
    for (const d of ankiInfo.decks) {
      parts.push(`
        <div class="item-row">
          <div class="item-main">
            <strong>${escapeHtml(d.name || d.id)}</strong>
            <span class="mono muted-inline">${Number(d.total || 0)} cards · ${Number(d.due || 0)} due · ${Number(d.newCount || 0)} new</span>
          </div>
          <span class="badge accent">Synced Deck</span>
        </div>`);
    }
    for (const f of ankiInfo.sdDropFiles) {
      parts.push(`
        <div class="item-row">
          <div class="item-main">
            <code>/flashcards/${escapeHtml(f.name)}</code>
            <span class="mono muted-inline">${formatBytes(f.size)}</span>
          </div>
          <button class="btn btn-sm btn-danger" type="button" data-delete-path="${escapeHtml(f.path)}">Delete</button>
        </div>`);
    }
    ankiWrap.innerHTML =
      parts.length > 0
        ? parts.join("")
        : `<div class="muted-note">No decks yet. Drop <code>.tsv</code>, <code>.csv</code>, <code>.txt</code>, or <code>.jsonl</code> files above — CrossDeck auto-imports <code>/flashcards/</code>.</div>`;
  }

  const quotesWrap = $("quoteFilesList");
  if (quotesWrap) {
    quotesWrap.innerHTML =
      quoteFiles.length > 0
        ? quoteFiles
            .map(
              (f) => `
              <div class="item-row">
                <div class="item-main">
                  <code>/quotes/${escapeHtml(f.name)}</code>
                  <span class="mono muted-inline">${formatBytes(f.size)}</span>
                </div>
                <button class="btn btn-sm btn-danger" type="button" data-delete-path="${escapeHtml(f.path)}">Delete</button>
              </div>`
            )
            .join("")
        : `<div class="muted-note">No custom files in <code>/quotes/</code> yet (CrossDeck seeds starter quotes on first boot).</div>`;
  }
}

// --- Sub-Tab 4: Books, Files & Backup ---

async function renderFilesTab() {
  if (!state.store) return;
  const folders = [
    { path: "/Books", elId: "booksFilesList", empty: "No books in /Books/ yet. Drop EPUB, XTC, XTCH, or TXT files above." },
    { path: "/sleep", elId: "sleepFilesList", empty: "No custom sleep BMPs in /sleep/ yet." },
    { path: "/games", elId: "gamesFilesList", empty: "No .z3 / .z5 Z-Machine stories in /games/ yet." },
  ];
  for (const f of folders) {
    const list = await state.store.listFolderFiles(f.path);
    const el = $(f.elId);
    if (!el) continue;
    el.innerHTML =
      list.length > 0
        ? list
            .map(
              (item) => `
              <div class="item-row">
                <div class="item-main">
                  <code>${escapeHtml(item.name)}</code>
                  <span class="mono muted-inline">${formatBytes(item.size)}</span>
                </div>
                <button class="btn btn-sm btn-danger" type="button" data-delete-path="${escapeHtml(item.path)}">Delete</button>
              </div>`
            )
            .join("")
        : `<div class="muted-note">${escapeHtml(f.empty)}</div>`;
  }
}

// --- Actions ---

async function handleToggleAppPin(appId) {
  if (!state.store) return;
  const cfg = await state.store.loadAppConfig();
  const idx = cfg.pinned.indexOf(appId);
  if (idx >= 0) cfg.pinned.splice(idx, 1);
  else cfg.pinned.push(appId);
  await state.store.saveAppConfig(cfg);
  await renderAppsTab();
  showSdBanner(`Updated pinned apps in /.crossink/apps.json.`, "ok");
}

async function handleToggleAppHide(appId) {
  if (!state.store) return;
  const cfg = await state.store.loadAppConfig();
  const idx = cfg.disabled.indexOf(appId);
  if (idx >= 0) cfg.disabled.splice(idx, 1);
  else cfg.disabled.push(appId);
  await state.store.saveAppConfig(cfg);
  await renderAppsTab();
  showSdBanner(`Updated visible apps in /.crossink/apps.json.`, "ok");
}

async function handleInstallStarterApp(appId) {
  if (!state.store) return;
  const entry = state.starterCatalog.find((a) => a.id === appId);
  if (!entry) return;
  try {
    const [mRes, wRes] = await Promise.all([
      fetch(entry.manifestUrl, { cache: "no-store" }),
      fetch(entry.wasmUrl, { cache: "no-store" }),
    ]);
    if (!mRes.ok || !wRes.ok) throw new Error("Could not fetch starter app files from site.");
    const manifest = await mRes.json();
    const wasmBytes = new Uint8Array(await wRes.arrayBuffer());
    const installed = await state.store.installWasmApp({ id: entry.id, manifest, wasmBytes });
    state.selectedKvAppId = installed.id;
    showSdBanner(`Installed "${installed.name}" (${formatBytes(installed.wasmBytes)}) to ${installed.dirPath}.`, "ok");
    await refreshAll();
  } catch (err) {
    showSdBanner(`Starter app install failed: ${err?.message || err}`, "error");
  }
}

async function handleInstallCompanionPwa() {
  if (!state.store || state.companionFiles.length === 0) return;
  const btn = $("installCompanionBtn");
  if (btn) btn.disabled = true;
  try {
    let copied = 0;
    for (const relPath of state.companionFiles) {
      const res = await fetch(`./companion-bundle/${relPath}`, { cache: "no-store" });
      if (!res.ok) throw new Error(`Failed to fetch ${relPath} (HTTP ${res.status})`);
      const bytes = new Uint8Array(await res.arrayBuffer());
      await state.store.fs.writeBytes(`/.crossink/app/${relPath}`, bytes);
      copied++;
    }
    showSdBanner(`Installed CrossDeck Companion PWA (${copied} files) to /.crossink/app/ on your SD card.`, "ok");
    await refreshAll();
  } catch (err) {
    showSdBanner(`Companion PWA install failed: ${err?.message || err}`, "error");
  } finally {
    if (btn) btn.disabled = false;
  }
}

async function handleUploadFilesToFolder(folderPath, fileList) {
  if (!state.store || !fileList?.length) return;
  try {
    let count = 0;
    for (const file of fileList) {
      const bytes = new Uint8Array(await file.arrayBuffer());
      await state.store.uploadFileToFolder(folderPath, file.name, bytes);
      count++;
    }
    showSdBanner(`Copied ${count} file${count === 1 ? "" : "s"} to ${folderPath} on SD card.`, "ok");
    await refreshAll();
  } catch (err) {
    showSdBanner(`Upload to ${folderPath} failed: ${err?.message || err}`, "error");
  }
}

function downloadBlob(blob, filename) {
  const url = URL.createObjectURL(blob);
  const a = document.createElement("a");
  a.href = url;
  a.download = filename;
  document.body.appendChild(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 10000);
}

// --- Event Wiring ---

function initEvents() {
  $("modeBtnFlasher")?.addEventListener("click", () => setWorkspaceMode("flasher"));
  $("modeBtnManager")?.addEventListener("click", () => setWorkspaceMode("manager"));
  $("navLinkFlasher")?.addEventListener("click", (e) => {
    e.preventDefault();
    setWorkspaceMode("flasher");
    window.scrollTo({ top: 0, behavior: "smooth" });
  });
  $("navLinkManager")?.addEventListener("click", (e) => {
    e.preventDefault();
    setWorkspaceMode("manager");
    window.scrollTo({ top: 0, behavior: "smooth" });
  });

  for (const t of ["apps", "settings", "hub", "files"]) {
    $(`sdTabBtn_${t}`)?.addEventListener("click", () => setManagerSubTab(t));
  }

  $("sdOpenBtn")?.addEventListener("click", openRealSdCard);
  $("sdOpenHeroBtn")?.addEventListener("click", openRealSdCard);
  $("sdDemoBtn")?.addEventListener("click", openDemoSd);
  $("sdDemoHeroBtn")?.addEventListener("click", openDemoSd);
  $("sdRefreshBtn")?.addEventListener("click", async () => {
    await refreshAll();
    showSdBanner("Refreshed SD card contents.", "ok");
  });
  $("sdCloseBtn")?.addEventListener("click", closeSd);
  $("installCompanionBtn")?.addEventListener("click", handleInstallCompanionPwa);

  // Compact Drawer toggle
  $("compactDrawerToggle")?.addEventListener("change", async (e) => {
    if (!state.store) return;
    const cfg = await state.store.loadAppConfig();
    cfg.compactDrawer = e.target.checked;
    await state.store.saveAppConfig(cfg);
    showSdBanner(`Compact App Drawer ${cfg.compactDrawer ? "enabled" : "disabled"} in /.crossink/apps.json.`, "ok");
  });

  // WASM App Installer inputs
  $("wasmFileInput")?.addEventListener("change", async (e) => {
    const file = e.target.files?.[0];
    if (!file) return;
    const bytes = new Uint8Array(await file.arrayBuffer());
    const check = validateWasmBinary(bytes);
    if (!check.ok) {
      state.pendingWasmFile = null;
      state.pendingWasmBytes = null;
      showSdBanner(check.error, "error");
      return;
    }
    state.pendingWasmFile = file;
    state.pendingWasmBytes = bytes;
    const baseName = file.name.replace(/\.wasm$/i, "");
    if (!$("wasmAppIdInput").value.trim()) $("wasmAppIdInput").value = sanitizeAppId(baseName);
    if (!$("wasmAppNameInput").value.trim()) $("wasmAppNameInput").value = baseName;
    $("wasmInstallStatus").textContent = `Ready: ${file.name} (${formatBytes(bytes.length)} / ${formatBytes(WASM_MAX_BYTES)})`;
    $("installWasmBtn").disabled = !state.store;
    showSdBanner("");
  });

  $("manifestFileInput")?.addEventListener("change", async (e) => {
    const file = e.target.files?.[0];
    if (!file) return;
    try {
      const obj = JSON.parse(await file.text());
      state.pendingManifestObj = obj;
      if (obj.id) $("wasmAppIdInput").value = sanitizeAppId(obj.id);
      if (obj.name) $("wasmAppNameInput").value = obj.name;
      if (obj.subtitle || obj.description) $("wasmAppSubInput").value = obj.subtitle || obj.description;
      if (obj.category) $("wasmAppCatInput").value = obj.category;
      showSdBanner(`Loaded manifest ${file.name}.`, "ok");
    } catch (err) {
      showSdBanner(`Invalid app.json: ${err?.message || err}`, "error");
    }
  });

  $("installWasmBtn")?.addEventListener("click", async () => {
    if (!state.store || !state.pendingWasmBytes) return;
    try {
      const id = sanitizeAppId($("wasmAppIdInput").value.trim() || state.pendingManifestObj?.id || "custom_app");
      const manifest = {
        ...(state.pendingManifestObj || {}),
        id,
        name: $("wasmAppNameInput").value.trim() || state.pendingManifestObj?.name || id,
        subtitle: $("wasmAppSubInput").value.trim() || state.pendingManifestObj?.subtitle || "WASM App",
        category: $("wasmAppCatInput").value || "wasm",
        entry: state.pendingManifestObj?.entry || "app.wasm",
      };
      const installed = await state.store.installWasmApp({ id, manifest, wasmBytes: state.pendingWasmBytes });
      state.selectedKvAppId = installed.id;
      showSdBanner(`Installed "${installed.name}" to ${installed.dirPath} (existing data/ preserved).`, "ok");
      await refreshAll();
    } catch (err) {
      showSdBanner(`Install failed: ${err?.message || err}`, "error");
    }
  });

  // KV Editor Save
  $("kvSaveBtn")?.addEventListener("click", async () => {
    if (!state.store || !state.selectedKvAppId) return;
    const key = $("kvKeyInput").value.trim();
    const val = $("kvValueInput").value;
    if (!key) {
      showSdBanner("Enter a key name first.", "warn");
      return;
    }
    try {
      const saved = await state.store.writeAppKv(state.selectedKvAppId, key, val);
      $("kvKeyInput").value = "";
      $("kvValueInput").value = "";
      showSdBanner(`Saved key "${saved.key}" (${formatBytes(saved.size)}) to SD card.`, "ok");
      await refreshAll();
    } catch (err) {
      showSdBanner(`Could not save KV key: ${err?.message || err}`, "error");
    }
  });

  // Delegated click handlers inside workspaceManager
  $("workspaceManager")?.addEventListener("click", async (e) => {
    const btn = e.target.closest("button");
    if (!btn || !state.store) return;

    if (btn.dataset.starterInstall) {
      await handleInstallStarterApp(btn.dataset.starterInstall);
    } else if (btn.dataset.togglePin) {
      await handleToggleAppPin(btn.dataset.togglePin);
    } else if (btn.dataset.toggleHide) {
      await handleToggleAppHide(btn.dataset.toggleHide);
    } else if (btn.dataset.inspectKv) {
      state.selectedKvAppId = state.selectedKvAppId === btn.dataset.inspectKv ? null : btn.dataset.inspectKv;
      await renderAppsTab();
    } else if (btn.dataset.uninstallApp) {
      const appId = btn.dataset.uninstallApp;
      if (!confirm(`Uninstall "${appId}" and delete /.crossink/apps/${appId}/ (including its data/)?`)) return;
      await state.store.uninstallWasmApp(appId);
      if (state.selectedKvAppId === appId) state.selectedKvAppId = null;
      showSdBanner(`Uninstalled "${appId}" from SD card.`, "ok");
      await refreshAll();
    } else if (btn.dataset.kvEdit && state.selectedKvAppId) {
      const detail = await state.store.readAppKv(state.selectedKvAppId, btn.dataset.kvEdit);
      if (detail) {
        $("kvKeyInput").value = detail.key;
        $("kvValueInput").value = detail.text ?? "";
        $("kvValueInput").focus();
      }
    } else if (btn.dataset.kvDownload && state.selectedKvAppId) {
      const detail = await state.store.readAppKv(state.selectedKvAppId, btn.dataset.kvDownload);
      if (detail) {
        downloadBlob(new Blob([detail.bytes], { type: "application/octet-stream" }), `${state.selectedKvAppId}-${detail.key}`);
      }
    } else if (btn.dataset.kvDelete && state.selectedKvAppId) {
      await state.store.deleteAppKv(state.selectedKvAppId, btn.dataset.kvDelete);
      showSdBanner(`Deleted KV key "${btn.dataset.kvDelete}".`, "ok");
      await refreshAll();
    } else if (btn.dataset.todoDelete) {
      const list = await state.store.loadTodos();
      await state.store.saveTodos(list.items.filter((t) => t.id !== btn.dataset.todoDelete));
      await refreshAll();
    } else if (btn.dataset.qrPin) {
      const items = await state.store.loadQrWallet();
      for (const q of items) {
        if (q.id === btn.dataset.qrPin) q.pinned = !q.pinned;
      }
      await state.store.saveQrWallet(items);
      await refreshAll();
    } else if (btn.dataset.qrDelete) {
      const items = await state.store.loadQrWallet();
      await state.store.saveQrWallet(items.filter((q) => q.id !== btn.dataset.qrDelete));
      await refreshAll();
    } else if (btn.dataset.deletePath) {
      if (!confirm(`Delete ${btn.dataset.deletePath} from SD card?`)) return;
      await state.store.deleteFile(btn.dataset.deletePath);
      showSdBanner(`Deleted ${btn.dataset.deletePath}.`, "ok");
      await refreshAll();
    }
  });

  $("workspaceManager")?.addEventListener("change", async (e) => {
    if (!state.store) return;
    const cb = e.target;
    if (cb?.dataset?.todoToggle) {
      const list = await state.store.loadTodos();
      for (const t of list.items) {
        if (t.id === cb.dataset.todoToggle) t.done = cb.checked;
      }
      await state.store.saveTodos(list.items);
      await refreshAll();
    }
  });

  // Settings Save
  $("saveSettingsBtn")?.addEventListener("click", async () => {
    if (!state.store) return;
    try {
      const { data } = await state.store.loadSettings();
      let next = { ...data };
      const presetVal = Number($("setFrontLayout").value);
      if (presetVal >= 0 && presetVal <= 4) {
        next = applyFrontButtonPreset(next, presetVal);
      } else {
        next.crossdeckNavVersion = 2;
      }
      next.menuNavAxis = Number($("setMenuSideKeys").value);
      next.uiTheme = Number($("setUiTheme").value);
      next.refreshFrequency = Number($("setRefreshFreq").value);
      next.sleepTimeoutMinutes = Math.max(1, Math.min(255, Number($("setSleepMinutes").value) || 10));
      next.fastUiRefresh = $("setFastUi").checked ? 1 : 0;
      next.screenInverted = $("setNightMode").checked ? 1 : 0;
      next.pluginsEnabled = $("setPluginsEnabled").checked ? 1 : 0;
      await state.store.saveSettings(next);
      showSdBanner("Saved settings to /.crosspoint/settings.json on SD card.", "ok");
      await refreshAll();
    } catch (err) {
      showSdBanner(`Failed to save settings: ${err?.message || err}`, "error");
    }
  });

  $("saveRawSettingsBtn")?.addEventListener("click", async () => {
    if (!state.store) return;
    try {
      const parsed = JSON.parse($("rawSettingsJson").value);
      await state.store.saveSettings(parsed);
      showSdBanner("Saved raw JSON to /.crosspoint/settings.json.", "ok");
      await refreshAll();
    } catch (err) {
      showSdBanner(`Invalid JSON: ${err?.message || err}`, "error");
    }
  });

  // To-Do Add
  $("addTodoForm")?.addEventListener("submit", async (e) => {
    e.preventDefault();
    if (!state.store) return;
    const text = $("todoTextInput").value.trim();
    if (!text) return;
    const list = await state.store.loadTodos();
    list.items.unshift({
      id: `t_${Date.now().toString(36)}`,
      text,
      done: false,
      priority: $("todoPriorityInput").checked ? 1 : 0,
      updatedAt: Math.floor(Date.now() / 1000),
    });
    await state.store.saveTodos(list.items);
    $("todoTextInput").value = "";
    $("todoPriorityInput").checked = false;
    await refreshAll();
  });

  // QR Wallet Add
  $("qrCategoryInput")?.addEventListener("change", () => {
    const isWifi = $("qrCategoryInput").value === "wifi";
    $("qrPayloadField")?.classList.toggle("hidden", isWifi);
    $("qrWifiFields")?.classList.toggle("hidden", !isWifi);
  });

  $("addQrForm")?.addEventListener("submit", async (e) => {
    e.preventDefault();
    if (!state.store) return;
    const label = $("qrLabelInput").value.trim();
    const category = $("qrCategoryInput").value;
    const payload =
      category === "wifi"
        ? formatWifiQrPayload($("qrWifiSsidInput").value.trim(), $("qrWifiPassInput").value)
        : $("qrPayloadInput").value.trim();
    if (!label || !payload) return;
    const items = await state.store.loadQrWallet();
    items.push({ id: label, label, category, payload, pinned: false });
    await state.store.saveQrWallet(items);
    $("qrLabelInput").value = "";
    $("qrPayloadInput").value = "";
    $("qrWifiSsidInput").value = "";
    $("qrWifiPassInput").value = "";
    await refreshAll();
  });

  // Folder uploads
  $("flashcardsUploadInput")?.addEventListener("change", (e) => handleUploadFilesToFolder("/flashcards", e.target.files));
  $("quotesUploadInput")?.addEventListener("change", (e) => handleUploadFilesToFolder("/quotes", e.target.files));
  $("booksUploadInput")?.addEventListener("change", (e) => handleUploadFilesToFolder("/Books", e.target.files));
  $("sleepUploadInput")?.addEventListener("change", (e) => handleUploadFilesToFolder("/sleep", e.target.files));
  $("gamesUploadInput")?.addEventListener("change", (e) => handleUploadFilesToFolder("/games", e.target.files));

  // SD Backup & Restore
  $("exportBackupBtn")?.addEventListener("click", async () => {
    if (!state.store) return;
    try {
      const includeCredentials = Boolean($("backupIncludeCreds")?.checked);
      const backup = await state.store.exportBackup({ includeCredentials });
      const info = state.store.inspectBackup(backup);
      const stamp = new Date().toISOString().slice(0, 10);
      const blob = new Blob([JSON.stringify(backup, null, 2)], { type: "application/json" });
      downloadBlob(blob, `crossdeck-sd-backup-${stamp}.json`);
      showSdBanner(
        `Exported backup (${info.fileCount} config/data files, ${info.wasmAppCount} WASM apps, ${info.kvCount} KV keys).`,
        "ok"
      );
    } catch (err) {
      showSdBanner(`Backup export failed: ${err?.message || err}`, "error");
    }
  });

  $("restoreBackupJsonInput")?.addEventListener("change", async (e) => {
    const file = e.target.files?.[0];
    if (!file || !state.store) return;
    try {
      const parsed = JSON.parse(await file.text());
      const info = state.store.inspectBackup(parsed);
      state.pendingBackupObj = parsed;
      $("restorePreviewBox").classList.remove("hidden");
      $("restorePreviewText").textContent =
        `Backup from ${info.exportedAt}: ${info.fileCount} config/data files, ${info.wasmAppCount} WASM apps, ${info.kvCount} KV keys` +
        (info.includesCredentials ? " (includes Wi-Fi/account credentials)." : " (credentials excluded).");
    } catch (err) {
      state.pendingBackupObj = null;
      $("restorePreviewBox").classList.add("hidden");
      showSdBanner(`Invalid backup file: ${err?.message || err}`, "error");
    }
  });

  $("confirmRestoreBackupBtn")?.addEventListener("click", async () => {
    if (!state.store || !state.pendingBackupObj) return;
    try {
      const res = await state.store.restoreBackup(state.pendingBackupObj);
      state.pendingBackupObj = null;
      $("restorePreviewBox").classList.add("hidden");
      showSdBanner(
        `Restored ${res.restoredFiles} config/data files, ${res.restoredApps} WASM apps, and ${res.restoredKv} KV keys to SD card.`,
        "ok"
      );
      await refreshAll();
    } catch (err) {
      showSdBanner(`Restore failed: ${err?.message || err}`, "error");
    }
  });
}

function init() {
  const fsSupported = "showDirectoryPicker" in window;
  const pill = $("fsSupportPill");
  if (pill) {
    pill.textContent = fsSupported ? "SD File Access Ready" : "SD Access Needs Chrome/Edge";
    pill.classList.add(fsSupported ? "ok" : "warn");
  }
  if (!fsSupported) {
    $("fsApiWarning")?.classList.remove("hidden");
  }

  initEvents();
  loadOptionalCatalogs();

  if (window.location.hash === "#manager" || window.location.hash === "#sd") {
    setWorkspaceMode("manager", false);
  } else {
    setWorkspaceMode("flasher", false);
  }
  setManagerSubTab("apps");
  renderConnectionState(null);
}

init();
