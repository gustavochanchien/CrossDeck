# Security Policy

## Security Model Overview

CrossDeck is an offline-first microcontroller OS for pocket e-ink hardware:

- **WPA2-Protected Local Hotspot & Hardened HTTP Server:** Wi-Fi stays off during normal use. File transfer and Companion PWA access run only when you explicitly start Hotspot or Join Wi-Fi mode. Hotspot mode uses a fresh per-session random WPA2-PSK passphrase (encoded into the on-screen QR code and printed beside the SSID) rather than an open network. The HTTP/WebDAV server disables wildcard CORS, validates `Host` (preventing DNS rebinding), blocks cross-origin `Origin` and `Sec-Fetch-Site: cross-site` API/mutating requests, sandboxes WebDAV `GET` responses (`Content-Security-Policy: default-src 'none'; sandbox`), enforces strict request body limits, and isolates credential stores (`wifi.json`, `opds.json`, `koreader.json`, `qr_wallet.json`, and `/.crossink/app`) from raw file APIs.
- **Verified TLS & OTA Updates:** All HTTPS clients (OTA, CrossPoint/KOReader Sync, OPDS, Weather, Neko-Lite, and plugins) verify peer certificate chains and hostnames via wolfSSL against CrossDeck's curated Mozilla NSS root CA bundle (`lib/TlsTrust/`) with `TrustedTime` SNTP clock sync for boards without an RTC. OTA updates restrict manifest and binary URLs to allow-listed GitHub HTTPS hosts (`api.github.com`, `github.com`, `objects/release-assets/releases.githubusercontent.com`), require a published SHA-256 digest before flashing, verify ESP32 chip/board headers, and roll back automatically if the updated image fails to boot healthy. Sync servers default scheme-less URLs to `https://` and never transmit HTTP Basic credentials over plain `http://`.
- **Sandboxed WASM Apps:** Third-party `.wasm` apps run inside the `wasm3` interpreter with a hard 1-page (64 KB) linear memory cap enforced before module load and on `memory.grow`, directory-pinned app IDs isolating per-app KV storage under `/.crossink/apps/<id>/data/`, no direct filesystem or raw network access, and a hardware-enforced **hold `Back` for 1.2 s** emergency exit.
- **ESP-NOW P2P Games:** Peer-to-peer multiplayer operates strictly over short-range local ESP-NOW frames during active multiplayer sessions, with CRC-16 verification, monotonic sequence replay protection, peer-table eviction, atomic RX ring synchronization, and strict bounds validation on every remote move payload.

## Reporting a Vulnerability

If you discover a security issue — such as a WASM sandbox escape, path traversal in the local web server, OTA verification bypass, or unsafe memory handling when parsing untrusted EPUB/SQLite/SD files — please report it responsibly:

1. **Preferred:** Open a [GitHub Private Security Advisory](https://github.com/gustavochanchien/CrossDeck/security/advisories/new) on this repository.
2. Include a clear description, affected firmware version/commit, target hardware, and minimal reproduction steps.

Please avoid posting unpatched exploits publicly before a fix is available.
