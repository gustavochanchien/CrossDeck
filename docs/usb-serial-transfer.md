# CrossDeck USB-Serial SD Transfer (`XUSB` v1)

ESP32-C3 targets (Xteink X3 and Xteink X4) have a fixed-function USB Serial/JTAG
(CDC-ACM) controller and lack a USB-OTG peripheral, so native TinyUSB Mass
Storage (`FREEINK_CAP_USB_MSC`) is not possible in hardware.

CrossDeck solves this with a three-layer USB-C file transfer bridge:

1. **Firmware (`UsbSerialTransferActivity`)** — Suspends serial log output on
   the USB-CDC port (via `HalSerial`) and serves a COBS-framed, CRC32-checked
   binary protocol over USB Full-Speed CDC directly against `HalStorage`.
   Writes stream to `<path>.tmp` and commit via `Storage.replaceFile()`, so
   unplugging mid-transfer discards incomplete `.tmp` writes and leaves
   existing files intact while the reader keeps sole ownership of FAT32.
2. **CrossDeck Web Studio (`flasher/usb-serial-fs.js`)** — Implements
   `WebSerialFsAdapter` for `CrossDeckSdStore`, unlocking zero-install browser
   drag-and-drop for books, folders, WASM apps, settings, Hub data, Anki decks,
   and backups over USB-C in Chrome, Edge, or Brave.
3. **Desktop CLI & Experimental WebDAV Bridge (`scripts/crossdeck_usb_mount.py`)** —
   Optional Python tool that speaks the same `XUSB` v1 protocol to expose CLI
   commands (`info`, `ls`, `push`, `pull`, `mkdir`, `rm`, `mv`, `bench`) plus an
   experimental loopback-only WebDAV server (`http://127.0.0.1:8089/`) for local
   WebDAV clients.

---

## Quick Start (Browser — CrossDeck Web Studio)

No software install is required on macOS, Windows, or Linux:

1. On your Xteink X3 or X4, open **File Transfer -> USB Transfer** and plug in a
   data-capable USB-C cable.
2. Open **CrossDeck Web Studio** (`flasher/` or the hosted GitHub Pages studio)
   in **Google Chrome**, **Microsoft Edge**, or **Brave**.
3. Switch to the **Apps & SD Manager** tab and click **Connect via USB-C**,
   then pick `USB JTAG/serial debug unit` in the browser prompt.
4. Drag and drop EPUB/XTC/TXT books, whole folders, WASM apps, Anki decks, or
   backups directly onto the SD Manager workspace.
5. Click **Disconnect** (or press **Back** on the reader) when done; the reader
   automatically refreshes its Library index and reloads updated settings/stores.

---

## Wire Framing (`XUSB` v1)

Every packet on the wire is COBS-encoded and bounded by `0x00` delimiters:

```text
[0x00] [COBS(raw_frame)] [0x00]
```

Wrapping outbound frames with both a leading and trailing `0x00` guarantees
clean resynchronization even if stray text or boot logs appeared on the port
before the transfer session started. Non-`XUSB` bytes between delimiters are
silently discarded.

### Raw Frame Layout (Little-Endian)

| Offset | Size | Field | Description |
| --- | --- | --- | --- |
| `0` | 2 | `magic` | `0x5558` (`'X'`, `'U'`) |
| `2` | 1 | `version` | Protocol version (`1`) |
| `3` | 1 | `opcode` | Request `0x01..0x0D`; response `0x80 \| reqOpcode` |
| `4` | 2 | `seq` | Request sequence counter echoed in the response |
| `6` | 2 | `payloadLen` | Payload byte length (`0..4112`) |
| `8` | `payloadLen` | `payload` | Operation payload (responses always begin with 1-byte `Status`) |
| `8 + payloadLen` | 4 | `crc32` | IEEE 802.3 CRC32 (`0xEDB88320`) over bytes `[0 .. 8+payloadLen-1]` |

- `MAX_CHUNK_BYTES = 4096` (8 FAT32 sectors; keeps on-device session heap under
  ~10 KB with zero per-frame allocations; automatically negotiates down to 192 B
  if the device cannot allocate the temporary 4.6 KB USB RX buffer).
- `MAX_PATH_BYTES = 240` (canonical POSIX path starting with `/`; rejects `..`,
  `.`, control characters, `:`, `*`, `?`, `"`, `<`, `>`, `|`, and NUL).

### Status Codes (Response Byte `0`)

| Code | Name | Meaning |
| --- | --- | --- |
| `0x00` | `Ok` | Command succeeded |
| `0x01` | `BadFrame` | Malformed frame header or length |
| `0x02` | `BadCrc` | Frame CRC32 mismatch (safe to retry) |
| `0x03` | `Unsupported` | Unknown opcode or protocol version |
| `0x04` | `InvalidPath` | Invalid, unsafe, or root path |
| `0x05` | `NotFound` | File or directory does not exist |
| `0x06` | `IoError` | SD card read/write/rename/delete error |
| `0x07` | `Busy` | Resource busy |
| `0x08` | `NoSession` | Unknown or expired write session ID |
| `0x09` | `OffsetMismatch` | Unexpected byte offset on `WRITE_DATA` (payload carries expected `u64` offset; session stays open) or byte count mismatch on `WRITE_END` (`.tmp` rolled back; no extra payload) |
| `0x0A` | `CrcMismatch` | Full-file CRC32 mismatch at `WRITE_END`; `.tmp` rolled back |
| `0x0B` | `TooLarge` | Chunk exceeds `MAX_CHUNK_BYTES` |

