#!/usr/bin/env python3
"""Cross-language Node + C++ parity tests for KoSync-safe EPUB optimization (#61)."""

import hashlib
import json
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def py_kosync_partial_md5(data: bytes) -> str:
    h = hashlib.md5()
    chunk = 1024
    for i in range(-1, 11):
        off = 0 if i < 0 else (chunk << (2 * i))
        if off >= len(data):
            continue
        h.update(data[off : min(len(data), off + chunk)])
    return h.hexdigest()


STUB_LOGGING_H = r"""#pragma once
template <typename... Args>
inline void _sinkLog(Args&&...) {}
#define LOG_ERR(...) _sinkLog(__VA_ARGS__)
#define LOG_INF(...) _sinkLog(__VA_ARGS__)
#define LOG_DBG(...) _sinkLog(__VA_ARGS__)
"""

STUB_HAL_STORAGE_H = r"""#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>

namespace fake_storage {
inline std::map<std::string, std::string> files;
}

class HalFile {
 public:
  HalFile() = default;
  explicit HalFile(std::string data) : data_(std::move(data)), open_(true) {}
  explicit operator bool() const { return open_; }
  size_t fileSize() const { return data_.size(); }
  bool seekSet(size_t off) {
    if (!open_ || off > data_.size()) return false;
    pos_ = off;
    return true;
  }
  int read(void* dst, size_t n) {
    if (!open_ || pos_ >= data_.size()) return 0;
    const size_t k = std::min(n, data_.size() - pos_);
    std::memcpy(dst, data_.data() + pos_, k);
    pos_ += k;
    return static_cast<int>(k);
  }
 private:
  std::string data_;
  size_t pos_ = 0;
  bool open_ = false;
};

class HalStorage {
 public:
  bool openFileForRead(const char*, const std::string& path, HalFile& out) {
    auto it = fake_storage::files.find(path);
    if (it == fake_storage::files.end()) return false;
    out = HalFile(it->second);
    return true;
  }
};

inline HalStorage Storage;
"""

STUB_MD5_H = r"""#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

class String {
 public:
  String(std::string s) : s_(std::move(s)) {}
  const char* c_str() const { return s_.c_str(); }
 private:
  std::string s_;
};

// Minimal RFC 1321 MD5 matching ESP32 Arduino MD5Builder for host verification.
class MD5Builder {
 public:
  void begin() { buf_.clear(); hex_.clear(); }
  void add(const char* s) { add(reinterpret_cast<const uint8_t*>(s), std::strlen(s)); }
  void add(const uint8_t* p, size_t n) { buf_.insert(buf_.end(), p, p + n); }
  void calculate() {
    static constexpr uint32_t K[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
        0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
        0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
        0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
        0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
        0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
        0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391,
    };
    static constexpr uint32_t S[64] = {
        7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
        5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
        4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
        6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
    };
    std::vector<uint8_t> msg = buf_;
    const uint64_t bits = static_cast<uint64_t>(msg.size()) * 8ULL;
    msg.push_back(0x80);
    while ((msg.size() % 64) != 56) msg.push_back(0);
    for (int i = 0; i < 8; ++i) msg.push_back(static_cast<uint8_t>((bits >> (i * 8)) & 0xFF));

    uint32_t a0 = 0x67452301, b0 = 0xefcdab89, c0 = 0x98badcfe, d0 = 0x10325476;
    for (size_t off = 0; off < msg.size(); off += 64) {
      uint32_t M[16];
      for (int j = 0; j < 16; ++j) {
        M[j] = uint32_t(msg[off + j * 4]) | (uint32_t(msg[off + j * 4 + 1]) << 8) |
               (uint32_t(msg[off + j * 4 + 2]) << 16) | (uint32_t(msg[off + j * 4 + 3]) << 24);
      }
      uint32_t A = a0, B = b0, C = c0, D = d0;
      for (int i = 0; i < 64; ++i) {
        uint32_t F, g;
        if (i < 16) { F = (B & C) | (~B & D); g = i; }
        else if (i < 32) { F = (D & B) | (~D & C); g = (5 * i + 1) & 15; }
        else if (i < 48) { F = B ^ C ^ D; g = (3 * i + 5) & 15; }
        else { F = C ^ (B | ~D); g = (7 * i) & 15; }
        uint32_t sum = A + F + K[i] + M[g];
        A = D; D = C; C = B;
        B = B + ((sum << S[i]) | (sum >> (32 - S[i])));
      }
      a0 += A; b0 += B; c0 += C; d0 += D;
    }
    uint32_t words[4] = {a0, b0, c0, d0};
    char out[33];
    for (int i = 0; i < 4; ++i) {
      std::snprintf(out + i * 8, 9, "%02x%02x%02x%02x", words[i] & 0xFF, (words[i] >> 8) & 0xFF,
                    (words[i] >> 16) & 0xFF, (words[i] >> 24) & 0xFF);
    }
    out[32] = '\0';
    hex_ = out;
  }
  String toString() const { return String(hex_); }
 private:
  std::vector<uint8_t> buf_;
  std::string hex_;
};
"""

