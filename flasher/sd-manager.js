// CrossDeck Apps & SD Data Manager UI Controller
// Runs 100% client-side in Chrome/Edge via the File System Access API (showDirectoryPicker),
// with an in-memory Demo SD mode so any visitor can explore the workspace immediately.

import { formatBytes } from "./esp-partition.js";
import { DEVICE_PRESETS, convertPdfToXtc } from "./pdf-to-xtc.js";
import {
  BUILTIN_APPS,
  BrowserFsAdapter,
  CROSSDECK_XTAPPS,
  CrossDeckSdStore,
  FRONT_BUTTON_PRESETS,
  LICORICE_BASE_URL,
  LICORICE_XTAPPS,
  MENU_NAV_AXIS_OPTIONS,
  REFRESH_FREQ_OPTIONS,
  UI_THEME_OPTIONS,
  WebSerialFsAdapter,
  applyFrontButtonPreset,
  createDemoSdStore,
  detectFrontButtonPreset,
  formatWifiQrPayload,
  sanitizeXtAppId,
} from "./sd-store.js";

const MANAGER_TABS = ["apps", "install", "drawer", "settings", "hub", "study", "files", "system"];

const state = {
  mode: "flasher", // "flasher" | "manager"
  subTab: "apps",
  store: null,
  busy: false,
  installedXtApps: [],
  pendingXtIndexBytes: null,
  pendingXtIndexName: "",
  pendingXtManifestObj: null,
  pendingXtManifestBytes: null,
  pendingXtLockscreenBytes: null,
  pendingBackupObj: null,
  companionFiles: [],
  pdfFile: null,
  pdfConverting: false,
  pdfAbortController: null,
  pdfLastResult: null,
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
    const res = await fetch("./companion-bundle/manifest-files.json", { cache: "no-store" });
    if (res.ok) {
      const data = await res.json();
      if (Array.isArray(data?.files)) state.companionFiles = data.files;
    }
  } catch {}
  renderLicoriceCatalog();
}

function renderLicoriceCatalog() {
  const wrap = $("licoriceCatalogList");
  if (!wrap) return;
  const installedSet = new Set();
  for (const a of state.installedXtApps) {
    installedSet.add(a.id);
    installedSet.add(sanitizeXtAppId(a.folderName));
  }
  const allCatalogApps = [...CROSSDECK_XTAPPS, ...LICORICE_XTAPPS];
  wrap.innerHTML = allCatalogApps.map((app) => {
    const isInstalled = installedSet.has(app.id);
    return `
      <div class="list-row">
        <div class="row-main">
          <div class="row-title">
            <strong>${escapeHtml(app.name)}</strong>
            <span class="tag">${escapeHtml(app.category)}</span>
            ${app.lockscreen ? `<span class="tag">Lockscreen</span>` : ""}
            ${isInstalled ? `<span class="tag accent">Installed</span>` : ""}
          </div>
          <div class="row-meta">${escapeHtml(app.subtitle)} &middot; <span class="mono">${escapeHtml(app.id)} (${app.files.length} ${app.files.length === 1 ? "file" : "files"})</span></div>
        </div>
        <div class="row-actions">
          <button class="btn btn-sm ${isInstalled ? "" : "btn-primary"}" type="button" data-licorice-install="${escapeHtml(app.id)}" ${state.store ? "" : "disabled"}>
            ${isInstalled ? "Reinstall" : "Install"}
          </button>
        </div>
      </div>`;
  }).join("");
}

// --- Open / USB-C / Demo / Close SD Card ---

async function closeActiveAdapter() {
  const prevFs = state.store?.fs;
  state.store = null;
  state.installedXtApps = [];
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
        state.installedXtApps = [];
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

  renderLicoriceCatalog();
  if ($("installXtAppBtn")) {
    $("installXtAppBtn").disabled = !state.store || !state.pendingXtIndexBytes;
  }
  syncPdfConverterHostAndState();
}

// --- PDF -> HD .xtc Converter ---

