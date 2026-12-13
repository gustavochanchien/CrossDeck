// CrossDeck USB-Serial SD Bridge (XUSB v1) — Browser WebSerial & Node transport
// Implements COBS framing + IEEE CRC32 + atomic .tmp writes matching
// src/network/UsbSerialProtocol.{h,cpp} and src/network/UsbSerialSession.{h,cpp}.

export const FRAME_MAGIC = 0x5558; // 'X', 'U' little-endian
export const PROTO_VERSION = 1;
export const RESPONSE_FLAG = 0x80;
export const FRAME_HEADER_BYTES = 8;
export const FRAME_CRC_BYTES = 4;
export const FRAME_OVERHEAD_BYTES = FRAME_HEADER_BYTES + FRAME_CRC_BYTES;
export const MAX_CHUNK_BYTES = 4096;
export const MAX_PAYLOAD_BYTES = MAX_CHUNK_BYTES + 16;
export const MAX_RAW_FRAME_BYTES = FRAME_OVERHEAD_BYTES + MAX_PAYLOAD_BYTES;

export const OPCODE = Object.freeze({
  HELLO: 0x01,
  PING: 0x02,
  STAT: 0x03,
  LIST_DIR: 0x04,
  MKDIR: 0x05,
  DELETE: 0x06,
  RENAME: 0x07,
  READ_CHUNK: 0x08,
  WRITE_BEGIN: 0x09,
  WRITE_DATA: 0x0a,
  WRITE_END: 0x0b,
  WRITE_ABORT: 0x0c,
  BYE: 0x0d,
});

export const STATUS = Object.freeze({
  OK: 0x00,
  BAD_FRAME: 0x01,
  BAD_CRC: 0x02,
  UNSUPPORTED: 0x03,
  INVALID_PATH: 0x04,
  NOT_FOUND: 0x05,
  IO_ERROR: 0x06,
  BUSY: 0x07,
  NO_SESSION: 0x08,
  OFFSET_MISMATCH: 0x09,
  CRC_MISMATCH: 0x0a,
  TOO_LARGE: 0x0b,
});

export const ENTRY_KIND = Object.freeze({
  NOT_FOUND: 0,
  FILE: 1,
  DIRECTORY: 2,
});

const STATUS_NAMES = Object.fromEntries(Object.entries(STATUS).map(([k, v]) => [v, k]));

const TEXT_ENCODER = new TextEncoder();
const TEXT_DECODER = new TextDecoder();

// --- IEEE 802.3 CRC32 (matches src/network/UsbSerialProtocol.cpp) ---

const CRC32_TABLE = (() => {
  const table = new Uint32Array(256);
  for (let i = 0; i < 256; i++) {
    let c = i;
    for (let k = 0; k < 8; k++) {
      c = (c & 1) ? (0xedb88320 ^ (c >>> 1)) : (c >>> 1);
    }
    table[i] = c >>> 0;
  }
  return table;
})();

export function crc32Update(state, bytes) {
  let c = state >>> 0;
  for (let i = 0; i < bytes.length; i++) {
    c = CRC32_TABLE[(c ^ bytes[i]) & 0xff] ^ (c >>> 8);
  }
  return c >>> 0;
}

export function crc32(bytes) {
  return (crc32Update(0xffffffff, bytes) ^ 0xffffffff) >>> 0;
}

// --- COBS Encode / Decode ---

export function cobsEncode(input) {
  const out = new Uint8Array(input.length + Math.floor(input.length / 254) + 2);
  let readIdx = 0;
  let writeIdx = 1;
  let codeIdx = 0;
  let code = 1;

  while (readIdx < input.length) {
    if (input[readIdx] === 0) {
      out[codeIdx] = code;
      code = 1;
      codeIdx = writeIdx++;
      readIdx++;
    } else {
      out[writeIdx++] = input[readIdx++];
      code++;
      if (code === 0xff) {
        out[codeIdx] = code;
        code = 1;
        codeIdx = writeIdx++;
      }
    }
  }
  out[codeIdx] = code;
  return out.subarray(0, writeIdx);
}

