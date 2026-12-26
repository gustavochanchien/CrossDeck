import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const repoRoot = path.resolve(__dirname, '../..');

const DEVICE_MAX_WS_FRAME = 15 * 1024; // links2004/WebSockets WEBSOCKETS_MAX_DATA_SIZE

// Minimal browser globals for uploader.js
globalThis.window = {
  location: { protocol: 'http:', hostname: '192.168.4.1', port: '' },
};

function createHarness() {
  const sdFiles = new Map(); // "/Books/foo.epub" -> Uint8Array
  const sdParts = new Map(); // "/Books/foo.epub.part" -> Uint8Array
  const sdDirs = new Set(['/', '/Books']);
  const requests = [];
  const wsFramesSeen = [];
  const wsControlsSeen = [];

  let wsBehavior = 'normal'; // 'normal' | 'close-before-progress' | 'connect-fail' | 'drop-once-at-half' | 'drop-once-corrupt-part' | 'legacy-no-resume'
  let wsDropFired = false;
  let httpBehavior = 'normal'; // 'normal' | 'fail-mid-upload'
  let fetchHang = false;

  function crc32Prefix(bytes, maxLen = 4096) {
    const len = Math.min(bytes.byteLength, maxLen);
    let crc = 0xffffffff;
    for (let i = 0; i < len; i++) {
      crc ^= bytes[i];
      for (let b = 0; b < 8; b++) crc = (crc & 1) ? ((crc >>> 1) ^ 0xedb88320) : (crc >>> 1);
    }
    return ((crc ^ 0xffffffff) >>> 0).toString(16).padStart(8, '0');
  }

  function dirEntries(normDir) {
    const prefix = normDir === '/' ? '/' : `${normDir}/`;
    const items = [];
    for (const d of sdDirs) {
      if (d === normDir || !d.startsWith(prefix)) continue;
      const rest = d.slice(prefix.length);
      if (rest && !rest.includes('/')) items.push({ name: rest, isDirectory: true, size: 0 });
    }
    for (const [p, bytes] of sdFiles.entries()) {
      if (!p.startsWith(prefix)) continue;
      const rest = p.slice(prefix.length);
      if (rest && !rest.includes('/')) items.push({ name: rest, isDirectory: false, size: bytes.byteLength });
    }
    return items;
  }

  globalThis.fetch = (url, opts = {}) => {
    requests.push({ method: opts.method || 'GET', url, body: opts.body });
    if (fetchHang) {
      return new Promise((_, reject) => {
        if (opts.signal) {
          if (opts.signal.aborted) {
            reject(new DOMException('Aborted', 'AbortError'));
            return;
          }
          opts.signal.addEventListener('abort', () => reject(new DOMException('Aborted', 'AbortError')), { once: true });
        }
      });
    }
    const parsed = new URL(url, 'http://192.168.4.1');
    if (parsed.pathname === '/api/files') {
      const p = parsed.searchParams.get('path') || '/';
      return Promise.resolve({
        ok: true,
        status: 200,
        json: async () => dirEntries(p),
      });
    }
    if (parsed.pathname === '/mkdir') {
      const params = new URLSearchParams(opts.body || '');
      const parent = params.get('path') || '/';
      const name = params.get('name') || '';
      const full = parent === '/' ? `/${name}` : `${parent}/${name}`;
      sdDirs.add(full);
      return Promise.resolve({ ok: true, status: 200, text: async () => 'OK' });
    }
    if (parsed.pathname === '/delete') {
      const params = new URLSearchParams(opts.body || '');
      const full = params.get('path') || '';
      sdFiles.delete(full);
      return Promise.resolve({ ok: true, status: 200, text: async () => 'OK' });
    }
    return Promise.resolve({ ok: false, status: 404, text: async () => 'Not Found' });
  };

  class MockWebSocket {
    static CONNECTING = 0;
    static OPEN = 1;
    static CLOSING = 2;
    static CLOSED = 3;

    constructor(url) {
      this.url = url;
      this.readyState = MockWebSocket.CONNECTING;
      this.bufferedAmount = 0;
      this._chunks = [];
      this._expectedSize = 0;
      this._destPath = null;
      this._received = 0;
      this._lastProgress = 0;

      setTimeout(() => {
        if (this.readyState !== MockWebSocket.CONNECTING) return;
        if (wsBehavior === 'connect-fail') {
          this.readyState = MockWebSocket.CLOSED;
          this.onerror?.(new Event('error'));
          this.onclose?.({ code: 1006 });
          return;
        }
        this.readyState = MockWebSocket.OPEN;
        this.onopen?.();
      }, 2);
    }

    send(payload) {
      if (this.readyState !== MockWebSocket.OPEN) return;
      if (typeof payload === 'string') {
        wsControlsSeen.push(payload);
        if (payload.startsWith('START:')) {
          const rest = payload.slice(6);
          const first = rest.indexOf(':');
          const second = rest.indexOf(':', first + 1);
          const name = rest.slice(0, first);
          const size = Number(rest.slice(first + 1, second));
          const folder = rest.slice(second + 1);
          const full = folder === '/' ? `/${name}` : `${folder}/${name}`;
          this._expectedSize = size;
          this._destPath = full;
          this._partPath = `${full}.part`;
          this._received = 0;
          this._lastProgress = 0;
          this._chunks = [];
          sdParts.delete(this._partPath);
          if (sdFiles.has(full)) {
            setTimeout(() => this.onmessage?.({ data: `ERROR:File already exists: ${name}` }), 1);
            return;
          }
          if (size === 0) {
            sdFiles.set(full, new Uint8Array(0));
            setTimeout(() => this.onmessage?.({ data: 'DONE' }), 1);
            return;
          }
          setTimeout(() => this.onmessage?.({ data: 'READY' }), 1);
        } else if (payload.startsWith('RESUME:')) {
          if (wsBehavior === 'legacy-no-resume') {
            setTimeout(() => this.onmessage?.({ data: 'ERROR:Invalid START format' }), 1);
            return;
          }
          const rest = payload.slice(7);
          const first = rest.indexOf(':');
          const second = rest.indexOf(':', first + 1);
          const last = rest.lastIndexOf(':');
          const name = rest.slice(0, first);
          const size = Number(rest.slice(first + 1, second));
          const folder = rest.slice(second + 1, last);
          const crcHex = rest.slice(last + 1).toLowerCase();
          const full = folder === '/' ? `/${name}` : `${folder}/${name}`;
          this._expectedSize = size;
          this._destPath = full;
          this._partPath = `${full}.part`;
          if (sdFiles.has(full)) {
            setTimeout(() => this.onmessage?.({ data: `ERROR:File already exists: ${name}` }), 1);
            return;
          }
          let resumeOffset = 0;
          const existingPart = sdParts.get(this._partPath);
          const prefixNeed = Math.min(size, 4096);
          if (existingPart && existingPart.byteLength >= prefixNeed && existingPart.byteLength < size) {
            if (crc32Prefix(existingPart) === crcHex) {
              resumeOffset = existingPart.byteLength;
              this._chunks = [new Uint8Array(existingPart)];
            } else {
              sdParts.delete(this._partPath);
              this._chunks = [];
            }
          } else {
            sdParts.delete(this._partPath);
            this._chunks = [];
          }
          this._received = resumeOffset;
          this._lastProgress = resumeOffset;
          setTimeout(() => this.onmessage?.({ data: `READY:${resumeOffset}` }), 1);
        }
        return;
      }

      const bytes = payload instanceof Uint8Array ? payload : new Uint8Array(payload);
      wsFramesSeen.push(bytes.byteLength);

      // Enforce exact firmware links2004/WebSockets limit (WebSockets.cpp:438)
      if (bytes.byteLength > DEVICE_MAX_WS_FRAME || wsBehavior === 'close-before-progress') {
        this.readyState = MockWebSocket.CLOSED;
        setTimeout(() => this.onclose?.({ code: 1009 }), 1);
        return;
      }

      this._chunks.push(new Uint8Array(bytes));
      this._received += bytes.byteLength;

      // Persist staged .part on every chunk so disconnect preserves partial data (never dest file)
      const partSnap = new Uint8Array(this._received);
      let snapOff = 0;
      for (const c of this._chunks) {
        partSnap.set(c, snapOff);
        snapOff += c.byteLength;
      }
      sdParts.set(this._partPath, partSnap);

      if (
        !wsDropFired &&
        (wsBehavior === 'drop-once-at-half' || wsBehavior === 'drop-once-corrupt-part' || wsBehavior === 'legacy-no-resume') &&
        this._received >= Math.floor(this._expectedSize / 2)
      ) {
        wsDropFired = true;
        if (wsBehavior === 'drop-once-corrupt-part') {
          partSnap[100] ^= 0xff;
          sdParts.set(this._partPath, partSnap);
        }
        this.readyState = MockWebSocket.CLOSED;
        setTimeout(() => this.onclose?.({ code: 1006 }), 1);
        return;
      }

      if (this._received - this._lastProgress >= 65536 || this._received >= this._expectedSize) {
        this._lastProgress = this._received;
        const rec = this._received;
        const tot = this._expectedSize;
        setTimeout(() => {
          if (this.readyState !== MockWebSocket.OPEN) return;
          this.onmessage?.({ data: `PROGRESS:${rec}:${tot}` });
          if (rec >= tot) {
            const out = sdParts.get(this._partPath);
            sdParts.delete(this._partPath);
            sdFiles.set(this._destPath, out);
            this.onmessage?.({ data: 'DONE' });
          }
        }, 1);
      }
    }

    close() {
      this.readyState = MockWebSocket.CLOSED;
    }
  }
  globalThis.WebSocket = MockWebSocket;

  class MockXMLHttpRequest {
    constructor() {
      this.upload = {};
      this.status = 0;
      this.responseText = '';
      this._aborted = false;
    }
    open(method, url) {
      this._method = method;
      this._url = url;
    }
    abort() {
      this._aborted = true;
      this.onabort?.();
    }
    send(formData) {
      requests.push({ method: this._method, url: this._url });
      const parsed = new URL(this._url, 'http://192.168.4.1');
      const folder = parsed.searchParams.get('path') || '/';
      const overwrite = parsed.searchParams.get('overwrite') === '1';
      const entry = formData.get('file');
      const filename = entry.name;
      const full = folder === '/' ? `/${filename}` : `${folder}/${filename}`;

      setTimeout(async () => {
        if (this._aborted) return;
        const bytes = new Uint8Array(await entry.arrayBuffer());
        this.upload.onprogress?.({ lengthComputable: true, loaded: Math.floor(bytes.byteLength / 2), total: bytes.byteLength });
        if (httpBehavior === 'fail-mid-upload') {
          // Device stages into .part and discards on error, leaving existing file untouched!
          this.status = 500;
          this.responseText = 'Simulated mid-upload power loss';
          this.onerror?.();
          return;
        }
        if (sdFiles.has(full) && !overwrite) {
          this.status = 409;
          this.responseText = `File already exists: ${filename}`;
          this.onload?.();
          return;
        }
        // Atomic .part -> replaceFile on device
        sdFiles.set(full, bytes);
        this.upload.onprogress?.({ lengthComputable: true, loaded: bytes.byteLength, total: bytes.byteLength });
        this.status = 200;
        this.responseText = 'OK';
        this.onload?.();
      }, 5);
    }
  }
  globalThis.XMLHttpRequest = MockXMLHttpRequest;

  return {
    sdFiles,
    sdParts,
    sdDirs,
    requests,
    wsFramesSeen,
    wsControlsSeen,
    setWsBehavior: (v) => { wsBehavior = v; },
    setHttpBehavior: (v) => { httpBehavior = v; },
    setFetchHang: (v) => { fetchHang = v; },
  };
}

