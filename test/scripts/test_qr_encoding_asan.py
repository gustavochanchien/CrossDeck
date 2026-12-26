#!/usr/bin/env python3
"""ASan/UBSan + jsQR decode test over payload lengths 1..3000 (L-26, IMG-01, APP-04, IMG-03, IMG-05).

Requires a local ricmoo/QRCode source directory (auto-discovered from .pio/libdeps/*/QRCode
or passed via --qrcode-dir). Patches a temporary copy via scripts/patch_qrcode.py, compiles a
native C/C++ harness with -fsanitize=address,undefined, sweeps every payload length 0..3000
plus direct overflow calls, and decodes boundary QR matrices with companion-app/vendor/jsQR.js.
"""

from __future__ import annotations

import argparse
import importlib.util
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

REPO = Path(__file__).resolve().parents[2]

HARNESS_CPP = r"""
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "qrcode.h"
#include "util/QrCapacity.h"

static std::string makeByteModePayload(size_t len) {
  // Always starts with lowercase 'a' so ricmoo/QRCode selects MODE_BYTE (worst-case density).
  static constexpr const char* kPrefix = "https://example.com/";
  std::string out;
  out.reserve(len);
  const size_t prefixLen = std::strlen(kPrefix);
  for (size_t i = 0; i < len; ++i) {
    if (i < prefixLen) {
      out.push_back(kPrefix[i]);
    } else {
      out.push_back(static_cast<char>('a' + (i % 26)));
    }
  }
  return out;
}

int main(int argc, char** argv) {
  // 1. Direct overflow guard inside patched qrcode_initBytes()
  {
    std::string over105 = makeByteModePayload(105);
    std::vector<uint8_t> mod(qrcode_getBufferSize(4));
    QRCode qr{};
    // Version 4 byte capacity is 78 bytes: 105 bytes MUST be rejected without overflowing.
    int8_t rc = qrcode_initBytes(&qr, mod.data(), 4, ECC_LOW,
                                 reinterpret_cast<uint8_t*>(over105.data()),
                                 static_cast<uint16_t>(over105.size()));
    assert(rc == -1);
  }
  {
    std::string over395 = makeByteModePayload(395);
    std::vector<uint8_t> mod(qrcode_getBufferSize(10));
    QRCode qr{};
    int8_t rc = qrcode_initBytes(&qr, mod.data(), 10, ECC_LOW,
                                 reinterpret_cast<uint8_t*>(over395.data()),
                                 static_cast<uint16_t>(over395.size()));
    assert(rc == -1);
  }

  // 2. Sweep lengths 0..3000 with selectVersionForBytes()
  assert(QrUtils::selectVersionForBytes(0) == 0);
  for (size_t len = 1; len <= 3000; ++len) {
    const uint8_t version = QrUtils::selectVersionForBytes(len);
    if (len <= QrUtils::MAX_QR_BYTE_CAPACITY) {
      assert(version >= 1 && version <= 40);
      assert(len <= QrUtils::maxBytesForVersion(version));
      if (version > 1) {
        assert(len > QrUtils::maxBytesForVersion(version - 1));
      }
      // Exercise actual encoding under ASan/UBSan at every length up to 1100 and at all v20..v40 boundaries.
      bool encodeNow = (len <= 1100) || (len == QrUtils::maxBytesForVersion(version)) ||
                       (version > 1 && len == static_cast<size_t>(QrUtils::maxBytesForVersion(version - 1)) + 1);
      if (encodeNow) {
        std::string payload = makeByteModePayload(len);
        std::vector<uint8_t> mod(qrcode_getBufferSize(version));
        QRCode qr{};
        int8_t rc = qrcode_initBytes(&qr, mod.data(), version, ECC_LOW,
                                     reinterpret_cast<uint8_t*>(payload.data()),
                                     static_cast<uint16_t>(payload.size()));
        assert(rc == 0);
        assert(qr.version == version);
        assert(qr.size == version * 4 + 17);
      }
    } else {
      assert(version == 0);
    }
  }

  // 3. Emit boundary QR matrices as JSON lines for real jsQR decoding
  if (argc == 2 && std::strcmp(argv[1], "--emit-decode-cases") == 0) {
    static constexpr size_t kCases[] = {
        1, 17, 18, 32, 33, 53, 78, 79, 100, 105, 114, 115,
        230, 256, 271, 272, 344, 395, 396, 512, 520, 521,
        858, 859, 1732, 1733, 2953,
    };
    for (size_t len : kCases) {
      std::string payload = makeByteModePayload(len);
      uint8_t version = QrUtils::selectVersionForBytes(len);
      assert(version >= 1 && version <= 40);
      std::vector<uint8_t> mod(qrcode_getBufferSize(version));
      QRCode qr{};
      int8_t rc = qrcode_initBytes(&qr, mod.data(), version, ECC_LOW,
                                   reinterpret_cast<uint8_t*>(payload.data()),
                                   static_cast<uint16_t>(payload.size()));
      assert(rc == 0);
      std::printf("%zu %u %u %s ", len, static_cast<unsigned>(version), static_cast<unsigned>(qr.size),
                  payload.c_str());
      for (uint8_t y = 0; y < qr.size; ++y) {
        for (uint8_t x = 0; x < qr.size; ++x) {
          std::putchar(qrcode_getModule(&qr, x, y) ? '1' : '0');
        }
      }
      std::putchar('\n');
    }
  }
  return 0;
}
"""