export function cobsDecode(input) {
  if (!input || input.length === 0) return null;
  const out = new Uint8Array(input.length);
  let readIdx = 0;
  let writeIdx = 0;

  while (readIdx < input.length) {
    const code = input[readIdx++];
    if (code === 0) return null;
    const copyLen = code - 1;
    if (readIdx + copyLen > input.length) return null;
    for (let i = 0; i < copyLen; i++) {
      const b = input[readIdx + i];
      if (b === 0) return null;
      out[writeIdx + i] = b;
    }
    readIdx += copyLen;
    writeIdx += copyLen;
    if (code < 0xff && readIdx < input.length) {
      out[writeIdx++] = 0;
    }
  }
  return out.subarray(0, writeIdx);
}

// --- Little-Endian Frame Helpers ---

function putU64LE(view, offset, value) {
  const big = BigInt(value);
  view.setUint32(offset, Number(big & 0xffffffffn), true);
  view.setUint32(offset + 4, Number((big >> 32n) & 0xffffffffn), true);
}

function getU64LE(view, offset) {
  const lo = BigInt(view.getUint32(offset, true));
  const hi = BigInt(view.getUint32(offset + 4, true));
  return Number((hi << 32n) | lo);
}

function normalizeUsbPath(path) {
  const parts = String(path || "")
    .replace(/\\/g, "/")
    .split("/")
    .filter((seg) => seg.length > 0 && seg !== ".");
  for (const seg of parts) {
    if (seg === "..") {
      throw new Error(`Invalid path traversal segment in "${path}"`);
    }
  }
  return "/" + parts.join("/");
}

export function encodeRawFrame(opcode, seq, payload = new Uint8Array(0)) {
  if (payload.length > MAX_PAYLOAD_BYTES) {
    throw new Error(`Payload exceeds ${MAX_PAYLOAD_BYTES} bytes`);
  }
  const raw = new Uint8Array(FRAME_OVERHEAD_BYTES + payload.length);
  const view = new DataView(raw.buffer);
  view.setUint16(0, FRAME_MAGIC, true);
  raw[2] = PROTO_VERSION;
  raw[3] = opcode & 0xff;
  view.setUint16(4, seq & 0xffff, true);
  view.setUint16(6, payload.length, true);
  if (payload.length > 0) {
    raw.set(payload, FRAME_HEADER_BYTES);
  }
  const checksum = crc32(raw.subarray(0, FRAME_HEADER_BYTES + payload.length));
  view.setUint32(FRAME_HEADER_BYTES + payload.length, checksum, true);
  return raw;
}

export function wrapWirePacket(rawFrame) {
  const encoded = cobsEncode(rawFrame);
  const wire = new Uint8Array(encoded.length + 2);
  wire[0] = 0x00;
  wire.set(encoded, 1);
  wire[encoded.length + 1] = 0x00;
  return wire;
}

export function decodeRawFrame(raw) {
  if (!raw || raw.length < FRAME_OVERHEAD_BYTES) {
    return { ok: false, status: STATUS.BAD_FRAME };
  }
  const view = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
  if (view.getUint16(0, true) !== FRAME_MAGIC) {
    return { ok: false, status: STATUS.BAD_FRAME };
  }
  const version = raw[2];
  if (version !== PROTO_VERSION) {
    return { ok: false, status: STATUS.UNSUPPORTED };
  }
  const opcode = raw[3];
  const seq = view.getUint16(4, true);
  const payloadLen = view.getUint16(6, true);
  if (payloadLen > MAX_PAYLOAD_BYTES || raw.length !== FRAME_OVERHEAD_BYTES + payloadLen) {
    return { ok: false, status: STATUS.BAD_FRAME };
  }
  const expectedCrc = view.getUint32(FRAME_HEADER_BYTES + payloadLen, true);
  const actualCrc = crc32(raw.subarray(0, FRAME_HEADER_BYTES + payloadLen));
  if (actualCrc !== expectedCrc) {
    return { ok: false, status: STATUS.BAD_CRC, seq, opcode };
  }
  return {
    ok: true,
    version,
    opcode,
    seq,
    payload: raw.subarray(FRAME_HEADER_BYTES, FRAME_HEADER_BYTES + payloadLen),
  };
}

export class UsbProtocolError extends Error {
  constructor(status, message, extra = null) {
    super(message || `USB bridge error (${STATUS_NAMES[status] || status})`);
    this.name = "UsbProtocolError";
    this.status = status;
    this.extra = extra;
  }
}

// --- Serial Transport Client ---

