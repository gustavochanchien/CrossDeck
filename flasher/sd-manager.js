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
  WebSerialFsAdapter,
  applyFrontButtonPreset,
  createDemoSdStore,
  detectFrontButtonPreset,
  formatWifiQrPayload,
  sanitizeAppId,
  validateWasmBinary,
} from "./sd-store.js";

const MANAGER_TABS = ["apps", "install", "drawer", "settings", "hub", "study", "files", "system"];

const state = {
  mode: "flasher", // "flasher" | "manager"
  subTab: "apps",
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
    box.className = "notice hidden";
    box.innerHTML = "";
    return;
  }
  box.className = `notice ${tone}`;
  box.innerHTML = `<div>${escapeHtml(message)}</div><button class="notice-close" type="button" aria-label="Dismiss">&times;</button>`;
  box.querySelector(".notice-close")?.addEventListener("click", () => showSdBanner(""));
}

function setSdProgress(label, pct = 0) {
  const wrap = $("sdProgressWrap");
  if (!wrap) return;
  if (label === null) {
    wrap.classList.add("hidden");
    return;
  }
  const clamped = Math.max(0, Math.min(100, Math.round(pct)));
  wrap.classList.remove("hidden");
  if ($("sdProgressLabel")) $("sdProgressLabel").textContent = label;
  if ($("sdProgressPct")) $("sdProgressPct").textContent = `${clamped}%`;
  if ($("sdProgressFill")) $("sdProgressFill").style.width = `${clamped}%`;
}

function hasWebSerial() {
  return typeof navigator !== "undefined" && "serial" in navigator;
}

// --- Top-Level Workspace Switcher (Flasher vs SD Manager) ---

function setWorkspaceMode(mode, updateHash = true) {
  state.mode = mode === "manager" ? "manager" : "flasher";
  const isMgr = state.mode === "manager";
  $("workspaceFlasher")?.classList.toggle("hidden", isMgr);
  $("workspaceManager")?.classList.toggle("hidden", !isMgr);
  $("modeBtnFlasher")?.classList.toggle("active", !isMgr);
  $("modeBtnManager")?.classList.toggle("active", isMgr);
  $("modeBtnFlasher")?.setAttribute("aria-selected", String(!isMgr));
  $("modeBtnManager")?.setAttribute("aria-selected", String(isMgr));
  if (updateHash) {
    const targetHash = isMgr ? "#manager" : "#flasher";
    if (window.location.hash !== targetHash) {
      history.replaceState(null, "", targetHash);
    }
  }
}

function setManagerSubTab(tab) {
  state.subTab = MANAGER_TABS.includes(tab) ? tab : "apps";
  for (const t of MANAGER_TABS) {
    const active = t === state.subTab;
    const btn = $(`sdTabBtn_${t}`);
    btn?.classList.toggle("active", active);
    if (active) btn?.setAttribute("aria-current", "page");
    else btn?.removeAttribute("aria-current");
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
    wrap.innerHTML = `<div class="empty-row">Starter WASM apps are bundled automatically by <code>scripts/build_flasher_pages.py</code>. You can install any custom <code>.wasm</code> binary below.</div>`;
    return;
  }
  wrap.innerHTML = state.starterCatalog
    .map(
      (app) => `
      <div class="list-row">
        <div class="row-main">
          <div class="row-title">
            <strong>${escapeHtml(app.name)}</strong>
            <span class="tag">${escapeHtml(app.category || "wasm")}</span>
          </div>
          <div class="row-meta">${escapeHtml(app.subtitle || "")} &middot; <span class="mono">${escapeHtml(app.id)} (${formatBytes(app.wasmBytes || 0)})</span></div>
        </div>
        <div class="row-actions">
          <button class="btn btn-sm btn-primary" type="button" data-starter-install="${escapeHtml(app.id)}" ${state.store ? "" : "disabled"}>
            Install
          </button>
        </div>
      </div>`
    )
    .join("");
}

// --- Open / USB-C / Demo / Close SD Card ---

async function closeActiveAdapter() {
  const prevFs = state.store?.fs;
  state.store = null;
  state.selectedKvAppId = null;
  state.pendingBackupObj = null;
  setSdProgress(null);
  if (prevFs && typeof prevFs.close === "function") {
    try {
      await prevFs.close();
    } catch {}
  }
}

async function openRealSdCard() {
  if (!("showDirectoryPicker" in window)) {
    showSdBanner("Direct SD access requires Chrome, Edge, or Brave on desktop — or try Demo SD.", "warn");
    return;
  }
  try {
    const handle = await window.showDirectoryPicker({ id: "crossdeck-sd", mode: "readwrite" });
    await closeActiveAdapter();
    state.store = new CrossDeckSdStore(new BrowserFsAdapter(handle));
    showSdBanner(`Opened "${handle.name}". Changes write directly to your SD card.`, "ok");
    await refreshAll();
  } catch (err) {
    if (err?.name !== "AbortError") {
      showSdBanner(`Could not open SD folder: ${err?.message || err}`, "error");
    }
  }
}

async function requestOtherSerialOwnersRelease() {
  const promises = [];
  window.dispatchEvent(new CustomEvent("crossdeck:release-serial", { detail: { requester: "sd-manager", promises } }));
  if (promises.length > 0) {
    await Promise.allSettled(promises);
  }
}

