/**
 * CrossInk Device API & Fast Chunked WebSocket Uploader
 *
 * Works seamlessly across:
 *   - Real X3 / X4 / S3 Hotspot (http://192.168.4.1 -> ws://192.168.4.1:81)
 *   - STA Wi-Fi mode (http://<device-ip> -> ws://<device-ip>:81)
 *   - CrossInk Simulator (http://127.0.0.1:8080 -> ws://127.0.0.1:8081)
 *   - Offline / Local Preview mode (graceful local file download fallback)
 */

const WS_CHUNK_BYTES = 16 * 1024;       // 16 KB binary chunks keep ESP32-C3 TCP smooth
const WS_MAX_BUFFERED = 64 * 1024;      // Backpressure ceiling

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
export async function fetchDeviceStatus(timeoutMs = 2500) {
  const ctrl = new AbortController();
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
    return {
      connected: true,
      device: dev || 'CrossInk',
      version: data.version || '',
      mode: data.mode || '',
      ip: data.ip || window.location.hostname,
      freeHeap: data.freeHeap || 0,
      screenWidth: Number(data.screenWidth) || defaultW,
      screenHeight: Number(data.screenHeight) || defaultH,
      wsPort: Number(data.wsPort) || (window.location.port === '8080' ? 8081 : 81),
    };
  } catch {
    return null;
  } finally {
    clearTimeout(timer);
  }
}

export async function listDirectory(path = '/') {
  const norm = normalizeFolder(path);
  const res = await fetch(`/api/files?path=${encodeURIComponent(norm)}`, { cache: 'no-store' });
  if (!res.ok) throw new Error(`Could not list ${norm} (${res.status})`);
  const items = await res.json();
  return Array.isArray(items) ? items : [];
}

export async function createFolder(parentPath, folderName) {
  const body = new URLSearchParams({
    path: normalizeFolder(parentPath),
    name: sanitizeFilename(folderName),
  });
  const res = await fetch('/mkdir', {
    method: 'POST',
    headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
    body: body.toString(),
  });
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
export async function ensureFolderPath(folderPath) {
  const norm = normalizeFolder(folderPath);
  if (norm === '/') return '/';
  const segments = norm.split('/').filter(Boolean);
  let current = '/';
  for (const seg of segments) {
    try {
      const items = await listDirectory(current);
      const exists = items.some((it) => it.isDirectory && it.name.toLowerCase() === seg.toLowerCase());
      if (!exists) {
        await createFolder(current, seg);
      }
    } catch {
      // Attempt mkdir anyway in case parent listing failed
      await createFolder(current, seg).catch(() => {});
    }
    current = current === '/' ? `/${seg}` : `${current}/${seg}`;
  }
  return norm;
}

export async function deleteDeviceItem(fullPath) {
  const body = new URLSearchParams({ path: normalizeFolder(fullPath) });
  const res = await fetch('/delete', {
    method: 'POST',
    headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
    body: body.toString(),
  });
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
}) {
  const data = bytes instanceof Uint8Array ? bytes : new Uint8Array(await bytes.arrayBuffer());
  const targetFolder = await ensureFolderPath(folder);
  let cleanName = sanitizeFilename(filename);

  // Resolve file collision cleanly before starting transfer
  try {
    const existing = await listDirectory(targetFolder);
    const match = existing.find((it) => !it.isDirectory && it.name.toLowerCase() === cleanName.toLowerCase());
    if (match) {
      if (overwrite) {
        const fullPath = targetFolder === '/' ? `/${match.name}` : `${targetFolder}/${match.name}`;
        await deleteDeviceItem(fullPath);
      } else {
        const set = new Set(existing.map((it) => it.name.toLowerCase()));
        cleanName = makeUniqueFilename(cleanName, set);
      }
    }
  } catch {
    // Non-fatal; upload itself will report any conflict
  }

  try {
    await uploadViaWebSocket({ data, filename: cleanName, folder: targetFolder, wsPort, onProgress, signal });
    return { filename: cleanName, folder: targetFolder, transport: 'websocket' };
  } catch (wsErr) {
    if (wsErr && wsErr.name === 'AbortError') throw wsErr;
    // Fallback to HTTP multipart POST if WebSocket couldn't connect
    if (wsErr && wsErr.isConnectFailure) {
      await uploadViaHttp({ data, filename: cleanName, folder: targetFolder, onProgress, signal });
      return { filename: cleanName, folder: targetFolder, transport: 'http' };
    }
    throw wsErr;
  }
}