export class UsbSerialClient {
  constructor(port, options = {}) {
    this.port = port;
    this.baudRate = options.baudRate || 115200;
    this.defaultTimeoutMs = options.timeoutMs || 5000;
    this.maxRetries = options.maxRetries ?? 2;
    this.onDisconnect = options.onDisconnect || null;

    this._reader = null;
    this._writer = null;
    this._readLoopPromise = null;
    this._opened = false;
    this._closing = false;
    this._seq = 0;
    this._txQueue = Promise.resolve();
    this._pending = null; // { seq, expectedOpcode, resolve, reject, timer }
    this._rxChunks = [];
    this._rxTotal = 0;
    this.deviceInfo = null;
    this.maxChunkBytes = MAX_CHUNK_BYTES;
  }

  get isOpen() {
    return this._opened && !this._closing;
  }

  async open() {
    if (this._opened) return;
    if (typeof this.port.open === "function") {
      await this.port.open({ baudRate: this.baudRate, bufferSize: 16384 });
    }
    // Keep DTR asserted and RTS released so ESP32-C3 USB-Serial/JTAG stays
    // connected without passing through the DTR=0/RTS=1 chip-reset state.
    if (typeof this.port.setSignals === "function") {
      try {
        await this.port.setSignals({ requestToSend: false, dataTerminalReady: true });
      } catch {}
    }

    this._writer = this.port.writable.getWriter();
    this._reader = this.port.readable.getReader();
    this._opened = true;
    this._closing = false;
    this._readLoopPromise = this._runReadLoop();
  }

  async _runReadLoop() {
    try {
      while (!this._closing) {
        const { value, done } = await this._reader.read();
        if (done) break;
        if (value && value.length > 0) {
          this._consumeBytes(value);
        }
      }
    } catch (err) {
      if (!this._closing) {
        this._failPending(new Error(`USB connection lost: ${err?.message || err}`));
      }
    } finally {
      this._opened = false;
      if (!this._closing) {
        this._failPending(new Error("USB device disconnected."));
        if (typeof this.onDisconnect === "function") {
          try {
            this.onDisconnect();
          } catch {}
        }
      }
    }
  }

  _consumeBytes(chunk) {
    let start = 0;
    for (let i = 0; i < chunk.length; i++) {
      if (chunk[i] === 0x00) {
        if (i > start) {
          this._pushRxSlice(chunk.subarray(start, i));
        }
        if (this._rxTotal > 0) {
          const encoded = this._takeRxBuffer();
          this._handleEncodedFrame(encoded);
        }
        start = i + 1;
      }
    }
    if (start < chunk.length) {
      this._pushRxSlice(chunk.subarray(start));
    }
  }

  _pushRxSlice(slice) {
    if (this._rxTotal + slice.length > MAX_RAW_FRAME_BYTES + 64) {
      // Oversized garbage before delimiter — drop until next 0x00.
      this._rxChunks = [];
      this._rxTotal = MAX_RAW_FRAME_BYTES + 128;
      return;
    }
    this._rxChunks.push(slice);
    this._rxTotal += slice.length;
  }

  _takeRxBuffer() {
    const total = this._rxTotal;
    const chunks = this._rxChunks;
    this._rxChunks = [];
    this._rxTotal = 0;
    if (total > MAX_RAW_FRAME_BYTES + 64) return null;
    if (chunks.length === 1) return chunks[0];
    const out = new Uint8Array(total);
    let pos = 0;
    for (const c of chunks) {
      out.set(c, pos);
      pos += c.length;
    }
    return out;
  }

  _handleEncodedFrame(encoded) {
    if (!encoded || encoded.length < FRAME_OVERHEAD_BYTES) return;
    const raw = cobsDecode(encoded);
    if (!raw) return;
    const decoded = decodeRawFrame(raw);
    if (!decoded.ok) return;

    const pending = this._pending;
    if (!pending) return;
    if (decoded.seq === pending.seq && decoded.opcode === pending.expectedOpcode) {
      clearTimeout(pending.timer);
      this._pending = null;
      pending.resolve(decoded.payload);
    }
  }

  _failPending(err) {
    if (!this._pending) return;
    clearTimeout(this._pending.timer);
    const p = this._pending;
    this._pending = null;
    p.reject(err);
  }

  _enqueueTransaction(fn) {
    const run = this._txQueue.then(fn, fn);
    this._txQueue = run.catch(() => {});
    return run;
  }

