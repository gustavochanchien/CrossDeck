// Automated Node unit tests for CrossDeck Web Studio's USB-C WebSerial SD Bridge
// (flasher/usb-serial-fs.js + WebSerialFsAdapter parity with CrossDeckSdStore).

import assert from "node:assert/strict";
import {
  CrossDeckSdStore,
  MemoryDirectoryAdapter,
  WebSerialFsAdapter,
} from "../../flasher/sd-store.js";
import {
  ENTRY_KIND,
  FRAME_HEADER_BYTES,
  FRAME_MAGIC,
  MAX_CHUNK_BYTES,
  OPCODE,
  PROTO_VERSION,
  RESPONSE_FLAG,
  STATUS,
  UsbProtocolError,
  UsbSerialClient,
  cobsDecode,
  cobsEncode,
  crc32,
  crc32Update,
  decodeRawFrame,
  encodeRawFrame,
  wrapWirePacket,
} from "../../flasher/usb-serial-fs.js";

// 1. CRC32 & COBS wire framing parity with C++ UsbSerialProtocol
assert.equal(crc32(new TextEncoder().encode("123456789")), 0xcbf43926);
{
  const zeros = new Uint8Array(24).fill(0);
  const enc = cobsEncode(zeros);
  assert.ok(!enc.includes(0));
  assert.deepEqual(cobsDecode(enc), zeros);

  const longRun = new Uint8Array(520).fill(0x5a);
  const enc2 = cobsEncode(longRun);
  assert.ok(!enc2.includes(0));
  assert.deepEqual(cobsDecode(enc2), longRun);

  assert.equal(cobsDecode(new Uint8Array([0x04, 0x11])), null);
}

{
  const raw = encodeRawFrame(OPCODE.PING, 42, new Uint8Array([1, 2, 3, 4]));
  const dec = decodeRawFrame(raw);
  assert.equal(dec.ok, true);
  assert.equal(dec.opcode, OPCODE.PING);
  assert.equal(dec.seq, 42);
  assert.deepEqual(dec.payload, new Uint8Array([1, 2, 3, 4]));

  const corrupted = new Uint8Array(raw);
  corrupted[corrupted.length - 1] ^= 0xff;
  assert.equal(decodeRawFrame(corrupted).status, STATUS.BAD_CRC);
}
console.log("PASS: JS CRC32, COBS, and XUSB frame encode/decode parity");