async function connectViaUsbSerial() {
  if (!hasWebSerial()) {
    showSdBanner(
      "USB-C browser transfer requires WebSerial (Chrome, Edge, or Brave on desktop) — or use scripts/crossdeck_usb_mount.py.",
      "warn"
    );
    return;
  }

  // Release Web Flasher's serial handle first if the user just finished flashing.
  await requestOtherSerialOwnersRelease();

  let port = null;
  try {
    port = await navigator.serial.requestPort();
  } catch (err) {
    if (err?.name === "NotFoundError" || err?.name === "AbortError") {
      return;
    }
    showSdBanner(`Could not pick USB-C port: ${err?.message || err}`, "error");
    return;
  }

  await closeActiveAdapter();
  const adapter = new WebSerialFsAdapter(port, {
    onDisconnect: () => {
      if (state.store?.fs === adapter) {
        state.store = null;
        state.selectedKvAppId = null;
        setSdProgress(null);
        renderConnectionState(null);
      }
    },
  });

  try {
    setSdProgress("Connecting to CrossDeck over USB-C…", 15);
    const info = await adapter.connect();
    setSdProgress(null);
    state.store = new CrossDeckSdStore(adapter);
    const capText = info.sdTotalBytes > 0 ? ` · ${formatBytes(info.sdTotalBytes)} SD` : "";
    showSdBanner(
      `Connected to ${info.model} (fw ${info.firmware}${capText}) over USB-C. Drop books, folders, apps, or backups below.`,
      "ok"
    );
    setManagerSubTab("files");
    await refreshAll();
  } catch (err) {
    setSdProgress(null);
    try {
      await adapter.close();
    } catch {}
    const msg = String(err?.message || err);
    if (/timed out/i.test(msg)) {
      showSdBanner(
        "Reader did not answer USB-C handshake. Open File Transfer → USB Transfer on your CrossDeck device, verify you're using a USB-C data cable (not charge-only), and try again.",
        "error"
      );
    } else if (/already open|in use|busy|failed to open/i.test(msg)) {
      showSdBanner(
        "USB serial port is busy. Disconnect Web Flasher or close any serial monitor, then try again.",
        "error"
      );
    } else {
      showSdBanner(`USB-C connect failed: ${msg}`, "error");
    }
    renderConnectionState(null);
  }
}

async function openDemoSd() {
  await closeActiveAdapter();
  state.store = await createDemoSdStore();
  showSdBanner("Demo SD loaded in memory — explore apps, settings, Hub data, and backups safely.", "ok");
  await refreshAll();
}

async function closeSd() {
  await closeActiveAdapter();
  showSdBanner("");
  renderConnectionState(null);
}

function renderConnectionState(summary) {
  const connected = Boolean(state.store);
  $("sdWorkspaceBody")?.classList.toggle("hidden", !connected);
  $("sdEmptyPrompt")?.classList.toggle("hidden", connected);

  if (connected) {
    const isDemo = Boolean(summary?.isDemo);
    const isUsb = Boolean(summary?.isUsbSerial);
    if ($("sdConnHeadline")) {
      $("sdConnHeadline").textContent = isDemo
        ? "Demo CrossDeck SD"
        : isUsb
          ? summary?.deviceInfo?.model || "CrossDeck USB-C"
          : summary?.name || "CrossDeck SD";
    }
    $("sdDemoBadge")?.classList.toggle("hidden", !isDemo);
    $("sdUsbBadge")?.classList.toggle("hidden", !isUsb);
    if ($("sdConnDetail")) {
      if (isDemo) {
        $("sdConnDetail").textContent = "In-memory preview";
      } else if (isUsb) {
        const fw = summary?.deviceInfo?.firmware ? `fw ${summary.deviceInfo.firmware}` : "USB-Serial SD bridge";
        const cap = summary?.deviceInfo?.sdTotalBytes ? ` · ${formatBytes(summary.deviceInfo.sdTotalBytes)} SD` : "";
        $("sdConnDetail").textContent = `${fw}${cap}`;
      } else {
        $("sdConnDetail").textContent = "Direct SD read/write";
      }
    }
    if ($("sdOpenBtn")) {
      $("sdOpenBtn").textContent = isDemo ? "Open Real SD" : "Switch Folder";
    }
    if ($("sdUsbBtn")) {
      $("sdUsbBtn").classList.toggle("hidden", isUsb);
    }
    if ($("sdCloseBtn")) {
      $("sdCloseBtn").textContent = isUsb ? "Disconnect" : "Close";
    }
  }

  renderStarterCatalog();
}

// --- Full Refresh ---

async function runSafe(label, fn) {
  try {
    return await fn();
  } catch (err) {
    showSdBanner(`${label}: ${err?.message || err}`, "error");
    return undefined;
  }
}

async function refreshAll() {
  if (!state.store) {
    renderConnectionState(null);
    return;
  }
  const summary = await state.store.summarize();
  renderConnectionState(summary);
  renderSidebarCounts(summary);
  await Promise.all([renderAppsTab(), renderSettingsTab(), renderHubTab(), renderFilesTab()]);
  if (state.store.corruptFiles && state.store.corruptFiles.size > 0) {
    const paths = Array.from(state.store.corruptFiles.keys()).join(", ");
    showSdBanner(
      `Unreadable JSON detected (${paths}). Saving over these files is blocked to prevent data loss — repair or back them up first.`,
      "error"
    );
  }
}

