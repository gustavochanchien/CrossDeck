#!/usr/bin/env python3
"""Host ASan/UBSan download tests for Neko-Lite manga chapters.

Runs the real neko::fetchAtHomeServer(), neko::PageSession and neko::downloadPageToFile()
(normally compiled out of host tests) on top of the unmodified freeink-sdk SecureHttpClient,
whose TLS transport is swapped for the scripted fake HTTPS server in
test/scripts/host_net_fakes. The downloaded pages are then packed with the real
buildChapterXtc() and read back with the real XtcParser, as the reader would open them.
"""

from __future__ import annotations

import base64
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
ROOT = SCRIPT_DIR.parents[1]
FAKES_DIR = SCRIPT_DIR / "host_net_fakes"
SDK_HTTP_CLIENT = ROOT / "freeink-sdk" / "libs" / "network" / "SecureNet" / "include" / "SecureHttpClient.h"

sys.path.insert(0, str(SCRIPT_DIR))
from test_neko_lite import EMBEDDED_VP8_B64, write_stubs  # noqa: E402  (shared HalStorage/decoder stubs)

# PNG signature + IHDR only: 1200x1800 gray (decodable at full resolution) and a 4299x6071
# gray print master (decodable, but oversized: Neko-Lite prefers the /data-saver/ copy).
VALID_PNG_HEADER = b"\x89PNG\r\n\x1a\n\x00\x00\x00\x0dIHDR\x00\x00\x04\xb0\x00\x00\x07\x08\x08\x00\x00\x00\x00"
MEGA_PNG_HEADER = b"\x89PNG\r\n\x1a\n\x00\x00\x00\x0dIHDR\x00\x00\x10\xcb\x00\x00\x17\xb7\x08\x00\x00\x00\x00"


def write_fixtures(fs_root: Path) -> None:
  fixtures = fs_root / "fixtures"
  fixtures.mkdir(parents=True, exist_ok=True)
  (fixtures / "page.webp").write_bytes(base64.b64decode(EMBEDDED_VP8_B64))
  (fixtures / "valid_header.png").write_bytes(VALID_PNG_HEADER)
  (fixtures / "mega_header.png").write_bytes(MEGA_PNG_HEADER)


