#!/usr/bin/env python3
"""Host ASan/UBSan download tests for FreeBooks.

Runs the real freebooks::downloadEpubToFile() (normally compiled out of host tests) on top of
the unmodified freeink-sdk SecureHttpClient, whose TLS transport is swapped for the scripted
fake HTTPS server in test/scripts/host_net_fakes. Covers fresh, chunked, resumed, paused,
redirected, rejected and failed downloads, and checks what is left on the fake SD card.
"""

from __future__ import annotations

import io
import random
import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
ROOT = SCRIPT_DIR.parents[1]
FAKES_DIR = SCRIPT_DIR / "host_net_fakes"
SDK_HTTP_CLIENT = ROOT / "freeink-sdk" / "libs" / "network" / "SecureNet" / "include" / "SecureHttpClient.h"

sys.path.insert(0, str(SCRIPT_DIR))
from test_free_books import write_stubs  # noqa: E402  (shared HalStorage/Logging/Print stubs)

WORDS = (
    "the creature wandered through the cold alpine valleys seeking warmth light and a companion "
    "while victor laboured in his laboratory at ingolstadt beneath a pale and sickly moon"
).split()


def make_epub(title: str, seed: int) -> bytes:
  """A valid multi-entry EPUB, stored uncompressed so it spans many 2 KB network reads (~33 KB)."""
  rng = random.Random(seed)
  buf = io.BytesIO()
  with zipfile.ZipFile(buf, "w") as zf:
    zf.writestr("mimetype", "application/epub+zip", compress_type=zipfile.ZIP_STORED)
    zf.writestr(
        "META-INF/container.xml",
        '<?xml version="1.0"?><container version="1.0"><rootfiles>'
        '<rootfile full-path="content.opf" media-type="application/oebps-package+xml"/>'
        "</rootfiles></container>",
    )
    zf.writestr("content.opf", f"<package><metadata><dc:title>{title}</dc:title></metadata></package>")
    for chapter in range(1, 4):
      text = " ".join(rng.choice(WORDS) for _ in range(1700))
      zf.writestr(
          f"chapter{chapter}.xhtml",
          f"<html><body><h1>Chapter {chapter}</h1><p>{text}</p></body></html>",
          compress_type=zipfile.ZIP_STORED,
      )
  return buf.getvalue()


def write_fixtures(fs_root: Path) -> None:
  fixtures = fs_root / "fixtures"
  fixtures.mkdir(parents=True, exist_ok=True)
  v1 = make_epub("Frankenstein", 1818)
  v2 = make_epub("Frankenstein (1831 revised edition)", 1831)
  assert v1 != v2 and len(v1) > 30000
  (fixtures / "book_v1.epub").write_bytes(v1)
  (fixtures / "book_v2.epub").write_bytes(v2)
  # Valid ZIP start, but the End-of-Central-Directory record never arrived.
  (fixtures / "truncated.epub").write_bytes(v1[:-300])
  (fixtures / "error.html").write_bytes(
      b"<!DOCTYPE html><html><head><title>Service Unavailable</title></head><body>"
      + b"<p>Our servers are busy. Please try again later.</p>" * 20
      + b"</body></html>"
  )