function renderSidebarCounts(s) {
  const setText = (id, val) => {
    const el = $(id);
    if (el) el.textContent = String(val);
  };
  setText("navCountApps", s.wasmAppCount);
  setText("navCountHub", s.openTodos + s.qrCount);
  setText("navCountStudy", s.ankiDeckCount + s.flashcardDropCount);
  setText("navCountBooks", s.bookCount);

  const compEl = $("statCompanion");
  if (compEl) {
    compEl.textContent = s.hasCompanion ? "Installed on SD" : "Not installed";
    compEl.className = s.hasCompanion ? "ok-text" : "";
  }
  const compBtn = $("installCompanionBtn");
  if (compBtn) {
    compBtn.textContent = s.hasCompanion ? "Update Companion PWA" : "Install Companion PWA";
    compBtn.disabled = state.companionFiles.length === 0;
  }
}

// --- Panel 1 & 3: Installed WASM Apps, KV Data & Hub Drawer ---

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
      wasmList.innerHTML = `<div class="empty-row">No WASM apps installed yet. Click <strong>+ Install App</strong> to add a starter or custom <code>.wasm</code> app.</div>`;
    } else {
      wasmList.innerHTML = wasmApps
        .map((app) => {
          const isPinned = pinnedSet.has(app.id);
          const isDisabled = disabledSet.has(app.id);
          const isInspecting = state.selectedKvAppId === app.id;
          return `
          <div class="list-row ${isInspecting ? "selected-row" : ""}">
            <div class="row-main">
              <div class="row-title">
                <strong>${escapeHtml(app.name)}</strong>
                <span class="tag">${escapeHtml(app.category)}</span>
                ${isPinned ? `<span class="tag accent">Pinned</span>` : ""}
                ${isDisabled ? `<span class="tag warn">Hidden</span>` : ""}
              </div>
              <div class="row-meta">${escapeHtml(app.subtitle)} &middot; <span class="mono">v${escapeHtml(app.version)} &middot; ${formatBytes(app.wasmBytes)} &middot; ${app.kvCount} ${app.kvCount === 1 ? "key" : "keys"}</span></div>
            </div>
            <div class="row-actions">
              <button class="btn btn-sm ${isInspecting ? "btn-primary" : ""}" type="button" data-inspect-kv="${escapeHtml(app.id)}">${isInspecting ? "Close KV" : "KV Data"}</button>
              <button class="btn btn-sm btn-ghost" type="button" data-toggle-pin="${escapeHtml(app.id)}">${isPinned ? "Unpin" : "Pin"}</button>
              <button class="btn btn-sm btn-ghost" type="button" data-toggle-hide="${escapeHtml(app.id)}">${isDisabled ? "Show" : "Hide"}</button>
              <button class="btn btn-sm btn-danger-ghost" type="button" data-uninstall-app="${escapeHtml(app.id)}" data-uninstall-dir="${escapeHtml(app.dirPath)}">Remove</button>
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
        <div class="drawer-app-row ${isDisabled ? "is-hidden" : ""}">
          <div class="drawer-app-info">
            <strong>${escapeHtml(app.name)}</strong>
            <span>${escapeHtml(app.subtitle)}</span>
          </div>
          <div class="row-actions">
            <button class="mini-btn ${isPinned ? "active" : ""}" type="button" data-toggle-pin="${escapeHtml(app.id)}">${isPinned ? "★ Pinned" : "Pin"}</button>
            <button class="mini-btn ${isDisabled ? "warn" : ""}" type="button" data-toggle-hide="${escapeHtml(app.id)}">${isDisabled ? "Hidden" : "Shown"}</button>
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
  $("kvInspectorTitle").textContent = `KV Data · ${appId}`;

  const keys = await state.store.listAppKv(appId);
  const tbody = $("kvKeysList");
  if (keys.length === 0) {
    tbody.innerHTML = `<div class="empty-row">No saved keys yet. Click <strong>+ Add Key</strong> or run this app on your CrossDeck device.</div>`;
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
      <div class="list-row">
        <div class="row-main">
          <div class="row-title">
            <code style="font-weight: 700;">${escapeHtml(item.key)}</code>
            <span class="tag mono">${formatBytes(item.size)}</span>
          </div>
          <div class="row-meta mono">${escapeHtml(preview)}</div>
        </div>
        <div class="row-actions">
          <button class="btn btn-sm btn-ghost" type="button" data-kv-edit="${escapeHtml(item.key)}">Edit</button>
          <button class="btn btn-sm btn-ghost" type="button" data-kv-download="${escapeHtml(item.key)}">Export</button>
          <button class="btn btn-sm btn-danger-ghost" type="button" data-kv-delete="${escapeHtml(item.key)}">Delete</button>
        </div>
      </div>`);
  }
  tbody.innerHTML = rows.join("");
}

// --- Panel 4: Controls & Settings ---