HARNESS_CPP = r"""
#include <FakeNet.h>
#include <HalStorage.h>
#include <Xtc/XtcParser.h>

#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

#include "util/MangaDexClient.h"
#include "util/MangaXtcBuilder.h"

using fakenet::Request;
using fakenet::Response;
using fakenet::server;

namespace {

const std::string kChapterId = "6310f6a1-17ee-4890-b837-2ec1b372905b";
const std::string kAtHomeUrl = "https://api.mangadex.org/at-home/server/" + kChapterId;
const std::string kCdn = "https://cmdxd98sb0x3yprd.mangadex.network";
const std::string kCdn2 = "https://uploads.mangadex.org";
const std::string kHash = "3e7f1a2b9c0d";
const std::string kTmpDir = "/.crossink/neko/tmp";
const std::string kPageDest = kTmpDir + "/page.img";

std::string readSd(const std::string& path) {
  std::ifstream in(mapHostPath(path), std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

bool sdExists(const std::string& path) { return Storage.exists(path.c_str()); }

void makeSdDir(const std::string& path) { std::filesystem::create_directories(mapHostPath(path)); }

struct Fixtures {
  std::string webp, validPng, megaPng;
} fx;

void resetWorld() {
  fakenet::resetAll();
  std::error_code ec;
  std::filesystem::remove_all(mapHostPath("/Manga"), ec);
  std::filesystem::remove_all(mapHostPath(kTmpDir), ec);
  makeSdDir(kTmpDir);
}

std::string dataUrl(const std::string& base, const std::string& file) { return base + "/data/" + kHash + "/" + file; }
std::string saverUrl(const std::string& base, const std::string& file) {
  return base + "/data-saver/" + kHash + "/" + file;
}

std::string atHomeJson(const std::string& baseUrl, int pages) {
  std::string data, saver;
  for (int i = 1; i <= pages; ++i) {
    if (i > 1) {
      data += ",";
      saver += ",";
    }
    data += "\"" + std::to_string(i) + "-page.webp\"";
    saver += "\"" + std::to_string(i) + "-page.jpg\"";
  }
  return R"({"result":"ok","baseUrl":")" + baseUrl + R"(","chapter":{"hash":")" + kHash + R"(","data":[)" + data +
         R"(],"dataSaver":[)" + saver + "]}}";
}

Response jsonOk(const std::string& body) { return fakenet::textResponse(200, body, "application/json"); }

fakenet::Handler imageFile(const std::string& body, const char* type = "image/webp") {
  return fakenet::staticFile(body, "", type);
}

struct PageResult {
  bool ok = false;
  std::string error;
  bool earlyRejected = false;
};

PageResult fetchPage(neko::PageSession& session, const std::string& url, const std::string& dest,
                     const std::function<bool()>& shouldCancel = {},
                     neko::PageSession::EarlyRejectFn earlyReject = nullptr) {
  PageResult r;
  const bool cancelFlag = false;
  r.ok = session.downloadToFile(url, dest, &cancelFlag, r.error, shouldCancel, earlyReject, nullptr,
                                &r.earlyRejected);
  assert(fakenet::powerSaveGuardDepth() == 0);  // Power-save restored after every page
  assert(!sdExists(dest + ".part"));             // Staging file never left behind
  return r;
}

// Same header policy NekoLiteActivity::downloadBestPage() installs when a /data-saver/ copy exists.
bool rejectLikeNekoLite(const uint8_t* prefix, size_t len, void*) {
  return neko::shouldEarlyRejectPrimary(neko::probeImageHeaderBytes(prefix, len));
}

bool rejects(const std::string& bytes) {
  return rejectLikeNekoLite(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), nullptr);
}

// ---------------------------------------------------------------------------

void testChapterDownloadEndToEnd() {
  resetWorld();
  server().route(kAtHomeUrl, jsonOk(atHomeJson(kCdn, 3)));
  for (int i = 1; i <= 3; ++i) server().route(dataUrl(kCdn, std::to_string(i) + "-page.webp"), imageFile(fx.webp));

  neko::AtHomeInfo info;
  std::string err;
  assert(neko::fetchAtHomeServer(kChapterId, info, err));
  assert(err.empty());
  assert(info.hasFullQuality());
  assert(info.pageCount() == 3);
  assert(fakenet::powerSaveGuardDepth() == 0);

  neko::PageSession session;
  std::vector<std::string> pages;
  for (size_t i = 0; i < info.pageCount(); ++i) {
    const std::string dest = kTmpDir + "/page_" + std::to_string(i) + ".img";
    const PageResult r = fetchPage(session, info.pageUrl(i), dest);
    assert(r.ok);
    assert(r.error.empty());
    assert(readSd(dest) == fx.webp);
    pages.push_back(dest);
  }
  assert(session.totalBytesDownloaded() == 3 * fx.webp.size());
  session.close();

  // One connection for the API, one kept-alive TLS session shared by all three pages.
  assert(server().requests.size() == 4);
  assert(server().connections == 2);
  assert(server().requests[0].url() == kAtHomeUrl);
  assert(server().requests[0].header("accept") == "application/json");
  for (size_t i = 1; i < server().requests.size(); ++i) {
    assert(server().requests[i].connectionId == server().requests[1].connectionId);
    assert(server().requests[i].header("accept").find("image/webp") != std::string::npos);
  }
  for (const auto& req : server().requests) {
    assert(req.tlsVerified);
    assert(req.powerSaveGuards >= 1);
    assert(req.header("accept-encoding") == "identity");
    assert(req.header("user-agent").rfind("CrossDeck-ESP32-", 0) == 0);
  }

  // Pack the pages into the offline chapter the reader opens.
  const std::string xtcPath = neko::buildChapterXtcPath("Frieren", "1", kChapterId);
  size_t packed = 0;
  assert(neko::buildChapterXtc(pages, kTmpDir + "/page.bmp", xtcPath, "Frieren - Ch. 1", "MangaDex / Neko-Lite", 528,
                               792, nullptr, nullptr, &packed));
  assert(packed == 3);
  assert(neko::isOfflineChapterComplete(xtcPath, 3));
  xtc::XtcParser parser;
  assert(parser.open(xtcPath.c_str()) == xtc::XtcError::OK);
  assert(parser.getPageCount() == 3);
  assert(parser.getTitle() == "Frieren - Ch. 1");
  parser.close();
  std::printf("PASS: chapter download: at-home lookup, 3 pages over one TLS session, packed into a readable XTC\n");
}

void testPageRetries() {
  const std::string url = dataUrl(kCdn, "1-page.webp");

  // Connection drop, then a 503, then success: each retry on a fresh connection.
  resetWorld();
  server().route(url, fakenet::sequence({fakenet::droppingAfter(imageFile(fx.webp), 100),
                                         fakenet::constant(fakenet::textResponse(503, "busy")),
                                         imageFile(fx.webp)}));
  neko::PageSession session;
  PageResult r = fetchPage(session, url, kPageDest);
  assert(r.ok);
  assert(readSd(kPageDest) == fx.webp);
  assert(server().requests.size() == 3);
  assert(server().connections == 3);  // A half-read socket is never reused
  assert(server().requests[1].atMs - server().requests[0].atMs >= 400);
  assert(server().requests[2].atMs - server().requests[1].atMs >= 800);

  // 429 backs off for 2.5 s before retrying.
  resetWorld();
  server().route(url, fakenet::sequence({fakenet::constant(fakenet::textResponse(429, "slow down")),
                                         imageFile(fx.webp)}));
  neko::PageSession rateLimited;
  r = fetchPage(rateLimited, url, kPageDest);
  assert(r.ok);
  assert(server().requests[1].atMs - server().requests[0].atMs >= 2500);
  std::printf("PASS: dropped/503/429 page downloads retried with back-off on fresh connections\n");
}

void testPageFailuresLeaveNothing() {
  const std::string url = dataUrl(kCdn, "1-page.webp");

  // Every attempt drops mid-image: gives up after 3 and leaves no file.
  resetWorld();
  server().route(url, fakenet::droppingAfter(imageFile(fx.webp), 100));
  neko::PageSession session;
  PageResult r = fetchPage(session, url, kPageDest);
  assert(!r.ok);
  assert(r.error.rfind("Page download failed (TLS/network", 0) == 0);  // Not "HTTP 200"
  assert(server().requests.size() == 3);
  assert(!sdExists(kPageDest));

  // 404 is final: one request.
  resetWorld();
  server().route(url, fakenet::constant(fakenet::textResponse(404, "gone")));
  neko::PageSession missing;
  r = fetchPage(missing, url, kPageDest);
  assert(!r.ok);
  assert(r.error == "Page download failed (HTTP 404)");
  assert(server().requests.size() == 1);
  assert(!sdExists(kPageDest));

  // A previous page at the same path is replaced only by a complete new one.
  resetWorld();
  {
    std::ofstream(mapHostPath(kPageDest), std::ios::binary) << "previous page";
  }
  server().route(url, fakenet::droppingAfter(imageFile(fx.webp), 100));
  neko::PageSession flaky;
  r = fetchPage(flaky, url, kPageDest);
  assert(!r.ok);
  assert(readSd(kPageDest) == "previous page");
  std::printf("PASS: failed page downloads leave no partial files and report drops as network errors\n");
}

void testCancel() {
  resetWorld();
  const std::string url = dataUrl(kCdn, "1-page.webp");
  const std::string big = fx.webp + std::string(256 * 1024, '\0');
  server().route(url, imageFile(big));

  neko::PageSession session;
  int polls = 0;
  PageResult r = fetchPage(session, url, kPageDest, [&polls] { return ++polls > 20; });
  assert(!r.ok);
  assert(r.error == "Download cancelled");
  assert(!sdExists(kPageDest));
  assert(server().bytesRead < big.size() / 2);  // Stopped well before the end

  // Cancel flag already set (user backed out): nothing is requested.
  const size_t before = server().requests.size();
  const bool cancelled = true;
  std::string err;
  assert(!session.downloadToFile(url, kPageDest, &cancelled, err));
  assert(err == "Download cancelled");
  assert(server().requests.size() == before);

  // The same session still works afterwards, on a new connection.
  r = fetchPage(session, url, kPageDest);
  assert(r.ok);
  assert(readSd(kPageDest) == big);
  assert(server().connections == 2);
  std::printf("PASS: cancel mid-page stops the transfer, cleans up, and the session recovers\n");
}

void testKeepAliveAndTlsHeadroom() {
  resetWorld();
  const std::string a1 = dataUrl(kCdn, "1-page.webp");
  const std::string a2 = dataUrl(kCdn, "2-page.webp");
  const std::string b1 = dataUrl(kCdn2, "3-page.webp");
  for (const auto& url : {a1, a2, b1}) server().route(url, imageFile(fx.webp));

  neko::PageSession session;
  assert(fetchPage(session, a1, kPageDest).ok);

  // Heap is low, but the TLS session to this CDN is already open: page 2 must not be refused.
  fakenet::heap().freeHeap = 30000;
  assert(fetchPage(session, a2, kPageDest).ok);
  assert(server().connections == 1);

  // A different CDN node needs a fresh handshake, which low heap does refuse.
  PageResult r = fetchPage(session, b1, kPageDest);
  assert(!r.ok);
  assert(r.error.rfind("Low memory for HTTPS", 0) == 0);
  assert(server().connections == 1);

  fakenet::heap() = fakenet::Heap{};
  assert(fetchPage(session, b1, kPageDest).ok);
  assert(server().connections == 2);
  assert(server().requests.back().connectionId == 2);
  std::printf("PASS: pages reuse one TLS session per CDN node; heap gate applies only to new handshakes\n");
}

void testOversizedPrimaryRejectedFromHeader() {
  // Sanity: the fixtures sit on the expected side of Neko-Lite's policy.
  assert(rejects(fx.megaPng));
  assert(!rejects(fx.validPng));
  assert(!rejects(fx.webp));

  resetWorld();
  const std::string primary = dataUrl(kCdn, "1-print-master.png");
  const std::string fallback = saverUrl(kCdn, "1-print-master.jpg");
  const std::string masterPng = fx.megaPng + std::string(300 * 1024, '\0');
  server().route(primary, imageFile(masterPng, "image/png"));
  server().route(fallback, imageFile(fx.webp));

  neko::PageSession session;
  PageResult r = fetchPage(session, primary, kPageDest, {}, &rejectLikeNekoLite);
  assert(!r.ok);
  assert(r.earlyRejected);
  assert(r.error == "Skipped oversized or unsupported primary image");
  assert(!sdExists(kPageDest));
  assert(server().bytesRead < 8 * 1024);  // Abandoned after the header, not 300 KB

  r = fetchPage(session, fallback, kPageDest);
  assert(r.ok);
  assert(readSd(kPageDest) == fx.webp);

  // A normal page passes the same header check and downloads in full.
  const std::string normal = dataUrl(kCdn, "2-page.png");
  const std::string normalPng = fx.validPng + std::string(20 * 1024, '\0');
  server().route(normal, imageFile(normalPng, "image/png"));
  r = fetchPage(session, normal, kPageDest, {}, &rejectLikeNekoLite);
  assert(r.ok);
  assert(!r.earlyRejected);
  assert(readSd(kPageDest) == normalPng);
  std::printf("PASS: oversized print-master PNG abandoned after its header; data-saver copy fetched instead\n");
}

void testRedirects() {
  const std::string url = dataUrl(kCdn, "1-page.webp");
  const std::string moved = dataUrl(kCdn, "moved.webp");

  resetWorld();
  server().route(url, fakenet::constant(fakenet::redirect(302, "/data/" + kHash + "/moved.webp")));
  server().route(moved, imageFile(fx.webp));
  neko::PageSession session;
  PageResult r = fetchPage(session, url, kPageDest);
  assert(r.ok);
  assert(readSd(kPageDest) == fx.webp);
  assert(server().requests.size() == 2);
  assert(server().requests[1].url() == moved);

  // https -> http downgrade is never followed.
  resetWorld();
  server().route(url, fakenet::constant(fakenet::redirect(302, "http://cdn.example.org/1-page.webp")));
  neko::PageSession downgraded;
  r = fetchPage(downgraded, url, kPageDest);
  assert(!r.ok);
  assert(!sdExists(kPageDest));
  for (const auto& req : server().requests) assert(req.url() == url);
  std::printf("PASS: page redirects followed over HTTPS; https->http downgrade refused\n");
}

void testRefusalsAndApiErrors() {
  resetWorld();
  neko::PageSession session;
  PageResult r = fetchPage(session, "http://uploads.mangadex.org/data/abc/1.png", kPageDest);
  assert(!r.ok);
  assert(r.error == "Refused non-HTTPS page URL");
  assert(server().connections == 0);

  neko::AtHomeInfo info;
  std::string err;
  assert(!neko::fetchAtHomeServer("not-a-chapter-id", info, err));
  assert(err == "Invalid chapter ID");
  assert(server().requests.empty());

  // 404 from the API is final.
  server().route(kAtHomeUrl, fakenet::constant(fakenet::textResponse(404, "{}", "application/json")));
  assert(!neko::fetchAtHomeServer(kChapterId, info, err));
  assert(err == "Chapter server failed (HTTP 404)");
  assert(server().requests.size() == 1);

  // 429 waits 3 s, then succeeds.
  resetWorld();
  server().route(kAtHomeUrl, fakenet::sequence({fakenet::constant(fakenet::textResponse(429, "{}")),
                                                fakenet::constant(jsonOk(atHomeJson(kCdn, 2)))}));
  assert(neko::fetchAtHomeServer(kChapterId, info, err));
  assert(info.pageCount() == 2);
  assert(server().requests[1].atMs - server().requests[0].atMs >= 3000);

  // The API connection keeps dropping mid-reply: reported as a network failure after 3 tries.
  resetWorld();
  server().route(kAtHomeUrl, fakenet::droppingAfter(fakenet::constant(jsonOk(atHomeJson(kCdn, 2))), 20));
  assert(!neko::fetchAtHomeServer(kChapterId, info, err));
  assert(err.rfind("Chapter server failed (TLS/network", 0) == 0);
  assert(server().requests.size() == 3);

  // A chapter server handing out plain-http page hosts is refused.
  resetWorld();
  server().route(kAtHomeUrl, jsonOk(atHomeJson("http://evil.example", 2)));
  assert(!neko::fetchAtHomeServer(kChapterId, info, err));
  assert(info.pageUrl(0).empty());

  // Low heap: refused before connecting.
  resetWorld();
  fakenet::heap().freeHeap = 30000;
  server().route(kAtHomeUrl, jsonOk(atHomeJson(kCdn, 2)));
  assert(!neko::fetchAtHomeServer(kChapterId, info, err));
  assert(err.rfind("Low memory for HTTPS", 0) == 0);
  assert(server().connections == 0);
  std::printf("PASS: non-HTTPS pages, bad chapter IDs, API 404/429, http page hosts and low heap handled\n");
}

void testCoverDownload() {
  resetWorld();
  makeSdDir("/Manga/Frieren");
  const std::string cover = "https://uploads.mangadex.org/covers/" + kChapterId + "/cover.jpg.512.jpg";
  server().route(cover, imageFile(fx.webp, "image/jpeg"));
  const bool cancelled = false;
  std::string err;
  assert(neko::downloadPageToFile(cover, "/Manga/Frieren/cover.jpg", &cancelled, err));
  assert(err.empty());
  assert(readSd("/Manga/Frieren/cover.jpg") == fx.webp);
  assert(!sdExists("/Manga/Frieren/cover.jpg.part"));
  assert(fakenet::powerSaveGuardDepth() == 0);
  std::printf("PASS: one-shot series cover download\n");
}

}  // namespace

int main() {
  fx.webp = readSd("/fixtures/page.webp");
  fx.validPng = readSd("/fixtures/valid_header.png");
  fx.megaPng = readSd("/fixtures/mega_header.png");
  assert(!fx.webp.empty() && !fx.validPng.empty() && !fx.megaPng.empty());

  testChapterDownloadEndToEnd();
  testPageRetries();
  testPageFailuresLeaveNothing();
  testCancel();
  testKeepAliveAndTlsHeadroom();
  testOversizedPrimaryRejectedFromHeader();
  testRedirects();
  testRefusalsAndApiErrors();
  testCoverDownload();
  std::printf("ALL NEKO-LITE DOWNLOAD TESTS PASSED\n");
  return 0;
}
"""


