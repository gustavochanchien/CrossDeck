---
title: Installation
nav_order: 2
---

# Installing CrossDeck

## Supported Devices

- **Xteink X3** *(flagship — ESP32-C3, 528×792, IMU, WASM App Runtime)*
- **Xteink X4** *(ESP32-C3, 480×800)*
- **Xteink X4 Classic & X4 Pro** *(ESP32-S3R8, 8 MB PSRAM)*
- **Seeed Studio Sticky** *(ESP32-S3R8, touch)*
- **EEGO Reader A4 & BOOX Picco**

---

## Method 1: CrossDeck Web Flasher (Recommended)

Flash CrossDeck straight from a Chromium desktop browser (**Google Chrome**, **Microsoft Edge**, or **Brave**) using the Web Serial API — no command-line tools required:

1. Connect your reader to your computer with a **data-capable USB-C cable**.
2. Open **[https://gustavochanchien.github.io/CrossDeck/](https://gustavochanchien.github.io/CrossDeck/)**.
3. Pick your device model (e.g., **Xteink X3**).
4. Choose an **Official Release** or drop a local `.bin` compiled with PlatformIO (e.g., `.pio/build/x3/firmware-x3.bin`).
5. Click **Connect Reader** and pick `USB JTAG/serial debug unit`.
6. *(Recommended)* Click **Save Full Flash Backup First** to store a recovery image.
7. Keep **Safe Dual-Slot Flash** selected (writes CrossDeck to the inactive OTA slot so your previous firmware stays intact in the other slot) and click **Flash CrossDeck**.

You can switch back and forth between CrossDeck and your previous slot anytime with **Switch Active Boot Slot** on the same page.

---

## Method 2: SD Card Firmware Update

If your reader already runs CrossInk, CrossPoint, or CrossDeck (or has USB locked):

1. Download the matching `firmware-*.bin` from the [Web Flasher](https://gustavochanchien.github.io/CrossDeck/) or [GitHub Releases](https://github.com/gustavochanchien/CrossDeck/releases).
2. Copy the `.bin` file to your microSD card.
3. On the device, open **Settings → System → SD Card Firmware Update**, select the `.bin`, and confirm.
4. Keep the device powered until it reboots.

Already running CrossDeck? You can also update over Wi-Fi via **Settings → System → Check for Updates**.

---

## Method 3: Command Line (`esptool` or PlatformIO)

```bash
# ESP32-C3 (Xteink X3 / X4)
esptool.py --chip esp32c3 --baud 921600 write_flash 0x10000 firmware-x3.bin

# Or build & flash from source with PlatformIO
pio run -e x3 --target upload
```

---

## Optional: Installing the Companion PWA onto Your SD Card

To enable the rich offline Companion App directly from your device's 1-tap Wi-Fi Hotspot (`http://192.168.4.1/`):

1. Copy the contents of [`companion-app/`](../companion-app) into `/.crossink/app/` on your SD card.
2. Turn on **Hotspot** from the CrossDeck Hub, connect your phone/laptop Wi-Fi to `CrossPoint-Reader`, and open `http://192.168.4.1/`.