function renderButtonPreview() {
  const presetVal = Number($("setFrontLayout")?.value ?? 0);
  const sideAxis = Number($("setMenuSideKeys")?.value ?? 0);
  const sideIsLR = sideAxis === 0 || sideAxis === 1;
  const preset = FRONT_BUTTON_PRESETS.find((p) => p.id === presetVal) || FRONT_BUTTON_PRESETS[0];

  const slotLabels = ["", "", "", ""];
  slotLabels[preset.left] = sideIsLR ? "Up" : "Left";
  slotLabels[preset.confirm] = "Select";
  slotLabels[preset.back] = "Back";
  slotLabels[preset.right] = sideIsLR ? "Down" : "Right";

  for (let i = 0; i < 4; i++) {
    const cap = $(`prevKey${i}`);
    if (!cap) continue;
    cap.textContent = slotLabels[i];
    cap.classList.toggle("primary", i === preset.confirm);
  }

  const sideEl = $("prevSideKeys");
  if (sideEl) {
    if (sideAxis === 0) sideEl.textContent = "Side keys: < / > on X3 · Up / Down on X4";
    else if (sideAxis === 1) sideEl.textContent = "Side keys: < / > (Left / Right)";
    else sideEl.textContent = "Side keys: Up / Down";
  }
}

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
      ? "Loaded from /.crosspoint/settings.json. Unknown keys are preserved."
      : "Saving will create /.crosspoint/settings.json with CrossDeck defaults.";
  }
  if ($("rawSettingsJson")) {
    $("rawSettingsJson").value = JSON.stringify(data, null, 2);
  }
  renderButtonPreview();
}

// --- Panel 5 & 6: To-Do, QR Wallet, Flashcards & Quotes ---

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
      todoWrap.innerHTML = `<div class="empty-row">No tasks yet — add one above to sync with your device.</div>`;
    } else {
      todoWrap.innerHTML = todos.items
        .map(
          (t) => `
          <div class="list-row ${t.done ? "is-done" : ""}">
            <label class="todo-check-label row-main">
              <input type="checkbox" data-todo-toggle="${escapeHtml(t.id)}" ${t.done ? "checked" : ""} />
              <span>${escapeHtml(t.text)}</span>
              ${t.priority ? `<span class="tag warn">High</span>` : ""}
            </label>
            <div class="row-actions">
              <button class="btn btn-sm btn-danger-ghost" type="button" data-todo-delete="${escapeHtml(t.id)}">Delete</button>
            </div>
          </div>`
        )
        .join("");
    }
  }

  const qrWrap = $("qrItemsList");
  if (qrWrap) {
    if (qrItems.length === 0) {
      qrWrap.innerHTML = `<div class="empty-row">No saved passes yet. Click <strong>+ Add Pass</strong> for Wi-Fi networks, URLs, or tickets.</div>`;
    } else {
      qrWrap.innerHTML = qrItems
        .map(
          (q) => `
          <div class="list-row">
            <div class="row-main">
              <div class="row-title">
                <strong>${escapeHtml(q.label)}</strong>
                <span class="tag">${escapeHtml(q.category)}</span>
                ${q.pinned ? `<span class="tag accent">Pinned</span>` : ""}
              </div>
              <div class="row-meta mono">${escapeHtml(q.payload.slice(0, 96))}</div>
            </div>
            <div class="row-actions">
              <button class="btn btn-sm btn-ghost" type="button" data-qr-pin="${escapeHtml(q.id)}">${q.pinned ? "Unpin" : "Pin"}</button>
              <button class="btn btn-sm btn-danger-ghost" type="button" data-qr-delete="${escapeHtml(q.id)}">Delete</button>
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
        <div class="list-row">
          <div class="row-main">
            <div class="row-title">
              <strong>${escapeHtml(d.name || d.id)}</strong>
              <span class="tag accent">Synced</span>
            </div>
            <div class="row-meta mono">${Number(d.total || 0)} cards &middot; ${Number(d.due || 0)} due &middot; ${Number(d.newCount || 0)} new</div>
          </div>
        </div>`);
    }
    for (const f of ankiInfo.sdDropFiles) {
      parts.push(`
        <div class="list-row">
          <div class="row-main">
            <div class="row-title">
              <code>${escapeHtml(f.name)}</code>
              <span class="tag">Queued</span>
            </div>
            <div class="row-meta mono">${formatBytes(f.size)}</div>
          </div>
          <div class="row-actions">
            <button class="btn btn-sm btn-danger-ghost" type="button" data-delete-path="${escapeHtml(f.path)}">Delete</button>
          </div>
        </div>`);
    }
    ankiWrap.innerHTML =
      parts.length > 0
        ? parts.join("")
        : `<div class="empty-row">No decks yet. Click <strong>+ Add Decks</strong> to import <code>.tsv</code>, <code>.csv</code>, <code>.txt</code>, or <code>.jsonl</code> cards.</div>`;
  }

  const quotesWrap = $("quoteFilesList");
  if (quotesWrap) {
    quotesWrap.innerHTML =
      quoteFiles.length > 0
        ? quoteFiles
            .map(
              (f) => `
              <div class="list-row">
                <div class="row-main">
                  <code>${escapeHtml(f.name)}</code>
                  <div class="row-meta mono">${formatBytes(f.size)}</div>
                </div>
                <div class="row-actions">
                  <button class="btn btn-sm btn-danger-ghost" type="button" data-delete-path="${escapeHtml(f.path)}">Delete</button>
                </div>
              </div>`
            )
            .join("")
        : `<div class="empty-row">No custom files in <code>/quotes/</code> (CrossDeck seeds starter quotes on first boot).</div>`;
  }
}