// 2. Mock XUSB v1 device over real Web Streams (ReadableStream + WritableStream)
//    including fault injection (stray log noise, single BadCrc, lost ACK OffsetMismatch).
function createMockUsbSerialPort({
  injectNoise = true,
  dropOneWriteAck = false,
  badCrcOnce = false,
  maxChunkBytes = MAX_CHUNK_BYTES,
  writeChunkBytes = 1024,
  stallAllReplies = false,
} = {}) {
  const backing = new MemoryDirectoryAdapter("Mock-X3-SD");
  const enc = new TextEncoder();
  const dec = new TextDecoder();

  let writeSession = null; // { id, path, chunks, size, crc }
  let nextSessionId = 1;
  let injectedBadCrc = false;
  let droppedAck = false;
  let rxAcc = [];
  let opened = false;
  let signals = null;
  let readController = null;

  const pushToHost = (bytes) => {
    if (readController) readController.enqueue(new Uint8Array(bytes));
  };

  const reply = (reqOp, seq, status, body = new Uint8Array(0)) => {
    const payload = new Uint8Array(1 + body.length);
    payload[0] = status;
    payload.set(body, 1);
    const wire = wrapWirePacket(encodeRawFrame(reqOp | RESPONSE_FLAG, seq, payload));
    if (injectNoise) {
      pushToHost(enc.encode("[999] [DBG] stray log line\n"));
    }
    pushToHost(wire);
  };

  const handleFrame = async (raw) => {
    const parsed = decodeRawFrame(raw);
    if (!parsed.ok) {
      if (parsed.status === STATUS.BAD_CRC) {
        reply(parsed.opcode, parsed.seq, STATUS.BAD_CRC);
      }
      return;
    }
    const { opcode, seq, payload } = parsed;
    const view = new DataView(payload.buffer, payload.byteOffset, payload.byteLength);

    if (badCrcOnce && !injectedBadCrc && opcode === OPCODE.PING) {
      injectedBadCrc = true;
      reply(opcode, seq, STATUS.BAD_CRC);
      return;
    }

    const readStrAt = (offset) => {
      const len = view.getUint16(offset, true);
      return { str: dec.decode(payload.subarray(offset + 2, offset + 2 + len)), next: offset + 2 + len };
    };

    if (stallAllReplies && opcode !== OPCODE.HELLO) {
      return;
    }

    if (opcode === OPCODE.HELLO) {
      const model = enc.encode("Xteink X3");
      const fw = enc.encode("0.1.0-mock");
      const out = new Uint8Array(25 + model.length + fw.length);
      const ov = new DataView(out.buffer);
      let p = 0;
      out[p++] = PROTO_VERSION;
      ov.setUint16(p, maxChunkBytes, true); p += 2;
      ov.setUint32(p, 0x03, true); p += 4;
      ov.setUint32(p, 0x00000000, true); ov.setUint32(p + 4, 0x00000008, true); p += 8; // 32 GB
      ov.setUint32(p, 0xffffffff, true); ov.setUint32(p + 4, 0xffffffff, true); p += 8;
      out[p++] = model.length; out.set(model, p); p += model.length;
      out[p++] = fw.length; out.set(fw, p);
      reply(opcode, seq, STATUS.OK, out);
      return;
    }

    if (opcode === OPCODE.PING) {
      reply(opcode, seq, STATUS.OK, payload);
      return;
    }

    if (opcode === OPCODE.STAT) {
      const { str: path } = readStrAt(0);
      const out = new Uint8Array(13);
      const ov = new DataView(out.buffer);
      if (backing.dirs.has(path)) {
        out[0] = ENTRY_KIND.DIRECTORY;
      } else if (backing.files.has(path)) {
        out[0] = ENTRY_KIND.FILE;
        ov.setUint32(1, backing.files.get(path).length, true);
      } else {
        out[0] = ENTRY_KIND.NOT_FOUND;
      }
      reply(opcode, seq, STATUS.OK, out);
      return;
    }

    if (opcode === OPCODE.LIST_DIR) {
      const cursor = view.getUint32(0, true);
      const { str: path } = readStrAt(6);
      if (!backing.dirs.has(path)) {
        reply(opcode, seq, STATUS.NOT_FOUND);
        return;
      }
      const all = await backing.listDir(path);
      // Deliberately paginate 2 entries per page to exercise cursor pagination!
      const page = all.slice(cursor, cursor + 2);
      const hasMore = cursor + page.length < all.length;
      const parts = [];
      let bodyLen = 7;
      for (const e of page) {
        const nb = enc.encode(e.name);
        const rec = new Uint8Array(15 + nb.length);
        const rv = new DataView(rec.buffer);
        rec[0] = e.kind === "directory" ? ENTRY_KIND.DIRECTORY : ENTRY_KIND.FILE;
        rv.setUint32(1, e.size, true);
        rv.setUint16(13, nb.length, true);
        rec.set(nb, 15);
        parts.push(rec);
        bodyLen += rec.length;
      }
      const out = new Uint8Array(bodyLen);
      const ov = new DataView(out.buffer);
      out[0] = hasMore ? 1 : 0;
      ov.setUint32(1, cursor + page.length, true);
      ov.setUint16(5, page.length, true);
      let pos = 7;
      for (const rec of parts) {
        out.set(rec, pos);
        pos += rec.length;
      }
      reply(opcode, seq, STATUS.OK, out);
      return;
    }

    if (opcode === OPCODE.MKDIR) {
      const { str: path } = readStrAt(0);
      await backing.ensureDir(path);
      reply(opcode, seq, STATUS.OK);
      return;
    }

    if (opcode === OPCODE.DELETE) {
      const recursive = (payload[0] & 1) !== 0;
      const { str: path } = readStrAt(1);
      if (!(await backing.exists(path))) {
        reply(opcode, seq, STATUS.NOT_FOUND);
        return;
      }
      if (backing.dirs.has(path)) {
        if (!recursive) {
          reply(opcode, seq, STATUS.IO_ERROR);
          return;
        }
        await backing.removeDir(path);
      } else {
        await backing.removeFile(path);
      }
      reply(opcode, seq, STATUS.OK);
      return;
    }

    if (opcode === OPCODE.RENAME) {
      const a = readStrAt(0);
      const b = readStrAt(a.next);
      const data = await backing.readBytes(a.str);
      if (!data) {
        reply(opcode, seq, STATUS.NOT_FOUND);
        return;
      }
      await backing.writeBytes(b.str, data);
      await backing.removeFile(a.str);
      reply(opcode, seq, STATUS.OK);
      return;
    }

    if (opcode === OPCODE.READ_CHUNK) {
      const offset = view.getUint32(0, true);
      const maxLen = Math.min(view.getUint16(8, true) || MAX_CHUNK_BYTES, 1024); // force multi-chunk reads
      const { str: path } = readStrAt(10);
      const data = await backing.readBytes(path);
      if (!data) {
        reply(opcode, seq, STATUS.NOT_FOUND);
        return;
      }
      const slice = data.subarray(offset, Math.min(data.length, offset + maxLen));
      const eof = offset + slice.length >= data.length;
      const out = new Uint8Array(11 + slice.length);
      const ov = new DataView(out.buffer);
      ov.setUint32(0, data.length, true);
      out[8] = eof ? 1 : 0;
      ov.setUint16(9, slice.length, true);
      out.set(slice, 11);
      reply(opcode, seq, STATUS.OK, out);
      return;
    }

    if (opcode === OPCODE.WRITE_BEGIN) {
      const { str: path } = readStrAt(8);
      writeSession = { id: nextSessionId++, path, chunks: [], size: 0, crc: 0xffffffff };
      const out = new Uint8Array(6);
      const ov = new DataView(out.buffer);
      ov.setUint32(0, writeSession.id, true);
      ov.setUint16(4, Math.min(maxChunkBytes, writeChunkBytes), true); // force multi-chunk writes
      reply(opcode, seq, STATUS.OK, out);
      return;
    }

    if (opcode === OPCODE.WRITE_DATA) {
      const sid = view.getUint32(0, true);
      const offset = view.getUint32(4, true);
      const chunk = payload.subarray(12);
      if (!writeSession || writeSession.id !== sid) {
        reply(opcode, seq, STATUS.NO_SESSION);
        return;
      }
      if (offset !== writeSession.size) {
        const extra = new Uint8Array(8);
        new DataView(extra.buffer).setUint32(0, writeSession.size, true);
        reply(opcode, seq, STATUS.OFFSET_MISMATCH, extra);
        return;
      }
      writeSession.chunks.push(new Uint8Array(chunk));
      writeSession.size += chunk.length;
      writeSession.crc = crc32Update(writeSession.crc, chunk);
      // Optionally simulate a lost ACK right after writing chunk 1 -> client retries and recovers via OffsetMismatch!
      if (dropOneWriteAck && !droppedAck && writeSession.size > 0) {
        droppedAck = true;
        return;
      }
      const out = new Uint8Array(8);
      new DataView(out.buffer).setUint32(0, writeSession.size, true);
      reply(opcode, seq, STATUS.OK, out);
      return;
    }

    if (opcode === OPCODE.WRITE_END) {
      const sid = view.getUint32(0, true);
      const total = view.getUint32(4, true);
      const expectedCrc = view.getUint32(12, true);
      if (!writeSession || writeSession.id !== sid) {
        reply(opcode, seq, STATUS.NO_SESSION);
        return;
      }
      const actualCrc = (writeSession.crc ^ 0xffffffff) >>> 0;
      if (total !== writeSession.size || actualCrc !== expectedCrc) {
        writeSession = null;
        reply(opcode, seq, STATUS.CRC_MISMATCH);
        return;
      }
      const merged = new Uint8Array(writeSession.size);
      let pos = 0;
      for (const c of writeSession.chunks) {
        merged.set(c, pos);
        pos += c.length;
      }
      await backing.writeBytes(writeSession.path, merged);
      const out = new Uint8Array(12);
      const ov = new DataView(out.buffer);
      ov.setUint32(0, merged.length, true);
      ov.setUint32(8, actualCrc, true);
      writeSession = null;
      reply(opcode, seq, STATUS.OK, out);
      return;
    }

    if (opcode === OPCODE.WRITE_ABORT) {
      writeSession = null;
      reply(opcode, seq, STATUS.OK);
      return;
    }

    if (opcode === OPCODE.BYE) {
      writeSession = null;
      reply(opcode, seq, STATUS.OK);
    }
  };

  const port = {
    backing,
    getSignals: () => signals,
    async open() {
      opened = true;
    },
    async setSignals(s) {
      signals = s;
    },
    async close() {
      opened = false;
      try {
        readController?.close();
      } catch {}
    },
    readable: new ReadableStream({
      start(controller) {
        readController = controller;
      },
    }),
    writable: new WritableStream({
      async write(chunk) {
        if (!opened) throw new Error("Port not open");
        for (const b of chunk) {
          if (b === 0x00) {
            if (rxAcc.length > 0) {
              const raw = cobsDecode(new Uint8Array(rxAcc));
              rxAcc = [];
              if (raw) await handleFrame(raw);
            }
          } else {
            rxAcc.push(b);
          }
        }
      },
    }),
  };

  return port;
}