HARNESS_CPP = r"""
#include <FakeNet.h>
#include <HalStorage.h>

#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "util/FreeBooksClient.h"

using namespace freebooks;
using fakenet::Request;
using fakenet::Response;
using fakenet::server;

namespace {

const std::string kUrl = "https://www.gutenberg.org/ebooks/84.epub3.images";
const std::string kNoImagesUrl = "https://www.gutenberg.org/ebooks/84.epub.noimages";
const std::string kDest = "/Books/FreeBooks/Mary Shelley - Frankenstein.epub";
const std::string kEpubType = "application/epub+zip";

std::string readSd(const std::string& path) {
  std::ifstream in(mapHostPath(path), std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void writeSd(const std::string& path, const std::string& bytes) {
  const std::filesystem::path host(mapHostPath(path));
  std::filesystem::create_directories(host.parent_path());
  std::ofstream out(host, std::ios::binary | std::ios::trunc);
  out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

bool sdExists(const std::string& path) { return Storage.exists(path.c_str()); }

struct Fixtures {
  std::string v1, v2, truncated, html;
} fx;

void resetWorld() {
  fakenet::resetAll();
  fakesd::totalBytes = 0;
  fakesd::usedBytes = 0;
  fakesd::writeBudget = -1;
  std::error_code ec;
  std::filesystem::remove_all(mapHostPath("/Books"), ec);
}

void assertNoStagingFiles(const std::string& dest) {
  assert(!sdExists(buildPartPath(dest)));
  assert(!sdExists(buildPartMetaPath(dest)));
  assert(!sdExists(buildPartMetaPath(dest) + ".tmp"));
}

BookSummary gutenbergBook() {
  BookSummary b;
  b.source = Source::GUTENBERG;
  b.id = "84";
  b.title = "Frankenstein";
  b.author = "Mary Shelley";
  b.epubUrl = kUrl;
  b.epubNoImagesUrl = kNoImagesUrl;
  return b;
}

struct Result {
  bool ok = false;
  uint64_t saved = 0;
  std::string error;
  std::vector<std::pair<size_t, size_t>> progress;
  std::vector<std::string> stages;

  bool sawStage(const char* prefix) const {
    for (const auto& s : stages) {
      if (s.rfind(prefix, 0) == 0) return true;
    }
    return false;
  }
};

struct Options {
  bool noImages = false;
  bool resumeAllowed = true;
  std::string patronEmail;
  std::function<bool(const Result&)> cancelWhen;  // Sees progress so far
  std::function<bool()> ensureWifi;
};

Result download(const BookSummary& book, const std::string& dest, const Options& opt = {}) {
  Result r;
  std::function<bool()> cancel;
  if (opt.cancelWhen) cancel = [&]() { return opt.cancelWhen(r); };
  r.ok = downloadEpubToFile(
      book, opt.noImages, opt.resumeAllowed, opt.patronEmail, dest, r.saved, r.error,
      [&](size_t done, size_t total) { r.progress.emplace_back(done, total); }, cancel,
      [&](const char* stage) { r.stages.emplace_back(stage); }, opt.ensureWifi);
  // Every WifiPowerSaveGuard taken during the download was released.
  assert(fakenet::powerSaveGuardDepth() == 0);
  return r;
}

void assertDownloaded(const Result& r, const std::string& dest, const std::string& expected) {
  if (!r.ok) std::fprintf(stderr, "download failed: %s\n", r.error.c_str());
  assert(r.ok);
  assert(r.error.empty());
  assert(r.saved == expected.size());
  assert(readSd(dest) == expected);
  assert(validateEpubFile(dest));
  assertNoStagingFiles(dest);
  for (const auto& req : server().requests) {
    assert(req.tlsVerified);          // Peer verification on for every request
    assert(req.powerSaveGuards >= 1);  // Wi-Fi power-save off while transferring
  }
}

fakenet::Handler epubFile(const std::string& body, const std::string& etag = "\"v1\"", bool honorRange = true) {
  return fakenet::staticFile(body, etag, kEpubType, honorRange);
}

// ---------------------------------------------------------------------------

void testFreshDownload() {
  resetWorld();
  server().route(kUrl, epubFile(fx.v1));

  const Result r = download(gutenbergBook(), kDest);
  assertDownloaded(r, kDest, fx.v1);

  assert(server().requests.size() == 1);
  const Request& req = server().requests[0];
  assert(req.method == "GET");
  assert(!req.hasHeader("range"));
  assert(!req.hasHeader("authorization"));
  assert(req.header("accept-encoding") == "identity");
  assert(req.header("user-agent").rfind("CrossDeck-ESP32-", 0) == 0);

  // Progress climbs to exactly (size, size).
  assert(r.progress.size() > 10);
  for (size_t i = 1; i < r.progress.size(); ++i) assert(r.progress[i].first > r.progress[i - 1].first);
  assert(r.progress.back().first == fx.v1.size());
  assert(r.progress.back().second == fx.v1.size());
  assert(r.sawStage("Verifying EPUB integrity"));
  std::printf("PASS: fresh Gutenberg EPUB download lands atomically with progress\n");
}

void testUnframedResponses() {
  // Chunked transfer (no Content-Length): total is unknown until the last chunk.
  resetWorld();
  server().route(kUrl, [](const Request&) {
    Response resp;
    resp.headers = {{"Content-Type", "application/epub+zip"}};
    resp.body = fx.v1;
    resp.chunked = true;
    return resp;
  });
  Result r = download(gutenbergBook(), kDest);
  assertDownloaded(r, kDest, fx.v1);
  for (const auto& p : r.progress) assert(p.second == 0);

  // HTTP/1.0-style body delimited by the server closing the connection.
  resetWorld();
  server().route(kUrl, [](const Request&) {
    Response resp;
    resp.body = fx.v1;
    resp.closeDelimited = true;
    return resp;
  });
  r = download(gutenbergBook(), kDest);
  assertDownloaded(r, kDest, fx.v1);
  std::printf("PASS: chunked and close-delimited EPUB bodies download intact\n");
}

void testResumesAfterConnectionDrop() {
  resetWorld();
  server().route(kUrl, fakenet::sequence({fakenet::droppingAfter(epubFile(fx.v1), 9000), epubFile(fx.v1)}));

  const Result r = download(gutenbergBook(), kDest);
  assertDownloaded(r, kDest, fx.v1);
  assert(server().requests.size() == 2);
  assert(!server().requests[0].hasHeader("range"));
  assert(server().requests[1].header("range") == "bytes=9000-");
  assert(server().requests[1].header("if-range") == "\"v1\"");
  assert(server().requests[1].atMs - server().requests[0].atMs >= 500);  // Back-off before retrying
  assert(r.sawStage("Resuming from 9 KB"));
  std::printf("PASS: mid-body drop resumes with Range + If-Range and stitches the file exactly\n");
}

void testFlakyConnectionStillCompletes() {
  // Every connection dies after 4 KB; each retry must pick up where the last stopped.
  resetWorld();
  server().route(kUrl, fakenet::droppingAfter(epubFile(fx.v1), 4096));

  const Result r = download(gutenbergBook(), kDest);
  assertDownloaded(r, kDest, fx.v1);
  const size_t expectedRequests = (fx.v1.size() + 4095) / 4096;
  assert(server().requests.size() == expectedRequests);
  for (size_t i = 1; i < server().requests.size(); ++i) {
    assert(server().requests[i].header("range") == "bytes=" + std::to_string(i * 4096) + "-");
  }
  std::printf("PASS: download completes across %zu dropped connections (4 KB each)\n", expectedRequests);
}

void testPauseThenResumeLater() {
  resetWorld();
  server().route(kUrl, epubFile(fx.v1));

  Options pause;
  pause.cancelWhen = [](const Result& r) { return !r.progress.empty() && r.progress.back().first >= 12000; };
  const Result paused = download(gutenbergBook(), kDest, pause);
  assert(!paused.ok);
  assert(paused.error.rfind("Paused at ", 0) == 0);
  assert(!sdExists(kDest));

  const size_t pausedAt = paused.progress.back().first;
  PartialInfo info;
  assert(inspectPartialDownload(kDest, info));
  assert(info.exists);
  assert(info.downloadedBytes == pausedAt);
  assert(info.totalBytes == fx.v1.size());
  assert(info.url == kUrl);
  assert(info.validator == "\"v1\"");

  // Later (after a reboot even): open the book again.
  const Result resumed = download(gutenbergBook(), kDest);
  assertDownloaded(resumed, kDest, fx.v1);
  assert(server().requests.size() == 2);
  assert(server().requests[1].header("range") == "bytes=" + std::to_string(pausedAt) + "-");
  assert(resumed.progress.front().first > pausedAt);  // No bytes fetched twice
  std::printf("PASS: user pause keeps .part + .part.meta and a later download resumes from it\n");
}

void testResumeDiscardedWhenServerFileChanged() {
  // A .part from the old edition is on the card, but the server now has a new file.
  resetWorld();
  writeSd(buildPartPath(kDest), fx.v1.substr(0, 10000));
  assert(savePartialMeta(kDest, PartialMeta{kUrl, fx.v1.size(), "\"v1\""}));
  server().route(kUrl, epubFile(fx.v2, "\"v2\""));

  const Result r = download(gutenbergBook(), kDest);
  assertDownloaded(r, kDest, fx.v2);  // Never a splice of v1 + v2
  assert(server().requests.size() == 1);
  assert(server().requests[0].header("range") == "bytes=10000-");
  assert(server().requests[0].header("if-range") == "\"v1\"");
  std::printf("PASS: If-Range mismatch restarts from byte 0 instead of splicing editions\n");
}

void testServerWithoutRangeSupport() {
  resetWorld();
  server().route(kUrl, fakenet::sequence({fakenet::droppingAfter(epubFile(fx.v1, "\"v1\"", false), 7000),
                                          epubFile(fx.v1, "\"v1\"", false)}));

  const Result r = download(gutenbergBook(), kDest);
  assertDownloaded(r, kDest, fx.v1);
  assert(server().requests.size() == 2);
  assert(server().requests[1].hasHeader("range"));  // Asked to resume, got a full 200 back
  std::printf("PASS: server ignoring Range gets a clean full re-download, no duplicated bytes\n");
}

void testInconsistentPartialContentRestarts() {
  resetWorld();
  writeSd(buildPartPath(kDest), fx.v1.substr(0, 6000));
  assert(savePartialMeta(kDest, PartialMeta{kUrl, fx.v1.size(), "\"v1\""}));
  const std::string total = std::to_string(fx.v1.size());
  server().route(kUrl, fakenet::sequence({
                           [total](const Request&) {
                             // Claims a range starting at 0 when 6000- was asked for.
                             Response resp;
                             resp.status = 206;
                             resp.headers = {{"Content-Range", "bytes 0-" + std::to_string(fx.v1.size() - 1) + "/" +
                                                                   total}};
                             resp.body = fx.v1;
                             return resp;
                           },
                           epubFile(fx.v1),
                       }));

  const Result r = download(gutenbergBook(), kDest);
  assertDownloaded(r, kDest, fx.v1);
  assert(server().requests.size() == 2);
  assert(server().requests[0].header("range") == "bytes=6000-");
  assert(!server().requests[1].hasHeader("range"));
  std::printf("PASS: 206 with a mismatched Content-Range is discarded and restarted from 0\n");
}

void testCrashRecoveryCommitsVerifiedPart() {
  // Power was cut after the last byte but before the .part was renamed into place.
  resetWorld();
  writeSd(buildPartPath(kDest), fx.v1);
  assert(savePartialMeta(kDest, PartialMeta{kUrl, fx.v1.size(), "\"v1\""}));

  const Result r = download(gutenbergBook(), kDest);
  assertDownloaded(r, kDest, fx.v1);
  assert(server().requests.empty());  // No network needed
  std::printf("PASS: complete verified .part is committed after a crash without re-downloading\n");
}

void testRangePastEndCommitsCompletePart() {
  resetWorld();
  writeSd(buildPartPath(kDest), fx.v1);
  // Meta expected a larger file, so crash recovery cannot shortcut; the server answers 416.
  assert(savePartialMeta(kDest, PartialMeta{kUrl, fx.v1.size() + 512, "\"v1\""}));
  server().route(kUrl, epubFile(fx.v1));

  const Result r = download(gutenbergBook(), kDest);
  assertDownloaded(r, kDest, fx.v1);
  assert(server().requests.size() == 1);
  assert(server().requests[0].header("range") == "bytes=" + std::to_string(fx.v1.size()) + "-");
  std::printf("PASS: 416 on resume commits an already-complete, valid .part\n");
}

void testHtmlErrorPageRejected() {
  resetWorld();
  server().route(kUrl, fakenet::constant(fakenet::textResponse(200, fx.html, "text/html")));

  const Result r = download(gutenbergBook(), kDest);
  assert(!r.ok);
  assert(r.error == "Server did not return a valid EPUB file");
  assert(!sdExists(kDest));
  assertNoStagingFiles(kDest);
  assert(server().requests.size() == 1);
  std::printf("PASS: HTML error page served as 200 is rejected and cleaned up\n");
}

void testTruncatedZipNeverCommitted() {
  resetWorld();
  server().route(kUrl, epubFile(fx.truncated));

  const Result r = download(gutenbergBook(), kDest);
  assert(!r.ok);
  assert(r.error == "EPUB download incomplete (truncated ZIP) - try again");
  assert(!sdExists(kDest));
  assertNoStagingFiles(kDest);  // Known-bad copy is not kept to be "resumed" next time
  // Full copy, Range past the end (416), one clean re-download, 416 again: then stop.
  assert(server().requests.size() == 4);
  assert(!server().requests[0].hasHeader("range"));
  assert(server().requests[1].header("range") == "bytes=" + std::to_string(fx.truncated.size()) + "-");
  assert(!server().requests[2].hasHeader("range"));
  std::printf("PASS: ZIP missing its central directory is never committed and gets a clear error\n");
}

void testExistingBookSurvivesFailedRedownload() {
  resetWorld();
  writeSd(kDest, fx.v1);
  server().route(kUrl, fakenet::constant(fakenet::textResponse(200, fx.html, "text/html")));
  Options fresh;
  fresh.resumeAllowed = false;
  Result r = download(gutenbergBook(), kDest, fresh);
  assert(!r.ok);
  assert(readSd(kDest) == fx.v1);
  assertNoStagingFiles(kDest);

  // SD card fills up part-way through the new copy.
  resetWorld();
  writeSd(kDest, fx.v1);
  server().route(kUrl, epubFile(fx.v2, "\"v2\""));
  fakesd::writeBudget = 5000;
  r = download(gutenbergBook(), kDest, fresh);
  assert(!r.ok);
  assert(r.error == "SD card full or write error");
  fakesd::writeBudget = -1;
  assert(readSd(kDest) == fx.v1);
  assertNoStagingFiles(kDest);
  std::printf("PASS: a failed re-download (bad body, SD full) leaves the existing EPUB untouched\n");
}

void testHttpErrorsAndRetries() {
  // 404 is final: one request, no retry, nothing on the card.
  resetWorld();
  server().route(kUrl, fakenet::constant(fakenet::textResponse(404, "gone")));
  Result r = download(gutenbergBook(), kDest);
  assert(!r.ok);
  assert(r.error == "EPUB download not found (HTTP 404)");
  assert(server().requests.size() == 1);
  assert(!sdExists(kDest));
  assertNoStagingFiles(kDest);

  // Transient 503s are retried with growing back-off.
  resetWorld();
  const Response unavailable = fakenet::textResponse(503, "busy");
  server().route(kUrl, fakenet::sequence({fakenet::constant(unavailable), fakenet::constant(unavailable),
                                          epubFile(fx.v1)}));
  r = download(gutenbergBook(), kDest);
  assertDownloaded(r, kDest, fx.v1);
  assert(server().requests.size() == 3);
  assert(server().requests[1].atMs - server().requests[0].atMs >= 500);
  assert(server().requests[2].atMs - server().requests[1].atMs >= 1000);

  // 429 waits at least 3 s before trying again.
  resetWorld();
  server().route(kUrl, fakenet::sequence({fakenet::constant(fakenet::textResponse(429, "slow down")),
                                          epubFile(fx.v1)}));
  r = download(gutenbergBook(), kDest);
  assertDownloaded(r, kDest, fx.v1);
  assert(server().requests[1].atMs - server().requests[0].atMs >= 3000);

  // A server that keeps failing is given up on after 4 stalled attempts.
  resetWorld();
  server().route(kUrl, fakenet::constant(unavailable));
  r = download(gutenbergBook(), kDest);
  assert(!r.ok);
  assert(r.error == "EPUB download failed (HTTP 503)");
  assert(server().requests.size() == 4);
  assertNoStagingFiles(kDest);

  // Connection drops right after the headers every time: a network failure, not "HTTP 200".
  resetWorld();
  server().route(kUrl, fakenet::droppingAfter(epubFile(fx.v1), 0));
  r = download(gutenbergBook(), kDest);
  assert(!r.ok);
  assert(r.error.rfind("EPUB download interrupted (TLS/network", 0) == 0);
  assert(server().requests.size() == 4);
  assert(!sdExists(kDest));
  assertNoStagingFiles(kDest);
  std::printf("PASS: 404 fails fast; 503/429 retried with back-off; persistent 503 or drop gives up after 4\n");
}

void testRedirects() {
  // Gutenberg's http:// mirror redirect is upgraded to https and followed.
  resetWorld();
  const std::string mirror = "https://www.gutenberg.org/cache/epub/84/pg84-images-3.epub";
  server().route(kUrl, fakenet::constant(fakenet::redirect(302, "http://www.gutenberg.org/cache/epub/84/pg84-images-3.epub")));
  server().route(mirror, epubFile(fx.v1));
  Result r = download(gutenbergBook(), kDest);
  assertDownloaded(r, kDest, fx.v1);
  assert(server().requests.size() == 2);
  assert(server().requests[1].url() == mirror);

  // Relative Location resolves against the current URL.
  resetWorld();
  server().route(kUrl, fakenet::constant(fakenet::redirect(301, "/files/84/84-0.epub")));
  server().route("https://www.gutenberg.org/files/84/84-0.epub", epubFile(fx.v1));
  r = download(gutenbergBook(), kDest);
  assertDownloaded(r, kDest, fx.v1);

  // Any other https -> http redirect is refused before a byte is fetched.
  resetWorld();
  server().route(kUrl, fakenet::constant(fakenet::redirect(302, "http://mirror.example.org/84.epub")));
  r = download(gutenbergBook(), kDest);
  assert(!r.ok);
  assert(r.error == "Blocked insecure HTTP redirect");
  assert(server().requests.size() == 1);
  assert(!sdExists(kDest));
  assertNoStagingFiles(kDest);
  std::printf("PASS: redirects followed (Gutenberg http upgraded, relative); insecure redirect blocked\n");
}

void testRedirectLoopGivesUp() {
  resetWorld();
  const std::string other = "https://www.gutenberg.org/ebooks/84.epub3.images.mirror";
  server().route(kUrl, fakenet::constant(fakenet::redirect(302, other)));
  server().route(other, fakenet::constant(fakenet::redirect(302, kUrl)));
  Result r = download(gutenbergBook(), kDest);
  assert(!r.ok);
  assert(r.error == "Too many redirects during EPUB download");
  assert(server().requests.size() == 6);  // The first request plus 5 redirect hops, no re-runs
  assert(!sdExists(kDest));
  assertNoStagingFiles(kDest);

  // Same for the Internet Archive file lookup that precedes an Archive download.
  resetWorld();
  BookSummary archive;
  archive.source = Source::ARCHIVE;
  archive.id = "frankenstein_1818";
  archive.title = "Frankenstein";
  archive.author = "Mary Shelley";
  const std::string metaUrl = buildArchiveFilesMetadataUrl(archive.id);
  server().route(metaUrl, fakenet::constant(fakenet::redirect(302, metaUrl)));
  r = download(archive, kDest);
  assert(!r.ok);
  assert(r.error == "No safe HTTPS EPUB link available");
  assert(server().requests.size() == 6);
  std::printf("PASS: redirect loops stop after 5 hops with a clear error (EPUB and Archive lookup)\n");
}

void testSafetyLimits() {
  // Less than the 16 MB reserve free: refused before any request.
  resetWorld();
  fakesd::totalBytes = 64ULL * 1024 * 1024;
  fakesd::usedBytes = fakesd::totalBytes - 10ULL * 1024 * 1024;
  server().route(kUrl, epubFile(fx.v1));
  Result r = download(gutenbergBook(), kDest);
  assert(!r.ok);
  assert(r.error.rfind("Not enough SD space", 0) == 0);
  assert(server().requests.empty());

  // Plenty free: goes ahead.
  fakesd::usedBytes = 8ULL * 1024 * 1024;
  r = download(gutenbergBook(), kDest);
  assertDownloaded(r, kDest, fx.v1);

  // Content-Length above the 64 MB per-book cap: aborted at the first chunk.
  resetWorld();
  server().route(kUrl, [](const Request&) {
    Response resp;
    resp.headers = {{"Content-Length", "70000000"}};
    resp.body = fx.v1;
    return resp;
  });
  r = download(gutenbergBook(), kDest);
  assert(!r.ok);
  assert(r.error == "EPUB exceeds 64 MB safety limit");
  assert(server().requests.size() == 1);
  assert(!sdExists(kDest));
  assertNoStagingFiles(kDest);

  // Too little heap for a TLS handshake: refused before connecting.
  resetWorld();
  fakenet::heap().freeHeap = 30000;
  server().route(kUrl, epubFile(fx.v1));
  r = download(gutenbergBook(), kDest);
  assert(!r.ok);
  assert(r.error.rfind("Low memory for HTTPS", 0) == 0);
  assert(server().connections == 0);
  std::printf("PASS: SD reserve, 64 MB cap and TLS heap headroom enforced\n");
}

void testWifiLoss() {
  // Wi-Fi gone before starting.
  resetWorld();
  server().route(kUrl, epubFile(fx.v1));
  Options offline;
  offline.ensureWifi = [] { return false; };
  Result r = download(gutenbergBook(), kDest, offline);
  assert(!r.ok);
  assert(r.error == "Wi-Fi connection lost");
  assert(server().requests.empty());

  // Wi-Fi drops mid-book and cannot reconnect: progress is kept for later.
  resetWorld();
  server().route(kUrl, fakenet::sequence({fakenet::droppingAfter(epubFile(fx.v1), 8192), epubFile(fx.v1)}));
  int wifiChecks = 0;
  Options flaky;
  flaky.ensureWifi = [&wifiChecks] { return ++wifiChecks == 1; };
  r = download(gutenbergBook(), kDest, flaky);
  assert(!r.ok);
  assert(r.error == "Wi-Fi dropped at 8 KB - resume when reconnected");
  PartialInfo info;
  assert(inspectPartialDownload(kDest, info) && info.downloadedBytes == 8192);

  r = download(gutenbergBook(), kDest);
  assertDownloaded(r, kDest, fx.v1);
  assert(server().requests.back().header("range") == "bytes=8192-");
  std::printf("PASS: Wi-Fi loss reported; mid-download drop keeps the partial for a later resume\n");
}

void testTextOnlyVariant() {
  resetWorld();
  const std::string dest = buildBookEpubPath("Mary Shelley", "Frankenstein", true);
  server().route(kNoImagesUrl, epubFile(fx.v2, "\"noimg\""));
  Options textOnly;
  textOnly.noImages = true;
  const Result r = download(gutenbergBook(), dest, textOnly);
  assertDownloaded(r, dest, fx.v2);
  assert(server().requests.size() == 1);
  assert(server().requests[0].url() == kNoImagesUrl);
  assert(!sdExists(kDest));
  std::printf("PASS: text-only option downloads the .epub.noimages variant to the (Text) path\n");
}

void testInternetArchiveBook() {
  const std::string id = "frankenstein_1818";
  const std::string metaUrl = buildArchiveFilesMetadataUrl(id);
  const std::string fileUrl = "https://archive.org/download/frankenstein_1818/frankenstein_1818.epub";
  BookSummary book;
  book.source = Source::ARCHIVE;
  book.id = id;
  book.title = "Frankenstein";
  book.author = "Mary Shelley";

  resetWorld();
  server().route(metaUrl, fakenet::constant(fakenet::textResponse(200, R"({"result": [
      {"name": "frankenstein_1818_encrypted.epub", "format": "Encrypted EPUB", "size": "500000"},
      {"name": "frankenstein_1818.epub", "format": "EPUB", "size": "33000"}
  ]})", "application/json")));
  server().route(fileUrl, epubFile(fx.v1));
  Result r = download(book, kDest);
  assertDownloaded(r, kDest, fx.v1);
  assert(server().requests.size() == 2);
  assert(server().requests[0].url() == metaUrl);
  assert(server().requests[1].url() == fileUrl);
  assert(r.sawStage("Resolving Internet Archive EPUB file"));

  // Resuming reuses the saved file URL instead of resolving it again.
  resetWorld();
  writeSd(buildPartPath(kDest), fx.v1.substr(0, 5000));
  assert(savePartialMeta(kDest, PartialMeta{fileUrl, fx.v1.size(), "\"v1\""}));
  server().route(fileUrl, epubFile(fx.v1));
  r = download(book, kDest);
  assertDownloaded(r, kDest, fx.v1);
  assert(server().requests.size() == 1);
  assert(server().requests[0].header("range") == "bytes=5000-");
  std::printf("PASS: Internet Archive book resolves its EPUB via /metadata, resume skips the lookup\n");
}

void testStandardEbooksCredentialsStayOnOrigin() {
  resetWorld();
  BookSummary book;
  book.source = Source::STANDARD_EBOOKS;
  book.id = "mary-shelley/frankenstein";
  book.title = "Frankenstein";
  book.author = "Mary Shelley";
  book.epubUrl =
      "https://standardebooks.org/ebooks/mary-shelley/frankenstein/downloads/mary-shelley_frankenstein.epub";
  const std::string cdn = "https://cdn.standardebooks.example/files/frankenstein.epub";
  server().route(book.epubUrl, fakenet::constant(fakenet::redirect(302, cdn)));
  server().route(cdn, epubFile(fx.v1));

  Options patron;
  patron.patronEmail = "reader@example.com";
  const Result r = download(book, kDest, patron);
  assertDownloaded(r, kDest, fx.v1);
  assert(server().requests.size() == 2);
  assert(server().requests[0].header("authorization") == "Basic cmVhZGVyQGV4YW1wbGUuY29tOg==");
  assert(!server().requests[1].hasHeader("authorization"));  // Not leaked to the CDN
  std::printf("PASS: Standard Ebooks patron credentials sent to its origin only\n");
}

}  // namespace

int main() {
  fx.v1 = readSd("/fixtures/book_v1.epub");
  fx.v2 = readSd("/fixtures/book_v2.epub");
  fx.truncated = readSd("/fixtures/truncated.epub");
  fx.html = readSd("/fixtures/error.html");
  assert(fx.v1.size() > 30000 && !fx.v2.empty() && !fx.truncated.empty() && !fx.html.empty());

  testFreshDownload();
  testUnframedResponses();
  testResumesAfterConnectionDrop();
  testFlakyConnectionStillCompletes();
  testPauseThenResumeLater();
  testResumeDiscardedWhenServerFileChanged();
  testServerWithoutRangeSupport();
  testInconsistentPartialContentRestarts();
  testCrashRecoveryCommitsVerifiedPart();
  testRangePastEndCommitsCompletePart();
  testHtmlErrorPageRejected();
  testTruncatedZipNeverCommitted();
  testExistingBookSurvivesFailedRedownload();
  testHttpErrorsAndRetries();
  testRedirects();
  testRedirectLoopGivesUp();
  testSafetyLimits();
  testWifiLoss();
  testTextOnlyVariant();
  testInternetArchiveBook();
  testStandardEbooksCredentialsStayOnOrigin();
  std::printf("ALL FREEBOOKS DOWNLOAD TESTS PASSED\n");
  return 0;
}
"""


