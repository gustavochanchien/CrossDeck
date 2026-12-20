/**
 * CrossInk Device API & Fast Chunked WebSocket Uploader
 *
 * Works seamlessly across:
 *   - Real X3 / X4 / S3 Hotspot (http://192.168.4.1 -> ws://192.168.4.1:81)
 *   - STA Wi-Fi mode (http://<device-ip> -> ws://<device-ip>:81)
 *   - CrossInk Simulator (http://127.0.0.1:8080 -> ws://127.0.0.1:8081)
 *   - Offline / Local Preview mode (graceful local file download fallback)
 */

export const WS_CHUNK_BYTES = 4 * 1024; // 4 KB binary chunks stay well below device WEBSOCKETS_MAX_DATA_SIZE (15 KB)
export const WS_PREFIX_CRC_BYTES = 4096;
export const WS_MAX_RECONNECTS = 3;
const WS_MAX_BUFFERED = 16 * 1024;      // Backpressure ceiling
const DEFAULT_FETCH_TIMEOUT_MS = 8000;
const WS_STALL_TIMEOUT_MS = 20000;
const WS_RECONNECT_BASE_MS = 400;
const HTTP_UPLOAD_STALL_MS = 30000;

/**
 * Compute standard IEEE 802.3 CRC32 (8 lowercase hex chars) of the first
 * `min(data.byteLength, maxBytes)` bytes — matches firmware wsupload::crc32Buffer.
 */
export function computePrefixCrc32Hex(data, maxBytes = WS_PREFIX_CRC_BYTES) {
  const bytes = data instanceof Uint8Array ? data : new Uint8Array(data || 0);
  const len = Math.min(bytes.byteLength, maxBytes);
  let crc = 0xFFFFFFFF;
  for (let i = 0; i < len; i++) {
    crc ^= bytes[i];
    for (let b = 0; b < 8; b++) {
      crc = (crc & 1) ? ((crc >>> 1) ^ 0xEDB88320) : (crc >>> 1);
    }
  }
  return ((crc ^ 0xFFFFFFFF) >>> 0).toString(16).padStart(8, '0');
}

function sleepAbortable(ms, signal) {
  if (signal && signal.aborted) return Promise.reject(makeAbortError());
  return new Promise((resolve, reject) => {
    const onAbort = () => {
      clearTimeout(t);
      reject(makeAbortError());
    };
    const t = setTimeout(() => {
      if (signal) signal.removeEventListener('abort', onAbort);
      resolve();
    }, ms);
    if (signal) signal.addEventListener('abort', onAbort, { once: true });
  });
}

function makeAbortError(msg = 'Upload cancelled') {
  try {
    return new DOMException(msg, 'AbortError');
  } catch {
    const err = new Error(msg);
    err.name = 'AbortError';
    return err;
  }
}

async function fetchWithTimeout(url, options = {}, timeoutMs = DEFAULT_FETCH_TIMEOUT_MS, signal = null) {
  if (signal && signal.aborted) {
    throw makeAbortError();
  }
  const ctrl = new AbortController();
  let abortedByUser = false;
  let timedOut = false;
  const onUserAbort = () => {
    abortedByUser = true;
    ctrl.abort();
  };
  if (signal) {
    signal.addEventListener('abort', onUserAbort, { once: true });
  }
  const timer = setTimeout(() => {
    timedOut = true;
    ctrl.abort();
  }, timeoutMs);
  try {
    return await fetch(url, { ...options, signal: ctrl.signal });
  } catch (err) {
    if (abortedByUser || (signal && signal.aborted)) {
      throw makeAbortError();
    }
    if (timedOut) {
      throw new Error('Device did not respond in time');
    }
    throw err;
  } finally {
    clearTimeout(timer);
    if (signal) {
      signal.removeEventListener('abort', onUserAbort);
    }
  }
}

export function formatBytes(bytes) {
  if (!Number.isFinite(bytes) || bytes < 0) return '0 B';
  if (bytes < 1024) return `${bytes} B`;
  if (bytes < 1024 * 1024) return `${(bytes / 1024).toFixed(1)} KB`;
  return `${(bytes / (1024 * 1024)).toFixed(2)} MB`;
}