async function run() {
  const uploader = await import('../../companion-app/uploader.js');

  // 1. Constant guard: WS_CHUNK_BYTES must be <= 4096 (and well below 15360)
  assert.ok(uploader.WS_CHUNK_BYTES <= 4096, `WS_CHUNK_BYTES (${uploader.WS_CHUNK_BYTES}) must be <= 4096`);
  assert.ok(uploader.WS_CHUNK_BYTES <= DEVICE_MAX_WS_FRAME);

  // 2. 300 KB new file upload via WebSocket succeeds with every frame <= 15360 bytes
  {
    const h = createHarness();
    const payload = new Uint8Array(300 * 1024);
    for (let i = 0; i < payload.length; i++) payload[i] = (i * 31) & 0xff;
    const res = await uploader.uploadToDevice({
      bytes: payload,
      filename: 'manga_300kb.xtc',
      folder: '/Books',
      overwrite: true,
    });
    assert.equal(res.transport, 'websocket');
    assert.ok(h.wsFramesSeen.length >= 75, `expected >= 75 chunks, got ${h.wsFramesSeen.length}`);
    for (const sz of h.wsFramesSeen) {
      assert.ok(sz <= 4096 && sz <= DEVICE_MAX_WS_FRAME, `frame size ${sz} exceeded limit`);
    }
    const stored = h.sdFiles.get('/Books/manga_300kb.xtc');
    assert.ok(stored && stored.byteLength === payload.byteLength);
    assert.deepEqual(stored, payload);
  }

  // 3. Overwrite existing file: NEVER calls /delete, uses HTTP POST /upload?overwrite=1, replaces atomically
  {
    const h = createHarness();
    const oldBytes = new Uint8Array([1, 2, 3, 4, 5]);
    const newBytes = new Uint8Array(32 * 1024).fill(0x5a);
    h.sdFiles.set('/Books/existing.epub', oldBytes);

    const res = await uploader.uploadToDevice({
      bytes: newBytes,
      filename: 'existing.epub',
      folder: '/Books',
      overwrite: true,
    });
    assert.equal(res.transport, 'http');
    assert.equal(h.requests.some((r) => r.url.startsWith('/delete')), false, 'must NOT pre-delete existing file');
    assert.ok(h.requests.some((r) => r.url.includes('/upload?path=%2FBooks&overwrite=1')));
    assert.deepEqual(h.sdFiles.get('/Books/existing.epub'), newBytes);
  }

  // 4. Failed overwrite keeps existing file intact (no pre-delete!)
  {
    const h = createHarness();
    const oldBytes = new Uint8Array([9, 8, 7, 6, 5, 4, 3, 2, 1]);
    const newBytes = new Uint8Array(64 * 1024).fill(0xaa);
    h.sdFiles.set('/Books/precious.epub', oldBytes);
    h.setHttpBehavior('fail-mid-upload');

    await assert.rejects(
      () => uploader.uploadToDevice({
        bytes: newBytes,
        filename: 'precious.epub',
        folder: '/Books',
        overwrite: true,
      }),
      /Network error/
    );
    assert.equal(h.requests.some((r) => r.url.startsWith('/delete')), false, 'must NOT delete existing file before upload');
    assert.deepEqual(h.sdFiles.get('/Books/precious.epub'), oldBytes, 'existing file must survive failed upload');
  }

  // 5. WebSocket close before first PROGRESS (e.g. code 1009) automatically falls back to HTTP
  {
    const h = createHarness();
    h.setWsBehavior('close-before-progress');
    const payload = new Uint8Array(25 * 1024).fill(0x33);

    const res = await uploader.uploadToDevice({
      bytes: payload,
      filename: 'fallback.epub',
      folder: '/Books',
      overwrite: true,
    });
    assert.equal(res.transport, 'http');
    assert.deepEqual(h.sdFiles.get('/Books/fallback.epub'), payload);
  }

  // 6. Cancel during pre-WS directory fetch aborts immediately with AbortError (PWA-16)
  {
    const h = createHarness();
    h.setFetchHang(true);
    const ctrl = new AbortController();
    setTimeout(() => ctrl.abort(), 25);

    const started = Date.now();
    await assert.rejects(
      () => uploader.uploadToDevice({
        bytes: new Uint8Array(1024),
        filename: 'cancel_me.epub',
        folder: '/Books/Subfolder',
        signal: ctrl.signal,
      }),
      (err) => err && err.name === 'AbortError'
    );
    assert.ok(Date.now() - started < 1000, 'cancel should abort pre-WS fetch promptly');
    assert.equal(h.wsFramesSeen.length, 0, 'must not open WebSocket after pre-WS abort');
  }

  // 7. Unreachable device fetch times out cleanly via timeoutMs (PWA-16)
  {
    const h = createHarness();
    h.setFetchHang(true);
    const started = Date.now();
    await assert.rejects(
      () => uploader.listDirectory('/Books', { timeoutMs: 40 }),
      /did not respond in time/
    );
    assert.ok(Date.now() - started < 1000);
  }

  // 8. Firmware source invariants for staged WS upload & staged multi-chunk Anki deck upload (L-02, L-15)
  const webServerCpp = fs.readFileSync(path.join(repoRoot, 'src/network/CrossPointWebServer.cpp'), 'utf8');
  assert.ok(
    webServerCpp.includes('wsUploadPartPath = filePath + ".part"'),
    'CrossPointWebServer must stage WebSocket uploads into a .part file'
  );
  assert.ok(
    webServerCpp.includes('server->hasArg("finalize") ? (server->arg("finalize") == "1") : !append'),
    'handlePostAnkiDeck must honor explicit finalize=0 on chunk 0'
  );
  const ankiStoreCpp = fs.readFileSync(path.join(repoRoot, 'src/util/AnkiStore.cpp'), 'utf8');
  assert.ok(
    webServerCpp.includes('anki::uploadDeckChunk(') &&
      ankiStoreCpp.includes('deckFilePath(deckId) + ".part"') &&
      ankiStoreCpp.includes('publishAtomicFile(partPath, finalPath)') &&
      ankiStoreCpp.includes('Storage.replaceFile(tmpPath.c_str(), dstPath.c_str())'),
    'handlePostAnkiDeck must stage multi-chunk uploads in .part via uploadDeckChunk and swap atomically on finalize'
  );

  // 9. Mid-upload WebSocket drop at ~50% automatically reconnects with RESUME: and skips already-uploaded bytes (#62)
  {
    const h = createHarness();
    h.setWsBehavior('drop-once-at-half');
    const payload = new Uint8Array(256 * 1024);
    for (let i = 0; i < payload.length; i++) payload[i] = (i * 41 + 7) & 0xff;

    const res = await uploader.uploadToDevice({
      bytes: payload,
      filename: 'resumable_manga.xtch',
      folder: '/Books',
      overwrite: true,
      reconnectBaseDelayMs: 5,
    });
    assert.equal(res.transport, 'websocket');
    assert.equal(h.wsControlsSeen.length, 2, 'should send START once then RESUME once');
    assert.ok(h.wsControlsSeen[0].startsWith('START:resumable_manga.xtch:'));
    assert.ok(h.wsControlsSeen[1].startsWith(`RESUME:resumable_manga.xtch:${payload.byteLength}:/Books:`));
    const totalBytesSentOverWire = h.wsFramesSeen.reduce((a, b) => a + b, 0);
    assert.ok(
      totalBytesSentOverWire <= payload.byteLength + uploader.WS_CHUNK_BYTES * 2,
      `expected resume without full re-send, sent ${totalBytesSentOverWire} vs ${payload.byteLength}`
    );
    assert.equal(h.sdParts.has('/Books/resumable_manga.xtch.part'), false, '.part must be promoted on DONE');
    assert.deepEqual(h.sdFiles.get('/Books/resumable_manga.xtch'), payload);
  }

  // 10. Prefix CRC mismatch on .part forces clean restart from READY:0 and produces exact final file (#62)
  {
    const h = createHarness();
    h.setWsBehavior('drop-once-corrupt-part');
    const payload = new Uint8Array(128 * 1024);
    for (let i = 0; i < payload.length; i++) payload[i] = (i * 19 + 3) & 0xff;

    const res = await uploader.uploadToDevice({
      bytes: payload,
      filename: 'corrupt_part_fallback.epub',
      folder: '/Books',
      overwrite: true,
      reconnectBaseDelayMs: 5,
    });
    assert.equal(res.transport, 'websocket');
    assert.ok(h.wsControlsSeen[1].startsWith('RESUME:'));
    assert.deepEqual(h.sdFiles.get('/Books/corrupt_part_fallback.epub'), payload);
  }

  // 11. Legacy firmware rejecting RESUME: gracefully retries with START: and succeeds (#62)
  {
    const h = createHarness();
    h.setWsBehavior('legacy-no-resume');
    const payload = new Uint8Array(96 * 1024);
    for (let i = 0; i < payload.length; i++) payload[i] = (i * 13) & 0xff;

    const res = await uploader.uploadToDevice({
      bytes: payload,
      filename: 'legacy_fw.epub',
      folder: '/Books',
      overwrite: true,
      reconnectBaseDelayMs: 5,
    });
    assert.equal(res.transport, 'websocket');
    assert.equal(h.wsControlsSeen.length, 3, 'START -> drop -> RESUME rejected -> START fallback');
    assert.ok(h.wsControlsSeen[2].startsWith('START:legacy_fw.epub:'));
    assert.deepEqual(h.sdFiles.get('/Books/legacy_fw.epub'), payload);
  }

  console.log('ALL companion uploader, resumable WS & staged Anki upload tests PASSED.');
}

run().catch((err) => {
  console.error(err);
  process.exit(1);
});