// --- Panel 7: Books & Media ---

async function renderFilesTab() {
  if (!state.store) return;
  const folders = [
    {
      path: "/Books",
      elId: "booksFilesList",
      includeDirs: true,
      empty: "No books in /Books/ yet. Drop files or folders above to copy EPUB, XTC, FB2, or TXT files.",
    },
    { path: "/sleep", elId: "sleepFilesList", includeDirs: false, empty: "No custom BMP sleep covers in /sleep/ yet." },
    { path: "/games", elId: "gamesFilesList", includeDirs: false, empty: "No Z-Machine story files (.z3 / .z5) in /games/ yet." },
  ];
  for (const f of folders) {
    const list = f.includeDirs
      ? await state.store.listFolderEntries(f.path)
      : await state.store.listFolderFiles(f.path);
    const el = $(f.elId);
    if (!el) continue;
    el.innerHTML =
      list.length > 0
        ? list
            .map((item) => {
              const isDir = item.kind === "directory";
              return `
              <div class="list-row">
                <div class="row-main">
                  <div class="row-title">
                    <code>${escapeHtml(isDir ? `${item.name}/` : item.name)}</code>
                    ${isDir ? `<span class="tag">Folder</span>` : ""}
                  </div>
                  <div class="row-meta mono">${isDir ? escapeHtml(item.path) : formatBytes(item.size)}</div>
                </div>
                <div class="row-actions">
                  ${
                    isDir
                      ? `<button class="btn btn-sm btn-danger-ghost" type="button" data-delete-dir="${escapeHtml(item.path)}">Delete Folder</button>`
                      : `<button class="btn btn-sm btn-ghost" type="button" data-download-path="${escapeHtml(item.path)}">Download</button>
                         <button class="btn btn-sm btn-danger-ghost" type="button" data-delete-path="${escapeHtml(item.path)}">Delete</button>`
                  }
                </div>
              </div>`;
            })
            .join("")
        : `<div class="empty-row">${escapeHtml(f.empty)}</div>`;
  }
}

// --- Actions ---

async function handleToggleAppPin(appId) {
  if (!state.store) return;
  await runSafe("Could not update pinned apps", async () => {
    const cfg = await state.store.loadAppConfig();
    const idx = cfg.pinned.indexOf(appId);
    if (idx >= 0) cfg.pinned.splice(idx, 1);
    else cfg.pinned.push(appId);
    await state.store.saveAppConfig(cfg);
    await renderAppsTab();
    showSdBanner("Updated pinned apps.", "ok");
  });
}

async function handleToggleAppHide(appId) {
  if (!state.store) return;
  await runSafe("Could not update app visibility", async () => {
    const cfg = await state.store.loadAppConfig();
    const idx = cfg.disabled.indexOf(appId);
    if (idx >= 0) cfg.disabled.splice(idx, 1);
    else cfg.disabled.push(appId);
    await state.store.saveAppConfig(cfg);
    await renderAppsTab();
    showSdBanner("Updated app visibility.", "ok");
  });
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
    showSdBanner(`Installed "${installed.name}" (${formatBytes(installed.wasmBytes)}) to SD.`, "ok");
    await refreshAll();
    setManagerSubTab("apps");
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
    showSdBanner(`Installed CrossDeck Companion PWA (${copied} files) to /.crossink/app/.`, "ok");
    await refreshAll();
  } catch (err) {
    showSdBanner(`Companion PWA install failed: ${err?.message || err}`, "error");
  } finally {
    if (btn) btn.disabled = false;
  }
}

function isIgnoredTransferFile(relPath) {
  const parts = String(relPath || "").replace(/\\/g, "/").split("/");
  return parts.some((p) => p === ".DS_Store" || p === "Thumbs.db" || p.startsWith("._"));
}

async function readFsEntryRecursive(entry, prefix = "") {
  if (!entry) return [];
  if (entry.isFile) {
    const file = await new Promise((resolve, reject) => entry.file(resolve, reject));
    const rel = prefix ? `${prefix}/${file.name}` : file.name;
    return isIgnoredTransferFile(rel) ? [] : [{ file, relativePath: rel }];
  }
  if (entry.isDirectory) {
    const dirPrefix = prefix ? `${prefix}/${entry.name}` : entry.name;
    const reader = entry.createReader();
    const collected = [];
    while (true) {
      const batch = await new Promise((resolve, reject) => reader.readEntries(resolve, reject));
      if (!batch || batch.length === 0) break;
      for (const child of batch) {
        const sub = await readFsEntryRecursive(child, dirPrefix);
        collected.push(...sub);
      }
    }
    return collected;
  }
  return [];
}

async function collectDroppedItems(dataTransfer) {
  const items = Array.from(dataTransfer?.items || []);
  const hasEntries = items.some((it) => typeof it.webkitGetAsEntry === "function");
  if (hasEntries) {
    // Snapshot all FileSystemEntry handles synchronously before awaiting:
    // Chromium clears DataTransferItem access once the drop handler yields.
    const rootEntries = items.map((it) => it.webkitGetAsEntry?.()).filter(Boolean);
    const out = [];
    for (const entry of rootEntries) {
      out.push(...(await readFsEntryRecursive(entry)));
    }
    return out;
  }
  return Array.from(dataTransfer?.files || [])
    .filter((f) => !isIgnoredTransferFile(f.webkitRelativePath || f.name))
    .map((file) => ({ file, relativePath: file.webkitRelativePath || file.name }));
}