function uploadViaWebSocket({ data, filename, folder, wsPort, onProgress, signal }) {
  return new Promise((resolve, reject) => {
    if (signal && signal.aborted) {
      reject(new DOMException('Upload cancelled', 'AbortError'));
      return;
    }

    const proto = window.location.protocol === 'https:' ? 'wss:' : 'ws:';
    const wsUrl = `${proto}//${window.location.hostname}:${wsPort}`;
    let ws;
    try {
      ws = new WebSocket(wsUrl);
    } catch (err) {
      err.isConnectFailure = true;
      reject(err);
      return;
    }

    let opened = false;
    let settled = false;
    let pumpActive = false;
    const startMs = performance.now();

    const finish = (err) => {
      if (settled) return;
      settled = true;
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

    const onAbort = () => finish(new DOMException('Upload cancelled', 'AbortError'));
    if (signal) signal.addEventListener('abort', onAbort, { once: true });

    const connectTimer = setTimeout(() => {
      if (!opened) {
        const err = new Error('WebSocket connection timed out');
        err.isConnectFailure = true;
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

    const pumpChunks = async () => {
      if (pumpActive) return;
      pumpActive = true;
      let offset = 0;
      try {
        while (offset < data.byteLength && !settled) {
          if (ws.readyState !== WebSocket.OPEN) {
            throw new Error('Connection lost during upload');
          }
          if (ws.bufferedAmount > WS_MAX_BUFFERED) {
            await new Promise((r) => setTimeout(r, 12));
            continue;
          }
          const end = Math.min(data.byteLength, offset + WS_CHUNK_BYTES);
          ws.send(data.subarray(offset, end));
          offset = end;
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
      emitProgress(0);
      ws.send(`START:${filename}:${data.byteLength}:${folder}`);
    };

    ws.onmessage = (ev) => {
      const msg = typeof ev.data === 'string' ? ev.data : '';
      if (msg === 'READY') {
        pumpChunks();
      } else if (msg.startsWith('PROGRESS:')) {
        const parts = msg.split(':');
        const received = Number(parts[1]) || 0;
        emitProgress(received);
      } else if (msg === 'DONE') {
        emitProgress(data.byteLength);
        finish(null);
      } else if (msg.startsWith('ERROR:')) {
        finish(new Error(msg.slice(6) || 'Device rejected upload'));
      }
    };

    ws.onerror = () => {
      clearTimeout(connectTimer);
      const err = new Error('WebSocket transfer failed');
      if (!opened) err.isConnectFailure = true;
      finish(err);
    };

    ws.onclose = () => {
      clearTimeout(connectTimer);
      if (!settled) {
        const err = new Error(opened ? 'Connection closed before upload finished' : 'Could not open WebSocket');
        if (!opened) err.isConnectFailure = true;
        finish(err);
      }
    };
  });
}

function uploadViaHttp({ data, filename, folder, onProgress, signal }) {
  return new Promise((resolve, reject) => {
    const xhr = new XMLHttpRequest();
    const startMs = performance.now();
    const form = new FormData();
    form.append('file', new Blob([data], { type: 'application/octet-stream' }), filename);

    const onAbort = () => {
      xhr.abort();
      reject(new DOMException('Upload cancelled', 'AbortError'));
    };
    if (signal) {
      if (signal.aborted) {
        reject(new DOMException('Upload cancelled', 'AbortError'));
        return;
      }
      signal.addEventListener('abort', onAbort, { once: true });
    }

    xhr.upload.onprogress = (ev) => {
      if (!onProgress || !ev.lengthComputable) return;
      const elapsedSec = Math.max(0.05, (performance.now() - startMs) / 1000);
      const kbps = (ev.loaded / 1024) / elapsedSec;
      const etaSec = kbps > 1 ? Math.max(0, ev.total - ev.loaded) / (kbps * 1024) : 0;
      onProgress({
        phase: 'upload',
        sent: ev.loaded,
        total: ev.total,
        percent: Math.round((ev.loaded / ev.total) * 100),
        kbps,
        etaSec,
      });
    };

    xhr.onload = () => {
      if (signal) signal.removeEventListener('abort', onAbort);
      if (xhr.status >= 200 && xhr.status < 300) resolve();
      else reject(new Error(xhr.responseText || `HTTP upload failed (${xhr.status})`));
    };
    xhr.onerror = () => {
      if (signal) signal.removeEventListener('abort', onAbort);
      reject(new Error('Network error during HTTP upload'));
    };

    xhr.open('POST', `/upload?path=${encodeURIComponent(folder)}`);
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