export function sanitizeFilename(name) {
  return String(name || 'file')
    .replace(/[\\/:*?"<>|]+/g, '_')
    .replace(/\s+/g, ' ')
    .trim()
    .slice(0, 120) || 'file';
}

export function normalizeFolder(path) {
  let p = String(path || '/').trim();
  if (!p.startsWith('/')) p = '/' + p;
  p = p.replace(/\/+/g, '/');
  if (p.length > 1 && p.endsWith('/')) p = p.slice(0, -1);
  return p || '/';
}

/**
 * Query GET /api/status to auto-detect device model, portrait screen dimensions,
 * and active WebSocket port. Returns null if not talking to a CrossInk device.
 */
export async function fetchDeviceStatus(timeoutMs = 2500, signal = null) {
  if (signal && signal.aborted) {
    throw makeAbortError();
  }
  const ctrl = new AbortController();
  let abortedByUser = false;
  const onUserAbort = () => {
    abortedByUser = true;
    ctrl.abort();
  };
  if (signal) {
    signal.addEventListener('abort', onUserAbort, { once: true });
  }
  const timer = setTimeout(() => ctrl.abort(), timeoutMs);
  try {
    const res = await fetch('/api/status', {
      cache: 'no-store',
      signal: ctrl.signal,
    });
    if (!res.ok) return null;
    const data = await res.json();
    if (!data || typeof data !== 'object') return null;

    // Fallback dimensions for older firmware without screenWidth/screenHeight
    const dev = String(data.device || '');
    const defaultW = dev === 'X3' ? 528 : 480;
    const defaultH = dev === 'X3' ? 792 : 800;
    const loc = typeof window !== 'undefined' && window.location ? window.location : { hostname: '192.168.4.1', port: '' };
    return {
      connected: true,
      device: dev || 'CrossInk',
      version: data.version || '',
      mode: data.mode || '',
      ip: data.ip || loc.hostname,
      freeHeap: data.freeHeap || 0,
      screenWidth: Number(data.screenWidth) || defaultW,
      screenHeight: Number(data.screenHeight) || defaultH,
      wsPort: Number(data.wsPort) || (loc.port === '8080' ? 8081 : 81),
      weatherEnabled: data.weatherEnabled !== false,
    };
  } catch (err) {
    if (abortedByUser || (signal && signal.aborted)) {
      throw makeAbortError();
    }
    return null;
  } finally {
    clearTimeout(timer);
    if (signal) {
      signal.removeEventListener('abort', onUserAbort);
    }
  }
}

export async function listDirectory(path = '/', { signal = null, timeoutMs = DEFAULT_FETCH_TIMEOUT_MS } = {}) {
  const norm = normalizeFolder(path);
  const res = await fetchWithTimeout(`/api/files?path=${encodeURIComponent(norm)}`, { cache: 'no-store' }, timeoutMs, signal);
  if (!res.ok) throw new Error(`Could not list ${norm} (${res.status})`);
  const items = await res.json();
  return Array.isArray(items) ? items : [];
}

export async function createFolder(parentPath, folderName, { signal = null, timeoutMs = DEFAULT_FETCH_TIMEOUT_MS } = {}) {
  const body = new URLSearchParams({
    path: normalizeFolder(parentPath),
    name: sanitizeFilename(folderName),
  });
  const res = await fetchWithTimeout(
    '/mkdir',
    {
      method: 'POST',
      headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
      body: body.toString(),
    },
    timeoutMs,
    signal
  );
  if (!res.ok) {
    const txt = await res.text().catch(() => '');
    if (txt.toLowerCase().includes('already exists')) return true;
    throw new Error(txt || `Create folder failed (${res.status})`);
  }
  return true;
}

/**
 * Ensure every segment of a target folder path (e.g. "/Manga" or "/sleep") exists on SD.
 */
export async function ensureFolderPath(folderPath, { signal = null, timeoutMs = DEFAULT_FETCH_TIMEOUT_MS } = {}) {
  const norm = normalizeFolder(folderPath);
  if (norm === '/') return '/';
  const segments = norm.split('/').filter(Boolean);
  let current = '/';
  for (const seg of segments) {
    if (signal && signal.aborted) throw makeAbortError();
    try {
      const items = await listDirectory(current, { signal, timeoutMs });
      const exists = items.some((it) => it.isDirectory && it.name.toLowerCase() === seg.toLowerCase());
      if (!exists) {
        await createFolder(current, seg, { signal, timeoutMs });
      }
    } catch (err) {
      if (err && err.name === 'AbortError') throw err;
      // Attempt mkdir anyway in case parent listing failed
      try {
        await createFolder(current, seg, { signal, timeoutMs });
      } catch (mkErr) {
        if (mkErr && mkErr.name === 'AbortError') throw mkErr;
      }
    }
    current = current === '/' ? `/${seg}` : `${current}/${seg}`;
  }
  return norm;
}

export async function deleteDeviceItem(fullPath, { signal = null, timeoutMs = DEFAULT_FETCH_TIMEOUT_MS } = {}) {
  const body = new URLSearchParams({ path: normalizeFolder(fullPath) });
  const res = await fetchWithTimeout(
    '/delete',
    {
      method: 'POST',
      headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
      body: body.toString(),
    },
    timeoutMs,
    signal
  );
  if (!res.ok) {
    const txt = await res.text().catch(() => '');
    throw new Error(txt || `Delete failed (${res.status})`);
  }
  return true;
}

function makeUniqueFilename(filename, existingNamesLower) {
  if (!existingNamesLower.has(filename.toLowerCase())) return filename;
  const dot = filename.lastIndexOf('.');
  const base = dot > 0 ? filename.slice(0, dot) : filename;
  const ext = dot > 0 ? filename.slice(dot) : '';
  for (let n = 2; n < 999; n++) {
    const candidate = `${base} (${n})${ext}`;
    if (!existingNamesLower.has(candidate.toLowerCase())) return candidate;
  }
  return `${base}_${Date.now()}${ext}`;
}

/**
 * Upload a Uint8Array / Blob to the reader via fast binary WebSocket,
 * with automatic fallback to multipart HTTP POST /upload.
 */
export async function uploadToDevice({
  bytes,
  filename,
  folder = '/',
  overwrite = true,
  wsPort = 81,
  onProgress = null,
  signal = null,
  maxReconnects = WS_MAX_RECONNECTS,
  reconnectBaseDelayMs = WS_RECONNECT_BASE_MS,
}) {
  if (signal && signal.aborted) {
    throw makeAbortError();
  }
  const data = bytes instanceof Uint8Array ? bytes : new Uint8Array(await bytes.arrayBuffer());
  const targetFolder = await ensureFolderPath(folder, { signal });
  let cleanName = sanitizeFilename(filename);
  let replaceExisting = false;

  // Check for existing files without ever pre-deleting them.
  // Replacements go through POST /upload?overwrite=1 so the device stages into .part
  // and swaps atomically only after the full file lands on SD.
  try {
    const existing = await listDirectory(targetFolder, { signal });
    const match = existing.find((it) => !it.isDirectory && it.name.toLowerCase() === cleanName.toLowerCase());
    if (match) {
      if (overwrite) {
        cleanName = match.name;
        replaceExisting = true;
      } else {
        const set = new Set(existing.map((it) => it.name.toLowerCase()));
        cleanName = makeUniqueFilename(cleanName, set);
      }
    }
  } catch (err) {
    if (err && err.name === 'AbortError') throw err;
    // Non-fatal; upload itself will report any conflict or trigger fallback
  }

  if (replaceExisting) {
    await uploadViaHttp({ data, filename: cleanName, folder: targetFolder, overwrite: true, onProgress, signal });
    return { filename: cleanName, folder: targetFolder, transport: 'http' };
  }

  try {
    await uploadViaWebSocket({
      data,
      filename: cleanName,
      folder: targetFolder,
      overwrite,
      wsPort,
      onProgress,
      signal,
      maxReconnects,
      reconnectBaseDelayMs,
    });
    return { filename: cleanName, folder: targetFolder, transport: 'websocket' };
  } catch (wsErr) {
    if (wsErr && wsErr.name === 'AbortError') throw wsErr;
    // Fallback to HTTP multipart POST if WebSocket couldn't connect, closed before
    // any PROGRESS frame (e.g. code 1009), or hit a race with an existing file when overwrite=true.
    if (wsErr && (wsErr.isConnectFailure || wsErr.canFallbackHttp)) {
      await uploadViaHttp({ data, filename: cleanName, folder: targetFolder, overwrite, onProgress, signal });
      return { filename: cleanName, folder: targetFolder, transport: 'http' };
    }
    throw wsErr;
  }
}

async function uploadViaWebSocket({
  data,
  filename,
  folder,
  overwrite = false,
  wsPort,
  onProgress,
  signal,
  maxReconnects = WS_MAX_RECONNECTS,
  reconnectBaseDelayMs = WS_RECONNECT_BASE_MS,
}) {
  const startMs = performance.now();
  const prefixCrcHex = computePrefixCrc32Hex(data);
  let useResume = false;
  let everReceivedProgress = false;

  for (let attempt = 0; attempt <= maxReconnects; attempt++) {
    if (signal && signal.aborted) throw makeAbortError();
    try {
      await runSingleWsAttempt({
        data,
        filename,
        folder,
        overwrite,
        wsPort,
        onProgress,
        signal,
        startMs,
        useResume,
        prefixCrcHex,
        onProgressSeen: () => { everReceivedProgress = true; },
      });
      return;
    } catch (err) {
      if (err && err.name === 'AbortError') throw err;
      if (err && err.legacyNoResume && attempt < maxReconnects) {
        useResume = false;
        await sleepAbortable(reconnectBaseDelayMs, signal);
        continue;
      }
      if (err && err.canResumeRetry && attempt < maxReconnects) {
        useResume = true;
        const delayMs = reconnectBaseDelayMs * (1 << attempt);
        await sleepAbortable(delayMs, signal);
        continue;
      }
      if (everReceivedProgress && err) {
        err.canFallbackHttp = false;
      }
      throw err;
    }
  }
}

function runSingleWsAttempt({
  data,
  filename,
  folder,
  overwrite = false,
  wsPort,
  onProgress,
  signal,
  startMs,
  useResume = false,
  prefixCrcHex = '',
  onProgressSeen = null,
}) {
  return new Promise((resolve, reject) => {
    if (signal && signal.aborted) {
      reject(makeAbortError());
      return;
    }

    const loc = typeof window !== 'undefined' && window.location
      ? window.location
      : { protocol: 'http:', hostname: '192.168.4.1' };
    const proto = loc.protocol === 'https:' ? 'wss:' : 'ws:';
    const wsUrl = `${proto}//${loc.hostname}:${wsPort}`;
    let ws;
    try {
      ws = new WebSocket(wsUrl);
    } catch (err) {
      err.isConnectFailure = true;
      err.canFallbackHttp = true;
      reject(err);
      return;
    }

    let opened = false;
    let receivedReady = false;
    let receivedProgress = false;
    let settled = false;
    let pumpActive = false;
    let stallTimer = null;

    const clearTimers = () => {
      clearTimeout(connectTimer);
      if (stallTimer) {
        clearTimeout(stallTimer);
        stallTimer = null;
      }
    };

    const resetStallTimer = () => {
      if (stallTimer) clearTimeout(stallTimer);
      stallTimer = setTimeout(() => {
        if (!settled) {
          const err = new Error('WebSocket upload stalled');
          if (!receivedProgress) err.canFallbackHttp = true;
          if (receivedReady) err.canResumeRetry = true;
          finish(err);
        }
      }, WS_STALL_TIMEOUT_MS);
    };

    const finish = (err) => {
      if (settled) return;
      settled = true;
      clearTimers();
      if (signal) signal.removeEventListener('abort', onAbort);
      try {
        if (ws.readyState === WebSocket.OPEN || ws.readyState === WebSocket.CONNECTING) {
          ws.close();
        }
      } catch {
        // ignore
      }
      if (err) reject(err);
      else resolve();
    };

    const onAbort = () => finish(makeAbortError());
    if (signal) signal.addEventListener('abort', onAbort, { once: true });

    const connectTimer = setTimeout(() => {
      if (!opened) {
        const err = new Error('WebSocket connection timed out');
        err.isConnectFailure = true;
        err.canFallbackHttp = true;
        if (useResume) err.canResumeRetry = true;
        finish(err);
      }
    }, 4500);

    const emitProgress = (sent) => {
      if (!onProgress) return;
      const elapsedSec = Math.max(0.05, (performance.now() - startMs) / 1000);
      const kbps = (sent / 1024) / elapsedSec;
      const remaining = Math.max(0, data.byteLength - sent);
      const etaSec = kbps > 1 ? remaining / (kbps * 1024) : 0;
      onProgress({
        phase: 'upload',
        sent,
        total: data.byteLength,
        percent: data.byteLength > 0 ? Math.min(100, Math.round((sent / data.byteLength) * 100)) : 100,
        kbps,
        etaSec,
      });
    };

    const pumpChunks = async (startOffset = 0) => {
      if (pumpActive) return;
      pumpActive = true;
      let offset = Math.max(0, Math.min(data.byteLength, startOffset));
      if (offset > 0) emitProgress(offset);
      try {
        while (offset < data.byteLength && !settled) {
          if (ws.readyState !== WebSocket.OPEN) {
            const err = new Error('Connection lost during upload');
            if (!receivedProgress) err.canFallbackHttp = true;
            if (receivedReady) err.canResumeRetry = true;
            throw err;
          }
          if (ws.bufferedAmount > WS_MAX_BUFFERED) {
            await new Promise((r) => setTimeout(r, 12));
            continue;
          }
          const end = Math.min(data.byteLength, offset + WS_CHUNK_BYTES);
          ws.send(data.subarray(offset, end));
          offset = end;
          resetStallTimer();
          emitProgress(Math.max(0, offset - ws.bufferedAmount));
          // Yield periodically so Safari UI stays responsive
          await new Promise((r) => setTimeout(r, 0));
        }
      } catch (err) {
        finish(err);
      }
    };

    ws.onopen = () => {
      opened = true;
      clearTimeout(connectTimer);
      resetStallTimer();
      if (!useResume) emitProgress(0);
      if (useResume && prefixCrcHex) {
        ws.send(`RESUME:${filename}:${data.byteLength}:${folder}:${prefixCrcHex}`);
      } else {
        ws.send(`START:${filename}:${data.byteLength}:${folder}`);
      }
    };

    ws.onmessage = (ev) => {
      resetStallTimer();
      const msg = typeof ev.data === 'string' ? ev.data : '';
      if (msg === 'READY') {
        receivedReady = true;
        pumpChunks(0);
      } else if (msg.startsWith('READY:')) {
        receivedReady = true;
        const parsedOffset = Number(msg.slice(6));
        const safeOffset = Number.isFinite(parsedOffset) && parsedOffset >= 0 ? Math.floor(parsedOffset) : 0;
        pumpChunks(safeOffset);
      } else if (msg.startsWith('PROGRESS:')) {
        receivedProgress = true;
        if (onProgressSeen) onProgressSeen();
        const parts = msg.split(':');
        const received = Number(parts[1]) || 0;
        emitProgress(received);
      } else if (msg === 'DONE') {
        receivedProgress = true;
        if (onProgressSeen) onProgressSeen();
        emitProgress(data.byteLength);
        finish(null);
      } else if (msg.startsWith('ERROR:')) {
        const errMsg = msg.slice(6) || 'Device rejected upload';
        const err = new Error(errMsg);
        if (overwrite && /already exists/i.test(errMsg)) {
          err.canFallbackHttp = true;
        }
        if (useResume && /invalid start format/i.test(errMsg)) {
          err.legacyNoResume = true;
        }
        finish(err);
      }
    };

    ws.onerror = () => {
      const err = new Error('WebSocket transfer failed');
      if (!opened) err.isConnectFailure = true;
      if (!receivedProgress) err.canFallbackHttp = true;
      if (receivedReady || useResume) err.canResumeRetry = true;
      finish(err);
    };

    ws.onclose = (ev) => {
      if (!settled) {
        const closeCode = ev && typeof ev.code === 'number' ? ev.code : 0;
        const err = new Error(opened ? 'Connection closed before upload finished' : 'Could not open WebSocket');
        if (!opened) err.isConnectFailure = true;
        if (!receivedProgress) err.canFallbackHttp = true;
        // Code 1009 ("Message Too Big") signals frame-size rejection — fall back to HTTP rather than retrying WS.
        if (closeCode !== 1009 && (receivedReady || useResume)) {
          err.canResumeRetry = true;
        }
        finish(err);
      }
    };
  });
}

function uploadViaHttp({ data, filename, folder, overwrite = false, onProgress, signal }) {
  return new Promise((resolve, reject) => {
    if (signal && signal.aborted) {
      reject(makeAbortError());
      return;
    }

    const xhr = new XMLHttpRequest();
    const startMs = performance.now();
    const form = new FormData();
    form.append('file', new Blob([data], { type: 'application/octet-stream' }), filename);
    let settled = false;
    let stallTimer = null;

    const cleanup = () => {
      if (stallTimer) {
        clearTimeout(stallTimer);
        stallTimer = null;
      }
      if (signal) signal.removeEventListener('abort', onAbort);
    };

    const done = (err) => {
      if (settled) return;
      settled = true;
      cleanup();
      if (err) reject(err);
      else resolve();
    };

    const resetStallTimer = () => {
      if (stallTimer) clearTimeout(stallTimer);
      stallTimer = setTimeout(() => {
        if (!settled) {
          try {
            xhr.abort();
          } catch {
            // ignore
          }
          done(new Error('HTTP upload timed out'));
        }
      }, HTTP_UPLOAD_STALL_MS);
    };

    const onAbort = () => {
      try {
        xhr.abort();
      } catch {
        // ignore
      }
      done(makeAbortError());
    };
    if (signal) {
      signal.addEventListener('abort', onAbort, { once: true });
    }

    if (xhr.upload) {
      xhr.upload.onprogress = (ev) => {
        resetStallTimer();
        if (!onProgress || !ev.lengthComputable) return;
        const elapsedSec = Math.max(0.05, (performance.now() - startMs) / 1000);
        const kbps = (ev.loaded / 1024) / elapsedSec;
        const etaSec = kbps > 1 ? Math.max(0, ev.total - ev.loaded) / (kbps * 1024) : 0;
        onProgress({
          phase: 'upload',
          sent: ev.loaded,
          total: ev.total,
          percent: ev.total > 0 ? Math.round((ev.loaded / ev.total) * 100) : 100,
          kbps,
          etaSec,
        });
      };
    }

    xhr.onload = () => {
      if (xhr.status >= 200 && xhr.status < 300) done(null);
      else done(new Error(xhr.responseText || `HTTP upload failed (${xhr.status})`));
    };
    xhr.onerror = () => done(new Error('Network error during HTTP upload'));
    xhr.onabort = () => done(signal && signal.aborted ? makeAbortError() : new Error('HTTP upload aborted'));

    resetStallTimer();
    const overwriteSuffix = overwrite ? '&overwrite=1' : '';
    xhr.open('POST', `/upload?path=${encodeURIComponent(folder)}${overwriteSuffix}`);
    xhr.send(form);
  });
}

/**
 * Download generated file locally (used when previewing offline or when user taps Save).
 */
export function triggerBrowserDownload(bytes, filename) {
  const blob = bytes instanceof Blob ? bytes : new Blob([bytes], { type: 'application/octet-stream' });
  const url = URL.createObjectURL(blob);
  const a = document.createElement('a');
  a.href = url;
  a.download = sanitizeFilename(filename);
  document.body.appendChild(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 5000);
}
