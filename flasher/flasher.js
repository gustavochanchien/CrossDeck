// CrossDeck Web Flasher — Web Serial + esptool-js controller
// Supports dual-slot OTA flashing, chip/board-tag safety checks, 1-click slot
// switching, full flash backup/restore, official GitHub release builds, and
// local PlatformIO .bin uploads.

import {
  DEFAULT_APP0_OFFSET,
  DEFAULT_APP1_OFFSET,
  DEFAULT_OTADATA_OFFSET,
  PARTITION_TABLE_OFFSET,
  PARTITION_TABLE_SIZE,
  SPI_FLASH_SEC_SIZE,
  buildNextOtaDataSector,
  decodeFlashSizeMbFromId,
  formatBytes,
  formatHexOffset,
  inspectFirmwareImage,
  md5Hex,
  parseOtaData,
  parsePartitionTable,
  validateFirmwareForTarget,
  validateFullBackupForTarget,
} from "./esp-partition.js";

const REPO = "gustavochanchien/CrossDeck";

const DEVICES = [
  {
    id: "x3",
    name: "Xteink X3",
    badge: "Flagship",
    chip: "ESP32-C3",
    screen: "528×792 · IMU · WASM",
    assetPrefixes: ["crossdeck-x3-x4", "firmware-x3", "firmware-x3-x4"],
    acceptedBoardTags: ["x3", "x3-x4", "x4"],
    baudrate: 921600,
  },
  {
    id: "x4",
    name: "Xteink X4",
    badge: null,
    chip: "ESP32-C3",
    screen: "480×800 · Buttons",
    assetPrefixes: ["crossdeck-x3-x4", "firmware-x3-x4"],
    acceptedBoardTags: ["x3-x4", "x4"],
    baudrate: 921600,
  },
  {
    id: "x4-classic",
    name: "Xteink X4 Classic",
    badge: null,
    chip: "ESP32-S3",
    screen: "800×480 · 8 MB PSRAM",
    assetPrefixes: ["crossdeck-x4c", "firmware-x4-classic"],
    acceptedBoardTags: ["x4c", "x4-classic"],
    baudrate: 921600,
  },
  {
    id: "x4-pro",
    name: "Xteink X4 Pro",
    badge: null,
    chip: "ESP32-S3",
    screen: "800×480 · Touch + Light",
    assetPrefixes: ["crossdeck-x4pro", "firmware-x4-pro"],
    acceptedBoardTags: ["x4pro", "x4-pro"],
    baudrate: 921600,
  },
  {
    id: "sticky",
    name: "Seeed Sticky",
    badge: null,
    chip: "ESP32-S3",
    screen: "800×480 · Touch",
    assetPrefixes: ["crossdeck-sticky", "firmware-sticky"],
    acceptedBoardTags: ["sticky"],
    baudrate: 921600,
  },
];

// --- State ---
const state = {
  selectedDevice: DEVICES[0],
  sourceTab: "official", // "official" | "local"
  releases: [],
  selectedReleaseTag: null,
  firmwareBytes: null,
  firmwareName: null,
  firmwareInfo: null,
  allowBoardOverride: false,

  // WebSerial / esptool-js live connection
  esptoolModule: null,
  port: null,
  transport: null,
  loader: null,
  connectedChip: null,
  flashSizeMb: 16,
  macAddr: null,
  partitions: null,
  otaData: null,
  busy: false,
};

// --- DOM refs ---
const el = {
  serialSupportPill: document.getElementById("serialSupportPill"),
  browserWarning: document.getElementById("browserWarning"),
  statusBanner: document.getElementById("statusBanner"),
  deviceGrid: document.getElementById("deviceGrid"),
  tabOfficial: document.getElementById("tabOfficial"),
  tabLocal: document.getElementById("tabLocal"),
  panelOfficial: document.getElementById("panelOfficial"),
  panelLocal: document.getElementById("panelLocal"),
  releaseSelect: document.getElementById("releaseSelect"),
  downloadBinBtn: document.getElementById("downloadBinBtn"),
  releaseEmptyNotice: document.getElementById("releaseEmptyNotice"),
  switchLocalQuickBtn: document.getElementById("switchLocalQuickBtn"),
  releaseNotesBox: document.getElementById("releaseNotesBox"),
  binDropzone: document.getElementById("binDropzone"),
  binFileInput: document.getElementById("binFileInput"),
  inspectBox: document.getElementById("inspectBox"),
  inspName: document.getElementById("inspName"),
  inspSize: document.getElementById("inspSize"),
  inspChip: document.getElementById("inspChip"),
  inspBoard: document.getElementById("inspBoard"),
  validationAlert: document.getElementById("validationAlert"),
  wakeReminder: document.getElementById("wakeReminder"),
  connDot: document.getElementById("connDot"),
  connHeadline: document.getElementById("connHeadline"),
  connDetail: document.getElementById("connDetail"),
  connectBtn: document.getElementById("connectBtn"),
  disconnectBtn: document.getElementById("disconnectBtn"),
  dualSlotHint: document.getElementById("dualSlotHint"),
  flashBtn: document.getElementById("flashBtn"),
  backupQuickBtn: document.getElementById("backupQuickBtn"),
  progressWrap: document.getElementById("progressWrap"),
  progressLabel: document.getElementById("progressLabel"),
  progressPct: document.getElementById("progressPct"),
  progressFill: document.getElementById("progressFill"),
  consoleDetails: document.getElementById("consoleDetails"),
  consoleLog: document.getElementById("consoleLog"),
  partitionSummary: document.getElementById("partitionSummary"),
  switchSlotBtn: document.getElementById("switchSlotBtn"),
  backupBtn: document.getElementById("backupBtn"),
  restoreBackupInput: document.getElementById("restoreBackupInput"),
};