HARNESS_CPP = r"""
#include <HalStorage.h>
#include <KOReaderDocumentId.h>

#include <cassert>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#include "util/KosyncSidecar.h"

static std::string readFile(const char* p) {
  std::ifstream in(p, std::ios::binary);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

int main(int argc, char** argv) {
  // Verify KOReaderDocumentId::calculate matches expected hex vectors passed on CLI
  for (int i = 1; i + 1 < argc; i += 2) {
    const std::string path = std::string("/Books/vec_") + std::to_string(i) + ".epub";
    fake_storage::files[path] = readFile(argv[i]);
    const std::string got = KOReaderDocumentId::calculate(path);
    const std::string expected = argv[i + 1];
    assert(got == expected);
  }

  // Verify KosyncSidecar JSON extraction and validation
  assert(kosyncSidecar::extractKosyncDocIdFromJson(
             R"({"plugin_id":"abc","kosync_doc_id":"0123456789abcdef0123456789abcdef"})") ==
         "0123456789abcdef0123456789abcdef");
  // Nested object with same key must NOT spoof top-level kosync_doc_id
  assert(kosyncSidecar::extractKosyncDocIdFromJson(
             R"({"nested":{"kosync_doc_id":"0123456789abcdef0123456789abcdef"},"other":1})") == "");
  // String value containing fake key text must NOT spoof
  assert(kosyncSidecar::extractKosyncDocIdFromJson(
             R"({"note":"\"kosync_doc_id\":\"0123456789abcdef0123456789abcdef\""})") == "");
  // Uppercase, short, or non-hex values must be rejected cleanly
  assert(kosyncSidecar::extractKosyncDocIdFromJson(
             R"({"kosync_doc_id":"0123456789ABCDEF0123456789abcdef"})") == "");
  assert(kosyncSidecar::extractKosyncDocIdFromJson(R"({"kosync_doc_id":"short"})") == "");
  assert(kosyncSidecar::extractKosyncDocIdFromJson(R"({broken json)") == "");
  assert(kosyncSidecar::extractKosyncDocIdFromJson("") == "");

  std::puts("KosyncSidecarTest C++ PASSED");
  return 0;
}
"""


def main() -> None:
    vectors = [
        ("empty", b""),
        ("tiny", b"PK\x03\x04hello epub world"),
        ("2kb", bytes((i * 37 + 11) & 0xFF for i in range(2048))),
        ("20kb", bytes((i * 73 + 5) & 0xFF for i in range(20 * 1024))),
        ("300kb", bytes((i * 131 + 19) & 0xFF for i in range(300 * 1024))),
    ]

    with tempfile.TemporaryDirectory(prefix="crossdeck-kosync-sidecar-") as tmp:
        tmp_path = Path(tmp)
        vec_args = []
        js_checks = []
        for name, payload in vectors:
            p = tmp_path / f"{name}.bin"
            p.write_bytes(payload)
            expected = py_kosync_partial_md5(payload)
            vec_args.extend([str(p), expected])
            js_checks.append({"name": name, "path": str(p), "expected": expected})

        # 1. Verify Companion App JS computeKosyncPartialMd5 + buildKosyncSidecarJson match Python vectors
        node_script = f"""
import assert from 'node:assert/strict';
import fs from 'node:fs';
import {{ computeKosyncPartialMd5, buildKosyncSidecarJson }} from {(ROOT / 'companion-app' / 'epub-tools.js').as_uri()!r};

const checks = {json.dumps(js_checks)};
for (const c of checks) {{
  const bytes = new Uint8Array(fs.readFileSync(c.path));
  const got = computeKosyncPartialMd5(bytes);
  assert.equal(got, c.expected, `Mismatch on vector ${{c.name}}: got ${{got}} expected ${{c.expected}}`);
}}
const merged = JSON.parse(buildKosyncSidecarJson(checks[2].expected, '{{"service_id":"calibre-42"}}'));
assert.equal(merged.service_id, 'calibre-42');
assert.equal(merged.kosync_doc_id, checks[2].expected);
assert.throws(() => buildKosyncSidecarJson('NOT-A-VALID-HASH'), /Invalid KoSync/);
console.log('KosyncSidecarTest JS PASSED (' + checks.length + ' shared vectors)');
"""
        subprocess.run(["node", "--input-type=module", "-e", node_script], check=True)

        # 2. Verify C++ KOReaderDocumentId + KosyncSidecar under ASan/UBSan -Werror
        (tmp_path / "Logging.h").write_text(STUB_LOGGING_H)
        (tmp_path / "HalStorage.h").write_text(STUB_HAL_STORAGE_H)
        (tmp_path / "MD5Builder.h").write_text(STUB_MD5_H)
        harness = tmp_path / "harness.cpp"
        harness.write_text(HARNESS_CPP)
        binary = tmp_path / "kosync_sidecar_test"

        subprocess.run(
            [
                "c++",
                "-std=c++20",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-fsanitize=address,undefined",
                f"-I{tmp_path}",
                f"-I{ROOT / 'lib' / 'KOReaderSync'}",
                f"-I{ROOT / 'src'}",
                str(harness),
                str(ROOT / "lib" / "KOReaderSync" / "KOReaderDocumentId.cpp"),
                "-o",
                str(binary),
            ],
            check=True,
        )
        subprocess.run([str(binary), *vec_args], check=True)


if __name__ == "__main__":
    main()