def main() -> int:
  cxx = shutil.which("c++") or shutil.which("clang++") or shutil.which("g++")
  if not cxx:
    print("FAIL: no C++ compiler found", file=sys.stderr)
    return 1

  with tempfile.TemporaryDirectory(prefix="crossdeck_neko_dl_test_") as tmp:
    tmp_dir = Path(tmp)
    stub_dir = tmp_dir / "stubs"
    sdk_dir = tmp_dir / "sdk_net"
    fs_root = tmp_dir / "sd"
    for d in (stub_dir, sdk_dir, fs_root):
      d.mkdir(parents=True, exist_ok=True)

    write_stubs(stub_dir, fs_root)
    write_fixtures(fs_root)
    # The real SDK client, copied away from its sibling SecureClient.h so that its
    # #include "SecureClient.h" resolves to the fake transport in host_net_fakes.
    shutil.copy(SDK_HTTP_CLIENT, sdk_dir / "SecureHttpClient.h")

    harness = tmp_dir / "harness.cpp"
    harness.write_text(HARNESS_CPP, encoding="utf-8")
    exe = tmp_dir / "neko_download_test"

    cmd = [
        cxx,
        "-std=c++20",
        "-O1",
        "-g",
        "-Wall",
        "-Wextra",
        "-Wno-parentheses",
        "-Werror",
        "-fsanitize=address,undefined",
        "-fno-sanitize-recover=undefined",
        '-DCROSSPOINT_VERSION="host-test"',
        f"-I{stub_dir}",
        f"-I{FAKES_DIR}",  # Must precede src/ so "network/*.h" resolve to the fakes
        f"-I{sdk_dir}",
        f"-I{ROOT / 'src'}",
        f"-I{ROOT / 'lib' / 'WebpToBmpConverter'}",
        f"-I{ROOT / 'lib' / 'GfxRenderer'}",
        f"-I{ROOT / 'lib' / 'Memory'}",
        f"-I{ROOT / 'lib' / 'Xtc'}",
        f"-I{ROOT / 'lib' / 'FsHelpers'}",
        f"-I{ROOT / 'lib' / 'Utf8'}",
        f"-I{ROOT / 'freeink-sdk' / 'libs' / 'network' / 'JsonSax' / 'include'}",
        str(harness),
        str(ROOT / "src" / "util" / "MangaDexClient.cpp"),
        str(ROOT / "src" / "util" / "MangaXtcBuilder.cpp"),
        str(ROOT / "lib" / "FsHelpers" / "FsHelpers.cpp"),
        str(ROOT / "lib" / "Utf8" / "Utf8.cpp"),
        str(ROOT / "lib" / "WebpToBmpConverter" / "WebpToBmpConverter.cpp"),
        str(ROOT / "lib" / "GfxRenderer" / "BmpStreamWriter.cpp"),
        str(ROOT / "lib" / "GfxRenderer" / "BitmapHelpers.cpp"),
        str(ROOT / "lib" / "Xtc" / "Xtc" / "XtcParser.cpp"),
        str(ROOT / "freeink-sdk" / "libs" / "network" / "JsonSax" / "src" / "StreamingJsonParser.cpp"),
        "-o",
        str(exe),
    ]
    subprocess.check_call(cmd)
    subprocess.check_call([str(exe)])

  return 0


if __name__ == "__main__":
  raise SystemExit(main())