function syncPdfConverterHostAndState() {
  const card = $("pdfConverterCard");
  const filesSlot = $("pdfConverterFilesSlot");
  const offlineSlot = $("pdfConverterOfflineSlot");
  const connected = Boolean(state.store);

  if (card && filesSlot && offlineSlot) {
    const desiredHost = connected ? filesSlot : offlineSlot;
    if (card.parentElement !== desiredHost) {
      desiredHost.appendChild(card);
    }
    offlineSlot.classList.toggle("hidden", connected);
  }

  const targetFolder = $("pdfTargetFolderSelect")?.value || "/Books";
  if ($("pdfTargetTag")) {
    $("pdfTargetTag").textContent = `${targetFolder}/`;
  }

  const hasFile = Boolean(state.pdfFile);
  const busy = state.pdfConverting;

  if ($("pdfConvertUploadBtn")) {
    $("pdfConvertUploadBtn").disabled = !connected || !hasFile || busy;
  }
  if ($("pdfConvertDownloadBtn")) {
    $("pdfConvertDownloadBtn").disabled = !hasFile || busy;
  }
  if ($("pdfCancelBtn")) {
    $("pdfCancelBtn").classList.toggle("hidden", !busy);
  }
  if ($("pdfClearBtn")) {
    $("pdfClearBtn").classList.toggle("hidden", !hasFile || busy);
  }

  const hint = $("pdfUploadHint");
  if (hint && !busy) {
    if (!hasFile) {
      hint.textContent = connected
        ? `Choose a .pdf to convert and upload straight to ${targetFolder}/ or download locally.`
        : "Choose a .pdf to convert & download offline. Connect via USB-C or SD folder to upload directly.";
    } else if (!connected) {
      hint.textContent = "Ready for offline .xtc download. Connect via USB-C or SD folder to enable direct upload.";
    } else {
      const via = state.store?.fs?.isUsbSerial
        ? "over USB-C"
        : state.store?.fs?.isDemo
          ? "to Demo SD"
          : "to SD card";
      hint.textContent = `Ready to convert "${state.pdfFile.name}" and upload to ${targetFolder}/ ${via}.`;
    }
  }
}

function setPdfSelectedFile(file) {
  if (!file) {
    state.pdfFile = null;
    state.pdfLastResult = null;
    const dz = $("pdfDropzone");
    dz?.classList.remove("has-file");
    if ($("pdfDropTitle")) $("pdfDropTitle").innerHTML = "Drop a <code>.pdf</code> file here, or click to browse";
    if ($("pdfDropSub")) $("pdfDropSub").textContent = "Converts locally in your browser · nothing is uploaded to any server";
    $("pdfProgressWrap")?.classList.add("hidden");
    $("pdfResultStrip")?.classList.add("hidden");
    if ($("pdfFileInput")) $("pdfFileInput").value = "";
    syncPdfConverterHostAndState();
    return;
  }
  if (!/\.pdf$/i.test(file.name || "") && file.type && file.type !== "application/pdf") {
    showSdBanner("Please select a valid .pdf file.", "warn");
    return;
  }
  state.pdfFile = file;
  state.pdfLastResult = null;
  const dz = $("pdfDropzone");
  dz?.classList.add("has-file");
  if ($("pdfDropTitle")) $("pdfDropTitle").textContent = file.name;
  if ($("pdfDropSub")) {
    $("pdfDropSub").textContent = `${formatBytes(file.size)} · Click or drop another .pdf to replace`;
  }
  $("pdfResultStrip")?.classList.add("hidden");
  $("pdfProgressWrap")?.classList.add("hidden");
  syncPdfConverterHostAndState();
}

function setPdfProgress(label, pct = 0) {
  const wrap = $("pdfProgressWrap");
  if (!wrap) return;
  if (label === null) {
    wrap.classList.add("hidden");
    return;
  }
  const clamped = Math.max(0, Math.min(100, Math.round(pct)));
  wrap.classList.remove("hidden");
  if ($("pdfProgressLabel")) $("pdfProgressLabel").textContent = label;
  if ($("pdfProgressPct")) $("pdfProgressPct").textContent = `${clamped}%`;
  if ($("pdfProgressFill")) $("pdfProgressFill").style.width = `${clamped}%`;
}

function renderPdfResultStrip(result, statusText) {
  const strip = $("pdfResultStrip");
  if (!strip || !result) return;
  strip.classList.remove("hidden");
  if ($("pdfStatPages")) {
    $("pdfStatPages").textContent =
      result.pageCount === result.totalPdfPages
        ? String(result.pageCount)
        : `${result.pageCount} / ${result.totalPdfPages}`;
  }
  if ($("pdfStatRes")) $("pdfStatRes").textContent = `${result.width}×${result.height}`;
  if ($("pdfStatSize")) $("pdfStatSize").textContent = formatBytes(result.bytes.length);
  if ($("pdfStatStatus")) $("pdfStatStatus").textContent = statusText;
}

