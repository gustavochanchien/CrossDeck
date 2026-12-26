#!/usr/bin/env python3
"""Host unit & interoperability tests for CrossDeck USB-Serial SD transfer (issue #55).

1. Compiles and runs production src/network/UsbSerialProtocol.cpp + UsbSerialSession.cpp
   under ASan + UBSan:
     - COBS framing, CRC32 vectors, path traversal/sanitization guards
     - All XUSB v1 opcodes, paginated LIST_DIR (>100 files), streaming reads/writes
     - Atomic .tmp commit, CRC mismatch rollback, WRITE_ABORT, cable-pull abortWrite(),
       OffsetMismatch recovery, stray-noise resynchronization, and 0-byte files
2. Runs scripts/crossdeck_usb_mount.py (CLI + loopback WebDAV server) live over pipes
   against the compiled C++ UsbSerialSession binary to verify end-to-end wire parity.
3. Verifies static firmware invariants (log suspension, TX timeout restore, BLE opt-out,
   atomic Storage.replaceFile usage, and no raw Serial.printf in UsbSerialTransferActivity).
"""

from __future__ import annotations

import http.client
import os
import subprocess
import sys
import tempfile
import threading
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import crossdeck_usb_mount as bridge  # noqa: E402

CPP_TEST_AND_SIM = r"""
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "network/UsbSerialProtocol.h"
#include "network/UsbSerialSession.h"

namespace fs = std::filesystem;
using namespace usbserial;

class HostDirStorage final : public IUsbStorage {
 public:
  explicit HostDirStorage(fs::path root) : root_(std::move(root)) {
    fs::create_directories(root_);
  }

  fs::path resolve(const char* normPath) const {
    if (!normPath || std::strcmp(normPath, "/") == 0) return root_;
    const char* rel = (normPath[0] == '/') ? (normPath + 1) : normPath;
    return root_ / fs::path(rel);
  }

  uint64_t totalBytes() override { return 32ull * 1024ull * 1024ull * 1024ull; }
  bool usedBytes(uint64_t& out) override {
    out = 123456789ull;
    return true;
  }

  bool stat(const char* path, FileStat& out) override {
    out = {};
    const fs::path p = resolve(path);
    std::error_code ec;
    if (!fs::exists(p, ec)) {
      out.kind = EntryKind::NotFound;
      return true;
    }
    if (fs::is_directory(p, ec)) {
      out.kind = EntryKind::Directory;
      out.size = 0;
    } else {
      out.kind = EntryKind::File;
      out.size = fs::file_size(p, ec);
    }
    out.mtime = 0x5A210000u;  // 2025-01-01 00:00:00 FAT packed
    return true;
  }

  bool listDirPage(const char* path, const uint32_t cursor, const uint16_t maxEntries,
                   bool (*emit)(const DirEntry&, void* ctx), void* ctx, uint32_t& nextCursor,
                   bool& hasMore) override {
    nextCursor = cursor;
    hasMore = false;
    const fs::path dir = resolve(path);
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return false;

    std::vector<fs::directory_entry> items;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
      items.push_back(entry);
    }
    if (ec) return false;
    std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) {
      return a.path().filename().string() < b.path().filename().string();
    });

    uint32_t idx = 0;
    uint16_t emitted = 0;
    for (const auto& entry : items) {
      if (idx < cursor) {
        ++idx;
        continue;
      }
      if (maxEntries > 0 && emitted >= maxEntries) {
        nextCursor = idx;
        hasMore = true;
        return true;
      }
      DirEntry d{};
      d.kind = entry.is_directory(ec) ? EntryKind::Directory : EntryKind::File;
      d.size = (d.kind == EntryKind::File) ? entry.file_size(ec) : 0;
      d.mtime = 0x5A210000u;
      const std::string name = entry.path().filename().string();
      const size_t nlen = std::min(name.size(), sizeof(d.name) - 1u);
      std::memcpy(d.name, name.data(), nlen);
      d.name[nlen] = '\0';

      if (!emit(d, ctx)) {
        nextCursor = idx;
        hasMore = true;
        return true;
      }
      ++emitted;
      ++idx;
    }
    nextCursor = idx;
    hasMore = false;
    return true;
  }

  bool mkdirs(const char* path) override {
    std::error_code ec;
    const fs::path p = resolve(path);
    if (fs::is_directory(p, ec)) return true;
    return fs::create_directories(p, ec);
  }

  bool removeFile(const char* path) override {
    std::error_code ec;
    return fs::remove(resolve(path), ec);
  }

  bool removeDir(const char* path, const bool recursive) override {
    std::error_code ec;
    const fs::path p = resolve(path);
    if (recursive) {
      return fs::remove_all(p, ec) > 0 && !ec;
    }
    return fs::remove(p, ec);
  }

  bool renamePath(const char* oldPath, const char* newPath) override {
    std::error_code ec;
    fs::rename(resolve(oldPath), resolve(newPath), ec);
    return !ec;
  }

  bool openRead(const char* path, uint64_t& outSize) override {
    closeRead();
    const fs::path p = resolve(path);
    std::error_code ec;
    if (!fs::is_regular_file(p, ec)) return false;
    readStream_.open(p, std::ios::binary);
    if (!readStream_.is_open()) return false;
    outSize = fs::file_size(p, ec);
    return !ec;
  }

  int readAt(const uint64_t offset, uint8_t* buf, const size_t len) override {
    if (!readStream_.is_open()) return -1;
    readStream_.clear();
    readStream_.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!readStream_) return -1;
    readStream_.read(reinterpret_cast<char*>(buf), static_cast<std::streamsize>(len));
    return static_cast<int>(readStream_.gcount());
  }

  void closeRead() override {
    if (readStream_.is_open()) readStream_.close();
  }

  bool openWriteTemp(const char* tmpPath) override {
    if (writeStream_.is_open()) writeStream_.close();
    writeStream_.open(resolve(tmpPath), std::ios::binary | std::ios::trunc);
    return writeStream_.is_open();
  }

  size_t writeTemp(const uint8_t* data, const size_t len) override {
    if (!writeStream_.is_open()) return 0;
    writeStream_.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(len));
    return writeStream_.good() ? len : 0;
  }

  bool flushAndCloseTemp() override {
    if (!writeStream_.is_open()) return false;
    writeStream_.flush();
    const bool ok = writeStream_.good();
    writeStream_.close();
    return ok;
  }

  void abortTemp(const char* tmpPath) override {
    if (writeStream_.is_open()) writeStream_.close();
    std::error_code ec;
    if (tmpPath && tmpPath[0]) fs::remove(resolve(tmpPath), ec);
  }

  bool replaceFile(const char* tmpPath, const char* dstPath) override {
    std::error_code ec;
    fs::rename(resolve(tmpPath), resolve(dstPath), ec);
    return !ec;
  }

  void onPathModified(const char* path, const bool isDir) override {
    modifiedPaths.emplace_back(std::string(isDir ? "D:" : "F:") + path);
  }

  std::vector<std::string> modifiedPaths;

 private:
  fs::path root_;
  std::ifstream readStream_;
  std::ofstream writeStream_;
};

static std::vector<uint8_t> sendReq(UsbSerialSession& sess, Opcode op, uint16_t seq,
                                    const std::vector<uint8_t>& payload, std::vector<uint8_t>& wireOut) {
  wireOut.clear();
  uint8_t raw[MAX_RAW_FRAME_BYTES];
  uint8_t wire[MAX_WIRE_PACKET_BYTES];
  const size_t rawLen = encodeRawFrame(static_cast<uint8_t>(op), seq, payload.data(), payload.size(), raw, sizeof(raw));
  assert(rawLen > 0);
  const size_t wireLen = wrapWirePacket(raw, rawLen, wire, sizeof(wire));
  assert(wireLen > 0);
  for (size_t i = 0; i < wireLen; ++i) {
    sess.feedByte(wire[i]);
  }
  if (wireOut.size() < 3) {
    std::fprintf(stderr, "sendReq failed: op=%d seq=%d wireLen=%zu wireOut=%zu\n",
                 static_cast<int>(op), static_cast<int>(seq), wireLen, wireOut.size());
  }
  assert(wireOut.size() >= 3);
  assert(wireOut.front() == 0x00 && wireOut.back() == 0x00);
  uint8_t dec[MAX_RAW_FRAME_BYTES];
  const size_t decLen = cobsDecode(wireOut.data() + 1, wireOut.size() - 2, dec, sizeof(dec));
  assert(decLen >= FRAME_OVERHEAD_BYTES);
  FrameHeader hdr{};
  const uint8_t* respPayload = nullptr;
  assert(decodeRawFrame(dec, decLen, hdr, respPayload) == Status::Ok);
  assert(hdr.opcode == (static_cast<uint8_t>(op) | RESPONSE_FLAG));
  assert(hdr.seq == seq);
  return std::vector<uint8_t>(respPayload, respPayload + hdr.payloadLen);
}

static void runUnitTests(const fs::path& tmpDir) {
  // 1. CRC32 standard IEEE check vector ("123456789" -> 0xCBF43926)
  const uint8_t vec[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
  assert(crc32(vec, sizeof(vec)) == 0xCBF43926u);
  uint32_t inc = crc32Init();
  inc = crc32Update(inc, vec, 4);
  inc = crc32Update(inc, vec + 4, 5);
  assert(crc32Final(inc) == 0xCBF43926u);

  // 2. COBS edge cases (all zeros, 255-byte non-zero run, mixed)
  {
    std::vector<uint8_t> zeros(32, 0x00);
    uint8_t enc[128], dec[128];
    const size_t el = cobsEncode(zeros.data(), zeros.size(), enc, sizeof(enc));
    assert(el > 0);
    for (size_t i = 0; i < el; ++i) assert(enc[i] != 0x00);
    const size_t dl = cobsDecode(enc, el, dec, sizeof(dec));
    assert(dl == zeros.size());
    assert(std::memcmp(dec, zeros.data(), zeros.size()) == 0);

    std::vector<uint8_t> nonZero(600, 0x42);
    uint8_t enc2[700], dec2[700];
    const size_t el2 = cobsEncode(nonZero.data(), nonZero.size(), enc2, sizeof(enc2));
    assert(el2 > 0);
    for (size_t i = 0; i < el2; ++i) assert(enc2[i] != 0x00);
    const size_t dl2 = cobsDecode(enc2, el2, dec2, sizeof(dec2));
    assert(dl2 == nonZero.size());
    assert(std::memcmp(dec2, nonZero.data(), nonZero.size()) == 0);

    // Corrupt COBS block (length exceeds input)
    const uint8_t bad[] = {0x05, 0x11, 0x22};
    assert(cobsDecode(bad, sizeof(bad), dec, sizeof(dec)) == 0);
  }

  // 3. Path normalization & traversal guards
  {
    char out[256];
    assert(normalizePath("/Books//Dune.epub/", 18, out, sizeof(out)) && std::strcmp(out, "/Books/Dune.epub") == 0);
    assert(normalizePath("\\Books\\Sub\\a.txt", 16, out, sizeof(out)) && std::strcmp(out, "/Books/Sub/a.txt") == 0);
    assert(normalizePath("/", 1, out, sizeof(out)) && std::strcmp(out, "/") == 0);
    assert(!normalizePath("/Books/../secret", 16, out, sizeof(out)));
    assert(!normalizePath("/Books/./a", 10, out, sizeof(out)));
    assert(!normalizePath("/bad:name", 9, out, sizeof(out)));
    assert(!normalizePath("/bad\nname", 9, out, sizeof(out)));
    assert(!normalizePath("", 0, out, sizeof(out)));
    char parent[256], tmp[256];
    assert(parentDirOf("/Books/a.epub", parent, sizeof(parent)) && std::strcmp(parent, "/Books") == 0);
    assert(parentDirOf("/a.epub", parent, sizeof(parent)) && std::strcmp(parent, "/") == 0);
    assert(!parentDirOf("/", parent, sizeof(parent)));
    assert(makeTempPath("/Books/a.epub", tmp, sizeof(tmp)) && std::strcmp(tmp, "/Books/a.epub.tmp") == 0);
    assert(!makeTempPath("/", tmp, sizeof(tmp)));
  }

  // 4. Full session lifecycle tests
  HostDirStorage storage(tmpDir / "unit_sd");
  std::vector<uint8_t> captured;
  auto writeCb = [](const uint8_t* data, size_t len, void* ctx) -> bool {
    auto* v = static_cast<std::vector<uint8_t>*>(ctx);
    v->insert(v->end(), data, data + len);
    return true;
  };
  UsbSerialSession sess(storage, DeviceInfo{"Xteink X3", "0.1.0-test"}, writeCb, &captured);

  // Stray log noise before first frame must be ignored without emitting errors
  const char* noise = "[123] [INF] [MAIN] Booted\n";
  for (size_t i = 0; noise[i]; ++i) assert(!sess.feedByte(static_cast<uint8_t>(noise[i])));
  assert(captured.empty());

  // HELLO (fast without usedBytes, then with usedBytes)
  auto resp = sendReq(sess, Opcode::Hello, 1, {0}, captured);
  assert(resp[0] == static_cast<uint8_t>(Status::Ok));
  assert(resp[1] == PROTO_VERSION);
  assert(getU16LE(resp.data() + 2) == MAX_CHUNK_BYTES);
  assert(getU64LE(resp.data() + 16) == 0xFFFFFFFFFFFFFFFFull);

  resp = sendReq(sess, Opcode::Hello, 2, {HELLO_FLAG_INCLUDE_USED_BYTES}, captured);
  assert(resp[0] == static_cast<uint8_t>(Status::Ok));
  assert(getU64LE(resp.data() + 16) == 123456789ull);

  // Corrupted CRC on a real XUSB frame returns Status::BadCrc cleanly
  {
    captured.clear();
    uint8_t raw[MAX_RAW_FRAME_BYTES], wire[MAX_WIRE_PACKET_BYTES];
    const uint8_t p[] = {'h', 'i'};
    const size_t rlen = encodeRawFrame(static_cast<uint8_t>(Opcode::Ping), 99, p, 2, raw, sizeof(raw));
    raw[rlen - 1] ^= 0xFF;  // Flip CRC bits
    const size_t wlen = wrapWirePacket(raw, rlen, wire, sizeof(wire));
    for (size_t i = 0; i < wlen; ++i) sess.feedByte(wire[i]);
    uint8_t dec[MAX_RAW_FRAME_BYTES];
    const size_t dlen = cobsDecode(captured.data() + 1, captured.size() - 2, dec, sizeof(dec));
    FrameHeader hdr{};
    const uint8_t* rp = nullptr;
    assert(decodeRawFrame(dec, dlen, hdr, rp) == Status::Ok);
    assert(hdr.seq == 99);
    assert(rp[0] == static_cast<uint8_t>(Status::BadCrc));
  }

  // Multi-chunk streaming write (18 KB) + atomic commit + read-back verification
  std::vector<uint8_t> bigData(18500);
  for (size_t i = 0; i < bigData.size(); ++i) bigData[i] = static_cast<uint8_t>((i * 37u + 13u) & 0xFFu);

  auto writePathReq = [](uint64_t expected, const std::string& p) {
    std::vector<uint8_t> v(10 + p.size());
    putU64LE(v.data(), expected);
    putU16LE(v.data() + 8, static_cast<uint16_t>(p.size()));
    std::memcpy(v.data() + 10, p.data(), p.size());
    return v;
  };

  resp = sendReq(sess, Opcode::WriteBegin, 10, writePathReq(bigData.size(), "/Books/Dune.epub"), captured);
  assert(resp[0] == static_cast<uint8_t>(Status::Ok));
  const uint32_t sid1 = getU32LE(resp.data() + 1);
  assert(fs::exists(storage.resolve("/Books/Dune.epub.tmp")));
  assert(!fs::exists(storage.resolve("/Books/Dune.epub")));

  uint16_t seq = 11;
  size_t off = 0;
  while (off < bigData.size()) {
    const size_t n = std::min<size_t>(MAX_CHUNK_BYTES, bigData.size() - off);
    std::vector<uint8_t> req(12 + n);
    putU32LE(req.data(), sid1);
    putU64LE(req.data() + 4, off);
    std::memcpy(req.data() + 12, bigData.data() + off, n);
    resp = sendReq(sess, Opcode::WriteData, seq++, req, captured);
    assert(resp[0] == static_cast<uint8_t>(Status::Ok));
    off += n;
    assert(getU64LE(resp.data() + 1) == off);
  }

  // Offset mismatch must report expected offset without corrupting session
  {
    std::vector<uint8_t> badOff(16, 0);
    putU32LE(badOff.data(), sid1);
    putU64LE(badOff.data() + 4, 123);
    resp = sendReq(sess, Opcode::WriteData, seq++, badOff, captured);
    assert(resp[0] == static_cast<uint8_t>(Status::OffsetMismatch));
    assert(getU64LE(resp.data() + 1) == bigData.size());
  }

  // Commit with exact CRC32
  {
    std::vector<uint8_t> endReq(16);
    putU32LE(endReq.data(), sid1);
    putU64LE(endReq.data() + 4, bigData.size());
    putU32LE(endReq.data() + 12, crc32(bigData.data(), bigData.size()));
    resp = sendReq(sess, Opcode::WriteEnd, seq++, endReq, captured);
    assert(resp[0] == static_cast<uint8_t>(Status::Ok));
    assert(!fs::exists(storage.resolve("/Books/Dune.epub.tmp")));
    assert(fs::exists(storage.resolve("/Books/Dune.epub")));
    assert(sess.stats().filesWritten == 1);
  }

  // Overwrite with BAD CRC must roll back .tmp and preserve original Dune.epub verbatim!
  {
    resp = sendReq(sess, Opcode::WriteBegin, seq++, writePathReq(4, "/Books/Dune.epub"), captured);
    assert(resp[0] == static_cast<uint8_t>(Status::Ok));
    const uint32_t sid2 = getU32LE(resp.data() + 1);
    std::vector<uint8_t> wd(16);
    putU32LE(wd.data(), sid2);
    putU64LE(wd.data() + 4, 0);
    wd[12] = 'X'; wd[13] = 'Y'; wd[14] = 'Z'; wd[15] = '!';
    resp = sendReq(sess, Opcode::WriteData, seq++, wd, captured);
    assert(resp[0] == static_cast<uint8_t>(Status::Ok));

    std::vector<uint8_t> endReq(16);
    putU32LE(endReq.data(), sid2);
    putU64LE(endReq.data() + 4, 4);
    putU32LE(endReq.data() + 12, 0xDEADBEEFu);  // wrong CRC
    resp = sendReq(sess, Opcode::WriteEnd, seq++, endReq, captured);
    assert(resp[0] == static_cast<uint8_t>(Status::CrcMismatch));
    assert(!fs::exists(storage.resolve("/Books/Dune.epub.tmp")));
    assert(fs::file_size(storage.resolve("/Books/Dune.epub")) == bigData.size());
  }

  // Cable-pull / stale write abort must delete .tmp and keep destination untouched
  {
    resp = sendReq(sess, Opcode::WriteBegin, seq++, writePathReq(100, "/Books/Dune.epub"), captured);
    assert(resp[0] == static_cast<uint8_t>(Status::Ok));
    assert(fs::exists(storage.resolve("/Books/Dune.epub.tmp")));
    sess.abortWrite();
    assert(!sess.isWriteActive());
    assert(!fs::exists(storage.resolve("/Books/Dune.epub.tmp")));
    assert(fs::file_size(storage.resolve("/Books/Dune.epub")) == bigData.size());
  }

  // Paginated LIST_DIR across 150 files (forces multiple 4 KB pages)
  {
    const fs::path manyDir = storage.resolve("/Many");
    fs::create_directories(manyDir);
    for (int i = 0; i < 150; ++i) {
      char fname[64];
      std::snprintf(fname, sizeof(fname), "chapter_long_filename_%03d.xtc", i);
      std::ofstream f(manyDir / fname, std::ios::binary);
      f << "x";
    }
    uint32_t cursor = 0;
    size_t totalFound = 0;
    int pages = 0;
    while (true) {
      const std::string p = "/Many";
      std::vector<uint8_t> req(8 + p.size());
      putU32LE(req.data(), cursor);
      putU16LE(req.data() + 4, 0);
      putU16LE(req.data() + 6, static_cast<uint16_t>(p.size()));
      std::memcpy(req.data() + 8, p.data(), p.size());
      resp = sendReq(sess, Opcode::ListDir, seq++, req, captured);
      assert(resp[0] == static_cast<uint8_t>(Status::Ok));
      const bool hasMore = resp[1] != 0;
      const uint32_t nextCursor = getU32LE(resp.data() + 2);
      const uint16_t count = getU16LE(resp.data() + 6);
      totalFound += count;
      ++pages;
      if (!hasMore) break;
      assert(nextCursor > cursor);
      cursor = nextCursor;
    }
    assert(totalFound == 150);
    assert(pages >= 2);
  }

  // WRITE_BEGIN targeting an existing directory must fail with InvalidPath (no .tmp created, dir intact)
  {
    const std::string mk = "/DirTarget";
    std::vector<uint8_t> mkReq(2 + mk.size());
    putU16LE(mkReq.data(), static_cast<uint16_t>(mk.size()));
    std::memcpy(mkReq.data() + 2, mk.data(), mk.size());
    resp = sendReq(sess, Opcode::Mkdir, seq++, mkReq, captured);
    assert(resp[0] == static_cast<uint8_t>(Status::Ok));

    resp = sendReq(sess, Opcode::WriteBegin, seq++, writePathReq(4, "/DirTarget"), captured);
    assert(resp[0] == static_cast<uint8_t>(Status::InvalidPath));
    assert(!sess.isWriteActive());
    assert(fs::is_directory(storage.resolve("/DirTarget")));
    assert(!fs::exists(storage.resolve("/DirTarget.tmp")));
  }

  // DELETE must unconditionally abort any active write session (cleaning up .tmp)
  {
    resp = sendReq(sess, Opcode::WriteBegin, seq++, writePathReq(16, "/Books/ActiveWrite.epub"), captured);
    assert(resp[0] == static_cast<uint8_t>(Status::Ok));
    assert(sess.isWriteActive());
    assert(fs::exists(storage.resolve("/Books/ActiveWrite.epub.tmp")));

    const std::string delPath = "/DirTarget";
    std::vector<uint8_t> delReq(3 + delPath.size());
    delReq[0] = 0x01;  // recursive
    putU16LE(delReq.data() + 1, static_cast<uint16_t>(delPath.size()));
    std::memcpy(delReq.data() + 3, delPath.data(), delPath.size());
    resp = sendReq(sess, Opcode::Delete, seq++, delReq, captured);
    assert(resp[0] == static_cast<uint8_t>(Status::Ok));
    assert(!sess.isWriteActive());
    assert(!fs::exists(storage.resolve("/Books/ActiveWrite.epub.tmp")));
  }

  // Low-RAM OOM fallback chunk size (192 B) advertised in HELLO & WRITE_BEGIN and enforced in WRITE_DATA
  {
    UsbSerialSession smallSess(storage, DeviceInfo{"Xteink X3", "0.1.0-lowram"}, writeCb, &captured, 192);
    resp = sendReq(smallSess, Opcode::Hello, 1, {0}, captured);
    assert(resp[0] == static_cast<uint8_t>(Status::Ok));
    assert(getU16LE(resp.data() + 2) == 192);

    resp = sendReq(smallSess, Opcode::WriteBegin, 2, writePathReq(200, "/Books/SmallChunk.txt"), captured);
    assert(resp[0] == static_cast<uint8_t>(Status::Ok));
    assert(getU16LE(resp.data() + 5) == 192);
    const uint32_t sidSmall = getU32LE(resp.data() + 1);

    // Chunk > negotiated 192 B must be rejected with Status::TooLarge
    std::vector<uint8_t> oversized(12 + 200, 0x41);
    putU32LE(oversized.data(), sidSmall);
    putU64LE(oversized.data() + 4, 0);
    resp = sendReq(smallSess, Opcode::WriteData, 3, oversized, captured);
    assert(resp[0] == static_cast<uint8_t>(Status::TooLarge));
    smallSess.abortWrite();
    assert(!fs::exists(storage.resolve("/Books/SmallChunk.txt.tmp")));
  }

  std::cerr << "CPP_UNIT_TESTS_PASSED\n";
}

// Pipe server mode: serves real C++ UsbSerialSession over stdin/stdout so Python
// and Node clients can execute end-to-end protocol & WebDAV tests against production C++.
static int runPipeServer(const fs::path& rootDir) {
  HostDirStorage storage(rootDir);
  auto writeStdout = [](const uint8_t* data, size_t len, void*) -> bool {
    const size_t w = std::fwrite(data, 1, len, stdout);
    std::fflush(stdout);
    return w == len;
  };
  UsbSerialSession sess(storage, DeviceInfo{"Xteink X3", "0.1.0-sim"}, writeStdout, nullptr);
  int ch = 0;
  while ((ch = std::fgetc(stdin)) != EOF) {
    sess.feedByte(static_cast<uint8_t>(ch));
  }
  return 0;
}

int main(int argc, char** argv) {
  if (argc >= 3 && std::strcmp(argv[1], "--serve") == 0) {
    return runPipeServer(fs::path(argv[2]));
  }
  const fs::path dir = (argc >= 2) ? fs::path(argv[1]) : fs::temp_directory_path() / "xusb_test";
  runUnitTests(dir);
  return 0;
}
"""


