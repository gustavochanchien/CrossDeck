import {
  DITHER_MODES,
  drawPreviewToCanvas,
  processAndDither,
  rgbaToGray,
} from './dither.js';
import { buildXtcFile, encodeXtgPage, encodeXthPage, estimateXtcSize } from './xtc-encoder.js';
import { encodeGrayscaleBmp8 } from './bmp-encoder.js';
import { buildEpubFromChapters, buildKosyncSidecarJson, optimizeEpubForReader } from './epub-tools.js';
import {
  extractPdfTextChapters,
  loadImageDocument,
  loadPdfDocument,
  processPagesResilient,
  slicePageToTargetCanvases,
} from './pdf-cbz.js';
import {
  createFolder,
  deleteDeviceItem,
  fetchDeviceStatus,
  formatBytes,
  listDirectory,
  normalizeFolder,
  sanitizeFilename,
  triggerBrowserDownload,
  uploadToDevice,
} from './uploader.js';
import { initSyncHub } from './sync-hub.js';
import { initAppsTab } from './apps-tab.js';
import {
  TODO_STORAGE_KEY,
  TODO_TOMBSTONES_KEY,
  initHubTools,
  mergeTodoState,
} from './hub-tools.js';
import {
  DEFAULT_HOTSPOT_SSID,
  DEFAULT_HOTSPOT_URL,
  DEFAULT_LOCAL_URL,
  DEFAULT_OFFLINE_MSG,
  OFFLINE_STORAGE_KEY,
  WEATHER_STORAGE_KEY,
  buildHandoffUrl,
  decodeHandoffHash,
} from './pwa-handoff.js';

// ---------------------------------------------------------------------------
// Presets per file kind
// ---------------------------------------------------------------------------
const PRESETS = {
  pdf: [
    {
      id: 'pdf-manga',
      label: 'Manga · XTCH',
      hint: '2-bit 4-shade e-ink with auto-margin crop, crisp Atkinson dithering, and RTL reading order.',
      folder: '/Manga',
      ext: '.xtch',
      visual: true,
      settings: {
        bitDepth: 2, dither: 'atkinson', autoTrim: true, layoutMode: 'portrait',
        spreadSplit: 'rtl', readDirection: 1, contrast: 12, gamma: 0.95,
        whitePoint: 248, blackPoint: 6, sharpen: 20, invert: false,
      },
    },
    {
      id: 'pdf-textbook',
      label: 'Textbook · 2-Half',
      hint: 'Slices each dense page into 2 overlapping rotated halves (792px wide on X3) with text sharpening & PDF TOC chapters.',
      folder: '/Textbooks',
      ext: '.xtch',
      visual: true,
      settings: {
        bitDepth: 2, dither: 'atkinson', autoTrim: true, layoutMode: 'landscape-2half',
        spreadSplit: 'off', readDirection: 0, contrast: 18, gamma: 0.85,
        whitePoint: 242, blackPoint: 10, sharpen: 45, invert: false,
      },
    },
    {
      id: 'pdf-portrait',
      label: 'Visual · Portrait',
      hint: 'Full-page 2-bit XTCH with auto-trim & Sierra Lite dithering. Preserves equations, diagrams, and TOC.',
      folder: '/Books',
      ext: '.xtch',
      visual: true,
      settings: {
        bitDepth: 2, dither: 'sierra', autoTrim: true, layoutMode: 'portrait',
        spreadSplit: 'off', readDirection: 0, contrast: 14, gamma: 0.9,
        whitePoint: 245, blackPoint: 8, sharpen: 35, invert: false,
      },
    },
    {
      id: 'pdf-1bit',
      label: 'Fast 1-bit · XTC',
      hint: 'Ultra-compact 1-bit monochrome XTC (~half file size, fastest page turns).',
      folder: '/Books',
      ext: '.xtc',
      visual: true,
      settings: {
        bitDepth: 1, dither: 'atkinson', autoTrim: true, layoutMode: 'portrait',
        spreadSplit: 'off', readDirection: 0, contrast: 20, gamma: 0.85,
        whitePoint: 240, blackPoint: 12, sharpen: 40, invert: false,
      },
    },
    {
      id: 'pdf-epub',
      label: 'Text Reflow · EPUB',
      hint: 'Extracts text, headings, and chapters into a reflowable EPUB so you can resize fonts on your reader.',
      folder: '/Books',
      ext: '.epub',
      visual: false,
    },
  ],
  cbz: [
    {
      id: 'cbz-manga',
      label: 'Manga · XTCH (RTL)',
      hint: 'Natural-sorted pages, auto-trim, automatic RTL 2-page spread split, 2-bit Atkinson dithering.',
      folder: '/Manga',
      ext: '.xtch',
      visual: true,
      settings: {
        bitDepth: 2, dither: 'atkinson', autoTrim: true, layoutMode: 'portrait',
        spreadSplit: 'rtl', readDirection: 1, contrast: 10, gamma: 0.95,
        whitePoint: 248, blackPoint: 5, sharpen: 15, invert: false,
      },
    },
    {
      id: 'cbz-comic',
      label: 'Comic · XTCH (LTR)',
      hint: 'Left-to-right western comics with 2-bit Floyd-Steinberg tonal dithering.',
      folder: '/Manga',
      ext: '.xtch',
      visual: true,
      settings: {
        bitDepth: 2, dither: 'floyd', autoTrim: true, layoutMode: 'portrait',
        spreadSplit: 'ltr', readDirection: 0, contrast: 12, gamma: 1.0,
        whitePoint: 250, blackPoint: 4, sharpen: 15, invert: false,
      },
    },
    {
      id: 'cbz-1bit',
      label: 'Fast 1-bit · XTC',
      hint: 'Compact 1-bit monochrome manga for huge multi-volume files.',
      folder: '/Manga',
      ext: '.xtc',
      visual: true,
      settings: {
        bitDepth: 1, dither: 'atkinson', autoTrim: true, layoutMode: 'portrait',
        spreadSplit: 'rtl', readDirection: 1, contrast: 16, gamma: 0.9,
        whitePoint: 244, blackPoint: 8, sharpen: 20, invert: false,
      },
    },
  ],
  image: [
    {
      id: 'img-sleep-dither',
      label: 'Sleep Screen · 4-Shade',
      hint: 'Exact screen-sized BMP with cover crop and 4-shade e-ink dithering, sent straight to /sleep.',
      folder: '/sleep',
      ext: '.bmp',
      visual: true,
      isSleep: true,
      settings: {
        bitDepth: 2, dither: 'atkinson', autoTrim: false, layoutMode: 'cover',
        spreadSplit: 'off', readDirection: 0, contrast: 10, gamma: 1.0,
        whitePoint: 255, blackPoint: 0, sharpen: 15, invert: false,
      },
    },
    {
      id: 'img-sleep-smooth',
      label: 'Sleep Screen · Smooth',
      hint: 'Full 8-bit grayscale BMP cropped to your screen so CrossDeck handles hardware shading.',
      folder: '/sleep',
      ext: '.bmp',
      visual: true,
      isSleep: true,
      settings: {
        bitDepth: 8, dither: 'floyd', autoTrim: false, layoutMode: 'cover',
        spreadSplit: 'off', readDirection: 0, contrast: 8, gamma: 1.0,
        whitePoint: 255, blackPoint: 0, sharpen: 10, invert: false,
      },
    },
    {
      id: 'img-sleep-fit',
      label: 'Sleep Screen · Full Fit',
      hint: 'Keeps the entire photo without cropping edges (adds clean white borders).',
      folder: '/sleep',
      ext: '.bmp',
      visual: true,
      isSleep: true,
      settings: {
        bitDepth: 2, dither: 'floyd', autoTrim: false, layoutMode: 'portrait',
        spreadSplit: 'off', readDirection: 0, contrast: 10, gamma: 1.0,
        whitePoint: 255, blackPoint: 0, sharpen: 10, invert: false,
      },
    },
  ],
  images: [
    {
      id: 'imgs-sleep-batch',
      label: 'Sleep Screens (.bmp)',
      hint: 'Converts every selected photo into an exact-resolution sleep screen BMP and uploads to /sleep.',
      folder: '/sleep',
      ext: '.bmp',
      visual: true,
      isSleep: true,
      settings: {
        bitDepth: 2, dither: 'atkinson', autoTrim: false, layoutMode: 'cover',
        spreadSplit: 'off', readDirection: 0, contrast: 10, gamma: 1.0,
        whitePoint: 255, blackPoint: 0, sharpen: 15, invert: false,
      },
    },
    {
      id: 'imgs-comic-xtch',
      label: 'Bundle as Manga (.xtch)',
      hint: 'Combines all selected images in natural filename order into a single 2-bit XTCH volume.',
      folder: '/Manga',
      ext: '.xtch',
      visual: true,
      settings: {
        bitDepth: 2, dither: 'atkinson', autoTrim: true, layoutMode: 'portrait',
        spreadSplit: 'rtl', readDirection: 1, contrast: 10, gamma: 0.95,
        whitePoint: 248, blackPoint: 5, sharpen: 15, invert: false,
      },
    },
  ],
  epub: [
    {
      id: 'epub-optimize',
      label: 'Optimize for X3 / C3',
      hint: 'Fixes progressive JPEGs & WebP images, downscales oversized art to screen size, and optionally strips fonts.',
      folder: '/Books',
      ext: '.epub',
      visual: false,
    },
    {
      id: 'epub-direct',
      label: 'Send Original',
      hint: 'Fast direct WebSocket transfer without modifying the EPUB.',
      folder: '/Books',
      ext: '.epub',
      visual: false,
    },
  ],
  direct: [
    {
      id: 'file-direct',
      label: 'Direct Fast Upload',
      hint: 'File is already ready for CrossDeck — streams directly over WebSocket.',
      folder: '/Books',
      ext: '',
      visual: false,
    },
  ],
};