// --- Logging & UI helpers ---
function logLine(text) {
  const ts = new Date().toLocaleTimeString([], { hour12: false });
  el.consoleLog.textContent += `\n[${ts}] ${text}`;
  el.consoleLog.scrollTop = el.consoleLog.scrollHeight;
}

const espTerminal = {
  clean() {
    el.consoleLog.textContent = "";
  },
  writeLine(data) {
    el.consoleLog.textContent += `\n${data}`;
    el.consoleLog.scrollTop = el.consoleLog.scrollHeight;
  },
  write(data) {
    el.consoleLog.textContent += data;
    el.consoleLog.scrollTop = el.consoleLog.scrollHeight;
  },
};

function escapeHtml(value) {
  return String(value ?? "")
    .replace(/&/g, "&amp;")
    .replace(/</g, "&lt;")
    .replace(/>/g, "&gt;")
    .replace(/"/g, "&quot;")
    .replace(/'/g, "&#39;");
}

function showStatus(kind, htmlMessage) {
  if (!htmlMessage) {
    el.statusBanner.className = "notice hidden";
    el.statusBanner.innerHTML = "";
    return;
  }
  el.statusBanner.className = `notice ${kind}`;
  el.statusBanner.innerHTML = `<div>${htmlMessage}</div><button class="notice-close" type="button" aria-label="Dismiss">&times;</button>`;
  el.statusBanner.querySelector(".notice-close")?.addEventListener("click", () => showStatus(null, ""));
}

function setProgress(label, pct) {
  if (label === null) {
    el.progressWrap.classList.add("hidden");
    return;
  }
  const clamped = Math.max(0, Math.min(100, Math.round(pct)));
  el.progressWrap.classList.remove("hidden");
  el.progressLabel.textContent = label;
  el.progressPct.textContent = `${clamped}%`;
  el.progressFill.style.width = `${clamped}%`;
}

function getSelectedFlashMode() {
  const checked = document.querySelector('input[name="flashMode"]:checked');
  return checked ? checked.value : "dual_inactive";
}

function hasWebSerial() {
  return typeof navigator !== "undefined" && "serial" in navigator;
}

async function loadEspToolJs() {
  if (state.esptoolModule) return state.esptoolModule;
  const vendorUrl = "./vendor/esptool-js.bundle.js";
  try {
    logLine(`Loading vendored esptool-js (${vendorUrl})…`);
    state.esptoolModule = await import(vendorUrl);
    return state.esptoolModule;
  } catch (err) {
    throw new Error(`Could not load vendored esptool-js from ${vendorUrl}: ${err?.message || "unknown error"}`);
  }
}

// --- Device Picker ---
function renderDevices() {
  el.deviceGrid.innerHTML = "";
  for (const dev of DEVICES) {
    const btn = document.createElement("button");
    btn.type = "button";
    btn.className = `device-card${state.selectedDevice.id === dev.id ? " selected" : ""}`;
    btn.setAttribute("role", "radio");
    btn.setAttribute("aria-checked", String(state.selectedDevice.id === dev.id));
    btn.innerHTML = `
      <div class="device-name">
        <span>${dev.name}</span>
        ${state.selectedDevice.id === dev.id ? `<span class="device-badge" aria-hidden="true"></span>` : ""}
      </div>
      <div class="device-meta">${dev.chip}</div>
    `;
    btn.addEventListener("click", () => {
      state.selectedDevice = dev;
      state.allowBoardOverride = false;
      renderDevices();
      if (state.sourceTab === "official") {
        syncSelectedReleaseAsset();
      }
      refreshValidationAndControls();
    });
    el.deviceGrid.appendChild(btn);
  }
}

// --- Release Discovery (same-origin mirrored releases.json + GitHub API fallback) ---
async function loadReleases() {
  let releases = [];

  // 1. Primary: same-origin manifest populated by .github/workflows/pages.yml
  //    so browser fetch() has zero CORS issues when downloading .bin files.
  try {
    const res = await fetch("./releases.json", { cache: "no-store" });
    if (res.ok) {
      const manifest = await res.json();
      if (Array.isArray(manifest.releases) && manifest.releases.length > 0) {
        releases = manifest.releases;
      }
    }
  } catch (_) {}

  // 2. Fallback: live GitHub Releases API (great for metadata & direct SD downloads)
  if (releases.length === 0) {
    try {
      const res = await fetch(`https://api.github.com/repos/${REPO}/releases?per_page=10`);
      if (res.ok) {
        const ghReleases = await res.json();
        if (Array.isArray(ghReleases) && ghReleases.length > 0) {
          releases = ghReleases
            .filter((r) => !r.draft)
            .map((r) => ({
              tag: r.tag_name,
              name: r.name || r.tag_name,
              published_at: r.published_at,
              notes: r.body || "",
              assets: (r.assets || [])
                .filter((a) => a.name.endsWith(".bin"))
                .map((a) => ({
                  name: a.name,
                  size: a.size,
                  url: null, // GitHub download URLs block browser CORS fetch
                  download_url: a.browser_download_url,
                })),
            }));
        }
      }
    } catch (_) {}
  }

  state.releases = releases;
  renderReleaseDropdown();
}

function findMatchingAsset(release, device) {
  if (!release || !Array.isArray(release.assets)) return null;
  const prefixes = device.assetPrefixes || [device.assetPrefix];
  // Prefer exact prefix match like crossdeck-x3-x4-v0.2.0.bin or crossdeck-x3-x4.bin
  // without confusing x3 with x3-x4 or x4c with x4pro.
  for (const prefix of prefixes) {
    const exact = release.assets.find(
      (a) => a.name === `${prefix}.bin` || a.name.startsWith(`${prefix}-v`)
    );
    if (exact) return exact;
  }
  for (const prefix of prefixes) {
    const fallback = release.assets.find((a) => a.name.startsWith(prefix));
    if (fallback) return fallback;
  }
  return null;
}

function renderReleaseDropdown() {
  el.releaseSelect.innerHTML = "";

  if (state.releases.length === 0) {
    const opt = document.createElement("option");
    opt.value = "";
    opt.textContent = "No published releases yet — use Custom / Local .bin";
    el.releaseSelect.appendChild(opt);
    el.releaseSelect.disabled = true;
    el.releaseEmptyNotice.classList.remove("hidden");
    el.downloadBinBtn.classList.add("hidden");
    el.releaseNotesBox.classList.add("hidden");
    refreshValidationAndControls();
    return;
  }

  el.releaseSelect.disabled = false;
  el.releaseEmptyNotice.classList.add("hidden");
  for (const rel of state.releases) {
    const opt = document.createElement("option");
    opt.value = rel.tag;
    const dateStr = rel.published_at ? ` (${rel.published_at.slice(0, 10)})` : "";
    opt.textContent = `${rel.name || rel.tag}${dateStr}`;
    el.releaseSelect.appendChild(opt);
  }
  state.selectedReleaseTag = state.releases[0].tag;
  el.releaseSelect.value = state.selectedReleaseTag;
  syncSelectedReleaseAsset();
}

async function syncSelectedReleaseAsset() {
  if (state.sourceTab !== "official") return;
  const rel = state.releases.find((r) => r.tag === state.selectedReleaseTag);
  const asset = findMatchingAsset(rel, state.selectedDevice);

  if (rel && rel.notes) {
    el.releaseNotesBox.textContent = rel.notes.trim();
    el.releaseNotesBox.classList.remove("hidden");
  } else {
    el.releaseNotesBox.classList.add("hidden");
  }

  if (!asset) {
    state.firmwareBytes = null;
    state.firmwareName = null;
    state.firmwareInfo = null;
    el.downloadBinBtn.classList.add("hidden");
    renderInspection();
    refreshValidationAndControls();
    return;
  }

  const dlHref = asset.url || asset.download_url;
  if (dlHref) {
    el.downloadBinBtn.href = dlHref;
    el.downloadBinBtn.download = asset.name;
    el.downloadBinBtn.classList.remove("hidden");
  } else {
    el.downloadBinBtn.classList.add("hidden");
  }

  if (asset.url) {
    // Fetch same-origin mirrored binary so we can inspect chip/board-tag immediately.
    try {
      logLine(`Fetching ${asset.name}…`);
      const res = await fetch(asset.url);
      if (!res.ok) throw new Error(`HTTP ${res.status}`);
      const buf = new Uint8Array(await res.arrayBuffer());
      setLoadedBinary(asset.name, buf);
    } catch (err) {
      logLine(`Failed to fetch mirrored firmware ${asset.name}: ${err.message}`);
      state.firmwareBytes = null;
      state.firmwareName = asset.name;
      state.firmwareInfo = null;
      renderInspection();
      refreshValidationAndControls();
    }
  } else {
    // Only cross-origin GitHub download URL available (not yet mirrored to Pages)
    state.firmwareBytes = null;
    state.firmwareName = asset.name;
    state.firmwareInfo = null;
    renderInspection();
    showStatus(
      "warn",
      `<strong>${escapeHtml(asset.name)}</strong> is on GitHub Releases but not mirrored to Pages yet. Click <strong>Download .bin</strong> above and drop it into <strong>Custom / Local .bin</strong> to flash over USB.`
    );
    refreshValidationAndControls();
  }
}

function setLoadedBinary(name, bytes) {
  state.firmwareName = name;
  state.firmwareBytes = bytes;
  state.firmwareInfo = inspectFirmwareImage(bytes);
  state.allowBoardOverride = false;
  logLine(
    `Loaded ${name} (${formatBytes(bytes.length)}, chip=${state.firmwareInfo.chipName || "unknown"}, board=${state.firmwareInfo.boardTag || "untagged"}, valid=${state.firmwareInfo.validAppImage})`
  );
  renderInspection();
  refreshValidationAndControls();
}

function renderInspection() {
  if (!state.firmwareInfo) {
    el.inspectBox.classList.add("hidden");
    return;
  }
  el.inspectBox.classList.remove("hidden");
  el.inspName.textContent = state.firmwareName || "—";
  el.inspSize.textContent = formatBytes(state.firmwareInfo.sizeBytes);
  el.inspChip.textContent = state.firmwareInfo.chipName || "Not an ESP app image";
  el.inspBoard.textContent = state.firmwareInfo.boardTag || "(untagged — custom build)";
}

function refreshValidationAndControls() {
  const isConnected = Boolean(state.loader);
  const canOperate = isConnected && !state.busy;

  el.connectBtn.disabled = !hasWebSerial() || state.busy || isConnected;
  el.disconnectBtn.classList.toggle("hidden", !isConnected);
  el.disconnectBtn.disabled = state.busy;
  el.wakeReminder?.classList.toggle("hidden", isConnected);
  el.backupQuickBtn.disabled = !canOperate;
  el.backupBtn.disabled = !canOperate;
  el.switchSlotBtn.disabled = !(canOperate && state.partitions?.app0 && state.partitions?.app1 && state.otaData);

  if (state.firmwareInfo) {
    const check = validateFirmwareForTarget(
      state.firmwareInfo,
      state.connectedChip,
      state.selectedDevice,
      { allowBoardMismatchOverride: state.allowBoardOverride }
    );
    const canOfferBoardOverride =
      check.boardMismatch &&
      state.firmwareInfo.validAppImage &&
      ((!check.ok && check.errors.length === 1) || (check.ok && state.allowBoardOverride));
    const overrideHtml = canOfferBoardOverride
      ? `<label style="display:flex;align-items:center;gap:8px;margin-top:8px;cursor:pointer;"><input type="checkbox" id="overrideBoardMismatch"${state.allowBoardOverride ? " checked" : ""} /> <span>I know this binary is tagged for another board — flash anyway</span></label>`
      : "";

    if (!check.ok) {
      el.validationAlert.className = "notice error";
      el.validationAlert.innerHTML = `<div><strong>Cannot flash this binary:</strong><br/>${check.errors.map(escapeHtml).join("<br/>")}${overrideHtml}</div>`;
      el.validationAlert.querySelector("#overrideBoardMismatch")?.addEventListener("change", (ev) => {
        state.allowBoardOverride = Boolean(ev.target.checked);
        refreshValidationAndControls();
      });
      el.flashBtn.disabled = true;
      return;
    }
    if (check.warnings.length > 0) {
      el.validationAlert.className = "notice warn";
      el.validationAlert.innerHTML = `<div><strong>Heads up:</strong> ${check.warnings.map(escapeHtml).join(" ")}${overrideHtml}</div>`;
      el.validationAlert.querySelector("#overrideBoardMismatch")?.addEventListener("change", (ev) => {
        state.allowBoardOverride = Boolean(ev.target.checked);
        refreshValidationAndControls();
      });
    } else {
      el.validationAlert.className = "notice hidden";
      el.validationAlert.innerHTML = "";
    }
    el.flashBtn.disabled = !canOperate || !state.firmwareBytes;
  } else {
    el.validationAlert.className = "notice hidden";
    el.validationAlert.innerHTML = "";
    el.flashBtn.disabled = true;
  }
}

// --- Connection & Partition Inspection ---
function renderPartitionSummary() {
  if (!state.loader) {
    el.partitionSummary.innerHTML =
      "Connect a device to inspect its live partition table (<code>app0</code>, <code>app1</code>, and active <code>otadata</code> slot).";
    el.dualSlotHint.innerHTML =
      "Writes to the inactive OTA slot and updates <code>otadata</code>, preserving your existing firmware in the other slot.";
    return;
  }

  const p = state.partitions;
  const ota = state.otaData;
  if (!p || !p.app0) {
    el.partitionSummary.innerHTML =
      `Connected to <strong>${escapeHtml(state.connectedChip)}</strong> (${escapeHtml(state.flashSizeMb)} MB flash). Standard OTA partition table was not found at <code>0x8000</code>; use Direct <code>app0</code> (<code>0x10000</code>) mode.`;
    return;
  }

  const activeIdx = ota ? ota.activeOtaPartitionIndex : 0;
  const activeName = activeIdx === 0 ? p.app0.label || "app0" : p.app1?.label || "app1";
  const inactiveIdx = activeIdx === 0 ? 1 : 0;
  const inactivePart = inactiveIdx === 0 ? p.app0 : p.app1;

  el.partitionSummary.innerHTML = `
    <div class="meta-cell">
      <span>Active Slot</span>
      <strong class="mono">${escapeHtml(activeName)} (seq ${ota ? ota.activeSeq : 0})</strong>
    </div>
    <div class="meta-cell">
      <span>app0 (ota_0)</span>
      <strong class="mono">${formatHexOffset(p.app0.offset)} · ${formatBytes(p.app0.size)}</strong>
    </div>
    <div class="meta-cell">
      <span>app1 (ota_1)</span>
      <strong class="mono">${p.app1 ? `${formatHexOffset(p.app1.offset)} · ${formatBytes(p.app1.size)}` : "—"}</strong>
    </div>
    <div class="meta-cell">
      <span>otadata</span>
      <strong class="mono">${p.otadata ? formatHexOffset(p.otadata.offset) : formatHexOffset(DEFAULT_OTADATA_OFFSET)}</strong>
    </div>
  `;

  if (inactivePart) {
    el.dualSlotHint.innerHTML = `Will flash inactive slot <code>${escapeHtml(inactivePart.label || `app${inactiveIdx}`)}</code> (${formatHexOffset(inactivePart.offset)}) and keep your current <code>${escapeHtml(activeName)}</code> slot untouched.`;
  }
}

async function readDevicePartitionsAndOta() {
  try {
    logLine(`Reading partition table at ${formatHexOffset(PARTITION_TABLE_OFFSET)}…`);
    const ptBytes = await state.loader.readFlash(PARTITION_TABLE_OFFSET, PARTITION_TABLE_SIZE);
    const parsedPt = parsePartitionTable(ptBytes, state.flashSizeMb * 1024 * 1024);
    if (!parsedPt.valid) {
      throw new Error(parsedPt.error || "No valid partition table entries found");
    }
    state.partitions = parsedPt;
    logLine(
      `Found ${state.partitions.partitions.length} partitions (MD5=${state.partitions.md5Present ? (state.partitions.md5Valid ? "ok" : "bad") : "absent"}, app0=${state.partitions.app0 ? formatHexOffset(state.partitions.app0.offset) : "none"}, app1=${state.partitions.app1 ? formatHexOffset(state.partitions.app1.offset) : "none"}).`
    );

    const otaOffset = state.partitions.otadata?.offset ?? DEFAULT_OTADATA_OFFSET;
    const otaSize = Math.max(2 * SPI_FLASH_SEC_SIZE, state.partitions.otadata?.size ?? 2 * SPI_FLASH_SEC_SIZE);
    logLine(`Reading otadata at ${formatHexOffset(otaOffset)}…`);
    const otaBytes = await state.loader.readFlash(otaOffset, otaSize);
    const otaCount = Math.max(1, state.partitions.otaApps.length || 2);
    state.otaData = parseOtaData(otaBytes, otaCount);
    logLine(
      `Active OTA partition: ota_${state.otaData.activeOtaPartitionIndex} (slot=${state.otaData.activeSlotIdx}, seq=${state.otaData.activeSeq}).`
    );
  } catch (err) {
    logLine(`Warning: could not parse partition/otadata (${err.message}). Dual-slot switching disabled.`);
    state.partitions = null;
    state.otaData = null;
  }
  renderPartitionSummary();
}

async function requestOtherSerialOwnersRelease() {
  const promises = [];
  window.dispatchEvent(new CustomEvent("crossdeck:release-serial", { detail: { requester: "flasher", promises } }));
  if (promises.length > 0) {
    await Promise.allSettled(promises);
  }
}

async function connectDevice() {
  if (!hasWebSerial()) return;
  showStatus(null, "");
  state.busy = true;
  el.connDot.className = "dot busy";
  el.connHeadline.textContent = "Connecting…";
  el.connDetail.textContent = "Make sure your reader is awake, then select it in the browser serial prompt.";
  refreshValidationAndControls();

  try {
    // Release SD Manager's USB-C session first if the user just transferred files.
    await requestOtherSerialOwnersRelease();
    const { ESPLoader, Transport } = await loadEspToolJs();
    const port = await navigator.serial.requestPort();
    const transport = new Transport(port, true);
    const loader = new ESPLoader({
      transport,
      baudrate: state.selectedDevice.baudrate || 921600,
      romBaudrate: 115200,
      terminal: espTerminal,
    });

    const chip = await loader.main();
    const mac = await loader.chip.readMac(loader).catch(() => null);
    let flashMb = 16;
    try {
      const flashId = typeof loader.readFlashId === "function"
        ? await loader.readFlashId()
        : await loader.flashId();
      const detectedMb = decodeFlashSizeMbFromId(flashId);
      if (detectedMb) flashMb = detectedMb;
    } catch (_) {}

    state.port = port;
    state.transport = transport;
    state.loader = loader;
    state.connectedChip = chip;
    state.macAddr = mac;
    state.flashSizeMb = flashMb;

    el.connDot.className = "dot connected";
    el.connHeadline.textContent = `Connected: ${chip}`;
    el.connDetail.textContent = `${flashMb} MB Flash${mac ? ` · MAC ${mac}` : ""}`;
    el.wakeReminder?.classList.toggle("hidden", true);
    logLine(`Connected to ${chip} (${flashMb} MB flash${mac ? `, MAC ${mac}` : ""}).`);

    await readDevicePartitionsAndOta();
    showStatus("ok", `Connected to <strong>${escapeHtml(chip)}</strong> (${escapeHtml(flashMb)} MB flash). Ready to back up or flash CrossDeck.`);
  } catch (err) {
    if (err?.name === "NotFoundError") {
      logLine("Serial port picker dismissed (no device selected).");
      await disconnectDevice(true);
      showStatus(
        "warn",
        "<strong>No reader selected.</strong> Didn't see <code>USB JTAG/serial debug unit</code> in the list? Press <strong>Power</strong> to wake your reader (plugging in while asleep only charges the battery), check that your USB-C cable supports data, and click <strong>Connect Reader</strong> again."
      );
    } else {
      logLine(`Connection failed: ${err?.message || err}`);
      await disconnectDevice(true);
      showStatus(
        "error",
        `<strong>Connection failed:</strong> ${escapeHtml(err?.message || err)}. Make sure your reader is awake (press <strong>Power</strong>), try a data-capable USB-C cable, or enter Download Mode (hold Boot + tap Reset).`
      );
    }
  } finally {
    state.busy = false;
    refreshValidationAndControls();
  }
}

async function disconnectDevice(silent = false) {
  try {
    if (state.transport) {
      await state.transport.disconnect();
    }
  } catch (_) {}
  state.port = null;
  state.transport = null;
  state.loader = null;
  state.connectedChip = null;
  state.macAddr = null;
  state.partitions = null;
  state.otaData = null;

  el.connDot.className = "dot";
  el.connHeadline.textContent = "No device connected";
  el.connDetail.innerHTML = "Press Power to wake your reader, then click Connect Reader and select <code>USB JTAG/serial debug unit</code>.";
  renderPartitionSummary();
  if (!silent) {
    logLine("Disconnected serial port.");
    showStatus(null, "");
  }
  refreshValidationAndControls();
}

// --- Flashing ---
async function flashFirmware() {
  if (!state.loader || !state.firmwareBytes || !state.firmwareInfo) return;

  const check = validateFirmwareForTarget(
    state.firmwareInfo,
    state.connectedChip,
    state.selectedDevice,
    { allowBoardMismatchOverride: state.allowBoardOverride }
  );
  if (!check.ok) {
    showStatus("error", check.errors.map(escapeHtml).join(" "));
    return;
  }

  state.busy = true;
  el.consoleDetails.open = true;
  showStatus(null, "");
  refreshValidationAndControls();

  try {
    const mode = getSelectedFlashMode();
    const otaCount = Math.max(1, state.partitions?.otaApps?.length || 2);
    const otaDataOffset = state.partitions?.otadata?.offset ?? DEFAULT_OTADATA_OFFSET;

    if (mode === "dual_inactive" && (!state.partitions?.app0 || !state.partitions?.app1 || !state.otaData)) {
      throw new Error(
        "Safe Dual-Slot mode requires a valid partition table and readable otadata. Reconnect your device or choose Direct app0 mode."
      );
    }

    let targetOtaIdx = 0;
    let targetOffset = state.partitions?.app0?.offset ?? DEFAULT_APP0_OFFSET;
    let targetMaxSize = state.partitions?.app0?.size ?? 0x640000;
    let targetLabel = state.partitions?.app0?.label || "app0";

    if (mode === "dual_inactive") {
      targetOtaIdx = state.otaData.activeOtaPartitionIndex === 0 ? 1 : 0;
      const part = targetOtaIdx === 0 ? state.partitions.app0 : state.partitions.app1;
      targetOffset = part.offset;
      targetMaxSize = part.size;
      targetLabel = part.label || `app${targetOtaIdx}`;
    }

    if (state.firmwareBytes.byteLength > targetMaxSize) {
      throw new Error(
        `Firmware (${formatBytes(state.firmwareBytes.byteLength)}) exceeds ${targetLabel} partition size (${formatBytes(targetMaxSize)}).`
      );
    }

    const fileArray = [
      {
        data: state.firmwareBytes,
        address: targetOffset,
      },
    ];

    let otaPlan = null;
    if (state.otaData) {
      otaPlan = buildNextOtaDataSector(state.otaData, targetOtaIdx, otaCount);
      fileArray.push({
        data: otaPlan.sectorBytes,
        address: otaDataOffset + otaPlan.writeOffsetInOtaData,
      });
    }

    logLine(
      `Flashing ${state.firmwareName} (${formatBytes(state.firmwareBytes.byteLength)}) to ${targetLabel} @ ${formatHexOffset(targetOffset)}…`
    );
    if (otaPlan) {
      logLine(
        `Updating otadata slot ${otaPlan.targetSlot} @ ${formatHexOffset(otaDataOffset + otaPlan.writeOffsetInOtaData)} -> seq=${otaPlan.newSeq} (crc=${formatHexOffset(otaPlan.crc)})`
      );
    }

    const totalBytes = fileArray.reduce((sum, f) => sum + f.data.byteLength, 0);
    let completedPrior = 0;
    let lastFileIdx = 0;

    setProgress(`Flashing ${targetLabel}…`, 1);
    await state.loader.writeFlash({
      fileArray,
      flashSize: "keep",
      flashMode: "keep",
      flashFreq: "keep",
      eraseAll: false,
      compress: true,
      calculateMD5Hash: (image) => md5Hex(image),
      reportProgress: (fileIndex, written, total) => {
        if (fileIndex !== lastFileIdx) {
          completedPrior += fileArray[lastFileIdx].data.byteLength;
          lastFileIdx = fileIndex;
        }
        const pct = ((completedPrior + written) / Math.max(1, totalBytes)) * 100;
        const stepName = fileIndex === 0 ? `Flashing ${targetLabel}…` : "Updating boot slot (otadata)…";
        setProgress(stepName, pct);
      },
    });

    setProgress("Rebooting device…", 100);
    logLine("Flash complete! Issuing hard reset…");
    await state.loader.after("hard_reset");

    if (otaPlan) {
      showStatus(
        "ok",
        `<strong>CrossDeck flashed &amp; verified!</strong> Your ${escapeHtml(state.selectedDevice.name)} is rebooting into <code>${escapeHtml(targetLabel)}</code>.`
      );
    } else {
      showStatus(
        "warn",
        `<strong>Wrote <code>${escapeHtml(targetLabel)}</code>, but <code>otadata</code> could not be updated.</strong> If your device previously booted from another slot, switch slots in Recovery Tools after reconnecting.`
      );
    }
    await disconnectDevice(true);
  } catch (err) {
    logLine(`Flash error: ${err.message}`);
    showStatus("error", `<strong>Flash failed:</strong> ${escapeHtml(err.message)}`);
  } finally {
    state.busy = false;
    setTimeout(() => setProgress(null, 0), 2500);
    refreshValidationAndControls();
  }
}

// --- 1-Click Dual-Boot Slot Switch ---
async function switchBootSlot() {
  if (!state.loader || !state.partitions?.app0 || !state.partitions?.app1 || !state.otaData) return;

  const currentIdx = state.otaData.activeOtaPartitionIndex;
  const nextIdx = currentIdx === 0 ? 1 : 0;
  const nextPart = nextIdx === 0 ? state.partitions.app0 : state.partitions.app1;
  const otaDataOffset = state.partitions.otadata?.offset ?? DEFAULT_OTADATA_OFFSET;

  if (!confirm(`Switch active boot slot to ${nextPart.label || `app${nextIdx}`} (${formatHexOffset(nextPart.offset)}) and reboot?`)) {
    return;
  }

  state.busy = true;
  el.consoleDetails.open = true;
  refreshValidationAndControls();

  try {
    const otaPlan = buildNextOtaDataSector(state.otaData, nextIdx, state.partitions.otaApps.length || 2);
    setProgress(`Switching boot slot to ${nextPart.label || `app${nextIdx}`}…`, 40);
    await state.loader.writeFlash({
      fileArray: [
        {
          data: otaPlan.sectorBytes,
          address: otaDataOffset + otaPlan.writeOffsetInOtaData,
        },
      ],
      flashSize: "keep",
      flashMode: "keep",
      flashFreq: "keep",
      eraseAll: false,
      compress: true,
      calculateMD5Hash: (image) => md5Hex(image),
    });
    setProgress("Rebooting…", 100);
    await state.loader.after("hard_reset");
    showStatus("ok", `Switched boot slot to <strong>${escapeHtml(nextPart.label || `app${nextIdx}`)}</strong> (seq ${otaPlan.newSeq}). Device is rebooting.`);
    await disconnectDevice(true);
  } catch (err) {
    logLine(`Slot switch failed: ${err.message}`);
    showStatus("error", `<strong>Slot switch failed:</strong> ${escapeHtml(err.message)}`);
  } finally {
    state.busy = false;
    setTimeout(() => setProgress(null, 0), 2000);
    refreshValidationAndControls();
  }
}

// --- Full Flash Backup & Restore ---
async function backupFullFlash() {
  if (!state.loader) return;
  const totalBytes = state.flashSizeMb * 1024 * 1024;
  if (!confirm(`Read full ${state.flashSizeMb} MB flash backup from ${state.connectedChip}? This takes ~2–3 minutes over USB.`)) {
    return;
  }

  state.busy = true;
  el.consoleDetails.open = true;
  showStatus(null, "");
  refreshValidationAndControls();

  try {
    logLine(`Reading full ${state.flashSizeMb} MB flash backup (0x0 .. ${formatHexOffset(totalBytes)})…`);
    setProgress(`Backing up ${state.flashSizeMb} MB flash…`, 1);
    let received = 0;
    const dump = await state.loader.readFlash(0x0, totalBytes, (packet) => {
      received += packet.length;
      setProgress(
        `Backing up flash (${formatBytes(received)} / ${formatBytes(totalBytes)})…`,
        (received / totalBytes) * 100
      );
    });

    const dateTag = new Date().toISOString().slice(0, 10);
    const chipSlug = (state.connectedChip || "esp32").toLowerCase().replace(/[^a-z0-9]+/g, "-");
    const filename = `crossdeck-backup-${chipSlug}-${state.flashSizeMb}mb-${dateTag}.bin`;
    const blob = new Blob([dump], { type: "application/octet-stream" });
    const a = document.createElement("a");
    a.href = URL.createObjectURL(blob);
    a.download = filename;
    a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 5000);

    logLine(`Saved backup: ${filename}`);
    showStatus("ok", `Saved full flash backup as <code>${escapeHtml(filename)}</code>. Keep this file safe for instant recovery.`);
  } catch (err) {
    logLine(`Backup failed: ${err.message}`);
    showStatus("error", `<strong>Backup failed:</strong> ${escapeHtml(err.message)}`);
  } finally {
    state.busy = false;
    setTimeout(() => setProgress(null, 0), 2000);
    refreshValidationAndControls();
  }
}

async function restoreFullBackup(file) {
  if (!state.loader) {
    showStatus("warn", "Connect your reader first before restoring a full flash backup.");
    return;
  }
  const bytes = new Uint8Array(await file.arrayBuffer());
  const info = inspectFirmwareImage(bytes);
  const backupCheck = validateFullBackupForTarget(info, state.connectedChip, state.flashSizeMb);
  if (!backupCheck.ok) {
    showStatus("error", backupCheck.errors.map(escapeHtml).join(" "));
    return;
  }
  const warnSuffix = backupCheck.warnings.length > 0 ? `\n\nWarning: ${backupCheck.warnings.join(" ")}` : "";
  if (!confirm(`Overwrite ENTIRE flash starting at 0x0 with ${file.name} (${formatBytes(bytes.byteLength)})?${warnSuffix}`)) {
    return;
  }

  state.busy = true;
  el.consoleDetails.open = true;
  refreshValidationAndControls();

  try {
    setProgress("Restoring full flash backup…", 1);
    await state.loader.writeFlash({
      fileArray: [{ data: bytes, address: 0x0 }],
      flashSize: "keep",
      flashMode: "keep",
      flashFreq: "keep",
      eraseAll: false,
      compress: true,
      calculateMD5Hash: (image) => md5Hex(image),
      reportProgress: (_, written, total) => {
        setProgress(`Restoring backup (${formatBytes(written)} / ${formatBytes(total)})…`, (written / total) * 100);
      },
    });
    setProgress("Rebooting…", 100);
    await state.loader.after("hard_reset");
    showStatus("ok", `Restored full backup <code>${escapeHtml(file.name)}</code> successfully. Device is rebooting.`);
    await disconnectDevice(true);
  } catch (err) {
    logLine(`Restore failed: ${err.message}`);
    showStatus("error", `<strong>Restore failed:</strong> ${escapeHtml(err.message)}`);
  } finally {
    state.busy = false;
    setTimeout(() => setProgress(null, 0), 2000);
    refreshValidationAndControls();
  }
}

// --- Event Wiring ---
function switchSourceTab(tab) {
  state.sourceTab = tab;
  const isOfficial = tab === "official";
  el.tabOfficial.classList.toggle("active", isOfficial);
  el.tabOfficial.setAttribute("aria-selected", String(isOfficial));
  el.tabLocal.classList.toggle("active", !isOfficial);
  el.tabLocal.setAttribute("aria-selected", String(!isOfficial));
  el.panelOfficial.classList.toggle("hidden", !isOfficial);
  el.panelLocal.classList.toggle("hidden", isOfficial);
  showStatus(null, "");
  if (isOfficial) {
    syncSelectedReleaseAsset();
  } else {
    state.firmwareBytes = null;
    state.firmwareName = null;
    state.firmwareInfo = null;
    renderInspection();
    refreshValidationAndControls();
  }
}

async function handleLocalFile(file) {
  if (!file) return;
  const bytes = new Uint8Array(await file.arrayBuffer());
  setLoadedBinary(file.name, bytes);
}

el.tabOfficial.addEventListener("click", () => switchSourceTab("official"));
el.tabLocal.addEventListener("click", () => switchSourceTab("local"));
el.switchLocalQuickBtn?.addEventListener("click", () => switchSourceTab("local"));
el.releaseSelect.addEventListener("change", () => {
  state.selectedReleaseTag = el.releaseSelect.value;
  syncSelectedReleaseAsset();
});

el.binFileInput.addEventListener("change", (e) => handleLocalFile(e.target.files?.[0]));
el.binDropzone.addEventListener("dragover", (e) => {
  e.preventDefault();
  el.binDropzone.classList.add("dragover");
});
el.binDropzone.addEventListener("dragleave", () => el.binDropzone.classList.remove("dragover"));
el.binDropzone.addEventListener("drop", (e) => {
  e.preventDefault();
  el.binDropzone.classList.remove("dragover");
  handleLocalFile(e.dataTransfer?.files?.[0]);
});

el.connectBtn.addEventListener("click", connectDevice);
el.disconnectBtn.addEventListener("click", () => disconnectDevice(false));
window.addEventListener("crossdeck:release-serial", (e) => {
  if (e.detail?.requester === "flasher") return;
  if (state.port || state.transport) {
    const p = disconnectDevice(true);
    if (Array.isArray(e.detail?.promises)) e.detail.promises.push(p);
  }
});
el.flashBtn.addEventListener("click", flashFirmware);
el.backupQuickBtn.addEventListener("click", backupFullFlash);
el.backupBtn.addEventListener("click", backupFullFlash);
el.switchSlotBtn.addEventListener("click", switchBootSlot);
el.restoreBackupInput.addEventListener("change", (e) => {
  const file = e.target.files?.[0];
  e.target.value = "";
  if (file) restoreFullBackup(file);
});

// --- Init ---
function init() {
  if (hasWebSerial()) {
    el.serialSupportPill.textContent = "Web Serial Ready";
    el.serialSupportPill.classList.add("ok");
  } else {
    el.serialSupportPill.textContent = "Use Chrome / Edge for USB";
    el.serialSupportPill.classList.add("warn");
    el.browserWarning.classList.remove("hidden");
  }

  renderDevices();
  renderPartitionSummary();
  loadReleases();
  refreshValidationAndControls();
}

init();