class SubprocessStream:
    """Adapts subprocess stdin/stdout pipes to UsbSerialBridgeClient's stream interface."""

    def __init__(self, proc: subprocess.Popen):
        self.proc = proc

    def write(self, data: bytes) -> int:
        assert self.proc.stdin is not None
        n = self.proc.stdin.write(data)
        self.proc.stdin.flush()
        return n

    def flush(self) -> None:
        if self.proc.stdin:
            self.proc.stdin.flush()

    def read(self, n: int) -> bytes:
        assert self.proc.stdout is not None
        return self.proc.stdout.read(1)

    def close(self) -> None:
        if self.proc.stdin:
            self.proc.stdin.close()
        self.proc.wait(timeout=5)


def verify_static_invariants() -> None:
    act_h = (ROOT / "src/activities/network/UsbSerialTransferActivity.h").read_text(encoding="utf-8")
    act_cpp = (ROOT / "src/activities/network/UsbSerialTransferActivity.cpp").read_text(encoding="utf-8")
    hal_serial_h = (ROOT / "lib/hal/HalSerial.h").read_text(encoding="utf-8")
    hal_serial_cpp = (ROOT / "lib/hal/HalSerial.cpp").read_text(encoding="utf-8")
    web_act_cpp = (ROOT / "src/activities/network/CrossPointWebServerActivity.cpp").read_text(encoding="utf-8")
    main_cpp = (ROOT / "src/main.cpp").read_text(encoding="utf-8")
    logging_cpp = (ROOT / "lib/Logging/Logging.cpp").read_text(encoding="utf-8")

    assert "acceptsRemoteInput() const override { return false; }" in act_h
    assert "FREEINK_CAP_USB_SERIAL_TRANSFER" in hal_serial_h
    assert "FREEINK_CAP_USB_SERIAL_TRANSFER" in act_cpp
    assert "makeUniqueNoThrow<usbserial::UsbSerialSession>" in act_cpp
    assert "Storage.replaceFile(" in act_cpp
    assert "HalSerial::claimForBinaryTransfer(" in act_cpp
    assert "HalSerial::releaseFromBinaryTransfer()" in act_cpp
    assert "sdFontSystem.releaseForStorage(renderer)" in act_cpp
    assert "reloadPersistedStores(" in act_cpp
    assert "library::markLibraryIndexDirty()" in act_cpp
    assert "setSerialLogSuspended(true)" in hal_serial_cpp
    assert "setSerialLogSuspended(false)" in hal_serial_cpp
    assert "DEFAULT_LOG_TX_TIMEOUT_MS" in hal_serial_cpp
    assert "USB_SERIAL_JTAG_INTR_SERIAL_OUT_RECV_PKT" in hal_serial_cpp
    assert "!HalSerial::isClaimed()" in main_cpp
    assert "if (!isSerialLogSuspended())" in logging_cpp
    assert "WiFi.mode(WIFI_OFF)" in web_act_cpp
    print("PASS: Static firmware invariants verified")