// ---------------------------------------------------------------------------
// App State
// ---------------------------------------------------------------------------
const state = {
  device: null,            // { connected, device, screenWidth, screenHeight, wsPort, ... }
  screenOverride: 'auto',  // 'auto' | '528x792' | '480x800' | '552x768'
  doc: null,               // Loaded PDF / CBZ / Image / EPUB / Direct descriptor
  kind: null,              // 'pdf' | 'cbz' | 'image' | 'images' | 'epub' | 'direct'
  presetId: null,
  previewPage: 0,          // 0-based source page currently previewed
  previewSliceIdx: 0,      // When a page splits into 2 slices, which slice to show
  previewSourceCache: null,// { pageIndex, canvas }
  previewSlices: [],       // Array of fitted canvases for current previewPage
  realisticPaper: true,
  zoom1to1: false,
  settings: {
    bitDepth: 2,
    dither: 'atkinson',
    autoTrim: true,
    layoutMode: 'portrait',
    spreadSplit: 'off',
    readDirection: 0,
    contrast: 0,
    gamma: 1.0,
    whitePoint: 255,
    blackPoint: 0,
    sharpen: 0,
    invert: false,
  },
  epubOpts: {
    grayscaleImages: true,
    stripFonts: false,
    jpegQuality: 0.82,
  },
  busy: false,
  abortCtrl: null,
  devicePath: '/',
};

// ---------------------------------------------------------------------------
// DOM References
// ---------------------------------------------------------------------------
const $ = (id) => document.getElementById(id);

const els = {
  statusPill: $('statusPill'),
  statusText: $('statusText'),
  tabSend: $('tabSend'),
  tabApps: $('tabApps'),
  tabTools: $('tabTools'),
  tabAnki: $('tabAnki'),
  tabSync: $('tabSync'),
  tabDevice: $('tabDevice'),
  viewSend: $('viewSend'),
  viewApps: $('viewApps'),
  viewTools: $('viewTools'),
  viewAnki: $('viewAnki'),
  viewSync: $('viewSync'),
  viewDevice: $('viewDevice'),
  portalLinkBtn: $('portalLinkBtn'),
  offlineBanner: $('offlineBanner'),
  offlineBannerMsg: $('offlineBannerMsg'),
  offlineHotspotHint: $('offlineHotspotHint'),
  openHotspotBtn: $('openHotspotBtn'),
  openLocalBtn: $('openLocalBtn'),
  offlineRetryBtn: $('offlineRetryBtn'),
  bannerBox: $('bannerBox'),

  pickerWrap: $('pickerWrap'),
  dropzone: $('dropzone'),
  fileInput: $('fileInput'),
  selectedFileCard: $('selectedFileCard'),
  fileNameLabel: $('fileNameLabel'),
  fileSubLabel: $('fileSubLabel'),
  changeFileBtn: $('changeFileBtn'),

  presetCard: $('presetCard'),
  targetScreenBadge: $('targetScreenBadge'),
  presetGrid: $('presetGrid'),
  presetHint: $('presetHint'),

  previewCard: $('previewCard'),
  previewEstimate: $('previewEstimate'),
  einkViewport: $('einkViewport'),
  previewCanvas: $('previewCanvas'),
  previewBusy: $('previewBusy'),
  pageNavRow: $('pageNavRow'),
  prevPageBtn: $('prevPageBtn'),
  nextPageBtn: $('nextPageBtn'),
  pageNavLabel: $('pageNavLabel'),
  pageScrubber: $('pageScrubber'),
  sliceRow: $('sliceRow'),
  paperToneBtn: $('paperToneBtn'),
  zoomToggleBtn: $('zoomToggleBtn'),

  imageTuningPanel: $('imageTuningPanel'),
  ditherGrid: $('ditherGrid'),
  ditherHintLabel: $('ditherHintLabel'),
  bitDepthGroup: $('bitDepthGroup'),
  layoutControls: $('layoutControls'),
  autoTrimToggle: $('autoTrimToggle'),
  layoutModeSelect: $('layoutModeSelect'),
  spreadSplitSelect: $('spreadSplitSelect'),
  readDirRow: $('readDirRow'),
  contrastRange: $('contrastRange'),
  contrastVal: $('contrastVal'),
  gammaRange: $('gammaRange'),
  gammaVal: $('gammaVal'),
  whitePointRange: $('whitePointRange'),
  whitePointVal: $('whitePointVal'),
  blackPointRange: $('blackPointRange'),
  blackPointVal: $('blackPointVal'),
  sharpenRange: $('sharpenRange'),
  sharpenVal: $('sharpenVal'),
  invertToggle: $('invertToggle'),

  epubOptionsCard: $('epubOptionsCard'),
  epubGrayscaleToggle: $('epubGrayscaleToggle'),
  epubStripFontsToggle: $('epubStripFontsToggle'),
  epubPreserveKosyncToggle: $('epubPreserveKosyncToggle'),
  epubQualityRange: $('epubQualityRange'),
  epubQualityVal: $('epubQualityVal'),

  outputDetailsPanel: $('outputDetailsPanel'),
  pageRangeRow: $('pageRangeRow'),
  pageFromInput: $('pageFromInput'),
  pageToInput: $('pageToInput'),
  metaTitleInput: $('metaTitleInput'),
  metaAuthorInput: $('metaAuthorInput'),
  outputFilenameInput: $('outputFilenameInput'),
  deviceProfileSelect: $('deviceProfileSelect'),

  sendCard: $('sendCard'),
  folderChips: $('folderChips'),
  folderInput: $('folderInput'),
  overwriteToggle: $('overwriteToggle'),
  progressBox: $('progressBox'),
  progressLabel: $('progressLabel'),
  progressFill: $('progressFill'),
  progressDetail: $('progressDetail'),
  progressPercent: $('progressPercent'),
  cancelBtn: $('cancelBtn'),
  primarySendBtn: $('primarySendBtn'),
  saveLocalBtn: $('saveLocalBtn'),

  newFolderBtn: $('newFolderBtn'),
  refreshFilesBtn: $('refreshFilesBtn'),
  upDirBtn: $('upDirBtn'),
  devicePathLabel: $('devicePathLabel'),
  deviceFileList: $('deviceFileList'),
};

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
function getTargetDims() {
  if (state.screenOverride !== 'auto') {
    const [w, h] = state.screenOverride.split('x').map(Number);
    if (w && h) return { w, h };
  }
  if (state.device && state.device.screenWidth && state.device.screenHeight) {
    return { w: state.device.screenWidth, h: state.device.screenHeight };
  }
  return { w: 528, h: 792 }; // Default X3 portrait
}

function getActivePreset() {
  if (!state.kind) return null;
  const list = PRESETS[state.kind] || [];
  return list.find((p) => p.id === state.presetId) || list[0] || null;
}

function showBanner(msg, type = 'info', action = null) {
  if (!msg) {
    els.bannerBox.textContent = '';
    els.bannerBox.classList.add('hidden');
    return;
  }
  els.bannerBox.textContent = '';
  const textEl = document.createElement('span');
  textEl.textContent = msg;
  els.bannerBox.appendChild(textEl);
  if (action && action.label && typeof action.onClick === 'function') {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'btn btn-sm';
    btn.style.marginLeft = '10px';
    btn.textContent = action.label;
    btn.addEventListener('click', action.onClick);
    els.bannerBox.appendChild(btn);
  }
  els.bannerBox.className = `banner ${type}`;
}

function getExt(filename) {
  const dot = String(filename).lastIndexOf('.');
  return dot >= 0 ? filename.slice(dot + 1).toLowerCase() : '';
}

function stripExt(filename) {
  return String(filename || 'book').replace(/\.[^.]+$/, '');
}