async function handleUploadEntriesToFolder(folderPath, entries) {
  if (!state.store || !entries?.length) return;
  const totalBytes = entries.reduce((sum, item) => sum + (item.file?.size || 0), 0);
  const startedAt = performance.now();
  let completedBytes = 0;
  let count = 0;

  try {
    for (const { file, relativePath } of entries) {
      const bytes = new Uint8Array(await file.arrayBuffer());
      const labelBase = `Copying ${count + 1}/${entries.length}: ${relativePath}`;
      setSdProgress(labelBase, totalBytes > 0 ? (completedBytes / totalBytes) * 100 : 0);

      await state.store.uploadRelativeFileToFolder(folderPath, relativePath, bytes, (evt) => {
        const overall = completedBytes + (evt?.transferred || 0);
        const elapsedSec = Math.max(0.05, (performance.now() - startedAt) / 1000);
        const kbps = Math.round(overall / 1024 / elapsedSec);
        const pct = totalBytes > 0 ? (overall / totalBytes) * 100 : 100;
        setSdProgress(`${labelBase} (${kbps} KB/s)`, pct);
      });
      completedBytes += bytes.length;
      count++;
    }
    const elapsedSec = Math.max(0.05, (performance.now() - startedAt) / 1000);
    const avgKbps = Math.round(completedBytes / 1024 / elapsedSec);
    setSdProgress(null);
    showSdBanner(
      `Copied ${count} file${count === 1 ? "" : "s"} (${formatBytes(completedBytes)}${completedBytes > 0 ? `, ${avgKbps} KB/s` : ""}) to ${folderPath}.`,
      "ok"
    );
    await refreshAll();
  } catch (err) {
    setSdProgress(null);
    showSdBanner(`Upload to ${folderPath} failed: ${err?.message || err}`, "error");
  }
}