  async _sendRequest(opcode, payload = new Uint8Array(0), options = {}) {
    const timeoutMs = options.timeoutMs || this.defaultTimeoutMs;
    const retries = options.retries ?? this.maxRetries;

    if (!this.isOpen) throw new Error("USB serial port is not open.");
    let lastErr = null;

    for (let attempt = 0; attempt <= retries; attempt++) {
      if (this._closing || !this._opened) throw new Error("USB connection closed.");
      this._seq = (this._seq + 1) & 0xffff;
      const seq = this._seq;
      const raw = encodeRawFrame(opcode, seq, payload);
      const wire = wrapWirePacket(raw);

      try {
        const respPayload = await new Promise((resolve, reject) => {
          const timer = setTimeout(() => {
            if (this._pending?.seq === seq) {
              this._pending = null;
              reject(new Error(`USB transfer timed out waiting for opcode 0x${opcode.toString(16)}.`));
            }
          }, timeoutMs);

          this._pending = {
            seq,
            expectedOpcode: (opcode | RESPONSE_FLAG) & 0xff,
            resolve,
            reject,
            timer,
          };

          this._writer.write(wire).catch((writeErr) => {
            if (this._pending?.seq === seq) {
              clearTimeout(timer);
              this._pending = null;
              reject(writeErr);
            }
          });
        });

        if (!respPayload || respPayload.length < 1) {
          throw new UsbProtocolError(STATUS.BAD_FRAME, "Empty USB response payload.");
        }
        const status = respPayload[0];
        const body = respPayload.subarray(1);
        if (status === STATUS.OK) {
          return body;
        }
        if (status === STATUS.BAD_CRC && attempt < retries) {
          lastErr = new UsbProtocolError(status, "CRC error; retrying.");
          continue;
        }
        const msg = body.length > 0 && status !== STATUS.OFFSET_MISMATCH ? TEXT_DECODER.decode(body) : "";
        throw new UsbProtocolError(status, msg || `USB device returned ${STATUS_NAMES[status] || status}`, body);
      } catch (err) {
        lastErr = err;
        const retryable =
          err instanceof UsbProtocolError
            ? err.status === STATUS.BAD_CRC
            : /timed out/i.test(String(err?.message || ""));
        if (!retryable || attempt >= retries || !this.isOpen) {
          throw err;
        }
      }
    }
    throw lastErr || new Error("USB request failed.");
  }

  async request(opcode, payload = new Uint8Array(0), options = {}) {
    return this._enqueueTransaction(() => this._sendRequest(opcode, payload, options));
  }

  async hello({ includeUsedBytes = false } = {}) {
    const req = new Uint8Array([includeUsedBytes ? 1 : 0]);
    const body = await this.request(OPCODE.HELLO, req, { timeoutMs: includeUsedBytes ? 12000 : 3000, retries: 2 });
    if (body.length < 25) throw new Error("Invalid HELLO response from device.");
    const view = new DataView(body.buffer, body.byteOffset, body.byteLength);
    let pos = 0;
    const protoVersion = body[pos++];
    const maxChunkBytes = view.getUint16(pos, true);
    pos += 2;
    const capabilities = view.getUint32(pos, true);
    pos += 4;
    const sdTotalBytes = getU64LE(view, pos);
    pos += 8;
    const rawUsed = view.getUint32(pos, true) === 0xffffffff && view.getUint32(pos + 4, true) === 0xffffffff
      ? null
      : getU64LE(view, pos);
    pos += 8;
    const modelLen = body[pos++];
    const model = TEXT_DECODER.decode(body.subarray(pos, pos + modelLen));
    pos += modelLen;
    const fwLen = body[pos++];
    const firmware = TEXT_DECODER.decode(body.subarray(pos, pos + fwLen));

    this.maxChunkBytes = Math.max(128, Math.min(MAX_CHUNK_BYTES, maxChunkBytes || MAX_CHUNK_BYTES));
    this.deviceInfo = {
      protoVersion,
      maxChunkBytes: this.maxChunkBytes,
      capabilities,
      sdTotalBytes,
      sdUsedBytes: rawUsed,
      model: model || "CrossDeck",
      firmware: firmware || "unknown",
    };
    return this.deviceInfo;
  }

  async ping(echo = "ping") {
    const bytes = typeof echo === "string" ? TEXT_ENCODER.encode(echo) : new Uint8Array(echo);
    return this.request(OPCODE.PING, bytes);
  }