function updatePrimaryButtonLabel() {
  const preset = getActivePreset();
  const connected = Boolean(state.device && state.device.connected);
  const devLabel = connected ? state.device.device : 'Reader';
  const isDirect = preset && (preset.id === 'file-direct' || preset.id === 'epub-direct');

  if (connected) {
    els.primarySendBtn.textContent = isDirect ? `Send to ${devLabel}` : `Convert & Send to ${devLabel}`;
    els.saveLocalBtn.classList.remove('hidden');
  } else {
    els.primarySendBtn.textContent = isDirect ? 'Save File Locally' : 'Convert & Save File';
    els.saveLocalBtn.classList.add('hidden');
  }
}

function syncTargetScreenBadge() {
  const { w, h } = getTargetDims();
  els.targetScreenBadge.textContent = `${w}×${h}`;
}

function selectFolderChip(folder) {
  const norm = normalizeFolder(folder);
  els.folderInput.value = norm;
  els.folderChips.querySelectorAll('.pill-btn').forEach((btn) => {
    btn.classList.toggle('active', btn.dataset.folder === norm);
  });
}

// ---------------------------------------------------------------------------
// Device Connection Status, Offline PWA Service Worker & Hotspot Handoff
// ---------------------------------------------------------------------------
const IS_HTTPS_PWA = typeof location !== 'undefined' && location.protocol === 'https:';

function readCachedWeather() {
  try {
    const raw = localStorage.getItem(WEATHER_STORAGE_KEY);
    return raw ? JSON.parse(raw) : null;
  } catch (_) {
    return null;
  }
}

function readCachedTodoState() {
  try {
    const rawItems = localStorage.getItem(TODO_STORAGE_KEY);
    const rawDeleted = localStorage.getItem(TODO_TOMBSTONES_KEY);
    const items = rawItems ? JSON.parse(rawItems) : [];
    const deleted = rawDeleted ? JSON.parse(rawDeleted) : {};
    return {
      items: Array.isArray(items) ? items : [],
      deleted: deleted && typeof deleted === 'object' && !Array.isArray(deleted) ? deleted : {},
    };
  } catch (_) {
    return { items: [], deleted: {} };
  }
}

let pendingHandoff = null;

function consumeHotspotHandoff() {
  if (typeof location === 'undefined' || !location.hash) return null;
  const payload = decodeHandoffHash(location.hash);
  if (!payload || (!payload.weather && !payload.todos)) {
    return null;
  }
  try {
    history.replaceState(null, '', location.pathname + location.search);
  } catch (_) {}
  return payload;
}

function applyPendingHandoff() {
  if (!pendingHandoff) return;
  const payload = pendingHandoff;
  pendingHandoff = null;
  if (payload.weather) {
    try {
      localStorage.setItem(WEATHER_STORAGE_KEY, JSON.stringify(payload.weather));
    } catch (_) {}
  }
  if (payload.todos) {
    try {
      const current = readCachedTodoState();
      const merged = mergeTodoState(current, payload.todos);
      localStorage.setItem(TODO_STORAGE_KEY, JSON.stringify(merged.items));
      localStorage.setItem(TODO_TOMBSTONES_KEY, JSON.stringify(merged.deleted));
    } catch (_) {}
  }
  if (syncHub) syncHub.onConnected();
  if (hubTools) hubTools.onConnected();
  showBanner('Pushed handoff data from CrossDeck PWA to reader!', 'success');
}

function registerOfflineServiceWorker() {
  if (typeof window === 'undefined' || !window.isSecureContext || !('serviceWorker' in navigator)) return;
  navigator.serviceWorker.register('/sw.js', { scope: '/' }).catch(() => {});
}

function readOfflineNotice() {
  try {
    const raw = localStorage.getItem(OFFLINE_STORAGE_KEY);
    if (raw) {
      const parsed = JSON.parse(raw);
      if (parsed && typeof parsed.message === 'string' && parsed.message.trim()) {
        return parsed;
      }
    }
  } catch (_) {}
  return { message: DEFAULT_OFFLINE_MSG };
}

function saveOfflineNotice(extra = {}) {
  try {
    const cur = readOfflineNotice();
    const next = {
      message: DEFAULT_OFFLINE_MSG,
      ssid: DEFAULT_HOTSPOT_SSID,
      hotspotUrl: DEFAULT_HOTSPOT_URL,
      origin: location.origin,
      ...cur,
      ...extra,
      updatedAt: Date.now(),
    };
    localStorage.setItem(OFFLINE_STORAGE_KEY, JSON.stringify(next));
    return next;
  } catch (_) {
    return { message: DEFAULT_OFFLINE_MSG };
  }
}

function updateHandoffLinks() {
  const weather = readCachedWeather();
  const todoState = readCachedTodoState();
  const hasWeather = !!(weather && Array.isArray(weather.days) && weather.days.length);
  const hasTodos = todoState.items.length > 0 || Object.keys(todoState.deleted).length > 0;
  const hotspotHref = buildHandoffUrl(DEFAULT_HOTSPOT_URL, weather, todoState);
  const localHref = buildHandoffUrl(DEFAULT_LOCAL_URL, weather, todoState);
  if (els.openHotspotBtn) {
    els.openHotspotBtn.href = hotspotHref;
    els.openHotspotBtn.textContent =
      hasWeather && hasTodos
        ? 'Open X3 Hotspot & Sync Data'
        : hasWeather
          ? 'Open X3 Hotspot & Sync Weather'
          : hasTodos
            ? 'Open X3 Hotspot & Sync To-Dos'
            : 'Open X3 Hotspot';
    els.openHotspotBtn.classList.toggle('hidden', !IS_HTTPS_PWA);
  }
  if (els.openLocalBtn) {
    els.openLocalBtn.href = localHref;
    els.openLocalBtn.classList.toggle('hidden', !IS_HTTPS_PWA);
  }
  if (els.portalLinkBtn && IS_HTTPS_PWA) {
    els.portalLinkBtn.href = hotspotHref;
    els.portalLinkBtn.textContent = 'Open X3';
  }
}

function setOfflineBannerVisible(offline) {
  if (!els.offlineBanner || !els.offlineBannerMsg) return;
  if (offline) {
    const notice = readOfflineNotice();
    els.offlineBannerMsg.textContent = notice.message || DEFAULT_OFFLINE_MSG;
    updateHandoffLinks();
    if (els.offlineRetryBtn) {
      els.offlineRetryBtn.classList.toggle('hidden', IS_HTTPS_PWA);
    }
    els.offlineBanner.classList.remove('hidden');
  } else {
    els.offlineBanner.classList.add('hidden');
  }
}

pendingHandoff = consumeHotspotHandoff();
saveOfflineNotice();
registerOfflineServiceWorker();

let syncHub = null;
let hubTools = null;

async function refreshConnection() {
  if (IS_HTTPS_PWA) {
    // Browsers block Mixed Content (https:// -> http:// LAN). Stay instant in offline PWA mode
    // and offer one-tap handoff to http://192.168.4.1/ once joined to the X3 Hotspot.
    state.device = null;
    els.statusPill.className = 'status-pill offline';
    els.statusText.textContent = 'Offline PWA Ready';
    setOfflineBannerVisible(true);
    syncTargetScreenBadge();
    updatePrimaryButtonLabel();
    if (state.doc) schedulePreviewRender(false);
    return;
  }

  els.statusText.textContent = 'Connecting…';
  els.statusPill.className = 'status-pill';
  const status = await fetchDeviceStatus(2500);
  state.device = status;

  if (status && status.connected) {
    els.statusPill.className = 'status-pill online';
    els.statusText.textContent = `${status.device} · ${status.screenWidth}×${status.screenHeight}`;
    saveOfflineNotice({ device: status.device || '', mode: status.mode || '', ip: status.ip || '' });
    setOfflineBannerVisible(false);
    if (syncHub) syncHub.onConnected();
    if (hubTools) hubTools.onConnected();
    if (pendingHandoff) {
      const hasWeather = Boolean(pendingHandoff.weather);
      const hasTodos = Boolean(pendingHandoff.todos);
      if (status.weatherEnabled === false) {
        if (hasTodos) {
          showBanner('To-dos received from CrossDeck PWA — push to reader? (Weather is disabled in Settings.)', 'info', {
            label: 'Push to Reader',
            onClick: () => applyPendingHandoff(),
          });
        } else {
          pendingHandoff = null;
          showBanner('Synced clock! Enable Weather in Settings → Connectivity to sync weather.', 'info');
        }
      } else {
        const label = hasWeather && hasTodos
          ? 'Weather & to-dos received from CrossDeck PWA — push to reader?'
          : hasWeather
            ? 'Weather received from CrossDeck PWA — push to reader?'
            : 'To-dos received from CrossDeck PWA — push to reader?';
        showBanner(label, 'info', {
          label: 'Push to Reader',
          onClick: () => applyPendingHandoff(),
        });
      }
    }
  } else {
    els.statusPill.className = 'status-pill offline';
    els.statusText.textContent = 'Offline · Tap to Retry';
    setOfflineBannerVisible(true);
  }
  syncTargetScreenBadge();
  updatePrimaryButtonLabel();
  if (state.doc) schedulePreviewRender(false);
}

