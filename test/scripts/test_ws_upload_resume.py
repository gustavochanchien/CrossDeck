#!/usr/bin/env python3
"""Host ASan/UBSan + cross-language parity tests for #62 Resumable Wi-Fi Uploads."""

import os
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def run_node_crc_parity() -> None:
    vectors = [
        b"",
        b"123456789",
        bytes((i * 37 + 13) & 0xFF for i in range(4096)),
        bytes((i * 73 + 5) & 0xFF for i in range(10000)),
    ]
    expected = [f"{zlib.crc32(v[:4096]) & 0xFFFFFFFF:08x}" for v in vectors]
    js = r"""
import assert from 'node:assert/strict';
import { computePrefixCrc32Hex } from './companion-app/uploader.js';

const expected = JSON.parse(process.argv[1]);
const vectors = [
  new Uint8Array(0),
  new TextEncoder().encode('123456789'),
  Uint8Array.from({ length: 4096 }, (_, i) => (i * 37 + 13) & 0xff),
  Uint8Array.from({ length: 10000 }, (_, i) => (i * 73 + 5) & 0xff),
];
for (let i = 0; i < vectors.length; i++) {
  const got = computePrefixCrc32Hex(vectors[i]);
  assert.equal(got, expected[i], `CRC32 mismatch on vector ${i}: got ${got}, expected ${expected[i]}`);
}
console.log('JS CRC32 prefix parity PASSED (4 vectors)');
"""
    import json

    res = subprocess.run(
        ["node", "--input-type=module", "-e", js, json.dumps(expected)],
        cwd=ROOT,
        capture_output=True,
        text=True,
        check=False,
    )
    if res.returncode != 0:
        sys.stderr.write(res.stdout + res.stderr)
        sys.exit(res.returncode)
    print(res.stdout.strip())