def main() -> int:
  cxx = shutil.which("c++") or shutil.which("clang++") or shutil.which("g++")
  if not cxx:
    print("ERROR: no C++ compiler found", file=sys.stderr)
    return 1

  with tempfile.TemporaryDirectory(prefix="crossdeck_freebooks_dl_test_") as tmp:
    tmp_path = Path(tmp)
    stub_dir = tmp_path / "stubs"
    sdk_dir = tmp_path / "sdk_net"
    fs_root = tmp_path / "sd"
    for d in (stub_dir, sdk_dir, fs_root):
      d.mkdir(parents=True, exist_ok=True)

    write_stubs(stub_dir, fs_root)
    write_fixtures(fs_root)
    # The real SDK client, copied away from its sibling SecureClient.h so that its
    # #include "SecureClient.h" resolves to the fake transport in host_net_fakes.
    shutil.copy(SDK_HTTP_CLIENT, sdk_dir / "SecureHttpClient.h")

    harness = tmp_path / "harness.cpp"
    harness.write_text(HARNESS_CPP, encoding="utf-8")
    exe = tmp_path / "freebooks_download_test"

    cmd = [
        cxx,
        "-std=c++20",
        "-O1",
        "-g",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-fsanitize=address,undefined",
        "-fno-sanitize-recover=undefined",
        '-DCROSSPOINT_VERSION="host-test"',
        f"-I{stub_dir}",
        f"-I{FAKES_DIR}",  # Must precede src/ so "network/*.h" resolve to the fakes
        f"-I{sdk_dir}",
        f"-I{ROOT / 'src'}",
        f"-I{ROOT / 'lib' / 'Memory'}",
        f"-I{ROOT / 'freeink-sdk' / 'libs' / 'network' / 'JsonSax' / 'include'}",
        f"-I{ROOT / 'freeink-sdk' / 'libs' / 'network' / 'Opds' / 'include'}",
        str(harness),
        str(ROOT / "src" / "util" / "FreeBooksClient.cpp"),
        str(ROOT / "freeink-sdk" / "libs" / "network" / "JsonSax" / "src" / "StreamingJsonParser.cpp"),
        "-o",
        str(exe),
    ]
    subprocess.check_call(cmd)
    subprocess.check_call([str(exe)])
  return 0


if __name__ == "__main__":
  raise SystemExit(main())