// ---------------------------------------------------------------------------
// File Selection & Document Loading
// ---------------------------------------------------------------------------
function resetSendView() {
  state.previewSeq++;
  if (state.doc && state.doc.dispose) {
    state.doc.dispose();
  }
  state.doc = null;
  state.kind = null;
  state.presetId = null;
  state.previewSourceCache = null;
  state.previewSlices = [];
  state.previewPage = 0;
  state.previewSliceIdx = 0;
  els.pickerWrap.classList.remove('hidden');
  els.selectedFileCard.classList.add('hidden');
  els.presetCard.classList.add('hidden');
  els.previewCard.classList.add('hidden');
  els.imageTuningPanel.classList.add('hidden');
  els.sendCard.classList.add('hidden');
}

async function handleFilesSelected(fileList) {
  const files = Array.from(fileList || []).filter(Boolean);
  if (files.length === 0) return;

  showBanner(null);
  state.previewSeq++;
  if (state.doc && state.doc.dispose) {
    state.doc.dispose();
  }
  state.doc = null;
  state.previewSourceCache = null;
  state.previewSlices = [];
  state.previewPage = 0;
  state.previewSliceIdx = 0;

  try {
    const first = files[0];
    const ext = getExt(first.name);
    const allImages = files.every(
      (f) => ['jpg', 'jpeg', 'png', 'webp', 'bmp', 'gif'].includes(getExt(f.name)) || (f.type && f.type.startsWith('image/'))
    );

    if (files.length === 1 && ext === 'pdf') {
      showBanner('Loading PDF…', 'info');
      state.doc = await loadPdfDocument(first);
      state.kind = 'pdf';
    } else if (files.length === 1 && (ext === 'cbz' || ext === 'zip')) {
      showBanner('Opening archive…', 'info');
      state.doc = await loadImageDocument(first);
      state.kind = 'cbz';
    } else if (allImages) {
      state.doc = await loadImageDocument(files);
      state.kind = files.length === 1 ? 'image' : 'images';
    } else if (files.length === 1 && ext === 'epub') {
      state.doc = {
        kind: 'epub',
        file: first,
        title: stripExt(first.name),
        author: '',
        pageCount: 1,
      };
      state.kind = 'epub';
    } else {
      state.doc = {
        kind: 'direct',
        file: first,
        files: files.length > 1 ? files : null,
        title: stripExt(first.name),
        author: '',
        pageCount: files.length,
      };
      state.kind = 'direct';
    }

    showBanner(null);
    populateDocumentUI();
  } catch (err) {
    console.error(err);
    resetSendView();
    showBanner(err.message || 'Could not open selected file', 'error');
  }
}

function populateDocumentUI() {
  const doc = state.doc;
  if (!doc) return;

  els.pickerWrap.classList.add('hidden');
  els.selectedFileCard.classList.remove('hidden');
  els.presetCard.classList.remove('hidden');
  els.sendCard.classList.remove('hidden');

  const isMulti = Array.isArray(doc.files) && doc.files.length > 1;
  els.fileNameLabel.textContent = isMulti
    ? `${doc.files.length} ${doc.kind === 'images' ? 'images' : 'files'} selected`
    : doc.file.name;
  const totalBytes = isMulti
    ? doc.files.reduce((sum, f) => sum + f.size, 0)
    : doc.file.size;
  const parts = [formatBytes(totalBytes)];
  if (doc.kind === 'pdf' || doc.kind === 'cbz') parts.push(`${doc.pageCount} pages`);
  if (doc.outlineEntries && doc.outlineEntries.length > 0) {
    parts.push(`${doc.outlineEntries.length} TOC chapters`);
  }
  els.fileSubLabel.textContent = parts.join(' · ');

  // Metadata & page range inputs
  els.metaTitleInput.value = doc.title || '';
  els.metaAuthorInput.value = doc.author || '';
  els.pageFromInput.min = '1';
  els.pageFromInput.max = String(doc.pageCount);
  els.pageFromInput.value = '1';
  els.pageToInput.min = '1';
  els.pageToInput.max = String(doc.pageCount);
  els.pageToInput.value = String(doc.pageCount);

  // Scrubber setup
  els.pageScrubber.min = '1';
  els.pageScrubber.max = String(doc.pageCount);
  els.pageScrubber.value = '1';
  els.pageScrubber.classList.toggle('hidden', doc.pageCount <= 1);
  els.pageNavRow.classList.toggle('hidden', doc.pageCount <= 1);

  // Render preset buttons
  const list = PRESETS[state.kind] || [];
  els.presetGrid.innerHTML = '';
  for (const p of list) {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'pill-btn';
    btn.textContent = p.label;
    btn.dataset.presetId = p.id;
    btn.addEventListener('click', () => applyPreset(p.id));
    els.presetGrid.appendChild(btn);
  }

  applyPreset(list[0].id);
}

function applyPreset(presetId) {
  const list = PRESETS[state.kind] || [];
  const preset = list.find((p) => p.id === presetId) || list[0];
  if (!preset) return;
  state.presetId = preset.id;

  els.presetGrid.querySelectorAll('.pill-btn').forEach((btn) => {
    btn.classList.toggle('active', btn.dataset.presetId === preset.id);
  });
  els.presetHint.textContent = preset.hint;

  if (preset.settings) {
    Object.assign(state.settings, preset.settings);
    syncTuningInputsFromState();
  }

  selectFolderChip(preset.folder || '/Books');

  // Output filename suggestion
  if (preset.id === 'file-direct' || preset.id === 'epub-direct') {
    els.outputFilenameInput.value = state.doc.file.name;
  } else if (preset.ext) {
    const base = sanitizeFilename(stripExt(state.doc.file.name));
    els.outputFilenameInput.value = `${base}${preset.ext}`;
  }

  // Toggle panel visibility
  const showVisual = Boolean(preset.visual);
  const isSleep = Boolean(preset.isSleep);
  els.previewCard.classList.toggle('hidden', !showVisual);
  els.imageTuningPanel.classList.toggle('hidden', !showVisual);
  els.bitDepthGroup.classList.toggle('hidden', isSleep);
  els.readDirRow.classList.toggle('hidden', isSleep);
  els.epubOptionsCard.classList.toggle('hidden', preset.id !== 'epub-optimize');
  els.outputDetailsPanel.classList.toggle('hidden', preset.id === 'file-direct');
  els.pageRangeRow.classList.toggle('hidden', !(state.kind === 'pdf' || state.kind === 'cbz'));

  updatePrimaryButtonLabel();
  if (showVisual) {
    state.previewSliceIdx = 0;
    schedulePreviewRender(true);
  }
}

function syncTuningInputsFromState() {
  const s = state.settings;
  els.ditherGrid.querySelectorAll('.pill-btn').forEach((b) => {
    b.classList.toggle('active', b.dataset.dither === s.dither);
  });
  const dMeta = DITHER_MODES.find((m) => m.id === s.dither);
  els.ditherHintLabel.textContent = dMeta ? dMeta.hint : '';

  els.bitDepthGroup.querySelectorAll('.pill-btn').forEach((b) => {
    b.classList.toggle('active', Number(b.dataset.bitdepth) === s.bitDepth);
  });
  els.readDirRow.querySelectorAll('.pill-btn').forEach((b) => {
    b.classList.toggle('active', Number(b.dataset.readdir) === s.readDirection);
  });

  els.autoTrimToggle.checked = Boolean(s.autoTrim);
  els.layoutModeSelect.value = s.layoutMode;
  els.spreadSplitSelect.value = s.spreadSplit;
  els.contrastRange.value = String(s.contrast);
  els.contrastVal.textContent = s.contrast > 0 ? `+${s.contrast}` : String(s.contrast);
  els.gammaRange.value = String(s.gamma);
  els.gammaVal.textContent = Number(s.gamma).toFixed(2);
  els.whitePointRange.value = String(s.whitePoint);
  els.whitePointVal.textContent = String(s.whitePoint);
  els.blackPointRange.value = String(s.blackPoint);
  els.blackPointVal.textContent = String(s.blackPoint);
  els.sharpenRange.value = String(s.sharpen);
  els.sharpenVal.textContent = String(s.sharpen);
  els.invertToggle.checked = Boolean(s.invert);

  // Sync output extension if user flipped 1-bit <-> 2-bit manually
  const preset = getActivePreset();
  if (preset && preset.visual && !preset.isSleep) {
    const cur = els.outputFilenameInput.value || '';
    if (s.bitDepth === 1 && cur.toLowerCase().endsWith('.xtch')) {
      els.outputFilenameInput.value = cur.slice(0, -5) + '.xtc';
    } else if (s.bitDepth === 2 && cur.toLowerCase().endsWith('.xtc')) {
      els.outputFilenameInput.value = cur.slice(0, -4) + '.xtch';
    }
  }
}

