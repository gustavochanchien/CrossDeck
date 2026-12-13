#!/usr/bin/env python3
"""CrossDeck ESP32-C3 USB-Serial SD Bridge CLI & Loopback WebDAV Virtual Drive.

Speaks the XUSB v1 binary protocol (COBS + IEEE CRC32 + atomic .tmp commits)
implemented by UsbSerialTransferActivity on ESP32-C3 devices (Xteink X3 / X4).

Commands:
  info   [--used]                    Show device info and SD capacity
  ls     [remote_path]               List files and folders on SD
  push   <local_path> [remote_path]  Copy a file or folder recursively to SD
  pull   <remote_path> [local_path]  Copy a file from SD to local disk
  mkdir  <remote_path>               Create directory (with parents)
  rm     [-r] <remote_path>          Delete a file or directory
  mv     <old_path> <new_path>       Rename/move a file or directory
  bench  [--size-kb 512]             Benchmark USB-C write/read throughput to SD
  mount  [--http-port 8089]          Expose SD as a local loopback WebDAV drive
                                     (native Finder / Explorer / Linux / Calibre)
"""

from __future__ import annotations

import argparse
import datetime as dt
import email.utils
import http.server
import os
import posixpath
import socketserver
import struct
import sys
import threading
import time
import urllib.parse
import uuid
import xml.etree.ElementTree as ET
import zlib
from pathlib import Path
from typing import Callable, Optional

FRAME_MAGIC = 0x5558  # 'X', 'U' LE
PROTO_VERSION = 1
RESPONSE_FLAG = 0x80
FRAME_HEADER_BYTES = 8
FRAME_CRC_BYTES = 4
FRAME_OVERHEAD_BYTES = FRAME_HEADER_BYTES + FRAME_CRC_BYTES
MAX_CHUNK_BYTES = 4096
MAX_PAYLOAD_BYTES = MAX_CHUNK_BYTES + 16
MAX_RAW_FRAME_BYTES = FRAME_OVERHEAD_BYTES + MAX_PAYLOAD_BYTES

OP_HELLO = 0x01
OP_PING = 0x02
OP_STAT = 0x03
OP_LIST_DIR = 0x04
OP_MKDIR = 0x05
OP_DELETE = 0x06
OP_RENAME = 0x07
OP_READ_CHUNK = 0x08
OP_WRITE_BEGIN = 0x09
OP_WRITE_DATA = 0x0A
OP_WRITE_END = 0x0B
OP_WRITE_ABORT = 0x0C
OP_BYE = 0x0D

ST_OK = 0x00
ST_BAD_FRAME = 0x01
ST_BAD_CRC = 0x02
ST_UNSUPPORTED = 0x03
ST_INVALID_PATH = 0x04
ST_NOT_FOUND = 0x05
ST_IO_ERROR = 0x06
ST_BUSY = 0x07
ST_NO_SESSION = 0x08
ST_OFFSET_MISMATCH = 0x09
ST_CRC_MISMATCH = 0x0A
ST_TOO_LARGE = 0x0B

STATUS_NAMES = {
    ST_OK: "OK",
    ST_BAD_FRAME: "BAD_FRAME",
    ST_BAD_CRC: "BAD_CRC",
    ST_UNSUPPORTED: "UNSUPPORTED",
    ST_INVALID_PATH: "INVALID_PATH",
    ST_NOT_FOUND: "NOT_FOUND",
    ST_IO_ERROR: "IO_ERROR",
    ST_BUSY: "BUSY",
    ST_NO_SESSION: "NO_SESSION",
    ST_OFFSET_MISMATCH: "OFFSET_MISMATCH",
    ST_CRC_MISMATCH: "CRC_MISMATCH",
    ST_TOO_LARGE: "TOO_LARGE",
}

KIND_NOT_FOUND = 0
KIND_FILE = 1
KIND_DIR = 2

IGNORED_NAMES = {".DS_Store", "Thumbs.db", "desktop.ini"}


class UsbProtocolError(RuntimeError):
    def __init__(self, status: int, message: str = "", extra: bytes = b""):
        super().__init__(message or f"USB error ({STATUS_NAMES.get(status, status)})")
        self.status = status
        self.extra = extra