// 3. Full CrossDeckSdStore parity over WebSerialFsAdapter (with noise, CRC retry, lost-ACK recovery, pagination & concurrency)
const mockPort = createMockUsbSerialPort({ injectNoise: true, dropOneWriteAck: true, badCrcOnce: true });
const progressEvents = [];
const adapter = new WebSerialFsAdapter(mockPort, {
  timeoutMs: 120,
  onProgress: (e) => progressEvents.push(e),
});

const info = await adapter.connect();
assert.equal(info.model, "Xteink X3");
assert.equal(info.firmware, "0.1.0-mock");
assert.deepEqual(mockPort.getSignals(), { requestToSend: false, dataTerminalReady: true });

// Ping recovers transparently from injected single BadCrc
const pong = await adapter.client.ping("hello-c3");
assert.equal(new TextDecoder().decode(pong), "hello-c3");

const store = new CrossDeckSdStore(adapter);

// Settings, WASM app + KV, To-Dos, QR Wallet, nested folder drag-and-drop, backup/restore
await store.saveSettings({ frontButtonLeft: 0, uiTheme: 5, fastUiRefresh: 1 });
const settings = await store.loadSettings();
assert.equal(settings.exists, true);
assert.equal(settings.data.fastUiRefresh, 1);

const validWasm = new Uint8Array([0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00]);
await store.installWasmApp({
  id: "usb_test_app",
  manifest: { name: "USB App", subtitle: "Installed over USB-C", category: "tools", version: "1.0" },
  wasmBytes: validWasm,
});
await store.writeAppKv("usb_test_app", "streak", "9");
assert.equal((await store.readAppKv("usb_test_app", "streak"))?.text, "9");