// ---------------------------------------------------------------------------
// Live E-Ink Preview Engine (Debounced)
// ---------------------------------------------------------------------------
let previewTimer = null;
let previewSeq = 0;

function schedulePreviewRender(reSlice = true) {
  clearTimeout(previewTimer);
  previewTimer = setTimeout(() => renderLivePreview(reSlice), 55);
}

async function renderLivePreview(reSlice = true) {
  const preset = getActivePreset();
  if (!state.doc || !preset || !preset.visual) return;

  const mySeq = ++previewSeq;
  const { w: targetW, h: targetH } = getTargetDims();
  const pageIndex = Math.max(0, Math.min(state.doc.pageCount - 1, state.previewPage));

  try {
    // 1) Load/cache raw source canvas for current preview page
    if (!state.previewSourceCache || state.previewSourceCache.pageIndex !== pageIndex) {
      els.previewBusy.classList.remove('hidden');
      const longEdge = state.settings.layoutMode === 'landscape-2half' ? 1600 : 1200;
      const srcCanvas = await state.doc.renderSourceCanvas(pageIndex, longEdge);
      if (mySeq !== previewSeq) return;
      state.previewSourceCache = { pageIndex, canvas: srcCanvas };
      reSlice = true;
    }

    // 2) Slice/crop/fit to exact target dimensions
    if (reSlice || state.previewSlices.length === 0) {
      state.previewSlices = slicePageToTargetCanvases(
        state.previewSourceCache.canvas,
        targetW,
        targetH,
        {
          autoTrim: state.settings.autoTrim,
          spreadSplit: state.settings.spreadSplit,
          layoutMode: state.settings.layoutMode,
        }
      );
      if (state.previewSliceIdx >= state.previewSlices.length) {
        state.previewSliceIdx = 0;
      }
      renderSlicePills();
    }

    const sliceCanvas = state.previewSlices[state.previewSliceIdx] || state.previewSlices[0];
    const ctx = sliceCanvas.getContext('2d', { willReadFrequently: true });
    const rgba = ctx.getImageData(0, 0, targetW, targetH).data;
    const gray = rgbaToGray(rgba, targetW, targetH);

    // 3) Tone + Sharpen + Dither
    const { levels } = processAndDither(gray, targetW, targetH, state.settings);
    if (mySeq !== previewSeq) return;

    drawPreviewToCanvas(
      els.previewCanvas,
      levels,
      targetW,
      targetH,
      state.settings.bitDepth,
      state.realisticPaper
    );

    // Update page label & estimated size badge
    els.pageNavLabel.textContent = `Page ${pageIndex + 1} / ${state.doc.pageCount}`;
    els.pageScrubber.value = String(pageIndex + 1);
    els.prevPageBtn.disabled = pageIndex <= 0;
    els.nextPageBtn.disabled = pageIndex >= state.doc.pageCount - 1;
    updateSizeEstimate();
  } catch (err) {
    console.error('Preview error:', err);
    showBanner(`Preview error: ${err.message}`, 'error');
  } finally {
    if (mySeq === previewSeq) {
      els.previewBusy.classList.add('hidden');
    }
  }
}

function renderSlicePills() {
  const count = state.previewSlices.length;
  if (count <= 1) {
    els.sliceRow.classList.add('hidden');
    return;
  }
  els.sliceRow.classList.remove('hidden');
  els.sliceRow.innerHTML = '';
  const labels =
    count === 2 && state.settings.layoutMode === 'landscape-2half'
      ? ['Top Half (90°)', 'Bottom Half (90°)']
      : count === 2 && state.settings.spreadSplit === 'rtl'
        ? ['Right Page', 'Left Page']
        : count === 2 && state.settings.spreadSplit === 'ltr'
          ? ['Left Page', 'Right Page']
          : Array.from({ length: count }, (_, i) => `Slice ${i + 1}`);

  labels.forEach((lbl, idx) => {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = `pill-btn${idx === state.previewSliceIdx ? ' active' : ''}`;
    btn.textContent = lbl;
    btn.addEventListener('click', () => {
      state.previewSliceIdx = idx;
      renderSlicePills();
      renderLivePreview(false);
    });
    els.sliceRow.appendChild(btn);
  });
}

function updateSizeEstimate() {
  const preset = getActivePreset();
  if (!state.doc || !preset) return;
  const { w, h } = getTargetDims();
  if (preset.isSleep) {
    const bmpSize = 54 + 1024 + ((w + 3) & ~3) * h;
    const n = state.doc.pageCount;
    els.previewEstimate.textContent = n > 1
      ? `${n} × ${formatBytes(bmpSize)}`
      : `${w}×${h} · ${formatBytes(bmpSize)}`;
    return;
  }
  const from = Math.max(1, Number(els.pageFromInput.value) || 1);
  const to = Math.min(state.doc.pageCount, Math.max(from, Number(els.pageToInput.value) || state.doc.pageCount));
  const multiplier = Math.max(1, state.previewSlices.length || (state.settings.layoutMode === 'landscape-2half' ? 2 : 1));
  const estPages = (to - from + 1) * multiplier;
  const estBytes = estimateXtcSize(estPages, w, h, state.settings.bitDepth);
  els.previewEstimate.textContent = `~${estPages}p · ~${formatBytes(estBytes)}`;
}

// ---------------------------------------------------------------------------
// Conversion & Transfer Execution
// ---------------------------------------------------------------------------
function setProgress(active, label = '', percent = 0, detail = '') {
  els.progressBox.classList.toggle('hidden', !active);
  els.primarySendBtn.disabled = active;
  els.saveLocalBtn.disabled = active;
  els.changeFileBtn.disabled = active;
  if (!active) return;
  els.progressLabel.textContent = label;
  const pct = Math.max(0, Math.min(100, Math.round(percent)));
  els.progressFill.style.width = `${pct}%`;
  els.progressPercent.textContent = `${pct}%`;
  els.progressDetail.textContent = detail;
}