NODE_DECODER = r"""
const fs = require('fs');
const jsQR = require(process.argv[2]);
if (typeof jsQR !== 'function') {
  throw new Error('Could not load jsQR from ' + process.argv[2]);
}

const lines = fs.readFileSync(0, 'utf8').trim().split('\n').filter(Boolean);
let count = 0;
for (const line of lines) {
  const parts = line.split(' ');
  const len = Number(parts[0]);
  const version = Number(parts[1]);
  const size = Number(parts[2]);
  const expected = parts[3];
  const bits = parts[4];
  if (bits.length !== size * size) {
    throw new Error(`Bit count mismatch for len=${len}: ${bits.length} != ${size * size}`);
  }
  const quiet = 4;
  const scale = size > 100 ? 2 : 3;
  const dim = (size + quiet * 2) * scale;
  const rgba = new Uint8ClampedArray(dim * dim * 4);
  rgba.fill(255);
  for (let y = 0; y < size; y++) {
    for (let x = 0; x < size; x++) {
      if (bits[y * size + x] === '1') {
        for (let dy = 0; dy < scale; dy++) {
          for (let dx = 0; dx < scale; dx++) {
            const px = (x + quiet) * scale + dx;
            const py = (y + quiet) * scale + dy;
            const off = (py * dim + px) * 4;
            rgba[off] = 0;
            rgba[off + 1] = 0;
            rgba[off + 2] = 0;
            rgba[off + 3] = 255;
          }
        }
      }
    }
  }
  const decoded = jsQR(rgba, dim, dim, { inversionAttempts: 'dontInvert' });
  if (!decoded || decoded.data !== expected) {
    throw new Error(
      `QR decode failed for len=${len} (v${version}, ${size}x${size}): got ${decoded ? JSON.stringify(decoded.data.slice(0, 40)) : 'null'}`
    );
  }
  count++;
}
console.log(`jsQR decoded ${count}/${count} QR codes (lengths 1..2953, versions 1..40) byte-for-byte!`);
"""


def find_qrcode_dir(explicit: str | None) -> Path | None:
    if explicit:
        p = Path(explicit)
        return p if (p / "src" / "qrcode.c").is_file() else None
    for candidate in sorted(REPO.glob(".pio/libdeps/*/QRCode")):
        if (candidate / "src" / "qrcode.c").is_file():
            return candidate
    return None


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qrcode-dir", default=None)
    parser.add_argument("--cxx", default=None)
    parser.add_argument("--sysroot", default=None)
    args = parser.parse_args()

    qr_dir = find_qrcode_dir(args.qrcode_dir)
    if qr_dir is None:
        print("ERROR: Could not locate ricmoo/QRCode source directory; pass --qrcode-dir", file=sys.stderr)
        return 1

    patch_spec = importlib.util.spec_from_file_location("patch_qrcode", REPO / "scripts" / "patch_qrcode.py")
    assert patch_spec and patch_spec.loader
    patch_mod = importlib.util.module_from_spec(patch_spec)
    patch_spec.loader.exec_module(patch_mod)

    cxx = args.cxx or shutil.which("clang++") or shutil.which("g++") or "/Library/Developer/CommandLineTools/usr/bin/clang++"
    cc = cxx.replace("clang++", "clang").replace("g++", "gcc")

    with tempfile.TemporaryDirectory() as td:
        tmp = Path(td)
        qr_copy = tmp / "QRCode"
        shutil.copytree(qr_dir, qr_copy)
        patch_mod.patch_library(str(qr_copy))

        harness = tmp / "harness.cpp"
        harness.write_text(HARNESS_CPP, encoding="utf-8")

        sysroot_flags = ["-isysroot", args.sysroot] if args.sysroot else []
        qr_obj = tmp / "qrcode.o"
        bin_path = tmp / "qr_test"

        subprocess.run(
            [
                cc,
                *sysroot_flags,
                "-O1",
                "-g",
                "-fsanitize=address,undefined",
                "-fno-sanitize-recover=all",
                "-I",
                str(qr_copy / "src"),
                "-c",
                str(qr_copy / "src" / "qrcode.c"),
                "-o",
                str(qr_obj),
            ],
            check=True,
        )
        subprocess.run(
            [
                cxx,
                *sysroot_flags,
                "-std=gnu++20",
                "-O1",
                "-g",
                "-fsanitize=address,undefined",
                "-fno-sanitize-recover=all",
                "-I",
                str(qr_copy / "src"),
                "-I",
                str(REPO / "src"),
                str(harness),
                str(qr_obj),
                "-o",
                str(bin_path),
            ],
            check=True,
        )

        res = subprocess.run([str(bin_path), "--emit-decode-cases"], capture_output=True, text=True, check=True)
        print("ASan/UBSan QR sweep (lengths 0..3000 + overflow rejection) PASSED")

        node = shutil.which("node") or "/opt/homebrew/bin/node"
        jsqr = REPO / "companion-app" / "vendor" / "jsQR.js"
        decode_script = tmp / "decode.js"
        decode_script.write_text(NODE_DECODER, encoding="utf-8")
        dec = subprocess.run([node, str(decode_script), str(jsqr)], input=res.stdout, text=True, check=True)
        return dec.returncode


if __name__ == "__main__":
    sys.exit(main())