// Large multi-chunk binary book upload (triggers lost-ACK OffsetMismatch recovery + progress events!)
const bigBook = new Uint8Array(6500);
for (let i = 0; i < bigBook.length; i++) bigBook[i] = (i * 19 + 7) & 0xff;
await store.uploadRelativeFileToFolder("/Books", "Sci-Fi/Dune.epub", bigBook);
assert.deepEqual(await adapter.readBytes("/Books/Sci-Fi/Dune.epub"), bigBook);
assert.ok(progressEvents.length >= 2);

// Create multiple files to exercise paginated LIST_DIR + concurrent summarize() Promise.all()
await store.uploadFileToFolder("/Books", "A.epub", new Uint8Array([1]));
await store.uploadFileToFolder("/Books", "B.epub", new Uint8Array([2]));
await store.uploadFileToFolder("/Books", "C.epub", new Uint8Array([3]));
const summary = await store.summarize();
assert.equal(summary.isUsbSerial, true);
assert.equal(summary.wasmAppCount, 1);
assert.equal(summary.bookCount, 4); // A.epub, B.epub, C.epub, Sci-Fi/

// Backup export + restore over USB-C
const backup = await store.exportBackup({ includeCredentials: false });
assert.equal(backup.wasmApps.length, 1);
assert.ok(backup.files["/.crosspoint/settings.json"]);

