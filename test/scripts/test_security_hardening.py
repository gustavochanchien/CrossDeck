#!/usr/bin/env python3
"""Security hardening regression tests for CrossDeck.

Compiles and runs real C++17 production headers/sources with ASan + UBSan:
  - src/network/WebServerSecurity.h (DNS rebinding, Origin/CSRF, header injection, passphrase)
  - src/network/ProtectedPaths.h (credential & Companion PWA isolation)
  - src/apps/P2pLink.cpp (ESP-NOW replay rejection, spoofed Accept rejection, OOB bounds)
  - src/apps/ChessEngine.h, BattleshipGame.h, MastermindGame.h

Also enforces static invariants across Wi-Fi Hotspot WPA2, HTTP/WebDAV/WASM/ZMachine
hardening, and Companion PWA / Web Flasher XSS sanitization.
"""

from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]

CPP_HARNESS = r"""
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include "network/OtaRelease.h"
#include "network/ProtectedPaths.h"
#include "network/WebServerSecurity.h"
#include "apps/P2pLink.h"
#include "apps/BattleshipGame.h"
#include "apps/ChessEngine.h"
#include "apps/MastermindGame.h"

static void testHostAllowlist() {
  // Local IPs, mDNS, device hostname, and localhost stay allowed
  assert(websec::isAllowedHost("192.168.4.1", "192.168.4.1"));
  assert(websec::isAllowedHost("192.168.1.42:80", "192.168.1.42"));
  assert(websec::isAllowedHost("crosspoint.local", "192.168.1.42"));
  assert(websec::isAllowedHost("CROSSPOINT.LOCAL.:8080", "192.168.1.42"));
  assert(websec::isAllowedHost("crossdeck.local", "192.168.1.42"));
  assert(websec::isAllowedHost("CrossPoint-Reader-AABBCCDDEEFF.local", "192.168.1.42", "CrossPoint-Reader-AABBCCDDEEFF"));
  assert(websec::isAllowedHost("localhost:8080", "192.168.1.42"));
  assert(websec::isAllowedHost("127.0.0.1:8080", "192.168.1.42"));
  assert(websec::isAllowedHost("[::1]:8080", "192.168.1.42"));

  // DNS-rebinding & foreign domains must be rejected
  assert(!websec::isAllowedHost("evil.example", "192.168.1.42"));
  assert(!websec::isAllowedHost("192.168.1.42.nip.io", "192.168.1.42"));
  assert(!websec::isAllowedHost("crosspoint.local.evil.com", "192.168.1.42"));
  assert(!websec::isAllowedHost("192.168.1.99", "192.168.1.42"));
  assert(!websec::isAllowedHost("user@192.168.1.42", "192.168.1.42"));
  assert(!websec::isAllowedHost("192.168.1.42:abc", "192.168.1.42"));
  assert(!websec::isAllowedHost("192.168.1.42/evil", "192.168.1.42"));
}

static void testOriginAndCrossSiteGuards() {
  // Same-origin browser requests and headerless CLI clients allowed
  assert(websec::isAllowedOrigin("", "192.168.4.1", "192.168.4.1"));
  assert(websec::isAllowedOrigin("http://192.168.4.1", "192.168.4.1", "192.168.4.1"));
  assert(websec::isAllowedOrigin("http://crosspoint.local", "crosspoint.local", "192.168.4.1"));
  assert(websec::isAllowedOrigin("http://localhost:8080", "localhost:8080", "192.168.1.10"));

  // Cross-origin, null sandbox origin, mismatched host, or weird schemes blocked
  assert(!websec::isAllowedOrigin("null", "192.168.4.1", "192.168.4.1"));
  assert(!websec::isAllowedOrigin("https://evil.example", "192.168.1.42", "192.168.1.42"));
  assert(!websec::isAllowedOrigin("http://192.168.1.42", "crosspoint.local", "192.168.1.42"));
  assert(!websec::isAllowedOrigin("file://192.168.4.1", "192.168.4.1", "192.168.4.1"));
  assert(!websec::isAllowedOrigin("http://attacker@192.168.4.1", "192.168.4.1", "192.168.4.1"));

  // Cross-site Fetch Metadata: allow top-level GET / navigation (PWA handoff), block mutations & /api/*
  assert(!websec::isBlockedCrossSiteRequest("cross-site", true, "/"));
  assert(!websec::isBlockedCrossSiteRequest("cross-site", true, "/send"));
  assert(!websec::isBlockedCrossSiteRequest("same-origin", false, "/delete"));
  assert(!websec::isBlockedCrossSiteRequest("same-origin", true, "/api/qr"));
  assert(websec::isBlockedCrossSiteRequest("cross-site", false, "/delete"));
  assert(websec::isBlockedCrossSiteRequest("cross-site", false, "/upload"));
  assert(websec::isBlockedCrossSiteRequest("cross-site", false, "/api/apps/install"));
  assert(websec::isBlockedCrossSiteRequest("cross-site", true, "/api/qr"));
  assert(websec::isBlockedCrossSiteRequest("cross-site", true, "/api/files"));
  assert(websec::isBlockedCrossSiteRequest("cross-site", true, "/download"));
  assert(websec::isBlockedCrossSiteRequest("cross-site", true, "/plugin"));

  // Referer fallback + Sec-Fetch-Mode + evaluateRequestSecurity (pre-body upload/PUT guard)
  assert(websec::isAllowedReferer("", "192.168.4.1", "192.168.4.1"));
  assert(websec::isAllowedReferer("http://192.168.4.1/files", "192.168.4.1", "192.168.4.1"));
  assert(websec::isAllowedReferer("http://crosspoint.local:80/files?p=/", "crosspoint.local", "192.168.1.42"));
  assert(!websec::isAllowedReferer("https://evil.example/attack.html", "192.168.1.42", "192.168.1.42"));
  assert(!websec::isAllowedReferer("javascript:alert(1)", "192.168.1.42", "192.168.1.42"));

  assert(!websec::isBlockedFetchMode("cors", false));
  assert(!websec::isBlockedFetchMode("same-origin", false));
  assert(!websec::isBlockedFetchMode("navigate", true));
  assert(!websec::isBlockedFetchMode("no-cors", true));
  assert(websec::isBlockedFetchMode("no-cors", false));
  assert(websec::isBlockedFetchMode("navigate", false));

  // Cross-origin no-cors upload (L-04 / NET-01) must be rejected before body write
  assert(websec::evaluateRequestSecurity("192.168.1.42", "http://localhost:8791", "", "cross-site", "no-cors", false,
                                         "/upload", "192.168.1.42") == websec::RequestDecision::CrossOrigin);
  // Missing Origin + no-cors mode or cross-origin Referer on POST must be rejected
  assert(websec::evaluateRequestSecurity("192.168.1.42", "", "https://evil.example/form", "", "navigate", false,
                                         "/upload", "192.168.1.42") == websec::RequestDecision::CrossOrigin);
  assert(websec::evaluateRequestSecurity("192.168.1.42", "", "", "", "no-cors", false, "/upload", "192.168.1.42") ==
         websec::RequestDecision::CrossSite);
  // DNS-rebinding WebDAV PUT must be rejected by Host check
  assert(websec::evaluateRequestSecurity("evil.example", "http://evil.example", "", "same-origin", "cors", false,
                                         "/book.epub", "192.168.1.42") == websec::RequestDecision::ForbiddenHost);
  // Same-origin portal upload, CLI/WebDAV client without Origin, and hosted PWA GET navigation stay allowed
  assert(websec::evaluateRequestSecurity("192.168.1.42", "http://192.168.1.42", "http://192.168.1.42/files",
                                         "same-origin", "cors", false, "/upload", "192.168.1.42") ==
         websec::RequestDecision::Allowed);
  assert(websec::evaluateRequestSecurity("192.168.1.42", "", "", "", "", false, "/book.epub", "192.168.1.42") ==
         websec::RequestDecision::Allowed);
  assert(websec::evaluateRequestSecurity("192.168.4.1", "", "https://crossdeck.app/", "cross-site", "navigate", true,
                                         "/", "192.168.4.1") == websec::RequestDecision::Allowed);
}

static void testWebSocketHeaderValidator() {
  // Valid device Host and same-device Origin (portal / on-device Companion PWA)
  assert(websec::isAllowedWebSocketHeader("Host", "192.168.4.1:81", "192.168.4.1"));
  assert(websec::isAllowedWebSocketHeader("Host", "crosspoint.local:81", "192.168.1.42"));
  assert(websec::isAllowedWebSocketHeader("Origin", "http://192.168.4.1", "192.168.4.1"));
  assert(websec::isAllowedWebSocketHeader("Origin", "http://crosspoint.local", "192.168.1.42"));
  assert(websec::isAllowedWebSocketHeader("Sec-Fetch-Site", "same-site", "192.168.4.1"));
  assert(websec::isAllowedWebSocketHeader("User-Agent", "Calibre/7.0", "192.168.1.42"));

  // Foreign Host, foreign/null/empty Origin, empty Host, and cross-site Fetch Metadata blocked
  assert(!websec::isAllowedWebSocketHeader("Host", "", "192.168.1.42"));
  assert(!websec::isAllowedWebSocketHeader("Host", "evil.example:81", "192.168.1.42"));
  assert(!websec::isAllowedWebSocketHeader("Origin", "", "192.168.1.42"));
  assert(!websec::isAllowedWebSocketHeader("Origin", "null", "192.168.1.42"));
  assert(!websec::isAllowedWebSocketHeader("Origin", "https://evil.example", "192.168.1.42"));
  assert(!websec::isAllowedWebSocketHeader("Origin", "http://localhost:8791", "192.168.1.42"));
  assert(websec::isAllowedWebSocketHeader("Origin", "http://localhost:8080", "127.0.0.1"));
  assert(!websec::isAllowedWebSocketHeader("Origin", "http://192.168.1.99", "192.168.1.42"));
  assert(!websec::isAllowedWebSocketHeader("Sec-Fetch-Site", "cross-site", "192.168.1.42"));
  assert(!websec::isAllowedWebSocketHeader("Sec-Fetch-Mode", "no-cors", "192.168.1.42"));
}

static void testHeaderAndFilenameSanitizers() {
  assert(websec::sanitizeHeaderFilename("book.epub") == "book.epub");
  assert(websec::sanitizeHeaderFilename("bad\"\r\nSet-Cookie: a=1;.epub") == "badSet-Cookie: a=1.epub");
  assert(websec::sanitizeHeaderFilename("\r\n\"\\/") == "download");

  assert(websec::isSafeFileNameComponent("Quotes.txt"));
  assert(websec::isSafeFileNameComponent("English Words.tsv"));
  assert(!websec::isSafeFileNameComponent(""));
  assert(!websec::isSafeFileNameComponent(".hidden"));
  assert(!websec::isSafeFileNameComponent("../wifi.json"));
  assert(!websec::isSafeFileNameComponent("sub/file.txt"));
  assert(!websec::isSafeFileNameComponent("a\\b.txt"));
  assert(!websec::isSafeFileNameComponent("bad\nname.txt"));

  const uint8_t rnd[websec::HOTSPOT_PASSPHRASE_LEN] = {0, 1, 2, 31, 32, 33, 64, 65, 127, 128, 254, 255};
  const std::string pass = websec::formatHotspotPassphrase(rnd);
  assert(pass.size() == 12);
  for (char c : pass) {
    assert(c != '0' && c != 'O' && c != '1' && c != 'I' && c != 'l');
  }

  // /api/qr redaction must scrub WIFI passwords while preserving SSID and non-WIFI payloads
  assert(websec::redactQrPayload("WIFI:T:WPA;S:MyHomeNet;P:SuperSecret123;;") ==
         "WIFI:T:WPA;S:MyHomeNet;P:[redacted];;");
  assert(websec::redactQrPayload("WIFI:T:WPA;S:Net;P:pa\\;ss\\:word;H:false;;") ==
         "WIFI:T:WPA;S:Net;P:[redacted];H:false;;");
  assert(websec::redactQrPayload("WIFI:T:nopass;S:Guest;P:;;") == "WIFI:T:nopass;S:Guest;P:;;");
  assert(websec::redactQrPayload("https://example.com/P:notwifi") == "https://example.com/P:notwifi");
}

static void testProtectedPathsHardening() {
  assert(protectedpaths::isSensitivePath("/.crosspoint/wifi.json"));
  assert(protectedpaths::isSensitivePath("/.crosspoint/opds_tokens.json"));
  assert(protectedpaths::isSensitivePath("/.crosspoint/lcp_passphrases.json"));
  assert(protectedpaths::isSensitivePath("/.crosspoint/lcp_device.json"));
  assert(protectedpaths::isSensitivePath("/.crossink/qr_wallet.json"));
  assert(protectedpaths::isSensitivePath("/.CROSSINK/QR_WALLET.JSON.tmp"));
  assert(protectedpaths::isSensitivePath("/.crossink/freebooks/config.json"));
  assert(protectedpaths::isSensitivePath("/.crossink/freebooks/config.json.bak"));
  assert(protectedpaths::isSensitivePath("/.crossink/app"));
  assert(protectedpaths::isSensitivePath("/.crossink/app/app.js"));
  assert(protectedpaths::isSensitivePath("/.crossink/app/../app/index.html"));
  assert(!protectedpaths::isPluginPath("/.crosspoint/opds_tokens.json"));
  assert(!protectedpaths::isPluginPath("/.crosspoint/lcp_passphrases.json"));
  assert(!protectedpaths::isPluginPath("/.crosspoint/lcp_device.json"));
  assert(!protectedpaths::isPluginPath("/.crossink/qr_wallet.json"));
  assert(!protectedpaths::isPluginPath("/.crossink/app/app.js"));
  assert(protectedpaths::isProtectedUserPath("/.crosspoint/anything"));
  assert(protectedpaths::isProtectedUserPath("/system volume information/foo"));
  assert(protectedpaths::isProtectedUserPath("/xtcache/bar"));
  // Regular user books and decks stay accessible
  assert(!protectedpaths::isSensitivePath("/Books/novel.epub"));
  assert(!protectedpaths::isProtectedUserPath("/Books/novel.epub"));
}

static void testP2pReplayAndSpoofingGuards() {
  p2p::P2pLink link;
  assert(link.begin(p2p::GameId::Chess));

  // Unsolicited Accept before we ever invited anyone must NOT connect
  const uint8_t attackerMac[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0x01};
  p2p::Packet fakeAccept{};
  fakeAccept.gameId = static_cast<uint8_t>(p2p::GameId::Chess);
  fakeAccept.type = static_cast<uint8_t>(p2p::MsgType::Accept);
  fakeAccept.seq = 1;
  uint8_t wire[p2p::PACKET_SIZE];
  p2p::serializePacket(fakeAccept, wire);
  link.injectRawFrame(attackerMac, wire, sizeof(wire));
  link.poll(50);
  assert(!link.isConnected());

  // Legitimate Invite connects as Guest
  const uint8_t peerMac[6] = {0xDE, 0xAD, 0xBE, 0xEF, 0x00, 0x02};
  p2p::Packet inv{};
  inv.gameId = static_cast<uint8_t>(p2p::GameId::Chess);
  inv.type = static_cast<uint8_t>(p2p::MsgType::Invite);
  inv.seq = 1;
  p2p::serializePacket(inv, wire);
  link.injectRawFrame(peerMac, wire, sizeof(wire));
  link.poll(100);
  assert(link.isConnected());

  // Move seq=10 accepted; older replayed seq=9 and duplicate seq=10 rejected; seq=11 accepted
  auto sendMove = [&](const uint8_t mac[6], uint16_t seq, uint8_t b0) {
    p2p::Packet mv{};
    mv.gameId = static_cast<uint8_t>(p2p::GameId::Chess);
    mv.type = static_cast<uint8_t>(p2p::MsgType::Move);
    mv.seq = seq;
    mv.payloadLen = 1;
    mv.payload[0] = b0;
    p2p::serializePacket(mv, wire);
    link.injectRawFrame(mac, wire, sizeof(wire));
  };

  sendMove(peerMac, 10, 0x11);
  sendMove(peerMac, 10, 0x22);      // duplicate -> drop
  sendMove(peerMac, 9, 0x33);       // older replay -> drop
  sendMove(attackerMac, 11, 0x44);  // wrong MAC -> drop
  sendMove(peerMac, 11, 0x55);      // valid next seq -> accept
  link.poll(200);

  p2p::Packet out{};
  assert(link.popIncoming(out) && out.seq == 10 && out.payload[0] == 0x11);
  assert(link.popIncoming(out) && out.seq == 11 && out.payload[0] == 0x55);
  assert(!link.popIncoming(out));

  // Verify OOB chess / battleship moves cannot crash or mutate board
  chess::Position pos;
  pos.resetStart();
  assert(!pos.makeMove({255, 255, 0}));
  battleship::Board board;
  board.randomizeFleet(1u);
  assert(!board.receiveShot(250, 250).valid);
}

static void testOtaUrlAllowlist() {
  assert(ota_release::isAllowedOtaUrl(
      "https://github.com/gustavochanchien/CrossDeck/releases/download/v2.0.0/crossdeck-x3-x4-v2.0.0.bin"));
  assert(ota_release::isAllowedOtaUrl("https://objects.githubusercontent.com/github-production-release-asset/123"));
  assert(ota_release::isAllowedOtaUrl("https://release-assets.githubusercontent.com/asset.bin"));
  assert(!ota_release::isAllowedOtaUrl("http://github.com/gustavochanchien/CrossDeck/releases/download/v2.0.0/fw.bin"));
  assert(!ota_release::isAllowedOtaUrl("https://evil.example/fw.bin"));
  assert(!ota_release::isAllowedOtaUrl("https://github.com.evil.example/fw.bin"));
  assert(!ota_release::isAllowedOtaUrl("https://github.com@evil.example/fw.bin"));
  assert(!ota_release::isAllowedOtaUrl("https://github.com:8443/fw.bin"));
  assert(!ota_release::isAllowedOtaUrl("https://github.com\\@evil.example/fw.bin"));
}

int main() {
  testHostAllowlist();
  testOriginAndCrossSiteGuards();
  testWebSocketHeaderValidator();
  testHeaderAndFilenameSanitizers();
  testProtectedPathsHardening();
  testP2pReplayAndSpoofingGuards();
  testOtaUrlAllowlist();
  std::puts("C++ security hardening harness (ASan/UBSan) passed.");
  return 0;
}
"""


