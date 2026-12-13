#!/usr/bin/env python3
"""Capture a CrossDeck device's framebuffer over USB serial and save it as PNG.

Talks to the firmware's serial hooks (src/main.cpp):
  CMD:SCREENSHOT        -> "SCREENSHOT_START:<bytes>\n" + raw 1-bit framebuffer + "SCREENSHOT_END\n"
  CMD:KEY <name>        -> one remote click (CONFIRM, BACK, HOME, NEXT, PREV, ALTNEXT, ALTPREV);
                           needs a build with CROSSPOINT_SERIAL_TEST_HOOKS (env:default has it)

The panel geometry is inferred from the dump size (X4: 800x480, X3: 792x528)
or given with --size. The framebuffer is in the panel's native landscape
layout, 1 bit per pixel, MSB first, 1 = white; --rotate turns it upright
(270, the default, matches portrait UI).

Only needs pyserial, which PlatformIO's own Python already ships:
  ~/.platformio/penv/bin/python scripts/capture_device_screenshot.py -o shot.png
  ~/.platformio/penv/bin/python scripts/capture_device_screenshot.py --pre "KEY NEXT" --settle 1.5 -o next.png
  ~/.platformio/penv/bin/python scripts/capture_device_screenshot.py --log 10     # just print 10 s of logs
"""

from __future__ import annotations

import argparse
import glob
import struct
import sys
import time
import zlib

# Framebuffer byte count -> native (width, height). Width is the panel's long side.
KNOWN_GEOMETRIES = {
    800 * 480 // 8: (800, 480),  # Xteink X4 and other 800x480 panels
    792 * 528 // 8: (792, 528),  # Xteink X3
}


def find_port() -> str:
    ports = sorted(glob.glob("/dev/cu.usbmodem*") + glob.glob("/dev/ttyACM*"))
    if not ports:
        sys.exit("No device port found (is it plugged in and awake?). Pass --port.")
    return ports[0]


def open_port(port: str, baud: int):
    import serial  # pyserial

    ser = serial.Serial()
    ser.port = port
    ser.baudrate = baud
    ser.timeout = 0.2
    # ESP32-C3/S3 USB-Serial/JTAG resets the chip while RTS is asserted with
    # DTR released. pyserial applies DTR before RTS after open(), so asking
    # for both released up front passes through exactly that state and reboots
    # the device. Open with both asserted, then drop RTS before DTR.
    ser.dtr = True
    ser.rts = True
    ser.open()
    ser.rts = False
    ser.dtr = False
    return ser


def send(ser, command: str) -> None:
    ser.write(f"CMD:{command}\n".encode())
    ser.flush()


def pump_logs(ser, seconds: float, echo: bool) -> list[str]:
    """Read text lines for `seconds`, optionally echoing them."""
    lines: list[str] = []
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        raw = ser.readline()
        if not raw:
            continue
        line = raw.decode("utf-8", "replace").rstrip("\r\n")
        lines.append(line)
        if echo:
            print(line)
    return lines


def read_screenshot(ser, timeout: float) -> bytes:
    send(ser, "SCREENSHOT")
    deadline = time.monotonic() + timeout
    size = None
    while time.monotonic() < deadline:
        raw = ser.readline()
        if raw.startswith(b"SCREENSHOT_START:"):
            size = int(raw.split(b":", 1)[1].strip())
            break
    if size is None:
        sys.exit("Device did not answer CMD:SCREENSHOT (wrong port, or firmware without serial hooks?)")
    data = bytearray()
    while len(data) < size and time.monotonic() < deadline:
        data += ser.read(size - len(data))
    if len(data) != size:
        sys.exit(f"Short screenshot: got {len(data)} of {size} bytes")
    return bytes(data)


def unpack(fb: bytes, width: int, height: int) -> list[bytearray]:
    """1-bit packed rows (1 = white) -> rows of 8-bit gray (255 = white)."""
    row_bytes = width // 8
    rows = []
    for y in range(height):
        row = bytearray(width)
        base = y * row_bytes
        for x in range(width):
            if (fb[base + (x >> 3)] >> (7 - (x & 7))) & 1:
                row[x] = 255
        rows.append(row)
    return rows


def rotate(rows: list[bytearray], degrees: int) -> list[bytearray]:
    """Rotate counter-clockwise by 0/90/180/270 degrees (PIL's convention)."""
    h = len(rows)
    w = len(rows[0]) if rows else 0
    if degrees == 0:
        return rows
    if degrees == 180:
        return [bytearray(reversed(r)) for r in reversed(rows)]
    if degrees == 90:  # counter-clockwise: new (x', y') = (y, w-1-x)
        return [bytearray(rows[y][w - 1 - x] for y in range(h)) for x in range(w)]
    if degrees == 270:  # clockwise
        return [bytearray(rows[h - 1 - y][x] for y in range(h)) for x in range(w)]
    raise ValueError("rotation must be 0, 90, 180 or 270")


def write_png(path: str, rows: list[bytearray]) -> None:
    height = len(rows)
    width = len(rows[0]) if rows else 0

    def chunk(tag: bytes, payload: bytes) -> bytes:
        return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", zlib.crc32(tag + payload))

    raw = b"".join(b"\x00" + bytes(r) for r in rows)  # filter type 0 per row
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0)  # 8-bit grayscale
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        f.write(chunk(b"IHDR", ihdr))
        f.write(chunk(b"IDAT", zlib.compress(raw, 9)))
        f.write(chunk(b"IEND", b""))


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", help="serial port (default: first /dev/cu.usbmodem* or /dev/ttyACM*)")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("-o", "--output", default="screenshot.png", help="PNG path (default: screenshot.png)")
    ap.add_argument("--rotate", type=int, default=270, choices=(0, 90, 180, 270),
                    help="counter-clockwise rotation applied to the native landscape buffer (default 270 = portrait)")
    ap.add_argument("--size", help="native WIDTHxHEIGHT when the dump size is not a known panel")
    ap.add_argument("--pre", action="append", default=[],
                    help='serial command to send first, without "CMD:" (repeatable), e.g. --pre "KEY NEXT"')
    ap.add_argument("--settle", type=float, default=1.0, help="seconds to wait after each --pre command")
    ap.add_argument("--log", type=float, metavar="SECONDS",
                    help="only print device logs for SECONDS (after any --pre commands); no screenshot")
    ap.add_argument("--timeout", type=float, default=15.0)
    ap.add_argument("--quiet", action="store_true", help="do not echo device logs")
    args = ap.parse_args()

    ser = open_port(args.port or find_port(), args.baud)
    try:
        for command in args.pre:
            send(ser, command)
            pump_logs(ser, args.settle, echo=not args.quiet)
        if args.log is not None:
            pump_logs(ser, args.log, echo=True)
            return
        fb = read_screenshot(ser, args.timeout)
    finally:
        ser.close()

    if args.size:
        width, height = (int(v) for v in args.size.lower().split("x"))
        if width * height // 8 != len(fb):
            sys.exit(f"--size {args.size} needs {width * height // 8} bytes, device sent {len(fb)}")
    elif len(fb) in KNOWN_GEOMETRIES:
        width, height = KNOWN_GEOMETRIES[len(fb)]
    else:
        sys.exit(f"Unknown framebuffer size {len(fb)} bytes; pass --size WIDTHxHEIGHT")

    write_png(args.output, rotate(unpack(fb, width, height), args.rotate))
    print(f"Saved {args.output} ({width}x{height} native, rotated {args.rotate})")


if __name__ == "__main__":
    main()