def run_cpp_harness() -> None:
    vec4k = bytes((i * 37 + 13) & 0xFF for i in range(4096))
    crc_4k = zlib.crc32(vec4k) & 0xFFFFFFFF
    crc_123456789 = zlib.crc32(b"123456789") & 0xFFFFFFFF
    assert crc_123456789 == 0xCBF43926

    harness = f"""
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "network/WsUploadProtocol.h"

int main() {{
  // 1. CRC32 parity with standard IEEE 802.3 & Python zlib.crc32
  {{
    const char* sample = "123456789";
    const uint32_t c = wsupload::crc32Buffer(reinterpret_cast<const uint8_t*>(sample), 9);
    assert(c == 0xCBF43926U);

    std::vector<uint8_t> buf(4096);
    for (size_t i = 0; i < buf.size(); ++i) buf[i] = static_cast<uint8_t>((i * 37 + 13) & 0xFF);
    assert(wsupload::crc32Buffer(buf.data(), buf.size()) == 0x{crc_4k:08X}U);
    assert(wsupload::crc32Buffer(nullptr, 0) == 0x00000000U);
  }}

  // 2. START control message parsing
  {{
    wsupload::ControlRequest req;
    const std::string ok = "START:manga.xtch:10485760:/Books/Manga";
    assert(wsupload::parseControlMessage(ok.data(), ok.size(), req));
    assert(!req.isResume);
    assert(req.filename == "manga.xtch");
    assert(req.totalSize == 10485760U);
    assert(req.path == "/Books/Manga");
    assert(!req.hasPrefixCrc);

    // Zero-byte upload allowed
    const std::string zero = "START:empty.txt:0:/";
    assert(wsupload::parseControlMessage(zero.data(), zero.size(), req));
    assert(req.totalSize == 0);

    // Reject bad formats, negative sizes, overflow, NUL bytes, empty filename
    const char* bads[] = {{
        "START::100:/",
        "START:a.epub:-5:/",
        "START:a.epub:abc:/",
        "START:a.epub:999999999999:/",
        "START:a.epub:100",
        "HELLO:a.epub:100:/",
    }};
    for (const char* b : bads) {{
      assert(!wsupload::parseControlMessage(b, std::strlen(b), req));
    }}
    std::string nulMsg = "START:a.epub:10:/";
    nulMsg.push_back('\\0');
    assert(!wsupload::parseControlMessage(nulMsg.data(), nulMsg.size(), req));
  }}

  // 3. RESUME control message parsing (including colons in path & hex validation)
  {{
    wsupload::ControlRequest req;
    const std::string ok = "RESUME:vol1.xtch:20971520:/Manga/Series:1:cbf43926";
    assert(wsupload::parseControlMessage(ok.data(), ok.size(), req));
    assert(req.isResume);
    assert(req.filename == "vol1.xtch");
    assert(req.totalSize == 20971520U);
    assert(req.path == "/Manga/Series:1");
    assert(req.hasPrefixCrc);
    assert(req.prefixCrc32 == 0xCBF43926U);

    // Uppercase hex accepted
    const std::string upper = "RESUME:a.epub:8192:/Books:DEADBEEF";
    assert(wsupload::parseControlMessage(upper.data(), upper.size(), req));
    assert(req.prefixCrc32 == 0xDEADBEEFU);

    // Missing or malformed CRC rejected
    const char* bads[] = {{
        "RESUME:a.epub:8192:/Books",
        "RESUME:a.epub:8192:/Books:1234",
        "RESUME:a.epub:8192:/Books:1234567G",
        "RESUME:a.epub:8192:/Books:123456789",
    }};
    for (const char* b : bads) {{
      assert(!wsupload::parseControlMessage(b, std::strlen(b), req));
    }}
  }}

  // 4. evaluateResume: valid partial, prefix mismatch, too-short partial, oversized partial, read error
  {{
    std::vector<uint8_t> part(12000);
    for (size_t i = 0; i < part.size(); ++i) part[i] = static_cast<uint8_t>((i * 37 + 13) & 0xFF);
    const uint32_t goodCrc = wsupload::crc32Buffer(part.data(), wsupload::PREFIX_CRC_BYTES);

    auto makeReader = [&](const std::vector<uint8_t>& src, size_t limit = SIZE_MAX) {{
      size_t pos = 0;
      return [src, limit, pos](uint8_t* dst, size_t n) mutable -> int {{
        const size_t avail = std::min(src.size(), limit);
        if (pos >= avail) return 0;
        const size_t take = std::min(n, avail - pos);
        std::memcpy(dst, src.data() + pos, take);
        pos += take;
        return static_cast<int>(take);
      }};
    }};

    // Happy path: 12000 / 24000 bytes with matching prefix CRC
    const auto dOk = wsupload::evaluateResume(part.size(), 24000, goodCrc, makeReader(part));
    assert(dOk.canResume);
    assert(dOk.offset == 12000);

    // Prefix CRC mismatch -> restart from 0
    const auto dBadCrc = wsupload::evaluateResume(part.size(), 24000, goodCrc ^ 1U, makeReader(part));
    assert(!dBadCrc.canResume);
    assert(dBadCrc.offset == 0);

    // Corrupted byte inside first 4 KB -> restart from 0
    auto corrupt = part;
    corrupt[2048] ^= 0xFF;
    const auto dCorrupt = wsupload::evaluateResume(corrupt.size(), 24000, goodCrc, makeReader(corrupt));
    assert(!dCorrupt.canResume);
    assert(dCorrupt.offset == 0);

    // Partial < 4 KB -> restart cleanly from 0
    const auto dShort = wsupload::evaluateResume(2048, 24000, goodCrc, makeReader(part, 2048));
    assert(!dShort.canResume);
    assert(dShort.offset == 0);

    // Partial >= totalSize -> restart from 0
    const auto dOver = wsupload::evaluateResume(24000, 24000, goodCrc, makeReader(part));
    assert(!dOver.canResume);
    const auto dBigger = wsupload::evaluateResume(30000, 24000, goodCrc, makeReader(part));
    assert(!dBigger.canResume);

    // Read error mid-prefix -> restart from 0
    const auto dReadErr = wsupload::evaluateResume(part.size(), 24000, goodCrc, makeReader(part, 1024));
    assert(!dReadErr.canResume);
  }}

  // 5. Idle auto-exit timer (including unsigned wrap-around & active transfer guard)
  {{
    assert(!wsupload::shouldAutoExitIdle(100000UL, 0UL, false, 300000UL));
    assert(wsupload::shouldAutoExitIdle(300000UL, 0UL, false, 300000UL));
    // Active transfer blocks exit even past timeout
    assert(!wsupload::shouldAutoExitIdle(900000UL, 0UL, true, 300000UL));
    // Unsigned wrap-around near UINT32/ULONG max
    const unsigned long nearMax = static_cast<unsigned long>(-1000UL);
    assert(!wsupload::shouldAutoExitIdle(nearMax + 100000UL, nearMax, false, 300000UL));
    assert(wsupload::shouldAutoExitIdle(nearMax + 300000UL, nearMax, false, 300000UL));
  }}

  std::printf("WsUploadProtocol C++ test PASSED (5/5 suites under ASan/UBSan)\\n");
  return 0;
}}
"""
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "test_ws_upload.cpp"
        exe = Path(tmp) / "test_ws_upload"
        src.write_text(harness, encoding="utf-8")
        cmd = [
            os.environ.get("CXX", "c++"),
            "-std=c++20",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-fsanitize=address,undefined",
            "-fno-omit-frame-pointer",
            f"-I{ROOT / 'src'}",
            str(src),
            "-o",
            str(exe),
        ]
        build = subprocess.run(cmd, capture_output=True, text=True, check=False)
        if build.returncode != 0:
            sys.stderr.write(build.stdout + build.stderr)
            sys.exit(build.returncode)
        run = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
        if run.returncode != 0:
            sys.stderr.write(run.stdout + run.stderr)
            sys.exit(run.returncode)
        print(run.stdout.strip())


def run_source_invariants() -> None:
    web_act = (ROOT / "src/activities/network/CrossPointWebServerActivity.cpp").read_text(encoding="utf-8")
    assert "QrUtils::drawQrCode(renderer, qrBoundsUrl, ipUrl)" in web_act, (
        "AP mode QR code must encode numeric IP URL first"
    )
    assert "wsupload::shouldAutoExitIdle(" in web_act, (
        "CrossPointWebServerActivity must auto-exit after sustained transfer inactivity"
    )

    wifi_act = (ROOT / "src/activities/network/WifiSelectionActivity.cpp").read_text(encoding="utf-8")
    assert wifi_act.count("STR_WIFI_24GHZ_HINT") >= 2, (
        "WifiSelectionActivity must display 2.4 GHz hint during scan and empty network list"
    )

    web_srv = (ROOT / "src/network/CrossPointWebServer.cpp").read_text(encoding="utf-8")
    assert "wsUploadFile.preAllocate(" in web_srv, (
        "CrossPointWebServer should call preAllocate on new WebSocket uploads"
    )
    assert "wsupload::evaluateResume(" in web_srv, (
        "CrossPointWebServer must validate .part prefix CRC before resuming"
    )
    assert "Storage.replaceFile(wsUploadPartPath.c_str(), filePath.c_str())" in web_srv, (
        "CrossPointWebServer must atomically promote .part via Storage.replaceFile"
    )
    print("Source invariants for #62 PASSED")


if __name__ == "__main__":
    run_node_crc_parity()
    run_cpp_harness()
    run_source_invariants()
