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

  const uint8_t rnd[8] = {0, 1, 2, 31, 32, 33, 254, 255};
  const std::string pass = websec::formatHotspotPassphrase(rnd);
  assert(pass.size() == 8);
  for (char c : pass) {
    assert(c != '0' && c != 'O' && c != '1' && c != 'I' && c != 'l');
  }
}

static void testProtectedPathsHardening() {
  assert(protectedpaths::isSensitivePath("/.crosspoint/wifi.json"));
  assert(protectedpaths::isSensitivePath("/.crossink/qr_wallet.json"));
  assert(protectedpaths::isSensitivePath("/.CROSSINK/QR_WALLET.JSON.tmp"));
  assert(protectedpaths::isSensitivePath("/.crossink/app"));
  assert(protectedpaths::isSensitivePath("/.crossink/app/app.js"));
  assert(protectedpaths::isSensitivePath("/.crossink/app/../app/index.html"));
  assert(!protectedpaths::isPluginPath("/.crossink/qr_wallet.json"));
  assert(!protectedpaths::isPluginPath("/.crossink/app/app.js"));
  // Regular user books and decks stay accessible
  assert(!protectedpaths::isSensitivePath("/Books/novel.epub"));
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

int main() {
  testHostAllowlist();
  testOriginAndCrossSiteGuards();
  testHeaderAndFilenameSanitizers();
  testProtectedPathsHardening();
  testP2pReplayAndSpoofingGuards();
  std::puts("C++ security hardening harness (ASan/UBSan) passed.");
  return 0;
}
"""


def strip_cpp_comments(src: str) -> str:
    src = re.sub(r"/\*[\s\S]*?\*/", "", src)
    src = re.sub(r"//[^\n]*", "", src)
    return src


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
                "-o",
                str(exe),
            ],
            check=True,
        )
        subprocess.run([str(exe)], check=True)


def check_static_security_invariants() -> None:
    ws_cpp = strip_cpp_comments((ROOT / "src/network/CrossPointWebServer.cpp").read_text(encoding="utf-8"))
    assert "enableCORS(true)" not in ws_cpp, "Wildcard CORS (enableCORS(true)) must remain disabled."
    assert "websec::isAllowedHost" in ws_cpp, "DNS-rebinding Host allowlist middleware missing."
    assert "websec::isAllowedOrigin" in ws_cpp, "Cross-origin Origin middleware missing."
    assert "websec::isBlockedCrossSiteRequest" in ws_cpp, "Sec-Fetch-Site cross-site guard missing."
    assert "String((char*)payload)" not in ws_cpp, "Unsafe NUL-dependent WebSocket payload cast found."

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


def main() -> None:
    run_cpp_harness()
    check_static_security_invariants()
    print("ALL CrossDeck security hardening checks PASSED.")


if __name__ == "__main__":
    main()