async function runWorkflow(sendToDevice) {
  if (state.busy || !state.doc) return;
  const preset = getActivePreset();
  if (!preset) return;

  state.busy = true;
  state.abortCtrl = new AbortController();
  const signal = state.abortCtrl.signal;
  showBanner(null);

  const startTime = performance.now();
  const folder = normalizeFolder(els.folderInput.value || preset.folder || '/Books');
  const overwrite = els.overwriteToggle.checked;
  let wsPort = (state.device && state.device.wsPort) || 81;
  const { w: targetW, h: targetH } = getTargetDims();
  const outputs = []; // Array of { bytes: Uint8Array, filename: string, summary?: string }

  try {
    // Re-check device reachability with a short timeout before starting a potentially long conversion.
    if (sendToDevice && state.device && state.device.connected) {
      setProgress(true, 'Checking reader connection…', 1, 'Verifying device is awake');
      const liveStatus = await fetchDeviceStatus(2500, signal);
      if (!liveStatus || !liveStatus.connected) {
        state.device = null;
        els.statusPill.className = 'status-pill offline';
        els.statusText.textContent = 'Offline · Tap to Retry';
        setOfflineBannerVisible(true);
        updatePrimaryButtonLabel();
        throw new Error('Reader is unreachable or asleep. Wake File Transfer on your reader and retry, or tap Save Converted File.');
      }
      state.device = liveStatus;
      wsPort = liveStatus.wsPort || wsPort;
    }

    // Case 1: Direct passthrough (single or multi-file)
    if (preset.id === 'file-direct' || preset.id === 'epub-direct') {
      const directFiles = Array.isArray(state.doc.files) && state.doc.files.length > 1
        ? state.doc.files
        : [state.doc.file];
      for (let i = 0; i < directFiles.length; i++) {
        if (signal.aborted) throw new DOMException('Cancelled', 'AbortError');
        const f = directFiles[i];
        setProgress(true, `Reading file ${i + 1} / ${directFiles.length}…`, ((i + 0.5) / directFiles.length) * 100, f.name);
        const bytes = new Uint8Array(await f.arrayBuffer());
        const outName = directFiles.length === 1
          ? sanitizeFilename(els.outputFilenameInput.value || f.name)
          : sanitizeFilename(f.name);
        outputs.push({ bytes, filename: outName });
      }
    }
    // Case 2: EPUB Optimizer
    else if (preset.id === 'epub-optimize') {
      setProgress(true, 'Optimizing EPUB…', 5, 'Scanning images and resources');
      const { bytes, stats, originalKosyncMd5 } = await optimizeEpubForReader(
        state.doc.file,
        {
          maxWidth: targetW,
          maxHeight: targetH,
          grayscaleImages: els.epubGrayscaleToggle.checked,
          stripFonts: els.epubStripFontsToggle.checked,
          jpegQuality: Number(els.epubQualityRange.value) / 100,
        },
        (p) => {
          const pct = p.total ? (p.current / p.total) * 100 : 50;
          setProgress(true, 'Optimizing EPUB…', pct, p.detail);
        }
      );
      const preserveKosync = els.epubPreserveKosyncToggle ? Boolean(els.epubPreserveKosyncToggle.checked) : true;
      const notes = [];
      if (stats.progressiveFixed > 0) notes.push(`${stats.progressiveFixed} progressive JPEG fixed`);
      if (stats.webpFixed > 0) notes.push(`${stats.webpFixed} WebP converted`);
      if (stats.imagesFixed > 0 && notes.length === 0) notes.push(`${stats.imagesFixed} images optimized`);
      if (stats.fontsStripped > 0) notes.push(`${stats.fontsStripped} fonts stripped`);
      if (preserveKosync && originalKosyncMd5) notes.push('KoSync ID preserved');
      const epubFilename = sanitizeFilename(els.outputFilenameInput.value || state.doc.file.name);
      const summary = `${formatBytes(stats.origBytes)} → ${formatBytes(stats.newBytes)}${notes.length ? ` (${notes.join(', ')})` : ''}`;
      outputs.push({
        bytes,
        filename: epubFilename,
        summary,
      });
      if (preserveKosync && originalKosyncMd5) {
        const sidecarJson = buildKosyncSidecarJson(originalKosyncMd5);
        outputs.push({
          bytes: new TextEncoder().encode(sidecarJson),
          filename: `${epubFilename}.meta.json`,
          summary: `KoSync sidecar (${originalKosyncMd5.slice(0, 8)}…)`,
        });
      }
    }
    // Case 3: PDF Text Reflow -> EPUB
    else if (preset.id === 'pdf-epub') {
      const fromIdx = Math.max(0, (Number(els.pageFromInput.value) || 1) - 1);
      const toIdx = Math.min(state.doc.pageCount - 1, Math.max(fromIdx, (Number(els.pageToInput.value) || state.doc.pageCount) - 1));
      setProgress(true, 'Extracting PDF text…', 2, `Pages ${fromIdx + 1}–${toIdx + 1}`);
      const { chapters, coverJpeg } = await extractPdfTextChapters(state.doc, {
        startPage: fromIdx,
        endPage: toIdx,
        signal,
        onProgress: (p) => {
          const pct = (p.current / Math.max(1, p.total)) * 85;
          setProgress(true, 'Extracting PDF text…', pct, p.detail);
        },
      });
      setProgress(true, 'Packaging EPUB…', 92, `${chapters.length} chapters`);
      const bytes = await buildEpubFromChapters({
        title: els.metaTitleInput.value.trim() || state.doc.title,
        author: els.metaAuthorInput.value.trim() || state.doc.author || 'Unknown',
        chapters,
        coverJpeg,
      });
      let outName = sanitizeFilename(els.outputFilenameInput.value || `${stripExt(state.doc.file.name)}.epub`);
      if (!outName.toLowerCase().endsWith('.epub')) outName += '.epub';
      outputs.push({
        bytes,
        filename: outName,
        summary: `${chapters.length} chapters · ${formatBytes(bytes.byteLength)}`,
      });
    }
    // Case 4: Sleep Screen BMP(s)
    else if (preset.isSleep) {
      const count = state.doc.pageCount;
      const { skipped } = await processPagesResilient(0, count - 1, {
        signal,
        getPageName: (i) =>
          typeof state.doc.getPageName === 'function' ? state.doc.getPageName(i) : `image ${i + 1}`,
        renderPage: async (i) => {
          setProgress(true, `Converting sleep screen ${i + 1} / ${count}…`, ((i + 0.3) / count) * 100, `${targetW}×${targetH}`);
          return state.doc.renderSourceCanvas(i, 1600);
        },
        onPage: async (i, srcCanvas) => {
          const slices = slicePageToTargetCanvases(srcCanvas, targetW, targetH, {
            autoTrim: state.settings.autoTrim,
            spreadSplit: 'off',
            layoutMode: state.settings.layoutMode,
          });
          try {
            const fitCanvas = slices[0];
            const rgba = fitCanvas.getContext('2d', { willReadFrequently: true }).getImageData(0, 0, targetW, targetH).data;
            const gray = rgbaToGray(rgba, targetW, targetH);
            const { grayOut } = processAndDither(gray, targetW, targetH, state.settings);
            const bmpBytes = encodeGrayscaleBmp8(grayOut, targetW, targetH);

            let fname;
            if (count === 1) {
              fname = sanitizeFilename(els.outputFilenameInput.value || `${stripExt(state.doc.file.name)}.bmp`);
            } else {
              const orig = state.doc.files ? state.doc.files[i].name : `sleep_${i + 1}`;
              fname = `${sanitizeFilename(stripExt(orig))}.bmp`;
            }
            if (!fname.toLowerCase().endsWith('.bmp')) fname += '.bmp';
            outputs.push({ bytes: bmpBytes, filename: fname });
          } finally {
            for (const sl of slices) {
              sl.width = 0;
              sl.height = 0;
            }
            srcCanvas.width = 0;
            srcCanvas.height = 0;
          }
          await new Promise((r) => setTimeout(r, 0));
        },
      });
      if (skipped.length > 0 && outputs.length > 0) {
        const previewList = skipped.slice(0, 3).join(', ') + (skipped.length > 3 ? ` (+${skipped.length - 3} more)` : '');
        outputs[0].summary = `skipped ${skipped.length} unreadable: ${previewList}`;
      }
    }
    // Case 5: Visual PDF / CBZ / Image Bundle -> Native XTCH (2-bit) or XTC (1-bit)
    else {
      const fromIdx = Math.max(0, (Number(els.pageFromInput.value) || 1) - 1);
      const toIdx = Math.min(state.doc.pageCount - 1, Math.max(fromIdx, (Number(els.pageToInput.value) || state.doc.pageCount) - 1));
      const totalSrc = toIdx - fromIdx + 1;
      if (totalSrc > 1500 && !window.confirm(`This conversion has ${totalSrc} pages and may use substantial memory. Continue?`)) {
        throw new DOMException('Cancelled', 'AbortError');
      }
      const bitDepth = state.settings.bitDepth === 1 ? 1 : 2;
      const longEdge = state.settings.layoutMode === 'landscape-2half' ? 1600 : 1200;

      const encodedPages = [];
      const srcToOutPage = new Map(); // 0-based srcPage -> first 0-based output page

      const { skipped } = await processPagesResilient(fromIdx, toIdx, {
        signal,
        getPageName: (p) =>
          typeof state.doc.getPageName === 'function' ? state.doc.getPageName(p) : `page ${p + 1}`,
        renderPage: async (p) => {
          const idxInRange = p - fromIdx;
          setProgress(
            true,
            `Converting page ${idxInRange + 1} / ${totalSrc}…`,
            (idxInRange / totalSrc) * 100,
            `${targetW}×${targetH} · ${bitDepth}-bit ${state.settings.dither}`
          );
          return state.doc.renderSourceCanvas(p, longEdge);
        },
        onPage: async (p, srcCanvas) => {
          const slices = slicePageToTargetCanvases(srcCanvas, targetW, targetH, {
            autoTrim: state.settings.autoTrim,
            spreadSplit: state.settings.spreadSplit,
            layoutMode: state.settings.layoutMode,
          });
          srcToOutPage.set(p, encodedPages.length);
          try {
            for (const sl of slices) {
              const rgba = sl.getContext('2d', { willReadFrequently: true }).getImageData(0, 0, targetW, targetH).data;
              const gray = rgbaToGray(rgba, targetW, targetH);
              const { levels } = processAndDither(gray, targetW, targetH, {
                ...state.settings,
                bitDepth,
              });
              const data = bitDepth === 1
                ? encodeXtgPage(levels, targetW, targetH)
                : encodeXthPage(levels, targetW, targetH);
              encodedPages.push({ data, width: targetW, height: targetH });
              sl.width = 0;
              sl.height = 0;
            }
          } finally {
            for (const sl of slices) {
              sl.width = 0;
              sl.height = 0;
            }
            srcCanvas.width = 0;
            srcCanvas.height = 0;
          }
          // Yield every page so Safari never freezes or kills the tab
          await new Promise((r) => setTimeout(r, 0));
        },
      });

      // Map PDF outline chapters onto final output page indices!
      const mappedChapters = [];
      const outline = (state.doc.outlineEntries || []).filter(
        (e) => e.srcPage >= fromIdx && e.srcPage <= toIdx && srcToOutPage.has(e.srcPage)
      );
      for (let i = 0; i < outline.length; i++) {
        const startOut = srcToOutPage.get(outline[i].srcPage);
        const nextOut = i + 1 < outline.length
          ? Math.max(startOut, srcToOutPage.get(outline[i + 1].srcPage) - 1)
          : encodedPages.length - 1;
        mappedChapters.push({
          name: outline[i].name,
          startPage: startOut,
          endPage: nextOut,
        });
      }

      setProgress(true, 'Assembling file…', 99, `${encodedPages.length} output pages`);
      const xtcBytes = buildXtcFile(encodedPages, {
        bitDepth,
        title: els.metaTitleInput.value.trim() || state.doc.title,
        author: els.metaAuthorInput.value.trim() || state.doc.author,
        readDirection: state.settings.readDirection,
        chapters: mappedChapters,
      });

      const wantedExt = bitDepth === 1 ? '.xtc' : '.xtch';
      let outName = sanitizeFilename(els.outputFilenameInput.value || `${stripExt(state.doc.file.name)}${wantedExt}`);
      if (!outName.toLowerCase().endsWith(wantedExt)) {
        outName = `${stripExt(outName)}${wantedExt}`;
      }
      const skipNote = skipped.length
        ? ` · skipped ${skipped.length} unreadable (${skipped.slice(0, 3).join(', ')}${skipped.length > 3 ? '…' : ''})`
        : '';
      outputs.push({
        bytes: xtcBytes,
        filename: outName,
        summary: `${encodedPages.length} pages · ${formatBytes(xtcBytes.byteLength)}${mappedChapters.length ? ` · ${mappedChapters.length} chapters` : ''}${skipNote}`,
      });
    }

    // Deliver outputs (either upload via WebSocket to device, or download locally)
    const shouldUpload = sendToDevice && state.device && state.device.connected;
    if (shouldUpload) {
      setProgress(true, `Connecting to ${state.device.device}…`, 0, folder);
      let lastResult = null;
      for (let i = 0; i < outputs.length; i++) {
        const item = outputs[i];
        const prefix = outputs.length > 1 ? `(${i + 1}/${outputs.length}) ` : '';
        lastResult = await uploadToDevice({
          bytes: item.bytes,
          filename: item.filename,
          folder,
          overwrite,
          wsPort,
          signal,
          onProgress: (u) => {
            const speed = u.kbps > 0 ? `${Math.round(u.kbps)} KB/s` : '';
            const eta = u.etaSec >= 1 ? ` · ${Math.ceil(u.etaSec)}s left` : '';
            setProgress(
              true,
              `${prefix}Uploading to ${state.device.device}…`,
              u.percent,
              `${formatBytes(u.sent)} / ${formatBytes(u.total)} ${speed}${eta}`
            );
          },
        });
      }
      const elapsed = ((performance.now() - startTime) / 1000).toFixed(1);
      if (outputs.length === 1) {
        const extra = outputs[0].summary ? ` — ${outputs[0].summary}` : ` (${formatBytes(outputs[0].bytes.byteLength)})`;
        showBanner(
          `Sent "${lastResult.filename}" to ${lastResult.folder}${extra} in ${elapsed}s.`,
          'success'
        );
      } else {
        showBanner(`Sent ${outputs.length} files to ${folder} in ${elapsed}s.`, 'success');
      }
    } else {
      for (const item of outputs) {
        triggerBrowserDownload(item.bytes, item.filename);
      }
      const extra = outputs.length === 1 && outputs[0].summary ? ` (${outputs[0].summary})` : '';
      showBanner(
        outputs.length === 1
          ? `Saved "${outputs[0].filename}"${extra}.`
          : `Saved ${outputs.length} converted files.`,
        'success'
      );
    }
  } catch (err) {
    const saveAction = outputs.length > 0
      ? {
          label: outputs.length === 1
            ? `Save "${outputs[0].filename}" Locally`
            : `Save ${outputs.length} Converted Files`,
          onClick: () => {
            for (const item of outputs) {
              triggerBrowserDownload(item.bytes, item.filename);
            }
          },
        }
      : null;
    if (err && err.name === 'AbortError') {
      showBanner(
        saveAction ? 'Upload cancelled — converted file is still ready to save.' : 'Cancelled.',
        'info',
        saveAction
      );
    } else {
      console.error(err);
      const baseMsg = (err && err.message) || 'Operation failed';
      showBanner(
        saveAction ? `${baseMsg} — converted file kept ready to save locally.` : baseMsg,
        'error',
        saveAction
      );
    }
  } finally {
    state.busy = false;
    state.abortCtrl = null;
    setProgress(false);
  }
}

