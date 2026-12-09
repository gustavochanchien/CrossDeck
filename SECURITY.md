# Security Policy

## Security Model Overview

CrossDeck is an offline-first microcontroller OS for pocket e-ink hardware:

- **Local-Only Networking:** Wi-Fi stays off during normal use. File transfer and Companion PWA access run only when you explicitly start Hotspot or Join Wi-Fi mode.
- **Sandboxed WASM Apps:** Third-party `.wasm` apps run inside the `wasm3` interpreter with a 64 KB linear memory cap, per-app sandboxed KV directories under `/.crossink/apps/<id>/data/`, no direct filesystem or raw network access, and a hardware-enforced **hold `Back` for 1.2 s** emergency exit.
- **ESP-NOW P2P Games:** Peer-to-peer multiplayer operates strictly over short-range local ESP-NOW frames during active multiplayer sessions.

## Reporting a Vulnerability

If you discover a security issue — such as a WASM sandbox escape, path traversal in the local web server, OTA verification bypass, or unsafe memory handling when parsing untrusted EPUB/SQLite/SD files — please report it responsibly:

1. **Preferred:** Open a [GitHub Private Security Advisory](https://github.com/gustavochanchien/CrossDeck/security/advisories/new) on this repository.
2. Include a clear description, affected firmware version/commit, target hardware, and minimal reproduction steps.

Please avoid posting unpatched exploits publicly before a fix is available.