def crc32_bytes(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def cobs_encode(data: bytes) -> bytes:
    out = bytearray()
    code_idx = 0
    out.append(0)
    code = 1
    for b in data:
        if b == 0:
            out[code_idx] = code
            code = 1
            code_idx = len(out)
            out.append(0)
        else:
            out.append(b)
            code += 1
            if code == 0xFF:
                out[code_idx] = code
                code = 1
                code_idx = len(out)
                out.append(0)
    out[code_idx] = code
    return bytes(out)


def cobs_decode(data: bytes) -> Optional[bytes]:
    if not data:
        return None
    out = bytearray()
    idx = 0
    n = len(data)
    while idx < n:
        code = data[idx]
        if code == 0:
            return None
        idx += 1
        copy_len = code - 1
        if idx + copy_len > n:
            return None
        chunk = data[idx : idx + copy_len]
        if 0 in chunk:
            return None
        out.extend(chunk)
        idx += copy_len
        if code < 0xFF and idx < n:
            out.append(0)
    return bytes(out)


def encode_raw_frame(opcode: int, seq: int, payload: bytes = b"") -> bytes:
    if len(payload) > MAX_PAYLOAD_BYTES:
        raise ValueError(f"Payload too large: {len(payload)}")
    header = struct.pack("<HBBHH", FRAME_MAGIC, PROTO_VERSION, opcode & 0xFF, seq & 0xFFFF, len(payload))
    body = header + payload
    return body + struct.pack("<I", crc32_bytes(body))


def wrap_wire_packet(raw: bytes) -> bytes:
    return b"\x00" + cobs_encode(raw) + b"\x00"


def decode_raw_frame(raw: bytes) -> tuple[bool, int, int, int, bytes]:
    if len(raw) < FRAME_OVERHEAD_BYTES:
        return False, ST_BAD_FRAME, 0, 0, b""
    magic, ver, opcode, seq, plen = struct.unpack_from("<HBBHH", raw, 0)
    if magic != FRAME_MAGIC:
        return False, ST_BAD_FRAME, opcode, seq, b""
    if ver != PROTO_VERSION:
        return False, ST_UNSUPPORTED, opcode, seq, b""
    if plen > MAX_PAYLOAD_BYTES or len(raw) != FRAME_OVERHEAD_BYTES + plen:
        return False, ST_BAD_FRAME, opcode, seq, b""
    expected_crc = struct.unpack_from("<I", raw, FRAME_HEADER_BYTES + plen)[0]
    actual_crc = crc32_bytes(raw[: FRAME_HEADER_BYTES + plen])
    if actual_crc != expected_crc:
        return False, ST_BAD_CRC, opcode, seq, b""
    return True, ST_OK, opcode, seq, raw[FRAME_HEADER_BYTES : FRAME_HEADER_BYTES + plen]


def normalize_remote_path(path: str) -> str:
    raw = (path or "/").replace("\\", "/")
    parts = [p for p in raw.split("/") if p and p != "."]
    for seg in parts:
        if seg == "..":
            raise ValueError(f"Unsafe path traversal in {path!r}")
    return "/" + "/".join(parts)


def fat_mtime_to_timestamp(mtime: int) -> float:
    if not mtime:
        return 0.0
    date = (mtime >> 16) & 0xFFFF
    t = mtime & 0xFFFF
    year = ((date >> 9) & 0x7F) + 1980
    month = max(1, min(12, (date >> 5) & 0x0F))
    day = max(1, min(31, date & 0x1F))
    hour = min(23, (t >> 11) & 0x1F)
    minute = min(59, (t >> 5) & 0x3F)
    second = min(59, (t & 0x1F) * 2)
    try:
        return dt.datetime(year, month, day, hour, minute, second, tzinfo=dt.timezone.utc).timestamp()
    except ValueError:
        return 0.0


def find_esp_port() -> Optional[str]:
    try:
        from serial.tools import list_ports  # type: ignore
    except ImportError as exc:
        raise RuntimeError("pyserial is required (install with: pip install pyserial)") from exc

    ports = list(list_ports.comports())
    # Prefer Espressif USB-Serial/JTAG VID 0x303A
    for p in ports:
        if p.vid == 0x303A:
            return p.device
    for p in ports:
        dev = (p.device or "").lower()
        if "usbmodem" in dev or "ttyacm" in dev or "usbserial" in dev:
            return p.device
    return ports[0].device if ports else None


def open_serial_port(port: str, baud: int = 115200):
    try:
        import serial  # type: ignore
    except ImportError as exc:
        raise RuntimeError("pyserial is required (install with: pip install pyserial)") from exc

    ser = serial.Serial()
    ser.port = port
    ser.baudrate = baud
    ser.timeout = 0.25
    ser.write_timeout = 3.0
    # Match scripts/capture_device_screenshot.py: ESP32-C3 USB-Serial/JTAG resets
    # if RTS=1 while DTR=0. Open with both asserted, then drop RTS first while
    # keeping DTR asserted so HWCDC stays connected without resetting the chip.
    ser.dtr = True
    ser.rts = True
    ser.open()
    ser.rts = False
    ser.reset_input_buffer()
    return ser


class UsbSerialBridgeClient:
    """Thread-safe XUSB v1 client over any stream with read()/write()."""

    def __init__(self, stream, timeout: float = 5.0, max_retries: int = 2):
        self.stream = stream
        self.timeout = timeout
        self.max_retries = max_retries
        self.max_chunk_bytes = MAX_CHUNK_BYTES
        self.device_info: dict = {}
        self._seq = 0
        # Re-entrant lock serializes full multi-frame transactions (write_file,
        # read_file, list_dir, rename, delete) across concurrent WebDAV threads.
        self._lock = threading.RLock()
        self._rx_buf = bytearray()

    def _read_matching_response(self, expected_op: int, expected_seq: int, timeout: float) -> bytes:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            # Consume any complete 0x00-delimited frame already buffered.
            while True:
                sep = self._rx_buf.find(0)
                if sep < 0:
                    break
                encoded = bytes(self._rx_buf[:sep])
                del self._rx_buf[: sep + 1]
                if not encoded:
                    continue
                raw = cobs_decode(encoded)
                if not raw:
                    continue
                ok, st, op, seq, payload = decode_raw_frame(raw)
                if not ok:
                    continue
                if op == expected_op and seq == expected_seq:
                    return payload

            waiting = getattr(self.stream, "in_waiting", 0)
            chunk = self.stream.read(max(1, min(waiting or 1, 4096)))
            if chunk:
                self._rx_buf.extend(chunk)
                if len(self._rx_buf) > MAX_RAW_FRAME_BYTES * 2:
                    # Drop stale noise if no delimiter was seen.
                    self._rx_buf.clear()
        raise TimeoutError(f"Timed out waiting for USB response (opcode 0x{expected_op & 0x7F:02x})")

    def request(self, opcode: int, payload: bytes = b"", timeout: Optional[float] = None, retries: Optional[int] = None) -> bytes:
        eff_timeout = self.timeout if timeout is None else timeout
        eff_retries = self.max_retries if retries is None else retries

        with self._lock:
            last_err: Optional[Exception] = None
            for attempt in range(eff_retries + 1):
                self._seq = (self._seq + 1) & 0xFFFF
                seq = self._seq
                wire = wrap_wire_packet(encode_raw_frame(opcode, seq, payload))
                self.stream.write(wire)
                if hasattr(self.stream, "flush"):
                    self.stream.flush()
                try:
                    resp = self._read_matching_response(opcode | RESPONSE_FLAG, seq, eff_timeout)
                    if not resp:
                        raise UsbProtocolError(ST_BAD_FRAME, "Empty response")
                    status = resp[0]
                    body = resp[1:]
                    if status == ST_OK:
                        return body
                    if status == ST_BAD_CRC and attempt < eff_retries:
                        last_err = UsbProtocolError(status, "CRC error; retrying")
                        continue
                    msg = body.decode("utf-8", errors="replace") if (body and status != ST_OFFSET_MISMATCH) else ""
                    raise UsbProtocolError(status, msg, body)
                except TimeoutError as exc:
                    last_err = exc
                    if attempt >= eff_retries:
                        raise
            raise last_err or RuntimeError("USB request failed")

    def hello(self, include_used: bool = False) -> dict:
        body = self.request(OP_HELLO, bytes([1 if include_used else 0]), timeout=12.0 if include_used else 3.0)
        if len(body) < 25:
            raise RuntimeError("Invalid HELLO response")
        ver, max_chunk, caps, sd_total, sd_used = struct.unpack_from("<BHIQQ", body, 0)
        pos = 23
        model_len = body[pos]
        pos += 1
        model = body[pos : pos + model_len].decode("utf-8", errors="replace")
        pos += model_len
        fw_len = body[pos]
        pos += 1
        fw = body[pos : pos + fw_len].decode("utf-8", errors="replace")
        self.max_chunk_bytes = max(128, min(MAX_CHUNK_BYTES, max_chunk or MAX_CHUNK_BYTES))
        self.device_info = {
            "proto_version": ver,
            "max_chunk_bytes": self.max_chunk_bytes,
            "capabilities": caps,
            "sd_total_bytes": sd_total,
            "sd_used_bytes": None if sd_used == 0xFFFFFFFFFFFFFFFF else sd_used,
            "model": model,
            "firmware": fw,
        }
        return self.device_info

    def ping(self, data: bytes = b"ping") -> bytes:
        return self.request(OP_PING, data)

    def stat(self, path: str) -> dict:
        norm = normalize_remote_path(path)
        pb = norm.encode("utf-8")
        body = self.request(OP_STAT, struct.pack("<H", len(pb)) + pb)
        kind, size, mtime = struct.unpack_from("<BQI", body, 0)
        return {
            "exists": kind != KIND_NOT_FOUND,
            "kind": "directory" if kind == KIND_DIR else "file" if kind == KIND_FILE else None,
            "size": size,
            "mtime": mtime,
            "path": norm,
        }

    def list_dir(self, path: str = "/") -> list[dict]:
        with self._lock:
            norm = normalize_remote_path(path)
            pb = norm.encode("utf-8")
            entries: list[dict] = []
            cursor = 0
            while True:
                req = struct.pack("<IHH", cursor, 0, len(pb)) + pb
                try:
                    body = self.request(OP_LIST_DIR, req)
                except UsbProtocolError as exc:
                    if exc.status == ST_NOT_FOUND:
                        return []
                    raise
                has_more, next_cursor, count = struct.unpack_from("<BIH", body, 0)
                pos = 7
                for _ in range(count):
                    kind, size, mtime, name_len = struct.unpack_from("<BQIH", body, pos)
                    pos += 15
                    name = body[pos : pos + name_len].decode("utf-8", errors="replace")
                    pos += name_len
                    full = f"/{name}" if norm == "/" else f"{norm}/{name}"
                    entries.append({
                        "name": name,
                        "kind": "directory" if kind == KIND_DIR else "file",
                        "size": size,
                        "mtime": mtime,
                        "path": full,
                    })
                if not has_more or next_cursor <= cursor:
                    break
                cursor = next_cursor
            entries.sort(key=lambda e: e["name"].lower())
            return entries

    def mkdir(self, path: str) -> None:
        norm = normalize_remote_path(path)
        if norm == "/":
            return
        pb = norm.encode("utf-8")
        self.request(OP_MKDIR, struct.pack("<H", len(pb)) + pb)

    def delete(self, path: str, recursive: bool = False) -> bool:
        norm = normalize_remote_path(path)
        pb = norm.encode("utf-8")
        try:
            self.request(OP_DELETE, struct.pack("<BH", 1 if recursive else 0, len(pb)) + pb)
            return True
        except UsbProtocolError as exc:
            if exc.status == ST_NOT_FOUND:
                return False
            raise

    def rename(self, old_path: str, new_path: str) -> None:
        old_b = normalize_remote_path(old_path).encode("utf-8")
        new_b = normalize_remote_path(new_path).encode("utf-8")
        req = struct.pack("<H", len(old_b)) + old_b + struct.pack("<H", len(new_b)) + new_b
        self.request(OP_RENAME, req)

    def read_file(self, path: str, on_progress: Optional[Callable[[int, int], None]] = None) -> Optional[bytes]:
        with self._lock:
            norm = normalize_remote_path(path)
            pb = norm.encode("utf-8")
            chunks: list[bytes] = []
            offset = 0
            while True:
                req = struct.pack("<QHH", offset, self.max_chunk_bytes, len(pb)) + pb
                try:
                    body = self.request(OP_READ_CHUNK, req)
                except UsbProtocolError as exc:
                    if exc.status == ST_NOT_FOUND:
                        return None
                    raise
                total_size, eof, dlen = struct.unpack_from("<QBH", body, 0)
                data = body[11 : 11 + dlen]
                if data:
                    chunks.append(data)
                    offset += len(data)
                if on_progress:
                    on_progress(offset, total_size)
                if eof or dlen == 0:
                    break
            return b"".join(chunks)

    def write_file(self, path: str, data: bytes, on_progress: Optional[Callable[[int, int], None]] = None) -> None:
        with self._lock:
            norm = normalize_remote_path(path)
            pb = norm.encode("utf-8")
            begin_body = self.request(OP_WRITE_BEGIN, struct.pack("<QH", len(data), len(pb)) + pb)
            session_id, chunk_limit = struct.unpack_from("<IH", begin_body, 0)
            chunk_limit = max(128, min(self.max_chunk_bytes, chunk_limit or self.max_chunk_bytes))

            offset = 0
            running_crc = 0
            try:
                while offset < len(data):
                    chunk = data[offset : offset + chunk_limit]
                    req = struct.pack("<IQ", session_id, offset) + chunk
                    try:
                        self.request(OP_WRITE_DATA, req, retries=1)
                    except UsbProtocolError as exc:
                        if exc.status == ST_OFFSET_MISMATCH and len(exc.extra) >= 8:
                            dev_offset = struct.unpack_from("<Q", exc.extra, 0)[0]
                            if dev_offset != offset + len(chunk):
                                raise
                        else:
                            raise
                    running_crc = zlib.crc32(chunk, running_crc) & 0xFFFFFFFF
                    offset += len(chunk)
                    if on_progress:
                        on_progress(offset, len(data))

                end_req = struct.pack("<IQI", session_id, len(data), running_crc)
                self.request(OP_WRITE_END, end_req, timeout=10.0, retries=0)
                if len(data) == 0 and on_progress:
                    on_progress(0, 0)
            except Exception:
                try:
                    self.request(OP_WRITE_ABORT, struct.pack("<I", session_id), timeout=1.5, retries=0)
                except Exception:
                    pass
                raise

    def bye(self) -> None:
        try:
            self.request(OP_BYE, b"", timeout=1.2, retries=0)
        except Exception:
            pass

    def close(self) -> None:
        self.bye()
        if hasattr(self.stream, "close"):
            try:
                self.stream.close()
            except Exception:
                pass


# --- Loopback WebDAV Server (Finder / Explorer / Linux / Calibre Virtual Drive) ---


def build_webdav_handler(client: UsbSerialBridgeClient):
    locks: dict[str, str] = {}
    locks_mu = threading.Lock()

    def parse_req_path(raw_path: str) -> str:
        parsed = urllib.parse.urlsplit(raw_path)
        decoded = urllib.parse.unquote(parsed.path)
        return normalize_remote_path(decoded)

    def prop_element_xml(entry: dict) -> ET.Element:
        resp = ET.Element("{DAV:}response")
        href = ET.SubElement(resp, "{DAV:}href")
        quoted = urllib.parse.quote(entry["path"], safe="/")
        if entry["kind"] == "directory" and not quoted.endswith("/"):
            quoted += "/"
        href.text = quoted

        propstat = ET.SubElement(resp, "{DAV:}propstat")
        prop = ET.SubElement(propstat, "{DAV:}prop")

        rtype = ET.SubElement(prop, "{DAV:}resourcetype")
        if entry["kind"] == "directory":
            ET.SubElement(rtype, "{DAV:}collection")
        else:
            clen = ET.SubElement(prop, "{DAV:}getcontentlength")
            clen.text = str(entry.get("size", 0))
            ctype = ET.SubElement(prop, "{DAV:}getcontenttype")
            ctype.text = "application/octet-stream"

        dname = ET.SubElement(prop, "{DAV:}displayname")
        dname.text = entry.get("name") or ("CrossDeck" if entry["path"] == "/" else posixpath.basename(entry["path"]))

        ts = fat_mtime_to_timestamp(entry.get("mtime", 0))
        if ts <= 0:
            ts = time.time()
        lmod = ET.SubElement(prop, "{DAV:}getlastmodified")
        lmod.text = email.utils.formatdate(ts, usegmt=True)

        etag = ET.SubElement(prop, "{DAV:}getetag")
        etag.text = f'"{entry.get("size", 0):x}-{entry.get("mtime", 0):x}"'

        status = ET.SubElement(propstat, "{DAV:}status")
        status.text = "HTTP/1.1 200 OK"
        return resp

    class CrossDeckWebDavHandler(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, fmt: str, *args) -> None:
            sys.stderr.write(f"[webdav] {self.command} {self.path} -> {fmt % args}\n")

        def _send_empty(self, code: int, extra_headers: Optional[dict[str, str]] = None) -> None:
            self.send_response(code)
            self.send_header("Content-Length", "0")
            if extra_headers:
                for k, v in extra_headers.items():
                    self.send_header(k, v)
            self.end_headers()

        def _send_bytes(self, code: int, data: bytes, content_type: str, extra_headers: Optional[dict[str, str]] = None) -> None:
            self.send_response(code)
            self.send_header("Content-Type", content_type)
            self.send_header("Content-Length", str(len(data)))
            if extra_headers:
                for k, v in extra_headers.items():
                    self.send_header(k, v)
            self.end_headers()
            if data and self.command != "HEAD":
                self.wfile.write(data)

        def _read_body(self) -> bytes:
            te = (self.headers.get("Transfer-Encoding") or "").lower()
            if "chunked" in te:
                buf = bytearray()
                while True:
                    line = self.rfile.readline()
                    if not line:
                        break
                    size_str = line.split(b";", 1)[0].strip()
                    chunk_size = int(size_str, 16)
                    if chunk_size == 0:
                        # Consume trailing CRLF
                        while True:
                            trailer = self.rfile.readline()
                            if trailer in (b"", b"\r\n", b"\n"):
                                break
                        break
                    buf.extend(self.rfile.read(chunk_size))
                    self.rfile.read(2)  # CRLF
                return bytes(buf)
            length = int(self.headers.get("Content-Length") or "0")
            return self.rfile.read(length) if length > 0 else b""

        def _handle_bridge_error(self, exc: Exception) -> None:
            if isinstance(exc, UsbProtocolError):
                code = {
                    ST_NOT_FOUND: 404,
                    ST_INVALID_PATH: 400,
                    ST_TOO_LARGE: 413,
                    ST_BUSY: 503,
                }.get(exc.status, 500)
                self._send_empty(code)
            elif isinstance(exc, TimeoutError):
                self._send_empty(504)
            else:
                self._send_empty(500)

        def do_OPTIONS(self) -> None:
            self._send_empty(
                200,
                {
                    "DAV": "1, 2",
                    "MS-Author-Via": "DAV",
                    "Allow": "OPTIONS, GET, HEAD, PUT, DELETE, PROPFIND, PROPPATCH, MKCOL, MOVE, COPY, LOCK, UNLOCK",
                },
            )

        def do_PROPFIND(self) -> None:
            try:
                path = parse_req_path(self.path)
            except ValueError:
                self._send_empty(400)
                return
            _ = self._read_body()
            depth = (self.headers.get("Depth") or "1").strip().lower()

            try:
                st = client.stat(path)
                if not st["exists"]:
                    self._send_empty(404)
                    return

                ET.register_namespace("D", "DAV:")
                ms = ET.Element("{DAV:}multistatus")
                self_entry = {
                    "path": path,
                    "name": "CrossDeck" if path == "/" else posixpath.basename(path),
                    "kind": st["kind"],
                    "size": st["size"],
                    "mtime": st["mtime"],
                }
                ms.append(prop_element_xml(self_entry))

                if st["kind"] == "directory" and depth != "0":
                    for child in client.list_dir(path):
                        ms.append(prop_element_xml(child))

                xml_bytes = b'<?xml version="1.0" encoding="utf-8"?>\n' + ET.tostring(ms, encoding="utf-8")
                self._send_bytes(207, xml_bytes, "application/xml; charset=utf-8")
            except Exception as exc:
                self._handle_bridge_error(exc)

        def do_PROPPATCH(self) -> None:
            _ = self._read_body()
            try:
                path = parse_req_path(self.path)
            except ValueError:
                self._send_empty(400)
                return
            ET.register_namespace("D", "DAV:")
            ms = ET.Element("{DAV:}multistatus")
            resp = ET.SubElement(ms, "{DAV:}response")
            ET.SubElement(resp, "{DAV:}href").text = urllib.parse.quote(path, safe="/")
            ps = ET.SubElement(resp, "{DAV:}propstat")
            ET.SubElement(ps, "{DAV:}prop")
            ET.SubElement(ps, "{DAV:}status").text = "HTTP/1.1 200 OK"
            xml_bytes = b'<?xml version="1.0" encoding="utf-8"?>\n' + ET.tostring(ms, encoding="utf-8")
            self._send_bytes(207, xml_bytes, "application/xml; charset=utf-8")

        def do_HEAD(self) -> None:
            try:
                path = parse_req_path(self.path)
            except ValueError:
                self._send_empty(400)
                return
            try:
                st = client.stat(path)
            except Exception as exc:
                self._handle_bridge_error(exc)
                return
            if not st["exists"]:
                self._send_empty(404)
                return
            headers = {
                "Accept-Ranges": "bytes",
                "ETag": f'"{st["size"]:x}-{st["mtime"]:x}"',
            }
            if st["kind"] == "directory":
                self._send_bytes(200, b"", "text/plain; charset=utf-8", headers)
            else:
                self.send_response(200)
                self.send_header("Content-Type", "application/octet-stream")
                self.send_header("Content-Length", str(st["size"]))
                for k, v in headers.items():
                    self.send_header(k, v)
                self.end_headers()

        def do_GET(self) -> None:
            try:
                path = parse_req_path(self.path)
            except ValueError:
                self._send_empty(400)
                return
            try:
                st = client.stat(path)
                if not st["exists"]:
                    self._send_empty(404)
                    return
                if st["kind"] == "directory":
                    entries = client.list_dir(path)
                    lines = [f"{e['name']}{'/' if e['kind'] == 'directory' else ''}\t{e['size']}" for e in entries]
                    self._send_bytes(200, ("\n".join(lines) + "\n").encode("utf-8"), "text/plain; charset=utf-8")
                    return

                data = client.read_file(path)
            except Exception as exc:
                self._handle_bridge_error(exc)
                return
            if data is None:
                self._send_empty(404)
                return
            range_hdr = self.headers.get("Range")
            if range_hdr and range_hdr.startswith("bytes="):
                spec = range_hdr[6:].split(",", 1)[0].strip()
                total = len(data)
                if "-" in spec and total > 0:
                    s_start, s_end = spec.split("-", 1)
                    try:
                        if not s_start and s_end:
                            # RFC 9110 §14.1.2 suffix byte-range: last N bytes
                            suffix = int(s_end)
                            if suffix <= 0:
                                self._send_empty(416, {"Content-Range": f"bytes */{total}"})
                                return
                            start = max(0, total - suffix)
                            end = total - 1
                        elif s_start:
                            start = int(s_start)
                            end = int(s_end) if s_end else total - 1
                            end = min(end, total - 1)
                        else:
                            self._send_empty(416, {"Content-Range": f"bytes */{total}"})
                            return
                    except ValueError:
                        self._send_empty(416, {"Content-Range": f"bytes */{total}"})
                        return
                    if 0 <= start <= end < total:
                        part = data[start : end + 1]
                        self._send_bytes(
                            206,
                            part,
                            "application/octet-stream",
                            {
                                "Accept-Ranges": "bytes",
                                "Content-Range": f"bytes {start}-{end}/{total}",
                            },
                        )
                        return
                    self._send_empty(416, {"Content-Range": f"bytes */{total}"})
                    return
            self._send_bytes(200, data, "application/octet-stream", {"Accept-Ranges": "bytes"})

        def do_PUT(self) -> None:
            try:
                path = parse_req_path(self.path)
            except ValueError:
                self._send_empty(400)
                return
            if path == "/":
                self._send_empty(405)
                return
            body = self._read_body()
            try:
                with client._lock:
                    st = client.stat(path)
                    if st["exists"] and st["kind"] == "directory":
                        self._send_empty(405)
                        return
                    client.write_file(path, body)
                self._send_empty(204 if st["exists"] else 201)
            except Exception as exc:
                self._handle_bridge_error(exc)

        def do_MKCOL(self) -> None:
            _ = self._read_body()
            try:
                path = parse_req_path(self.path)
            except ValueError:
                self._send_empty(400)
                return
            try:
                with client._lock:
                    if client.stat(path)["exists"]:
                        self._send_empty(405)
                        return
                    client.mkdir(path)
                self._send_empty(201)
            except Exception as exc:
                self._handle_bridge_error(exc)

        def do_DELETE(self) -> None:
            try:
                path = parse_req_path(self.path)
            except ValueError:
                self._send_empty(400)
                return
            if path == "/":
                self._send_empty(403)
                return
            try:
                deleted = client.delete(path, recursive=True)
                self._send_empty(204 if deleted else 404)
            except Exception as exc:
                self._handle_bridge_error(exc)

        def do_MOVE(self) -> None:
            dest_hdr = self.headers.get("Destination") or ""
            try:
                src = parse_req_path(self.path)
                dst = parse_req_path(dest_hdr)
            except ValueError:
                self._send_empty(400)
                return
            if src == "/" or dst == "/":
                self._send_empty(403)
                return
            if src == dst:
                self._send_empty(204)
                return
            if dst.lower().startswith(src.lower() + "/"):
                self._send_empty(409)
                return

            overwrite = (self.headers.get("Overwrite") or "T").upper() != "F"
            try:
                with client._lock:
                    src_stat = client.stat(src)
                    if not src_stat["exists"]:
                        self._send_empty(404)
                        return

                    # Case-only FAT32 rename (e.g. /Books/dune.epub -> /Books/Dune.epub):
                    # never delete dst (it aliases src on case-insensitive FAT32); hop via
                    # a unique sibling temp name instead.
                    if src.lower() == dst.lower():
                        parent = posixpath.dirname(src)
                        tmp_name = f".xusb_mv_{uuid.uuid4().hex[:8]}"
                        tmp_path = f"/{tmp_name}" if parent == "/" else f"{parent}/{tmp_name}"
                        client.rename(src, tmp_path)
                        try:
                            client.rename(tmp_path, dst)
                        except Exception:
                            try:
                                client.rename(tmp_path, src)
                            except Exception:
                                pass
                            raise
                        self._send_empty(204)
                        return

                    dst_stat = client.stat(dst)
                    if dst_stat["exists"]:
                        if not overwrite:
                            self._send_empty(412)
                            return
                        client.delete(dst, recursive=True)
                    client.rename(src, dst)
                self._send_empty(204 if dst_stat["exists"] else 201)
            except Exception as exc:
                self._handle_bridge_error(exc)

        def do_COPY(self) -> None:
            dest_hdr = self.headers.get("Destination") or ""
            try:
                src = parse_req_path(self.path)
                dst = parse_req_path(dest_hdr)
            except ValueError:
                self._send_empty(400)
                return
            if src == "/" or dst == "/":
                self._send_empty(403)
                return
            try:
                with client._lock:
                    src_stat = client.stat(src)
                    if not src_stat["exists"]:
                        self._send_empty(404)
                        return
                    if src_stat["kind"] != "file":
                        self._send_empty(501)
                        return
                    data = client.read_file(src)
                    if data is None:
                        self._send_empty(404)
                        return
                    existed = client.stat(dst)["exists"]
                    client.write_file(dst, data)
                self._send_empty(204 if existed else 201)
            except Exception as exc:
                self._handle_bridge_error(exc)

        def do_LOCK(self) -> None:
            _ = self._read_body()
            try:
                path = parse_req_path(self.path)
            except ValueError:
                self._send_empty(400)
                return
            token = f"urn:uuid:{uuid.uuid4()}"
            with locks_mu:
                locks[path] = token
            xml = (
                '<?xml version="1.0" encoding="utf-8"?>'
                '<D:prop xmlns:D="DAV:"><D:lockdiscovery><D:activelock>'
                "<D:locktype><D:write/></D:locktype><D:lockscope><D:exclusive/></D:lockscope>"
                "<D:depth>infinity</D:depth><D:timeout>Second-600</D:timeout>"
                f"<D:locktoken><D:href>{token}</D:href></D:locktoken>"
                "</D:activelock></D:lockdiscovery></D:prop>"
            ).encode("utf-8")
            self._send_bytes(200, xml, "application/xml; charset=utf-8", {"Lock-Token": f"<{token}>"})

        def do_UNLOCK(self) -> None:
            try:
                path = parse_req_path(self.path)
            except ValueError:
                self._send_empty(400)
                return
            with locks_mu:
                locks.pop(path, None)
            self._send_empty(204)

    return CrossDeckWebDavHandler


class LoopbackWebDavServer(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    allow_reuse_address = True


def start_webdav_server(client: UsbSerialBridgeClient, host: str = "127.0.0.1", port: int = 8089) -> LoopbackWebDavServer:
    if host not in ("127.0.0.1", "localhost", "::1"):
        raise ValueError("Refusing to bind CrossDeck USB WebDAV bridge to non-loopback address.")
    return LoopbackWebDavServer((host, port), build_webdav_handler(client))


# --- CLI Subcommands ---


def format_size(n: int) -> str:
    if n >= 1024 * 1024 * 1024:
        return f"{n / (1024 ** 3):.2f} GB"
    if n >= 1024 * 1024:
        return f"{n / (1024 ** 2):.2f} MB"
    if n >= 1024:
        return f"{n / 1024:.1f} KB"
    return f"{n} B"


def cmd_push(client: UsbSerialBridgeClient, local_path: Path, remote_dest: str, dest_is_dir_hint: bool = False) -> None:
    if local_path.is_file():
        wants_dir = dest_is_dir_hint or remote_dest.endswith("/") or remote_dest.endswith("\\")
        dst = normalize_remote_path(remote_dest)
        st = client.stat(dst)
        if wants_dir or (st["exists"] and st["kind"] == "directory"):
            if not st["exists"] and dst != "/":
                client.mkdir(dst)
            dst = f"/{local_path.name}" if dst == "/" else f"{dst}/{local_path.name}"
        data = local_path.read_bytes()
        t0 = time.monotonic()
        client.write_file(dst, data)
        dt_s = max(0.001, time.monotonic() - t0)
        print(f"PUSH {local_path} -> {dst} ({format_size(len(data))}, {len(data) / 1024 / dt_s:.1f} KB/s)")
        return

    if local_path.is_dir():
        base_remote = normalize_remote_path(remote_dest)
        target_root = f"/{local_path.name}" if base_remote == "/" else f"{base_remote}/{local_path.name}"
        files = [p for p in sorted(local_path.rglob("*")) if p.is_file() and p.name not in IGNORED_NAMES and not p.name.startswith("._")]
        total_bytes = 0
        t0 = time.monotonic()
        for src in files:
            rel = src.relative_to(local_path).as_posix()
            dst = f"{target_root}/{rel}"
            data = src.read_bytes()
            client.write_file(dst, data)
            total_bytes += len(data)
            print(f"  -> {dst} ({format_size(len(data))})")
        dt_s = max(0.001, time.monotonic() - t0)
        print(f"Pushed {len(files)} files ({format_size(total_bytes)}, {total_bytes / 1024 / dt_s:.1f} KB/s)")
        return

    raise FileNotFoundError(f"Local path not found: {local_path}")


def cmd_bench(client: UsbSerialBridgeClient, size_kb: int, remote_path: str) -> None:
    payload = os.urandom(size_kb * 1024)
    print(f"Benchmarking {size_kb} KB over USB-C -> {remote_path} ...")
    t0 = time.monotonic()
    client.write_file(remote_path, payload)
    write_s = max(0.001, time.monotonic() - t0)

    t1 = time.monotonic()
    readback = client.read_file(remote_path)
    read_s = max(0.001, time.monotonic() - t1)

    client.delete(remote_path, recursive=False)
    if readback != payload:
        raise RuntimeError("Benchmark read-back verification FAILED!")

    print(f"  Write: {size_kb / write_s:.1f} KB/s ({write_s:.2f} s)")
    print(f"  Read:  {size_kb / read_s:.1f} KB/s ({read_s:.2f} s)")
    print("  Integrity: OK (exact byte + CRC32 match)")


def main(argv: Optional[list[str]] = None) -> int:
    parser = argparse.ArgumentParser(description="CrossDeck ESP32-C3 USB-Serial SD Bridge & Virtual Drive")
    parser.add_argument("--port", help="Serial port (auto-detected if omitted)")
    parser.add_argument("--baud", type=int, default=115200, help="Baud rate (default: 115200)")

    sub = parser.add_subparsers(dest="command", required=True)

    p_info = sub.add_parser("info", help="Show device info and SD capacity")
    p_info.add_argument("--used", action="store_true", help="Compute SD used space (triggers FAT scan)")

    p_ls = sub.add_parser("ls", help="List files on SD")
    p_ls.add_argument("path", nargs="?", default="/")

    p_push = sub.add_parser("push", help="Copy a local file or directory to SD")
    p_push.add_argument("local_path")
    p_push.add_argument("remote_path", nargs="?", default=None)

    p_pull = sub.add_parser("pull", help="Copy a file from SD to local disk")
    p_pull.add_argument("remote_path")
    p_pull.add_argument("local_path", nargs="?")

    p_mkdir = sub.add_parser("mkdir", help="Create directory on SD")
    p_mkdir.add_argument("path")

    p_rm = sub.add_parser("rm", help="Delete file or directory on SD")
    p_rm.add_argument("-r", "--recursive", action="store_true")
    p_rm.add_argument("path")

    p_mv = sub.add_parser("mv", help="Rename/move file or directory on SD")
    p_mv.add_argument("old_path")
    p_mv.add_argument("new_path")

    p_bench = sub.add_parser("bench", help="Benchmark sustained USB-C write/read throughput")
    p_bench.add_argument("--size-kb", type=int, default=512)
    p_bench.add_argument("--path", default="/.crosspoint/_usb_bench.bin")

    p_mount = sub.add_parser("mount", help="Start local loopback WebDAV virtual drive")
    p_mount.add_argument("--host", default="127.0.0.1")
    p_mount.add_argument("--http-port", type=int, default=8089)

    args = parser.parse_args(argv)
    port = args.port or find_esp_port()
    if not port:
        print("Error: No USB serial port found. Check your USB-C data cable and pass --port.", file=sys.stderr)
        return 1

    ser = open_serial_port(port, args.baud)
    client = UsbSerialBridgeClient(ser)
    try:
        info = client.hello(include_used=getattr(args, "used", False))
        if args.command == "info":
            print(f"Device:    {info['model']} (fw {info['firmware']})")
            print(f"Protocol:  XUSB v{info['proto_version']} (max chunk {info['max_chunk_bytes']} B)")
            print(f"SD Total:  {format_size(info['sd_total_bytes'])}")
            if info["sd_used_bytes"] is not None:
                free = max(0, info["sd_total_bytes"] - info["sd_used_bytes"])
                print(f"SD Used:   {format_size(info['sd_used_bytes'])} ({format_size(free)} free)")
        elif args.command == "ls":
            for e in client.list_dir(args.path):
                suffix = "/" if e["kind"] == "directory" else ""
                size_col = "<DIR>" if e["kind"] == "directory" else format_size(e["size"])
                print(f"{size_col:>10}  {e['name']}{suffix}")
        elif args.command == "push":
            if args.remote_path is None:
                cmd_push(client, Path(args.local_path), "/Books", dest_is_dir_hint=True)
            else:
                cmd_push(client, Path(args.local_path), args.remote_path, dest_is_dir_hint=False)
        elif args.command == "pull":
            remote = normalize_remote_path(args.remote_path)
            dst = Path(args.local_path or posixpath.basename(remote))
            t0 = time.monotonic()
            data = client.read_file(remote)
            if data is None:
                print(f"Not found: {remote}", file=sys.stderr)
                return 1
            dst.write_bytes(data)
            dt_s = max(0.001, time.monotonic() - t0)
            print(f"PULL {remote} -> {dst} ({format_size(len(data))}, {len(data) / 1024 / dt_s:.1f} KB/s)")
        elif args.command == "mkdir":
            client.mkdir(args.path)
            print(f"Created {normalize_remote_path(args.path)}")
        elif args.command == "rm":
            ok = client.delete(args.path, recursive=args.recursive)
            if not ok:
                print(f"Not found: {args.path}", file=sys.stderr)
                return 1
            print(f"Deleted {normalize_remote_path(args.path)}")
        elif args.command == "mv":
            client.rename(args.old_path, args.new_path)
            print(f"Moved {normalize_remote_path(args.old_path)} -> {normalize_remote_path(args.new_path)}")
        elif args.command == "bench":
            cmd_bench(client, max(4, args.size_kb), args.path)
        elif args.command == "mount":
            server = start_webdav_server(client, host=args.host, port=args.http_port)
            url = f"http://{args.host}:{args.http_port}/"
            print(f"CrossDeck Virtual Drive active for {info['model']} (fw {info['firmware']})")
            print(f"  Loopback WebDAV URL: {url}")
            print(f"  macOS Finder:        Cmd+K -> {url}")
            print(f"  Windows Explorer:    Map Network Drive -> {url}")
            print(f"  Linux (GIO):         gio mount dav://{args.host}:{args.http_port}/")
            print("  Calibre:             Connect/share -> Connect to folder (select mounted volume)")
            print("Press Ctrl+C to unmount and disconnect cleanly.")
            try:
                server.serve_forever()
            except KeyboardInterrupt:
                print("\nStopping CrossDeck Virtual Drive...")
            finally:
                server.server_close()
    finally:
        client.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