// ---------------------------------------------------------------------------
// On-Device File Manager View
// ---------------------------------------------------------------------------
async function loadDeviceFiles(path = state.devicePath) {
  state.devicePath = normalizeFolder(path);
  els.devicePathLabel.textContent = state.devicePath;
  els.upDirBtn.disabled = state.devicePath === '/';

  if (!state.device || !state.device.connected) {
    els.deviceFileList.innerHTML = `<div class="muted-center">Connect to your CrossDeck Hotspot to browse SD card files.</div>`;
    return;
  }

  els.deviceFileList.innerHTML = `<div class="muted-center">Loading…</div>`;
  try {
    const items = await listDirectory(state.devicePath);
    items.sort((a, b) => {
      if (a.isDirectory !== b.isDirectory) return a.isDirectory ? -1 : 1;
      return String(a.name).localeCompare(String(b.name), undefined, { numeric: true, sensitivity: 'base' });
    });

    if (items.length === 0) {
      els.deviceFileList.innerHTML = `<div class="muted-center">This folder is empty.</div>`;
      return;
    }

    els.deviceFileList.innerHTML = '';
    for (const item of items) {
      const row = document.createElement('div');
      row.className = 'file-row';

      const main = document.createElement('div');
      main.className = 'file-row-main';
      main.innerHTML = `
        <div class="file-row-icon">${item.isDirectory ? '📁' : '📄'}</div>
        <div style="min-width:0;flex:1">
          <div class="file-row-name"></div>
          <div class="file-row-size">${item.isDirectory ? 'Folder' : formatBytes(item.size)}</div>
        </div>
      `;
      main.querySelector('.file-row-name').textContent = item.name;
      if (item.isDirectory) {
        main.addEventListener('click', () => {
          const next = state.devicePath === '/' ? `/${item.name}` : `${state.devicePath}/${item.name}`;
          loadDeviceFiles(next);
        });
      }

      const delBtn = document.createElement('button');
      delBtn.type = 'button';
      delBtn.className = 'btn btn-sm btn-danger';
      delBtn.textContent = 'Delete';
      delBtn.addEventListener('click', async () => {
        if (!window.confirm(`Delete "${item.name}" from SD card?`)) return;
        const full = state.devicePath === '/' ? `/${item.name}` : `${state.devicePath}/${item.name}`;
        try {
          await deleteDeviceItem(full);
          loadDeviceFiles(state.devicePath);
        } catch (err) {
          showBanner(err.message || 'Delete failed', 'error');
        }
      });

      row.appendChild(main);
      row.appendChild(delBtn);
      els.deviceFileList.appendChild(row);
    }
  } catch (err) {
    els.deviceFileList.textContent = '';
    const msg = document.createElement('div');
    msg.className = 'muted-center';
    msg.textContent = err.message || 'Could not list files';
    els.deviceFileList.appendChild(msg);
  }
}