// Rename & recursive directory removal
await adapter.rename("/Books/A.epub", "/Books/A_renamed.epub");
assert.equal(await adapter.exists("/Books/A.epub"), false);
assert.equal(await adapter.exists("/Books/A_renamed.epub"), true);
assert.equal(await store.deleteDir("/Books/Sci-Fi"), true);
assert.equal(await adapter.exists("/Books/Sci-Fi/Dune.epub"), false);

// Concurrent multi-chunk writes on one adapter must serialize cleanly via _txQueue (no NO_SESSION)
{
  const files = [0, 1, 2].map((i) => {
    const buf = new Uint8Array(3500);
    for (let j = 0; j < buf.length; j++) buf[j] = (i * 53 + j * 11) & 0xff;
    return { path: `/Books/Concurrent_${i}.epub`, buf };
  });
  await Promise.all(files.map((f) => adapter.writeBytes(f.path, f.buf)));
  for (const f of files) {
    assert.deepEqual(await adapter.readBytes(f.path), f.buf);
  }
}

await adapter.close();
console.log("PASS: WebSerialFsAdapter full CrossDeckSdStore parity, retries, concurrency, pagination & recovery");

// 4. Low-RAM 192 B chunk negotiation clamp
{
  const lowRamPort = createMockUsbSerialPort({ injectNoise: false, maxChunkBytes: 192, writeChunkBytes: 192 });
  const lowAdapter = new WebSerialFsAdapter(lowRamPort, { timeoutMs: 250 });
  const lowInfo = await lowAdapter.connect();
  assert.equal(lowInfo.maxChunkBytes, 192);
  assert.equal(lowAdapter.client.maxChunkBytes, 192);
  const payload = new Uint8Array(600);
  for (let i = 0; i < payload.length; i++) payload[i] = (i * 7 + 3) & 0xff;
  await lowAdapter.writeBytes("/Books/LowRam.epub", payload);
  assert.deepEqual(await lowAdapter.readBytes("/Books/LowRam.epub"), payload);
  await lowAdapter.close();
  console.log("PASS: WebSerialFsAdapter 192 B low-RAM chunk clamp");
}

// 5. close() during a stalled in-flight transfer must abort promptly without hanging
{
  const stalledPort = createMockUsbSerialPort({ injectNoise: false, stallAllReplies: true });
  const stalledAdapter = new WebSerialFsAdapter(stalledPort, { timeoutMs: 5000 });
  await stalledAdapter.connect();
  const pendingWrite = stalledAdapter.writeBytes("/Books/Stalled.epub", new Uint8Array(256));
  // Let the first request enter _sendRequest before closing
  await new Promise((r) => setTimeout(r, 25));
  const t0 = Date.now();
  await stalledAdapter.close();
  const elapsedMs = Date.now() - t0;
  assert.ok(elapsedMs < 1500, `close() took too long while stalled: ${elapsedMs}ms`);
  await assert.rejects(pendingWrite, /closed|disconnected|aborted/i);
  console.log("PASS: WebSerialFsAdapter close() unblocks stalled transactions cleanly");
}