  async stat(path) {
    const norm = normalizeUsbPath(path);
    const pathBytes = TEXT_ENCODER.encode(norm);
    const req = new Uint8Array(2 + pathBytes.length);
    new DataView(req.buffer).setUint16(0, pathBytes.length, true);
    req.set(pathBytes, 2);
    const body = await this.request(OPCODE.STAT, req);
    if (body.length < 13) throw new Error("Invalid STAT response.");
    const view = new DataView(body.buffer, body.byteOffset, body.byteLength);
    const kindCode = body[0];
    return {
      exists: kindCode !== ENTRY_KIND.NOT_FOUND,
      kind: kindCode === ENTRY_KIND.DIRECTORY ? "directory" : kindCode === ENTRY_KIND.FILE ? "file" : null,
      size: getU64LE(view, 1),
      mtime: view.getUint32(9, true),
    };
  }

  async listDir(dirPath) {
    return this._enqueueTransaction(async () => {
      const norm = normalizeUsbPath(dirPath);
      const pathBytes = TEXT_ENCODER.encode(norm);
      const entries = [];
      let cursor = 0;

      while (true) {
        const req = new Uint8Array(8 + pathBytes.length);
        const reqView = new DataView(req.buffer);
        reqView.setUint32(0, cursor, true);
        reqView.setUint16(4, 0, true); // fill frame
        reqView.setUint16(6, pathBytes.length, true);
        req.set(pathBytes, 8);

        let body;
        try {
          body = await this._sendRequest(OPCODE.LIST_DIR, req);
        } catch (err) {
          if (err instanceof UsbProtocolError && err.status === STATUS.NOT_FOUND) {
            return [];
          }
          throw err;
        }

        if (body.length < 7) throw new Error("Invalid LIST_DIR response.");
        const view = new DataView(body.buffer, body.byteOffset, body.byteLength);
        const hasMore = body[0] !== 0;
        const nextCursor = view.getUint32(1, true);
        const count = view.getUint16(5, true);
        let pos = 7;

        for (let i = 0; i < count; i++) {
          const kindCode = body[pos++];
          const size = getU64LE(view, pos);
          pos += 8;
          const mtime = view.getUint32(pos, true);
          pos += 4;
          const nameLen = view.getUint16(pos, true);
          pos += 2;
          const name = TEXT_DECODER.decode(body.subarray(pos, pos + nameLen));
          pos += nameLen;
          const fullPath = norm === "/" ? `/${name}` : `${norm}/${name}`;
          entries.push({
            name,
            kind: kindCode === ENTRY_KIND.DIRECTORY ? "directory" : "file",
            path: fullPath,
            size,
            mtime,
          });
        }

        if (!hasMore || nextCursor <= cursor) break;
        cursor = nextCursor;
      }

      return entries.sort((a, b) => a.name.localeCompare(b.name));
    });
  }

  async mkdir(dirPath) {
    const norm = normalizeUsbPath(dirPath);
    if (norm === "/") return;
    const pathBytes = TEXT_ENCODER.encode(norm);
    const req = new Uint8Array(2 + pathBytes.length);
    new DataView(req.buffer).setUint16(0, pathBytes.length, true);
    req.set(pathBytes, 2);
    await this.request(OPCODE.MKDIR, req);
  }

  async deletePath(path, { recursive = false } = {}) {
    const norm = normalizeUsbPath(path);
    const pathBytes = TEXT_ENCODER.encode(norm);
    const req = new Uint8Array(3 + pathBytes.length);
    req[0] = recursive ? 1 : 0;
    new DataView(req.buffer).setUint16(1, pathBytes.length, true);
    req.set(pathBytes, 3);
    try {
      await this.request(OPCODE.DELETE, req);
      return true;
    } catch (err) {
      if (err instanceof UsbProtocolError && err.status === STATUS.NOT_FOUND) {
        return false;
      }
      throw err;
    }
  }

  async rename(oldPath, newPath) {
    const oldNorm = normalizeUsbPath(oldPath);
    const newNorm = normalizeUsbPath(newPath);
    const oldBytes = TEXT_ENCODER.encode(oldNorm);
    const newBytes = TEXT_ENCODER.encode(newNorm);
    const req = new Uint8Array(4 + oldBytes.length + newBytes.length);
    const view = new DataView(req.buffer);
    view.setUint16(0, oldBytes.length, true);
    req.set(oldBytes, 2);
    view.setUint16(2 + oldBytes.length, newBytes.length, true);
    req.set(newBytes, 4 + oldBytes.length);
    await this.request(OPCODE.RENAME, req);
  }