async function handleUploadFilesToFolder(folderPath, fileList) {
  if (!state.store || !fileList?.length) return;
  const entries = Array.from(fileList)
    .filter((f) => !isIgnoredTransferFile(f.webkitRelativePath || f.name))
    .map((file) => ({ file, relativePath: file.webkitRelativePath || file.name }));
  await handleUploadEntriesToFolder(folderPath, entries);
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

  for (const t of MANAGER_TABS) {
    $(`sdTabBtn_${t}`)?.addEventListener("click", () => setManagerSubTab(t));
  }

  $("jumpInstallBtn")?.addEventListener("click", () => setManagerSubTab("install"));
  $("sdUsbHeroBtn")?.addEventListener("click", connectViaUsbSerial);
  $("sdUsbBtn")?.addEventListener("click", connectViaUsbSerial);
  $("sdOpenBtn")?.addEventListener("click", openRealSdCard);
  $("sdOpenHeroBtn")?.addEventListener("click", openRealSdCard);
  $("sdDemoHeroBtn")?.addEventListener("click", openDemoSd);
  $("sdRefreshBtn")?.addEventListener("click", () =>
    runSafe("Refresh failed", async () => {
      await refreshAll();
      if (!state.store?.corruptFiles?.size) {
        showSdBanner("Refreshed SD contents.", "ok");
      }
    })
  );
  $("sdCloseBtn")?.addEventListener("click", closeSd);
  $("installCompanionBtn")?.addEventListener("click", handleInstallCompanionPwa);
  window.addEventListener("crossdeck:release-serial", (e) => {
    if (e.detail?.requester === "sd-manager") return;
    if (state.store?.fs?.isUsbSerial) {
      e.detail?.promises?.push(closeSd());
    }
  });
  window.addEventListener("beforeunload", () => {
    if (state.store?.fs && typeof state.store.fs.close === "function") {
      state.store.fs.close();
    }
  });

  // KV Inspector editor toggle
  $("toggleKvAddBtn")?.addEventListener("click", () => {
    const wrap = $("kvEditorWrap");
    if (!wrap) return;
    wrap.classList.toggle("hidden");
    if (!wrap.classList.contains("hidden")) {
      $("kvKeyInput")?.focus();
    }
  });
  $("kvCancelBtn")?.addEventListener("click", () => {
    $("kvEditorWrap")?.classList.add("hidden");
    if ($("kvKeyInput")) $("kvKeyInput").value = "";
    if ($("kvValueInput")) $("kvValueInput").value = "";
  });
  $("closeKvBtn")?.addEventListener("click", () =>
    runSafe("Could not refresh apps", async () => {
      state.selectedKvAppId = null;
      $("kvEditorWrap")?.classList.add("hidden");
      await renderAppsTab();
    })
  );

  // QR Wallet collapsible form
  $("toggleQrFormBtn")?.addEventListener("click", () => {
    const form = $("addQrForm");
    if (!form) return;
    form.classList.toggle("hidden");
    if (!form.classList.contains("hidden")) {
      $("qrLabelInput")?.focus();
    }
  });
  $("cancelQrFormBtn")?.addEventListener("click", () => {
    $("addQrForm")?.classList.add("hidden");
  });

  // Live button layout preview
  $("setFrontLayout")?.addEventListener("change", renderButtonPreview);
  $("setMenuSideKeys")?.addEventListener("change", renderButtonPreview);

  // Compact Drawer toggle
  $("compactDrawerToggle")?.addEventListener("change", (e) =>
    runSafe("Could not update drawer setting", async () => {
      if (!state.store) return;
      const cfg = await state.store.loadAppConfig();
      cfg.compactDrawer = e.target.checked;
      await state.store.saveAppConfig(cfg);
      showSdBanner(`Compact App Drawer ${cfg.compactDrawer ? "enabled" : "disabled"}.`, "ok");
    })
  );

  // WASM App Installer inputs
  $("wasmFileInput")?.addEventListener("change", (e) =>
    runSafe("Could not read WASM file", async () => {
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
    })
  );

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
      setManagerSubTab("apps");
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
      $("kvEditorWrap")?.classList.add("hidden");
      showSdBanner(`Saved key "${saved.key}" (${formatBytes(saved.size)}).`, "ok");
      await refreshAll();
    } catch (err) {
      showSdBanner(`Could not save KV key: ${err?.message || err}`, "error");
    }
  });

  // Delegated click handlers inside workspaceManager
  $("workspaceManager")?.addEventListener("click", (e) =>
    runSafe("SD action failed", async () => {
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
        $("kvEditorWrap")?.classList.add("hidden");
        await renderAppsTab();
      } else if (btn.dataset.uninstallApp) {
        const appId = btn.dataset.uninstallApp;
        const dirPath = btn.dataset.uninstallDir || `/.crossink/apps/${appId}`;
        if (!confirm(`Uninstall "${appId}" and delete ${dirPath}/ (including its data/)?`)) return;
        const removed = await state.store.uninstallWasmApp(dirPath);
        if (!removed) {
          showSdBanner(`Could not remove "${appId}" (${dirPath} not found or could not be deleted).`, "error");
          return;
        }
        if (state.selectedKvAppId === appId) state.selectedKvAppId = null;
        showSdBanner(`Removed "${appId}" from SD card.`, "ok");
        await refreshAll();
      } else if (btn.dataset.kvEdit && state.selectedKvAppId) {
        const detail = await state.store.readAppKv(state.selectedKvAppId, btn.dataset.kvEdit);
        if (detail) {
          $("kvEditorWrap")?.classList.remove("hidden");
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
        const removed = await state.store.deleteAppKv(state.selectedKvAppId, btn.dataset.kvDelete);
        if (!removed) {
          showSdBanner(`Could not delete KV key "${btn.dataset.kvDelete}".`, "error");
          return;
        }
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
      } else if (btn.dataset.downloadPath) {
        const path = btn.dataset.downloadPath;
        try {
          setSdProgress(`Downloading ${path}…`, 50);
          const bytes = await state.store.fs.readBytes(path);
          setSdProgress(null);
          if (!bytes) {
            showSdBanner(`Could not read ${path}.`, "error");
          } else {
            const name = path.split("/").pop() || "download.bin";
            downloadBlob(new Blob([bytes], { type: "application/octet-stream" }), name);
          }
        } catch (err) {
          setSdProgress(null);
          showSdBanner(`Download failed: ${err?.message || err}`, "error");
        }
      } else if (btn.dataset.deleteDir) {
        if (!confirm(`Delete folder ${btn.dataset.deleteDir} and everything inside it?`)) return;
        const removed = await state.store.deleteDir(btn.dataset.deleteDir);
        if (!removed) {
          showSdBanner(`Could not delete folder ${btn.dataset.deleteDir}.`, "error");
          return;
        }
        showSdBanner(`Deleted folder ${btn.dataset.deleteDir}.`, "ok");
        await refreshAll();
      } else if (btn.dataset.deletePath) {
        if (!confirm(`Delete ${btn.dataset.deletePath} from SD card?`)) return;
        const removed = await state.store.deleteFile(btn.dataset.deletePath);
        if (!removed) {
          showSdBanner(`Could not delete ${btn.dataset.deletePath}.`, "error");
          return;
        }
        showSdBanner(`Deleted ${btn.dataset.deletePath}.`, "ok");
        await refreshAll();
      }
    })
  );

  $("workspaceManager")?.addEventListener("change", (e) =>
    runSafe("Could not update task", async () => {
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
    })
  );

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
      showSdBanner("Saved settings to /.crosspoint/settings.json.", "ok");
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
  $("addTodoForm")?.addEventListener("submit", (e) => {
    e.preventDefault();
    runSafe("Could not save task", async () => {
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
  });

  // QR Wallet Add
  $("qrCategoryInput")?.addEventListener("change", () => {
    const isWifi = $("qrCategoryInput").value === "wifi";
    $("qrPayloadField")?.classList.toggle("hidden", isWifi);
    $("qrWifiFields")?.classList.toggle("hidden", !isWifi);
  });

  $("addQrForm")?.addEventListener("submit", (e) => {
    e.preventDefault();
    runSafe("Could not save QR item", async () => {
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
      $("addQrForm")?.classList.add("hidden");
      showSdBanner(`Saved "${label}" to QR Wallet.`, "ok");
      await refreshAll();
    });
  });

  // Folder uploads & drag-and-drop
  $("flashcardsUploadInput")?.addEventListener("change", (e) => handleUploadFilesToFolder("/flashcards", e.target.files));
  $("quotesUploadInput")?.addEventListener("change", (e) => handleUploadFilesToFolder("/quotes", e.target.files));
  $("booksUploadInput")?.addEventListener("change", (e) => {
    handleUploadFilesToFolder("/Books", e.target.files);
    e.target.value = "";
  });
  $("booksFolderInput")?.addEventListener("change", (e) => {
    handleUploadFilesToFolder("/Books", e.target.files);
    e.target.value = "";
  });
  $("sleepUploadInput")?.addEventListener("change", (e) => handleUploadFilesToFolder("/sleep", e.target.files));
  $("gamesUploadInput")?.addEventListener("change", (e) => handleUploadFilesToFolder("/games", e.target.files));

  const booksDropzone = $("booksDropzone");
  if (booksDropzone) {
    booksDropzone.addEventListener("click", () => $("booksUploadInput")?.click());
    booksDropzone.addEventListener("keydown", (e) => {
      if (e.key === "Enter" || e.key === " ") {
        e.preventDefault();
        $("booksUploadInput")?.click();
      }
    });
    const setOver = (on) => booksDropzone.classList.toggle("dragover", on);
    booksDropzone.addEventListener("dragover", (e) => {
      e.preventDefault();
      setOver(true);
    });
    booksDropzone.addEventListener("dragleave", () => setOver(false));
    booksDropzone.addEventListener("drop", (e) => {
      e.preventDefault();
      setOver(false);
      runSafe("Drop upload failed", async () => {
        if (!state.store) return;
        const entries = await collectDroppedItems(e.dataTransfer);
        if (entries.length === 0) {
          showSdBanner("No transferable files found in dropped selection.", "warn");
          return;
        }
        await handleUploadEntriesToFolder("/Books", entries);
      });
    });
  }

  // SD Backup & Restore (v2 lossless, v1 backward-compatible)
  function formatBackupSummary(info) {
    const c = info.categories || {};
    const parts = [];
    if (c.core) parts.push(`${c.core} core/settings`);
    if (c.bookmarks) parts.push(`${c.bookmarks} bookmarks`);
    if (c.clippings) parts.push(`${c.clippings} clippings`);
    if (c.readingSessions) parts.push(`${c.readingSessions} session logs`);
    if (c.progress || c.sidecars) parts.push(`${(c.progress || 0) + (c.sidecars || 0)} progress/sidecars`);
    if (c.plugins) parts.push(`${c.plugins} plugin files`);
    if (c.credentials) parts.push(`${c.credentials} credential files`);
    if (info.wasmAppCount) parts.push(`${info.wasmAppCount} WASM apps (${info.kvCount} KV)`);
    return parts.length > 0 ? parts.join(", ") : `${info.fileCount} files`;
  }

  $("exportBackupBtn")?.addEventListener("click", async () => {
    if (!state.store) return;
    try {
      const options = {
        includeCore: $("backupIncludeCore") ? Boolean($("backupIncludeCore").checked) : true,
        includeReadingHistory: $("backupIncludeHistory") ? Boolean($("backupIncludeHistory").checked) : true,
        includeProgress: $("backupIncludeProgress") ? Boolean($("backupIncludeProgress").checked) : true,
        includeWasmApps: $("backupIncludeWasm") ? Boolean($("backupIncludeWasm").checked) : true,
        includePlugins: $("backupIncludePlugins") ? Boolean($("backupIncludePlugins").checked) : true,
        includeCredentials: Boolean($("backupIncludeCreds")?.checked),
      };
      const backup = await state.store.exportBackup(options);
      const info = state.store.inspectBackup(backup);
      const stamp = new Date().toISOString().slice(0, 10);
      const blob = new Blob([JSON.stringify(backup, null, 2)], { type: "application/json" });
      downloadBlob(blob, `crossdeck-sd-backup-${stamp}.json`);
      showSdBanner(`Exported ${info.format}: ${formatBackupSummary(info)}.`, "ok");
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
      const previewPaths = info.filePaths.slice(0, 12);
      const extraCount = info.filePaths.length - previewPaths.length;
      const pathPreview =
        previewPaths.length > 0
          ? ` Paths: ${previewPaths.join(", ")}${extraCount > 0 ? ` (+${extraCount} more)` : ""}.`
          : "";
      $("restorePreviewText").textContent =
        `Dry-run (${info.format}, ${info.exportedAt}): ${formatBackupSummary(info)}` +
        (info.includesCredentials ? " (includes credentials)." : " (credentials excluded).") +
        pathPreview;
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
        `Restored ${res.restoredFiles} files, ${res.restoredApps} WASM apps, and ${res.restoredKv} KV keys (${res.format}).`,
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
  const serialSupported = hasWebSerial();
  const usbPill = $("usbSupportPill");
  if (usbPill) {
    usbPill.textContent = serialSupported ? "USB-C WebSerial Ready" : "USB-C Needs Chrome / Edge";
    usbPill.classList.add(serialSupported ? "ok" : "warn");
  }
  const pill = $("fsSupportPill");
  if (pill) {
    pill.textContent = fsSupported ? "Direct SD Access Ready" : "SD Access Needs Chrome / Edge";
    pill.classList.add(fsSupported ? "ok" : "warn");
  }
  if (!fsSupported && !serialSupported) {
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