// ---------------------------------------------------------------------------
// Wire UI Event Listeners
// ---------------------------------------------------------------------------
function initUI() {
  // Build dithering pills
  for (const mode of DITHER_MODES) {
    const btn = document.createElement('button');
    btn.type = 'button';
    btn.className = 'pill-btn';
    btn.textContent = mode.label;
    btn.dataset.dither = mode.id;
    btn.addEventListener('click', () => {
      state.settings.dither = mode.id;
      syncTuningInputsFromState();
      schedulePreviewRender(false);
    });
    els.ditherGrid.appendChild(btn);
  }

  // Tabs
  syncHub = initSyncHub({
    showBanner,
    isConnected: () => Boolean(state.device && state.device.connected),
    getDevice: () => state.device,
  });
  const appsTab = initAppsTab({
    showBanner,
    isConnected: () => Boolean(state.device && state.device.connected),
  });
  hubTools = initHubTools({
    showBanner,
    isConnected: () => Boolean(state.device && state.device.connected),
    uploadFile: (bytes, name, folder) =>
      uploadToDevice({
        bytes,
        filename: sanitizeFilename(name),
        folder,
        wsPort: (state.device && state.device.wsPort) || 81,
      }),
  });

  const activateTab = (name) => {
    const map = [
      ['send', els.tabSend, els.viewSend],
      ['apps', els.tabApps, els.viewApps],
      ['tools', els.tabTools, els.viewTools],
      ['anki', els.tabAnki, els.viewAnki],
      ['sync', els.tabSync, els.viewSync],
      ['device', els.tabDevice, els.viewDevice],
    ];
    showBanner(null);
    for (const [key, btn, view] of map) {
      if (btn) {
        btn.classList.toggle('active', key === name);
        btn.setAttribute('aria-selected', key === name ? 'true' : 'false');
      }
      if (view) view.classList.toggle('hidden', key !== name);
    }
    if (name === 'device') loadDeviceFiles(state.devicePath);
    if (name === 'apps' && appsTab) appsTab.refreshAppsView();
    if (name === 'tools' && hubTools) hubTools.refreshToolsView();
    if (name === 'anki' && syncHub) syncHub.refreshAnkiView();
    if (name === 'sync' && syncHub) syncHub.refreshSyncView();
  };

  els.tabSend.addEventListener('click', () => activateTab('send'));
  if (els.tabApps) els.tabApps.addEventListener('click', () => activateTab('apps'));
  if (els.tabTools) els.tabTools.addEventListener('click', () => activateTab('tools'));
  if (els.tabAnki) els.tabAnki.addEventListener('click', () => activateTab('anki'));
  if (els.tabSync) els.tabSync.addEventListener('click', () => activateTab('sync'));
  els.tabDevice.addEventListener('click', () => activateTab('device'));

  els.statusPill.addEventListener('click', () => refreshConnection());

  // File picking & drag/drop
  els.fileInput.addEventListener('change', (e) => {
    handleFilesSelected(e.target.files);
    e.target.value = '';
  });
  els.changeFileBtn.addEventListener('click', () => els.fileInput.click());

  ['dragenter', 'dragover'].forEach((evName) => {
    els.dropzone.addEventListener(evName, (e) => {
      e.preventDefault();
      els.dropzone.classList.add('dragover');
    });
  });
  ['dragleave', 'drop'].forEach((evName) => {
    els.dropzone.addEventListener(evName, (e) => {
      e.preventDefault();
      els.dropzone.classList.remove('dragover');
    });
  });
  els.dropzone.addEventListener('drop', (e) => {
    if (e.dataTransfer && e.dataTransfer.files) {
      handleFilesSelected(e.dataTransfer.files);
    }
  });
  els.dropzone.addEventListener('keydown', (e) => {
    if (e.key === 'Enter' || e.key === ' ') {
      e.preventDefault();
      els.fileInput.click();
    }
  });

  // Preview navigation & toggles
  els.prevPageBtn.addEventListener('click', () => {
    if (state.previewPage > 0) {
      state.previewPage--;
      state.previewSliceIdx = 0;
      schedulePreviewRender(true);
    }
  });
  els.nextPageBtn.addEventListener('click', () => {
    if (state.doc && state.previewPage < state.doc.pageCount - 1) {
      state.previewPage++;
      state.previewSliceIdx = 0;
      schedulePreviewRender(true);
    }
  });
  els.pageScrubber.addEventListener('input', () => {
    state.previewPage = Math.max(0, (Number(els.pageScrubber.value) || 1) - 1);
    state.previewSliceIdx = 0;
    schedulePreviewRender(true);
  });
  els.paperToneBtn.addEventListener('click', () => {
    state.realisticPaper = !state.realisticPaper;
    els.paperToneBtn.classList.toggle('active', state.realisticPaper);
    schedulePreviewRender(false);
  });
  els.zoomToggleBtn.addEventListener('click', () => {
    state.zoom1to1 = !state.zoom1to1;
    els.zoomToggleBtn.classList.toggle('active', state.zoom1to1);
    els.einkViewport.classList.toggle('zoom-1to1', state.zoom1to1);
  });

  // Bit depth & reading direction pills
  els.bitDepthGroup.querySelectorAll('.pill-btn').forEach((btn) => {
    btn.addEventListener('click', () => {
      state.settings.bitDepth = Number(btn.dataset.bitdepth);
      syncTuningInputsFromState();
      schedulePreviewRender(false);
    });
  });
  els.readDirRow.querySelectorAll('.pill-btn').forEach((btn) => {
    btn.addEventListener('click', () => {
      state.settings.readDirection = Number(btn.dataset.readdir);
      syncTuningInputsFromState();
    });
  });

  // Layout controls (require re-slicing)
  els.autoTrimToggle.addEventListener('change', () => {
    state.settings.autoTrim = els.autoTrimToggle.checked;
    schedulePreviewRender(true);
  });
  els.layoutModeSelect.addEventListener('change', () => {
    state.settings.layoutMode = els.layoutModeSelect.value;
    state.previewSliceIdx = 0;
    schedulePreviewRender(true);
  });
  els.spreadSplitSelect.addEventListener('change', () => {
    state.settings.spreadSplit = els.spreadSplitSelect.value;
    state.previewSliceIdx = 0;
    schedulePreviewRender(true);
  });

  // Tone sliders (fast re-dither without re-rendering PDF!)
  const bindSlider = (el, key, valEl, fmt) => {
    el.addEventListener('input', () => {
      const v = Number(el.value);
      state.settings[key] = v;
      valEl.textContent = fmt(v);
      schedulePreviewRender(false);
    });
  };
  bindSlider(els.contrastRange, 'contrast', els.contrastVal, (v) => (v > 0 ? `+${v}` : String(v)));
  bindSlider(els.gammaRange, 'gamma', els.gammaVal, (v) => v.toFixed(2));
  bindSlider(els.whitePointRange, 'whitePoint', els.whitePointVal, String);
  bindSlider(els.blackPointRange, 'blackPoint', els.blackPointVal, String);
  bindSlider(els.sharpenRange, 'sharpen', els.sharpenVal, String);

  els.invertToggle.addEventListener('change', () => {
    state.settings.invert = els.invertToggle.checked;
    schedulePreviewRender(false);
  });

  // EPUB quality slider
  els.epubQualityRange.addEventListener('input', () => {
    els.epubQualityVal.textContent = `${els.epubQualityRange.value}%`;
  });

  // Page range & target screen override
  els.pageFromInput.addEventListener('change', updateSizeEstimate);
  els.pageToInput.addEventListener('change', updateSizeEstimate);
  els.deviceProfileSelect.addEventListener('change', () => {
    state.screenOverride = els.deviceProfileSelect.value;
    syncTargetScreenBadge();
    schedulePreviewRender(true);
  });

  // Destination folder chips
  els.folderChips.querySelectorAll('.pill-btn').forEach((btn) => {
    btn.addEventListener('click', () => selectFolderChip(btn.dataset.folder));
  });
  els.folderInput.addEventListener('input', () => {
    const val = normalizeFolder(els.folderInput.value);
    els.folderChips.querySelectorAll('.pill-btn').forEach((btn) => {
      btn.classList.toggle('active', btn.dataset.folder === val);
    });
  });

  // Primary & local actions
  els.primarySendBtn.addEventListener('click', () => runWorkflow(true));
  els.saveLocalBtn.addEventListener('click', () => runWorkflow(false));
  els.cancelBtn.addEventListener('click', () => {
    if (state.abortCtrl) state.abortCtrl.abort();
  });

  // Device file manager controls
  els.refreshFilesBtn.addEventListener('click', () => loadDeviceFiles(state.devicePath));
  els.upDirBtn.addEventListener('click', () => {
    if (state.devicePath === '/') return;
    const parts = state.devicePath.split('/').filter(Boolean);
    parts.pop();
    loadDeviceFiles(parts.length ? `/${parts.join('/')}` : '/');
  });
  els.newFolderBtn.addEventListener('click', async () => {
    const name = window.prompt('New folder name:');
    if (!name || !name.trim()) return;
    try {
      await createFolder(state.devicePath, name.trim());
      loadDeviceFiles(state.devicePath);
    } catch (err) {
      showBanner(err.message || 'Could not create folder', 'error');
    }
  });

  if (els.offlineRetryBtn) {
    els.offlineRetryBtn.addEventListener('click', () => refreshConnection());
  }
  if (els.openHotspotBtn) {
    els.openHotspotBtn.addEventListener('click', () => updateHandoffLinks());
  }
  if (els.openLocalBtn) {
    els.openLocalBtn.addEventListener('click', () => updateHandoffLinks());
  }
  if (els.portalLinkBtn && IS_HTTPS_PWA) {
    els.portalLinkBtn.addEventListener('click', () => updateHandoffLinks());
  }
  window.addEventListener('crossink:weather-updated', () => updateHandoffLinks());
  window.addEventListener('crossink:todos-updated', () => updateHandoffLinks());
  window.addEventListener('offline', () => setOfflineBannerVisible(true));
  window.addEventListener('online', () => refreshConnection());
  document.addEventListener('visibilitychange', () => {
    if (document.visibilityState === 'visible') refreshConnection();
  });

  refreshConnection();
}

initUI();