def strip_cpp_comments(src: str) -> str:
    # Preserve string literals (e.g. "https://...") while stripping // and /* */ comments.
    pattern = re.compile(r'"(?:\\.|[^"\\])*"|/\*[\s\S]*?\*/|//[^\n]*')
    return pattern.sub(lambda m: m.group(0) if m.group(0).startswith('"') else "", src)


def run_cpp_harness() -> None:
    with tempfile.TemporaryDirectory(prefix="crossdeck-sec-") as tmp:
        tmp_path = Path(tmp)
        harness = tmp_path / "security_test.cpp"
        harness.write_text(CPP_HARNESS, encoding="utf-8")
        exe = tmp_path / "security_test"
        subprocess.run(
            [
                "c++",
                "-std=c++17",
                "-DSIMULATOR",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-fsanitize=address,undefined",
                "-I" + str(ROOT / "src"),
                str(harness),
                str(ROOT / "src/apps/P2pLink.cpp"),
                str(ROOT / "src/network/OtaRelease.cpp"),
                "-o",
                str(exe),
            ],
            check=True,
        )
        subprocess.run([str(exe)], check=True)


def check_static_security_invariants() -> None:
    ws_cpp = strip_cpp_comments((ROOT / "src/network/CrossPointWebServer.cpp").read_text(encoding="utf-8"))
    assert "enableCORS(true)" not in ws_cpp, "Wildcard CORS (enableCORS(true)) must remain disabled."
    assert "websec::evaluateRequestSecurity" in ws_cpp, "Unified Host/Origin/CSRF evaluator missing in web server."
    assert '"Referer"' in ws_cpp and '"Sec-Fetch-Mode"' in ws_cpp, (
        "Web server must collect Referer and Sec-Fetch-Mode headers for CSRF checks."
    )
    assert "String((char*)payload)" not in ws_cpp, "Unsafe NUL-dependent WebSocket payload cast found."
    assert "websec::redactQrPayload(" in ws_cpp, "/api/qr must redact WIFI passwords."
    assert ws_cpp.count("protectedpaths::isProtectedUserPath(") >= 8, (
        "All file endpoints (/api/files, /download, /upload, /mkdir, /rename, /move, /delete, WS) must use "
        "protectedpaths::isProtectedUserPath()."
    )

    obf_cpp = strip_cpp_comments((ROOT / "lib/Serialization/ObfuscationUtils.cpp").read_text(encoding="utf-8"))
    assert "deviceSecret(" in obf_cpp and "esp_fill_random(" in obf_cpp, (
        "ObfuscationUtils must derive credential obfuscation keys from DeviceSecret with per-entry random nonces."
    )

    # Verify Host/Origin/CSRF check precedes SD writes in canUpload and all 3 upload START handlers (L-04, NET-01)
    can_upload = re.search(r"bool\s+canUpload\([^)]*\)\s*override\s*\{[\s\S]*?\}", ws_cpp)
    assert can_upload and "isRequestSecurityAllowed" in can_upload.group(0), (
        "RouteHandler::canUpload must check isRequestSecurityAllowed before accepting multipart bodies."
    )
    for fn_name, write_marker in [
        ("CrossPointWebServer::handleUpload(", "openFileForWrite"),
        ("CrossPointWebServer::handlePluginFsUpload()", "ensureDirectoryExists"),
        ("CrossPointWebServer::handleFontUploadData()", "ensureFamilyDir"),
    ]:
        start = ws_cpp.find(fn_name)
        assert start != -1, f"Could not find {fn_name}"
        body = ws_cpp[start : start + 4000]
        sec_pos = body.find("isRequestSecurityAllowed(")
        write_pos = body.find(write_marker)
        assert sec_pos != -1 and write_pos != -1 and sec_pos < write_pos, (
            f"{fn_name} must check isRequestSecurityAllowed() before {write_marker}."
        )

    # Verify WebSocket server validates handshake headers on startup and resume (NET-02)
    assert "onValidateHttpHeader(" in ws_cpp and "websec::isAllowedWebSocketHeader(" in ws_cpp, (
        "WebSocket upload server (port 81) must validate handshake headers with onValidateHttpHeader."
    )
    assert ws_cpp.count("configureWebSocketSecurity();") >= 2, (
        "configureWebSocketSecurity() must run in both begin() and resumeTransferServices()."
    )

    ap_cpp = strip_cpp_comments(
        (ROOT / "src/activities/network/CrossPointWebServerActivity.cpp").read_text(encoding="utf-8")
    )
    assert "AP_PASSWORD = nullptr" not in ap_cpp, "Open unencrypted Hotspot AP_PASSWORD=nullptr must not return."
    assert "WIFI:T:WPA;S:" in ap_cpp, "Hotspot QR code must use WPA2 credentials."
    assert "esp_fill_random" in ap_cpp, "Hotspot passphrase must use hardware RNG (esp_fill_random)."

    dav_cpp = strip_cpp_comments((ROOT / "src/network/WebDAVHandler.cpp").read_text(encoding="utf-8"))
    assert "Content-Security-Policy" in dav_cpp and "sandbox" in dav_cpp, (
        "WebDAV GET must sandbox user files with Content-Security-Policy to prevent same-origin HTML/SVG XSS."
    )
    can_raw = re.search(r"bool\s+WebDAVHandler::canRaw\([^)]*\)\s*\{[\s\S]*?\}", dav_cpp)
    assert can_raw and "isRequestAllowed(" in can_raw.group(0), (
        "WebDAVHandler::canRaw must check Host/Origin before accepting PUT bodies."
    )
    dav_raw_start = dav_cpp.find("void WebDAVHandler::raw(")
    assert dav_raw_start != -1
    dav_raw_body = dav_cpp[dav_raw_start : dav_raw_start + 1800]
    assert (
        dav_raw_body.find("isRequestAllowed(") != -1
        and dav_raw_body.find("isRequestAllowed(") < dav_raw_body.find("openFileForWrite")
    ), "WebDAVHandler::raw must check isRequestAllowed() before opening .davtmp."

    wasm_cpp = strip_cpp_comments((ROOT / "src/apps/WasmAppActivity.cpp").read_text(encoding="utf-8"))
    assert "memoryInfo.initPages > 1" in wasm_cpp and "memoryInfo.maxPages = 1" in wasm_cpp, (
        "WasmAppActivity must enforce 1-page linear memory limit before loading modules."
    )

    app_store = strip_cpp_comments((ROOT / "src/apps/AppStore.cpp").read_text(encoding="utf-8"))
    assert "manifest.id = folderId;" in app_store, (
        "AppStore::scanInstalledWasmApps must pin manifest.id to folderId to isolate per-app KV storage."
    )
    assert "wasmLen > 65536" in app_store, "AppStore::installWasmApp must enforce 64 KB binary cap."

    chess_cpp = strip_cpp_comments((ROOT / "src/apps/ChessActivity.cpp").read_text(encoding="utf-8"))
    assert "m.from >= 64 || m.to >= 64" in chess_cpp, (
        "ChessActivity::commitMove must bounds-check m.from/m.to before indexing pos.sq[]."
    )

    zvm_cpp = strip_cpp_comments((ROOT / "src/util/ZMachine.cpp").read_text(encoding="utf-8"))
    assert "tmpFrames[i].stackBase > newSp" in zvm_cpp, (
        "ZMachine::restoreSnapshot must validate CallFrame stackBase/returnPc/numLocals bounds."
    )

    # Companion PWA & Web Flasher XSS guards: no raw dynamic err.message or w.location in innerHTML / HTML banners
    for rel in [
        "companion-app/app.js",
        "companion-app/sync-hub.js",
        "companion-app/apps-tab.js",
        "companion-app/hub-tools.js",
    ]:
        js = (ROOT / rel).read_text(encoding="utf-8")
        assert not re.search(r"innerHTML\s*=[^\n]*\$\{err\.message", js), (
            f"Unescaped err.message interpolated into innerHTML in {rel}"
        )
        assert not re.search(r"innerHTML\s*=[\s\S]{0,200}\$\{w\.location", js), (
            f"Unescaped w.location interpolated into innerHTML in {rel}"
        )

    flasher_js = (ROOT / "flasher/flasher.js").read_text(encoding="utf-8")
    assert "function escapeHtml(" in flasher_js, "flasher/flasher.js must define escapeHtml()."
    assert not re.search(r"showStatus\([^\n]*\$\{err\.message\}", flasher_js), (
        "Unescaped err.message in flasher/flasher.js showStatus HTML."
    )
    assert "<code>${file.name}</code>" not in flasher_js, "Unescaped file.name in flasher/flasher.js HTML."

    # TLS certificate verification: no setInsecure() anywhere in first-party src/ or lib/
    for root_dir in ("src", "lib"):
        for path in sorted((ROOT / root_dir).rglob("*")):
            if path.suffix not in (".h", ".hpp", ".c", ".cpp"):
                continue
            code = strip_cpp_comments(path.read_text(encoding="utf-8", errors="ignore"))
            assert "setInsecure(" not in code, f"Disallowed setInsecure() call found in {path.relative_to(ROOT)}"

    # Submodule OpdsImplicitAuth.cpp must be patched at build time to use tlstrust::configureClient
    pio_ini = (ROOT / "platformio.ini").read_text(encoding="utf-8")
    assert "pre:scripts/patch_opds_tls.py" in pio_ini, "platformio.ini must register pre:scripts/patch_opds_tls.py."
    opds_auth = ROOT / "freeink-sdk/libs/network/Opds/src/OpdsImplicitAuth.cpp"
    if opds_auth.is_file():
        import importlib.util

        spec = importlib.util.spec_from_file_location("patch_opds_tls", ROOT / "scripts/patch_opds_tls.py")
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        patched_opds = strip_cpp_comments(mod.patch_source(opds_auth.read_text(encoding="utf-8")))
        assert "setInsecure(" not in patched_opds, "Patched OpdsImplicitAuth.cpp must not call setInsecure()."
        assert "tlstrust::configureClient(http);" in patched_opds, (
            "Patched OpdsImplicitAuth.cpp must configure TLS via tlstrust::configureClient(http)."
        )

    # Curated root CA bundle must exist and every embedded PEM cert must parse and be unexpired
    tls_cpp = (ROOT / "lib/TlsTrust/TlsTrust.cpp").read_text(encoding="utf-8")
    raw_pems = re.findall(
        r"-----BEGIN CERTIFICATE-----\\n.*?-----END CERTIFICATE-----\\n",
        tls_cpp,
        flags=re.DOTALL,
    )
    assert len(raw_pems) >= 24, f"Expected >= 24 root CAs in lib/TlsTrust/TlsTrust.cpp, got {len(raw_pems)}"
    subjects = []
    for idx, chunk in enumerate(raw_pems):
        pem = "".join(re.findall(r'"([^"]*)"', '"' + chunk + '"')).replace("\\n", "\n")
        res = subprocess.run(
            ["openssl", "x509", "-noout", "-checkend", "0", "-subject"],
            input=pem,
            text=True,
            capture_output=True,
        )
        assert res.returncode == 0, f"Root CA #{idx + 1} in lib/TlsTrust/TlsTrust.cpp failed openssl validation: {res.stderr}"
        subjects.append(res.stdout)
    all_subjects = "\n".join(subjects)
    for required_ca in (
        "ISRG Root X1",
        "SSL.com TLS RSA Root CA 2022",
        "SSL.com Root Certification Authority RSA",
        "Go Daddy Root Certificate Authority - G2",
    ):
        assert required_ca in all_subjects, f"Missing required root CA '{required_ca}' in lib/TlsTrust/TlsTrust.cpp"

    wolfssl_patch = (ROOT / "scripts/patch_wolfssl.py").read_text(encoding="utf-8")
    assert "#define WOLFSSL_ALT_CERT_CHAINS" in wolfssl_patch, (
        "scripts/patch_wolfssl.py must define WOLFSSL_ALT_CERT_CHAINS for cross-signed chains (e.g. archive.org, gutenberg.org)."
    )
    for define, reason in (
        ("WOLFSSL_SHA384", "ecdsa-with-SHA384 chains (gutendex.com, api.mangadex.org) fail with HASH_TYPE_E -232"),
        ("WOLFSSL_SP_384", "fast-math P-384 makes the MangaDex handshake outlast its ~5 s edge timeout on ESP32-C3"),
    ):
        assert f"#define {define}" in wolfssl_patch, f"scripts/patch_wolfssl.py must define {define}: {reason}."

    # OTA updater must enforce GitHub host allow-list and mandatory SHA-256 verification
    ota_cpp = strip_cpp_comments((ROOT / "src/network/OtaUpdater.cpp").read_text(encoding="utf-8"))
    assert "ota_release::isAllowedOtaUrl(" in ota_cpp, "OtaUpdater must enforce ota_release::isAllowedOtaUrl."
    assert "if (!hasExpectedSha256)" in ota_cpp, "OtaUpdater must refuse OTA assets without a SHA-256 digest."

    # KOReader sync must default scheme-less URLs to https:// and withhold Basic auth on plain http://
    kr_store = strip_cpp_comments(
        (ROOT / "lib/KOReaderSync/KOReaderCredentialStore.cpp").read_text(encoding="utf-8")
    )
    assert 'url = "https://" + serverUrl;' in kr_store, (
        "KOReaderCredentialStore must default scheme-less server URLs to https://."
    )
    kr_client = strip_cpp_comments((ROOT / "lib/KOReaderSync/KOReaderSyncClient.cpp").read_text(encoding="utf-8"))
    assert "isHttpsUrl(" in kr_client, "KOReaderSyncClient must guard Basic auth with isHttpsUrl()."
    sync_req = strip_cpp_comments((ROOT / "src/sync/SyncRequest.cpp").read_text(encoding="utf-8"))
    assert "KOReaderCredentialStore::isHttpsUrl(" in sync_req, (
        "SyncRequest must not send Basic auth over plain http://."
    )


def main() -> None:
    run_cpp_harness()
    check_static_security_invariants()
    print("ALL CrossDeck security hardening checks PASSED.")


if __name__ == "__main__":
    main()