---

## Opcodes

| Opcode | Name | Request Payload | Response Payload (after `status = 0x00`) |
| --- | --- | --- | --- |
| `0x01` | `HELLO` | optional `[flags:1]` (bit 0 = compute `sdUsedBytes`) | `[protoVer:1][maxChunk:2][caps:4][sdTotal:8][sdUsed:8][modelLen:1][model][fwLen:1][fw]` |
| `0x02` | `PING` | `[echo:0..64]` | `[echo]` |
| `0x03` | `STAT` | `[pathLen:2][path]` | `[kind:1 (0=none,1=file,2=dir)][size:8][mtime:4]` |
| `0x04` | `LIST_DIR` | `[cursor:4][maxEntries:2][pathLen:2][path]` | `[hasMore:1][nextCursor:4][count:2]` + `count * ([kind:1][size:8][mtime:4][nameLen:2][name])` |
| `0x05` | `MKDIR` | `[pathLen:2][path]` | empty |
| `0x06` | `DELETE` | `[flags:1 (bit 0=recursive)][pathLen:2][path]` | empty |
| `0x07` | `RENAME` | `[oldLen:2][oldPath][newLen:2][newPath]` | empty |
| `0x08` | `READ_CHUNK` | `[offset:8][maxLen:2][pathLen:2][path]` | `[totalSize:8][eof:1][dataLen:2][data]` |
| `0x09` | `WRITE_BEGIN` | `[expectedSize:8][pathLen:2][path]` | `[sessionId:4][maxChunk:2]` |
| `0x0A` | `WRITE_DATA` | `[sessionId:4][offset:8][chunk]` | `[bytesWritten:8]` |
| `0x0B` | `WRITE_END` | `[sessionId:4][totalBytes:8][crc32:4]` | `[finalSize:8][crc32:4]` |
| `0x0C` | `WRITE_ABORT` | `[sessionId:4]` | empty |
| `0x0D` | `BYE` | empty | empty |

### Atomic Commit & Crash Safety

- `WRITE_BEGIN` creates parent directories if needed and opens `<path>.tmp`.
- `WRITE_DATA` streams sequential chunks to `<path>.tmp` and updates a running
  CRC32.
- `WRITE_END` verifies exact byte count and full-file CRC32, calls `flush()` +
  `close()`, and atomically commits via `Storage.replaceFile("<path>.tmp", "<path>")`.
- On CRC mismatch, `WRITE_ABORT`, `BYE`, user exit, or 15 seconds of mid-write
  inactivity (such as a pulled cable), `<path>.tmp` is closed and deleted,
  leaving any existing file untouched.
- On exit from `UsbSerialTransferActivity`, the Library index is marked dirty if
  any book or directory changed, and all SD-backed stores (`SETTINGS`,
  `APP_STATE`, `APP_CONTROLS`, `RECENT_BOOKS`, `WIFI_STORE`, `OPDS_STORE`,
  `AppRegistry`, and SD fonts) are reloaded if `/.crosspoint/`, `/.crossink/`,
  or `/fonts/` was modified.

---

## ESP32-C3 Serial Port Opening (No-Reset Sequence)

ESP32-C3 USB-Serial/JTAG resets the chip whenever `RTS=1` while `DTR=0`.

- **WebSerial:** Open the port (`port.open({ baudRate: 115200, bufferSize: 16384 })`)
  and set `{ requestToSend: false, dataTerminalReady: true }`.
- **pyserial (`scripts/crossdeck_usb_mount.py`):** Pre-set `dtr = True` and
  `rts = True` before `open()`, then drop `rts = False` first while keeping
  `dtr = True` so `HWCDC` stays connected without passing through `DTR=0, RTS=1`.

---

## Desktop Usage & Hardware Benchmarking

Install `pyserial` once:

```bash
pip install pyserial
```

On the reader, open **File Transfer -> USB Transfer**, plug in a USB-C data
cable, and run:

```bash
# Inspect device info and SD capacity
python3 scripts/crossdeck_usb_mount.py info

# Benchmark sustained USB-C -> SD write and read throughput on your X3/X4
python3 scripts/crossdeck_usb_mount.py bench --size-kb 512

# Copy books or folders directly
python3 scripts/crossdeck_usb_mount.py push ./Dune.epub /Books/Dune.epub
python3 scripts/crossdeck_usb_mount.py ls /Books

# Experimental: expose a loopback-only WebDAV server for WebDAV clients
python3 scripts/crossdeck_usb_mount.py mount --http-port 8089
# macOS Finder: Cmd+K -> http://127.0.0.1:8089/
# Note: WebDAV mounting is experimental. Native Windows Explorer (WebClient)
# blocks plain HTTP WebDAV by default, and macOS Finder emits noisy dotfile
# probes; use Web Studio or the CLI commands above for fastest bulk transfers.
```