  async readFile(path, onProgress = null) {
    return this._enqueueTransaction(async () => {
      const norm = normalizeUsbPath(path);
      const pathBytes = TEXT_ENCODER.encode(norm);
      const chunks = [];
      let offset = 0;
      let totalSize = 0;

      while (true) {
        const req = new Uint8Array(12 + pathBytes.length);
        const reqView = new DataView(req.buffer);
        putU64LE(reqView, 0, offset);
        reqView.setUint16(8, this.maxChunkBytes, true);
        reqView.setUint16(10, pathBytes.length, true);
        req.set(pathBytes, 12);

        let body;
        try {
          body = await this._sendRequest(OPCODE.READ_CHUNK, req);
        } catch (err) {
          if (err instanceof UsbProtocolError && err.status === STATUS.NOT_FOUND) {
            return null;
          }
          throw err;
        }

        if (body.length < 11) throw new Error("Invalid READ_CHUNK response.");
        const view = new DataView(body.buffer, body.byteOffset, body.byteLength);
        totalSize = getU64LE(view, 0);
        const eof = body[8] !== 0;
        const dataLen = view.getUint16(9, true);
        const data = body.subarray(11, 11 + dataLen);
        if (data.length > 0) {
          chunks.push(new Uint8Array(data));
          offset += data.length;
        }
        if (typeof onProgress === "function") {
          onProgress({ path: norm, direction: "read", transferred: offset, total: totalSize });
        }
        if (eof || dataLen === 0) break;
      }

      const out = new Uint8Array(offset);
      let pos = 0;
      for (const c of chunks) {
        out.set(c, pos);
        pos += c.length;
      }
      return out;
    });
  }

  async writeFile(path, data, onProgress = null) {
    return this._enqueueTransaction(async () => {
      const norm = normalizeUsbPath(path);
      const bytes = data instanceof Uint8Array ? data : new Uint8Array(data);
      const pathBytes = TEXT_ENCODER.encode(norm);

      const beginReq = new Uint8Array(10 + pathBytes.length);
      const beginView = new DataView(beginReq.buffer);
      putU64LE(beginView, 0, bytes.length);
      beginView.setUint16(8, pathBytes.length, true);
      beginReq.set(pathBytes, 10);

      const beginBody = await this._sendRequest(OPCODE.WRITE_BEGIN, beginReq);
      if (beginBody.length < 6) throw new Error("Invalid WRITE_BEGIN response.");
      const beginRespView = new DataView(beginBody.buffer, beginBody.byteOffset, beginBody.byteLength);
      const sessionId = beginRespView.getUint32(0, true);
      const chunkLimit = Math.max(128, Math.min(this.maxChunkBytes, beginRespView.getUint16(4, true) || this.maxChunkBytes));

      let runningCrc = 0xffffffff;
      let offset = 0;

      try {
        while (offset < bytes.length) {
          const slice = bytes.subarray(offset, Math.min(bytes.length, offset + chunkLimit));
          const req = new Uint8Array(12 + slice.length);
          const view = new DataView(req.buffer);
          view.setUint32(0, sessionId, true);
          putU64LE(view, 4, offset);
          req.set(slice, 12);

          try {
            await this._sendRequest(OPCODE.WRITE_DATA, req, { retries: 1 });
          } catch (err) {
            // If an ACK was lost after the device already wrote this exact chunk, recover cleanly.
            if (err instanceof UsbProtocolError && err.status === STATUS.OFFSET_MISMATCH && err.extra?.length >= 8) {
              const devOffset = getU64LE(new DataView(err.extra.buffer, err.extra.byteOffset, err.extra.byteLength), 0);
              if (devOffset !== offset + slice.length) {
                throw err;
              }
            } else {
              throw err;
            }
          }

          runningCrc = crc32Update(runningCrc, slice);
          offset += slice.length;
          if (typeof onProgress === "function") {
            onProgress({ path: norm, direction: "write", transferred: offset, total: bytes.length });
          }
        }

        const finalCrc = (runningCrc ^ 0xffffffff) >>> 0;
        const endReq = new Uint8Array(16);
        const endView = new DataView(endReq.buffer);
        endView.setUint32(0, sessionId, true);
        putU64LE(endView, 4, bytes.length);
        endView.setUint32(12, finalCrc, true);

        const endBody = await this._sendRequest(OPCODE.WRITE_END, endReq, { timeoutMs: 10000, retries: 0 });
        if (endBody.length >= 12) {
          const endRespView = new DataView(endBody.buffer, endBody.byteOffset, endBody.byteLength);
          const committedSize = getU64LE(endRespView, 0);
          const committedCrc = endRespView.getUint32(8, true);
          if (committedSize !== bytes.length || committedCrc !== finalCrc) {
            throw new Error("Device write verification mismatch.");
          }
        }
        if (bytes.length === 0 && typeof onProgress === "function") {
          onProgress({ path: norm, direction: "write", transferred: 0, total: 0 });
        }
      } catch (err) {
        // Best-effort abort so the device removes the .tmp file immediately.
        if (this.isOpen) {
          try {
            const abortReq = new Uint8Array(4);
            new DataView(abortReq.buffer).setUint32(0, sessionId, true);
            await this._sendRequest(OPCODE.WRITE_ABORT, abortReq, { timeoutMs: 1500, retries: 0 });
          } catch {}
        }
        throw err;
      }
    });
  }