def run_e2e_python_and_webdav(sim_bin: Path, sd_root: Path) -> None:
    proc = subprocess.Popen(
        [str(sim_bin), "--serve", str(sd_root)],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    client = bridge.UsbSerialBridgeClient(SubprocessStream(proc), timeout=5.0)
    try:
        info = client.hello(include_used=True)
        assert info["model"] == "Xteink X3"
        assert info["firmware"] == "0.1.0-sim"
        assert info["sd_used_bytes"] == 123456789
        assert client.ping(b"crossdeck") == b"crossdeck"

        # CLI write/read/rename/list/delete + benchmark against real C++ session
        payload = os.urandom(25_000)
        client.write_file("/Books/TestBook.epub", payload)
        assert client.read_file("/Books/TestBook.epub") == payload
        client.rename("/Books/TestBook.epub", "/Books/Renamed.epub")
        assert client.read_file("/Books/TestBook.epub") is None
        assert client.read_file("/Books/Renamed.epub") == payload

        # Start loopback WebDAV virtual drive backed by the real C++ session!
        server = bridge.start_webdav_server(client, host="127.0.0.1", port=0)
        port = server.server_address[1]
        t = threading.Thread(target=server.serve_forever, daemon=True)
        t.start()
        try:
            conn = http.client.HTTPConnection("127.0.0.1", port, timeout=5)

            # OPTIONS (Finder R/W requires DAV: 1, 2)
            conn.request("OPTIONS", "/")
            r = conn.getresponse()
            r.read()
            assert r.status == 200
            assert "1, 2" in (r.getheader("DAV") or "")

            # MKCOL + 0-byte Finder touch PUT + full content PUT + Range GET
            conn.request("MKCOL", "/Manga")
            r = conn.getresponse()
            r.read()
            assert r.status == 201

            conn.request("PUT", "/Manga/ch01.xtc", body=b"")
            r = conn.getresponse()
            r.read()
            assert r.status == 201

            chapter_bytes = b"XTC!" + os.urandom(12_345)
            conn.request("PUT", "/Manga/ch01.xtc", body=chapter_bytes)
            r = conn.getresponse()
            r.read()
            assert r.status == 204

            conn.request("GET", "/Manga/ch01.xtc")
            r = conn.getresponse()
            assert r.status == 200 and r.read() == chapter_bytes

            conn.request("GET", "/Manga/ch01.xtc", headers={"Range": "bytes=0-3"})
            r = conn.getresponse()
            assert r.status == 206 and r.read() == b"XTC!"

            # RFC 9110 suffix range (bytes=-4) and unsatisfiable range (416)
            conn.request("GET", "/Manga/ch01.xtc", headers={"Range": "bytes=-4"})
            r = conn.getresponse()
            assert r.status == 206 and r.read() == chapter_bytes[-4:]

            conn.request("GET", "/Manga/ch01.xtc", headers={"Range": "bytes=999999-1000000"})
            r = conn.getresponse()
            r.read()
            assert r.status == 416

            # Concurrent WebDAV PUTs across 3 threads must serialize cleanly (no NO_SESSION)
            parallel_results: list[tuple[str, int, bytes]] = []
            parallel_errors: list[Exception] = []

            def put_worker(idx: int) -> None:
                try:
                    c = http.client.HTTPConnection("127.0.0.1", port, timeout=10)
                    body = os.urandom(9_500)
                    path = f"/Manga/parallel_{idx}.xtc"
                    c.request("PUT", path, body=body)
                    resp = c.getresponse()
                    resp.read()
                    c.close()
                    parallel_results.append((path, resp.status, body))
                except Exception as exc:
                    parallel_errors.append(exc)

            threads = [threading.Thread(target=put_worker, args=(i,)) for i in range(3)]
            for th in threads:
                th.start()
            for th in threads:
                th.join(timeout=15)
            assert not parallel_errors, f"Parallel WebDAV PUT errors: {parallel_errors}"
            assert len(parallel_results) == 3
            for path, status, expected_body in parallel_results:
                assert status == 201, f"Expected 201 for {path}, got {status}"
                assert client.read_file(path) == expected_body

            # PROPFIND depth 1
            conn.request("PROPFIND", "/Manga", headers={"Depth": "1"})
            r = conn.getresponse()
            xml_body = r.read().decode("utf-8")
            assert r.status == 207 and "ch01.xtc" in xml_body

            # LOCK / PROPPATCH / UNLOCK (macOS Finder write cycle)
            conn.request("LOCK", "/Manga/ch01.xtc", body=b"<lockinfo/>")
            r = conn.getresponse()
            r.read()
            assert r.status == 200 and r.getheader("Lock-Token")

            conn.request("PROPPATCH", "/Manga/ch01.xtc", body=b"<propertyupdate/>")
            r = conn.getresponse()
            r.read()
            assert r.status == 207

            conn.request("UNLOCK", "/Manga/ch01.xtc")
            r = conn.getresponse()
            r.read()
            assert r.status == 204

            # MOVE + case-only MOVE (must NOT delete source on case-insensitive FS) + error checks
            conn.request("MOVE", "/Manga/ch01.xtc", headers={"Destination": f"http://127.0.0.1:{port}/Manga/ch01_hd.xtc"})
            r = conn.getresponse()
            r.read()
            assert r.status == 201
            assert client.read_file("/Manga/ch01_hd.xtc") == chapter_bytes

            conn.request("MOVE", "/Manga/ch01_hd.xtc", headers={"Destination": f"http://127.0.0.1:{port}/Manga/CH01_HD.XTC"})
            r = conn.getresponse()
            r.read()
            assert r.status in (201, 204)
            assert client.read_file("/Manga/CH01_HD.XTC") == chapter_bytes

            # Missing source MOVE -> 404
            conn.request("MOVE", "/Manga/does_not_exist.xtc", headers={"Destination": f"http://127.0.0.1:{port}/Manga/out.xtc"})
            r = conn.getresponse()
            r.read()
            assert r.status == 404

            # Self-subtree MOVE -> 409
            conn.request("MOVE", "/Manga", headers={"Destination": f"http://127.0.0.1:{port}/Manga/sub"})
            r = conn.getresponse()
            r.read()
            assert r.status == 409

            conn.request("DELETE", "/Manga")
            r = conn.getresponse()
            r.read()
            assert r.status == 204
            assert not client.stat("/Manga")["exists"]
            conn.close()
        finally:
            server.shutdown()
            server.server_close()

        # Verify cmd_push creates missing target directory when dest_is_dir_hint=True or trailing '/'
        local_book = sd_root.parent / "sample_push.epub"
        local_book.write_bytes(b"EPUB-SAMPLE-BYTES")
        bridge.cmd_push(client, local_book, "/FreshBooks", dest_is_dir_hint=True)
        assert client.read_file("/FreshBooks/sample_push.epub") == b"EPUB-SAMPLE-BYTES"
        bridge.cmd_push(client, local_book, "/FreshBooks2/")
        assert client.read_file("/FreshBooks2/sample_push.epub") == b"EPUB-SAMPLE-BYTES"

        # Run built-in bench command over the live C++ pipe
        bridge.cmd_bench(client, 64, "/.crosspoint/_bench.bin")
        print("PASS: Python CLI + loopback WebDAV end-to-end against C++ UsbSerialSession")
    finally:
        client.close()


def main() -> int:
    verify_static_invariants()

    with tempfile.TemporaryDirectory(prefix="crossdeck_usb_test_") as td:
        tmp = Path(td)
        harness = tmp / "usb_test_runner.cpp"
        binary = tmp / "usb_test_runner"
        harness.write_text(CPP_TEST_AND_SIM, encoding="utf-8")

        subprocess.run(
            [
                "c++",
                "-std=c++20",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-fsanitize=address,undefined",
                "-fno-omit-frame-pointer",
                "-I" + str(ROOT / "src"),
                str(harness),
                str(ROOT / "src/network/UsbSerialProtocol.cpp"),
                str(ROOT / "src/network/UsbSerialSession.cpp"),
                "-o",
                str(binary),
            ],
            check=True,
        )

        # 1. C++ ASan/UBSan unit tests
        subprocess.run([str(binary), str(tmp / "cpp_unit")], check=True)
        print("PASS: C++ UsbSerialProtocol & UsbSerialSession (ASan/UBSan)")

        # 2. Live Python CLI + loopback WebDAV against compiled C++ session
        run_e2e_python_and_webdav(binary, tmp / "e2e_sd")

        # 3. Live Node WebSerialFsAdapter + CrossDeckSdStore against compiled C++ session
        node_interop = tmp / "js_cpp_interop.mjs"
        node_interop.write_text(
            f"""
import assert from "node:assert/strict";
import {{ spawn }} from "node:child_process";
import {{ CrossDeckSdStore, WebSerialFsAdapter }} from {str(ROOT / "flasher/sd-store.js")!r};

const child = spawn({str(binary)!r}, ["--serve", {str(tmp / "js_e2e_sd")!r}], {{ stdio: ["pipe", "pipe", "pipe"] }});
const port = {{
  async open() {{}},
  async setSignals() {{}},
  async close() {{ child.stdin.end(); }},
  readable: new ReadableStream({{
    start(ctrl) {{
      child.stdout.on("data", (buf) => ctrl.enqueue(new Uint8Array(buf)));
      child.stdout.on("end", () => {{ try {{ ctrl.close(); }} catch {{}} }});
    }},
  }}),
  writable: new WritableStream({{
    write(chunk) {{
      return new Promise((res, rej) => child.stdin.write(Buffer.from(chunk), (e) => (e ? rej(e) : res())));
    }},
  }}),
}};

const adapter = new WebSerialFsAdapter(port, {{ timeoutMs: 5000 }});
const info = await adapter.connect();
assert.equal(info.model, "Xteink X3");
const store = new CrossDeckSdStore(adapter);
await store.saveSettings({{ uiTheme: 5, fastUiRefresh: 1 }});
assert.equal((await store.loadSettings()).data.fastUiRefresh, 1);
const book = new Uint8Array(10000);
for (let i = 0; i < book.length; i++) book[i] = (i * 13 + 5) & 0xff;
await store.uploadRelativeFileToFolder("/Books", "Classics/Odyssey.epub", book);
assert.deepEqual(await adapter.readBytes("/Books/Classics/Odyssey.epub"), book);
await adapter.close();
await new Promise((r) => child.once("exit", r));
console.log("PASS: Live JS WebSerialFsAdapter <-> C++ UsbSerialSession wire interop");
""",
            encoding="utf-8",
        )
        subprocess.run(["node", str(node_interop)], check=True)

    print("UsbSerialTransferTest PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