function readPdfConverterOptions(signal) {
  const presetKey = $("pdfPresetSelect")?.value || "x3_hd";
  const preset = DEVICE_PRESETS[presetKey] || DEVICE_PRESETS.x3_hd;
  return {
    preset: preset.id,
    ditherMode: $("pdfDitherSelect")?.value || "atkinson",
    contrast: Number($("pdfContrastRange")?.value || 1.0),
    autoTrim: Boolean($("pdfAutoTrimToggle")?.checked),
    fromPage: $("pdfFromPage")?.value?.trim() || null,
    toPage: $("pdfToPage")?.value?.trim() || null,
    signal,
  };
}

async function runPdfConversion(action) {
  if (!state.pdfFile || state.pdfConverting) return;
  if (action === "upload" && !state.store) {
    showSdBanner("Connect via USB-C or open an SD folder first, or use Convert & Download .xtc.", "warn");
    return;
  }

  const controller = new AbortController();
  state.pdfConverting = true;
  state.pdfAbortController = controller;
  syncPdfConverterHostAndState();
  setPdfProgress("Starting PDF conversion…", 2);

  try {
    const options = readPdfConverterOptions(controller.signal);
    const result = await convertPdfToXtc(state.pdfFile, options, (evt) => {
      const label = evt.total > 0 && evt.stage === "render" ? `Page ${evt.page} / ${evt.total}` : evt.message;
      setPdfProgress(label, evt.pct);
    });

    state.pdfLastResult = result;

    if (action === "upload") {
      const folderPath = $("pdfTargetFolderSelect")?.value || "/Books";
      const startedAt = performance.now();
      setPdfProgress(`Uploading ${result.fileName} to ${folderPath}/…`, 0);
      setSdProgress(`Uploading ${result.fileName} to ${folderPath}/…`, 0);

      const uploaded = await state.store.uploadFileToFolder(folderPath, result.fileName, result.bytes, (evt) => {
        const transferred = evt?.transferred || 0;
        const pct = result.bytes.length > 0 ? (transferred / result.bytes.length) * 100 : 100;
        const elapsedSec = Math.max(0.05, (performance.now() - startedAt) / 1000);
        const kbps = Math.round(transferred / 1024 / elapsedSec);
        const msg = `Uploading ${result.fileName} (${kbps} KB/s)`;
        setPdfProgress(msg, pct);
        setSdProgress(msg, pct);
      });

      setSdProgress(null);
      setPdfProgress(`Uploaded ${uploaded.path}`, 100);
      renderPdfResultStrip(result, `Uploaded → ${uploaded.path}`);
      showSdBanner(
        `Converted & uploaded "${result.fileName}" (${result.pageCount} pages, ${formatBytes(result.bytes.length)}) to ${uploaded.path}.`,
        "ok"
      );
      await refreshAll();
    } else {
      downloadBlob(new Blob([result.bytes], { type: "application/octet-stream" }), result.fileName);
      setPdfProgress(`Downloaded ${result.fileName}`, 100);
      renderPdfResultStrip(result, `Downloaded (${result.fileName})`);
      showSdBanner(
        `Converted "${result.fileName}" (${result.pageCount} pages, ${result.width}×${result.height}, ${formatBytes(result.bytes.length)}).`,
        "ok"
      );
    }
  } catch (err) {
    setSdProgress(null);
    if (err?.name === "AbortError") {
      setPdfProgress(null);
      showSdBanner("PDF conversion cancelled.", "warn");
    } else {
      setPdfProgress(null);
      showSdBanner(`PDF conversion failed: ${err?.message || err}`, "error");
    }
  } finally {
    state.pdfConverting = false;
    state.pdfAbortController = null;
    syncPdfConverterHostAndState();
  }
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
  setText("navCountApps", s.xtAppCount ?? 0);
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

// --- Panel 1 & 3: Installed XTApps (/xtapps/) & Hub Drawer ---

async function renderAppsTab() {
  if (!state.store) return;
  const [xtApps, appCfg] = await Promise.all([state.store.listXtApps(), state.store.loadAppConfig()]);
  state.installedXtApps = xtApps;
  const pinnedSet = new Set(appCfg.pinned);
  const disabledSet = new Set(appCfg.disabled);

  const compactEl = $("compactDrawerToggle");
  if (compactEl) compactEl.checked = appCfg.compactDrawer !== false;

  const xtList = $("installedXtAppsList");
  if (xtList) {
    if (xtApps.length === 0) {
      xtList.innerHTML = `<div class="empty-row">No XTApps installed yet. Click <strong>+ Install XTApp</strong> to 1-click install curated Licorice Lua apps or upload your own.</div>`;
    } else {
      xtList.innerHTML = xtApps
        .map((app) => {
          const desc = app.description || (app.author ? `By ${app.author}` : "Licorice Lua XTApp");
          const lockBtn = app.lockscreenEnabled
            ? app.activeLockscreen
              ? `<button class="btn btn-sm" type="button" data-xt-lockscreen-clear="${escapeHtml(app.id)}">Clear Lockscreen</button>`
              : `<button class="btn btn-sm btn-primary" type="button" data-xt-lockscreen-set="${escapeHtml(app.id)}" data-xt-interval="${escapeHtml(app.lockscreenIntervalSec)}">Set Lockscreen</button>`
            : "";
          return `
          <div class="list-row">
            <div class="row-main">
              <div class="row-title">
                <strong>${escapeHtml(app.name)}</strong>
                ${app.activeLockscreen ? `<span class="tag accent">Active Lockscreen</span>` : app.lockscreenEnabled ? `<span class="tag">Lockscreen</span>` : `<span class="tag">Lua</span>`}
              </div>
              <div class="row-meta">${escapeHtml(desc)} &middot; <span class="mono">${escapeHtml(app.dirPath)} &middot; v${escapeHtml(app.version)}</span></div>
            </div>
            <div class="row-actions">
              ${lockBtn}
              <button class="btn btn-sm btn-danger-ghost" type="button" data-xt-uninstall="${escapeHtml(app.id)}" data-xt-dir="${escapeHtml(app.dirPath)}" data-xt-name="${escapeHtml(app.name)}">Uninstall</button>
            </div>
          </div>`;
        })
        .join("");
    }
  }

  renderLicoriceCatalog();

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

async function handleInstallLicoriceApp(appId) {
  if (!state.store) return;
  const entry = [...CROSSDECK_XTAPPS, ...LICORICE_XTAPPS].find((a) => a.id === appId);
  if (!entry) return;
  const baseUrl = entry.baseUrl || LICORICE_BASE_URL;
  try {
    const fetchedFiles = [];
    const total = entry.files.length;
    for (let i = 0; i < total; i++) {
      const rel = entry.files[i];
      setSdProgress(`Fetching ${entry.name} (${i + 1}/${total}): ${rel}`, ((i + 0.2) / total) * 50);
      const res = await fetch(`${baseUrl}${entry.id}/${rel}`, { cache: "no-store" });
      if (!res.ok) throw new Error(`Failed fetching ${rel} (HTTP ${res.status})`);
      const bytes = new Uint8Array(await res.arrayBuffer());
      fetchedFiles.push({ path: rel, data: bytes });
    }
    const installed = await state.store.installXtApp({
      id: entry.id,
      files: fetchedFiles,
      onProgress: ({ index, total: writeTotal, path }) => {
        setSdProgress(
          `Writing ${entry.name} (${index + 1}/${writeTotal}): ${path}`,
          50 + ((index + 1) / Math.max(1, writeTotal)) * 50
        );
      },
    });
    setSdProgress(null);
    showSdBanner(`Installed "${entry.name}" (${installed.fileCount} files) to ${installed.dirPath}.`, "ok");
    await refreshAll();
    setManagerSubTab("apps");
  } catch (err) {
    setSdProgress(null);
    showSdBanner(`Install failed for ${entry.name}: ${err?.message || err}`, "error");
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

  // Custom Lua XTApp Installer inputs
  $("xtIndexInput")?.addEventListener("change", (e) =>
    runSafe("Could not read index.lua", async () => {
      const file = e.target.files?.[0];
      if (!file) return;
      const bytes = new Uint8Array(await file.arrayBuffer());
      if (bytes.length === 0) {
        state.pendingXtIndexBytes = null;
        showSdBanner("Selected Lua script is empty.", "error");
        return;
      }
      state.pendingXtIndexBytes = bytes;
      state.pendingXtIndexName = file.name.toLowerCase().endsWith(".luac") ? "index.luac" : "index.lua";
      const baseName = file.name.replace(/\.luac?$/i, "");
      if (!$("xtAppIdInput").value.trim() && baseName.toLowerCase() !== "index") {
        $("xtAppIdInput").value = sanitizeXtAppId(baseName);
      }
      if (!$("xtAppNameInput").value.trim() && baseName.toLowerCase() !== "index") {
        $("xtAppNameInput").value = baseName;
      }
      $("xtInstallStatus").textContent = `Ready: ${file.name} (${formatBytes(bytes.length)})`;
      $("installXtAppBtn").disabled = !state.store;
      showSdBanner("");
    })
  );

  $("xtManifestInput")?.addEventListener("change", async (e) => {
    const file = e.target.files?.[0];
    if (!file) return;
    try {
      const rawText = await file.text();
      const obj = JSON.parse(rawText);
      if (!obj || typeof obj !== "object" || Array.isArray(obj)) {
        throw new Error("manifest.json must be a JSON object.");
      }
      state.pendingXtManifestObj = obj;
      state.pendingXtManifestBytes = new TextEncoder().encode(rawText);
      if (obj.app_id) $("xtAppIdInput").value = sanitizeXtAppId(obj.app_id);
      if (obj.display_name || obj.name) $("xtAppNameInput").value = obj.display_name || obj.name;
      if (obj.description) $("xtAppDescInput").value = obj.description;
      if ($("xtLockscreenToggle") && obj.lockscreen?.enabled) {
        $("xtLockscreenToggle").checked = true;
      }
      showSdBanner(`Loaded manifest ${file.name}.`, "ok");
    } catch (err) {
      state.pendingXtManifestObj = null;
      state.pendingXtManifestBytes = null;
      showSdBanner(`Invalid manifest.json: ${err?.message || err}`, "error");
    }
  });

  $("xtLockscreenInput")?.addEventListener("change", (e) =>
    runSafe("Could not read lockscreen.lua", async () => {
      const file = e.target.files?.[0];
      if (!file) return;
      state.pendingXtLockscreenBytes = new Uint8Array(await file.arrayBuffer());
      if ($("xtLockscreenToggle")) $("xtLockscreenToggle").checked = true;
      showSdBanner(`Attached lockscreen script ${file.name} (${formatBytes(state.pendingXtLockscreenBytes.length)}).`, "ok");
    })
  );

  $("installXtAppBtn")?.addEventListener("click", async () => {
    if (!state.store || !state.pendingXtIndexBytes) return;
    try {
      const id = sanitizeXtAppId($("xtAppIdInput").value.trim() || state.pendingXtManifestObj?.app_id || "custom_xtapp");
      if (!id) {
        showSdBanner("Enter a valid App ID (letters, digits, hyphens, underscores).", "warn");
        return;
      }
      const lockEnabled = Boolean($("xtLockscreenToggle")?.checked && state.pendingXtLockscreenBytes);
      const manifest = state.pendingXtManifestObj
        ? {
            ...state.pendingXtManifestObj,
            app_id: id,
            display_name:
              $("xtAppNameInput").value.trim() || state.pendingXtManifestObj.display_name || state.pendingXtManifestObj.name || id,
            description: $("xtAppDescInput").value.trim() || state.pendingXtManifestObj.description || "",
            ...(lockEnabled
              ? {
                  lockscreen: {
                    ...(state.pendingXtManifestObj.lockscreen || {}),
                    enabled: true,
                    entry: state.pendingXtManifestObj.lockscreen?.entry || "lockscreen.lua",
                    interval_sec: Number(state.pendingXtManifestObj.lockscreen?.interval_sec) || 60,
                  },
                }
              : {}),
          }
        : {
            app_id: id,
            display_name: $("xtAppNameInput").value.trim() || id,
            version: "1.0.0",
            author: "Custom",
            description: $("xtAppDescInput").value.trim() || "Custom Lua XTApp",
            entry: "index.lua",
            api: "2.9",
            ...(lockEnabled ? { lockscreen: { enabled: true, entry: "lockscreen.lua", interval_sec: 60 } } : {}),
          };

      const files = [{ path: state.pendingXtIndexName || "index.lua", data: state.pendingXtIndexBytes }];
      if (state.pendingXtLockscreenBytes) {
        files.push({ path: manifest.lockscreen?.entry || "lockscreen.lua", data: state.pendingXtLockscreenBytes });
      }
      const installed = await state.store.installXtApp({
        id,
        manifest,
        files,
        onProgress: ({ index, total, path }) => {
          setSdProgress(`Installing ${id} (${index + 1}/${total}): ${path}`, ((index + 1) / total) * 100);
        },
      });
      setSdProgress(null);
      showSdBanner(`Installed "${manifest.display_name}" (${installed.fileCount} files) to ${installed.dirPath}.`, "ok");
      await refreshAll();
      setManagerSubTab("apps");
    } catch (err) {
      setSdProgress(null);
      showSdBanner(`XTApp install failed: ${err?.message || err}`, "error");
    }
  });

  // Delegated click handlers inside workspaceManager
  $("workspaceManager")?.addEventListener("click", (e) =>
    runSafe("SD action failed", async () => {
      const btn = e.target.closest("button");
      if (!btn || !state.store) return;

      if (btn.dataset.licoriceInstall) {
        await handleInstallLicoriceApp(btn.dataset.licoriceInstall);
      } else if (btn.dataset.xtLockscreenSet) {
        const appId = btn.dataset.xtLockscreenSet;
        const interval = Number(btn.dataset.xtInterval) || 60;
        await state.store.saveXtLockscreen(appId, interval);
        showSdBanner(`Set "${appId}" as active XTApp Lockscreen (Dashboard Sleep enabled).`, "ok");
        await refreshAll();
      } else if (btn.dataset.xtLockscreenClear) {
        await state.store.clearXtLockscreen();
        showSdBanner("Cleared active XTApp Lockscreen.", "ok");
        await refreshAll();
      } else if (btn.dataset.xtUninstall) {
        const appId = btn.dataset.xtUninstall;
        const appName = btn.dataset.xtName || appId;
        const dirPath = btn.dataset.xtDir || `/xtapps/${appId}`;
        if (!confirm(`Uninstall "${appName}" and delete ${dirPath}/?`)) return;
        const removed = await state.store.uninstallXtApp(dirPath);
        if (!removed) {
          showSdBanner(`Could not uninstall "${appName}" (${dirPath} not found).`, "error");
          return;
        }
        showSdBanner(`Uninstalled "${appName}" from SD card.`, "ok");
        await refreshAll();
      } else if (btn.dataset.togglePin) {
        await handleToggleAppPin(btn.dataset.togglePin);
      } else if (btn.dataset.toggleHide) {
        await handleToggleAppHide(btn.dataset.toggleHide);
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

  // PDF -> HD .xtc Converter wiring
  const pdfDropzone = $("pdfDropzone");
  const pdfFileInput = $("pdfFileInput");
  if (pdfDropzone && pdfFileInput) {
    pdfDropzone.addEventListener("click", () => {
      if (!state.pdfConverting) pdfFileInput.click();
    });
    pdfDropzone.addEventListener("keydown", (e) => {
      if ((e.key === "Enter" || e.key === " ") && !state.pdfConverting) {
        e.preventDefault();
        pdfFileInput.click();
      }
    });
    const setPdfOver = (on) => pdfDropzone.classList.toggle("dragover", on);
    pdfDropzone.addEventListener("dragover", (e) => {
      e.preventDefault();
      if (!state.pdfConverting) setPdfOver(true);
    });
    pdfDropzone.addEventListener("dragleave", () => setPdfOver(false));
    pdfDropzone.addEventListener("drop", (e) => {
      e.preventDefault();
      setPdfOver(false);
      if (state.pdfConverting) return;
      const dropped = Array.from(e.dataTransfer?.files || []);
      const pdf = dropped.find((f) => /\.pdf$/i.test(f.name) || f.type === "application/pdf") || dropped[0];
      if (pdf) setPdfSelectedFile(pdf);
    });
    pdfFileInput.addEventListener("change", (e) => {
      const f = e.target.files?.[0];
      if (f) setPdfSelectedFile(f);
    });
  }

  $("pdfContrastRange")?.addEventListener("input", (e) => {
    const val = Number(e.target.value || 1.0);
    if ($("pdfContrastValue")) $("pdfContrastValue").textContent = `${val.toFixed(2)}×`;
  });

  $("pdfTargetFolderSelect")?.addEventListener("change", () => syncPdfConverterHostAndState());
  $("pdfConvertUploadBtn")?.addEventListener("click", () => runPdfConversion("upload"));
  $("pdfConvertDownloadBtn")?.addEventListener("click", () => runPdfConversion("download"));
  $("pdfCancelBtn")?.addEventListener("click", () => {
    state.pdfAbortController?.abort();
  });
  $("pdfClearBtn")?.addEventListener("click", () => setPdfSelectedFile(null));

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