  async close() {
    if (this._closing) return;
    // Mark closing immediately so re-entrant close() calls return and active/stalled
    // queued operations abort without blocking Disconnect behind the transaction queue.
    const canSendBye = this._opened && !this._pending;
    if (canSendBye) {
      try {
        await this._sendRequest(OPCODE.BYE, new Uint8Array(0), { timeoutMs: 800, retries: 0 });
      } catch {}
    }
    this._closing = true;
    this._failPending(new Error("USB connection closed."));

    try {
      if (this._reader) {
        await this._reader.cancel();
        this._reader.releaseLock();
      }
    } catch {}
    this._reader = null;

    try {
      if (this._writer) {
        this._writer.releaseLock();
      }
    } catch {}
    this._writer = null;

    if (this._readLoopPromise) {
      try {
        await this._readLoopPromise;
      } catch {}
      this._readLoopPromise = null;
    }

    try {
      if (typeof this.port.close === "function") {
        await this.port.close();
      }
    } catch {}
    this._opened = false;
  }
}

// --- CrossDeckSdStore Adapter ---

export class WebSerialFsAdapter {
  constructor(portOrClient, options = {}) {
    this.client =
      portOrClient instanceof UsbSerialClient
        ? portOrClient
        : new UsbSerialClient(portOrClient, options);
    this.name = options.name || "CrossDeck USB-C";
    this.isDemo = false;
    this.isUsbSerial = true;
    this.deviceInfo = null;
    this.onProgress = options.onProgress || null;
  }

  async connect(options = {}) {
    await this.client.open();
    this.deviceInfo = await this.client.hello(options);
    this.name = `${this.deviceInfo.model} (USB-C)`;
    return this.deviceInfo;
  }

  async close() {
    await this.client.close();
  }

  async stat(path) {
    return this.client.stat(path);
  }

  async ensureDir(dirPath) {
    await this.client.mkdir(dirPath);
  }

  async exists(path) {
    const st = await this.client.stat(path);
    return st.exists;
  }

  async readBytes(path, onProgress = this.onProgress) {
    return this.client.readFile(path, onProgress);
  }

  async readText(path) {
    const bytes = await this.readBytes(path);
    if (!bytes) return null;
    return TEXT_DECODER.decode(bytes);
  }

  async writeBytes(path, bytes, onProgress = this.onProgress) {
    await this.client.writeFile(path, bytes, onProgress);
  }

  async writeText(path, text) {
    await this.writeBytes(path, TEXT_ENCODER.encode(String(text)));
  }

  async listDir(dirPath) {
    return this.client.listDir(dirPath);
  }

  async removeFile(path) {
    return this.client.deletePath(path, { recursive: false });
  }

  async removeDir(dirPath) {
    const norm = normalizeUsbPath(dirPath);
    if (norm === "/") throw new Error("Refusing to remove SD root.");
    return this.client.deletePath(norm, { recursive: true });
  }

  async rename(oldPath, newPath) {
    await this.client.rename(oldPath, newPath);
  }
}
