// Automated Node unit tests for the CrossDeck Web Flasher core module:
//   - Pure-JS MD5 & SHA-256 verified against node:crypto
//   - ESP-IDF ROM CRC32 vectors (verified against test/ota_boot_switch/OtaBootSwitchTest.cpp)
//   - ESP-IDF partition table binary parsing + MD5 + bounds + non-entry termination
//   - Dual-slot otadata parsing and next-sector toggling (app0 <-> app1)
//   - Full ESP32 app image validation (segment walking, XOR checksum, appended SHA-256)
//   - Truncated, header-only, checksum-corrupted, SHA-corrupted, wrong-board & untagged images
//   - Full backup chip + flash-size validation & JEDEC flash ID decoding
//   - Vendored same-origin esptool-js offline availability

import assert from "node:assert/strict";
import crypto from "node:crypto";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

import {
  DEFAULT_APP0_OFFSET,
  DEFAULT_APP1_OFFSET,
  DEFAULT_OTADATA_OFFSET,
  OTA_IMG_INVALID,
  PARTITION_TABLE_OFFSET,
  SPI_FLASH_SEC_SIZE,
  buildNextOtaDataSector,
  computeOtaSeqCrc,
  decodeFlashSizeMbFromId,
  inspectFirmwareImage,
  md5Bytes,
  md5Hex,
  parseOtaData,
  parsePartitionTable,
  sha256Bytes,
  validateFirmwareForTarget,
  validateFullBackupForTarget,
} from "../../flasher/esp-partition.js";

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const repoRoot = path.resolve(__dirname, "../..");

// 0. Pure-JS SHA-256 & MD5 exact parity against node:crypto
for (const sample of ["", "abc", "CrossDeck ESP32 Web Flasher!", "A".repeat(4096)]) {
  const bytes = new TextEncoder().encode(sample);
  const expectedMd5 = crypto.createHash("md5").update(bytes).digest("hex");
  const expectedSha = crypto.createHash("sha256").update(bytes).digest("hex");
  assert.equal(md5Hex(bytes), expectedMd5, `MD5 mismatch on len=${bytes.length}`);
  assert.equal(md5Hex(sample), expectedMd5, `MD5 binary-string mismatch on len=${bytes.length}`);
  assert.equal(Buffer.from(sha256Bytes(bytes)).toString("hex"), expectedSha, `SHA-256 mismatch on len=${bytes.length}`);
}
console.log("PASS: Pure-JS MD5 & SHA-256 match node:crypto");

// 1. Exact ESP-IDF ROM CRC32 vectors from OtaBootSwitchTest.cpp
assert.equal(computeOtaSeqCrc(0), 0xffffffff, "seq 0 CRC mismatch");
assert.equal(computeOtaSeqCrc(1), 0x4743989a, "seq 1 CRC mismatch");
assert.equal(computeOtaSeqCrc(2), 0x55f63774, "seq 2 CRC mismatch");
assert.equal(computeOtaSeqCrc(0x12345678), 0x71d6a731, "seq 0x12345678 CRC mismatch");
assert.equal(computeOtaSeqCrc(0xfffffffe), 0x99f8b879, "seq 0xfffffffe CRC mismatch");
console.log("PASS: ESP-IDF otadata CRC32 vectors (5/5 exact matches)");

// 2. Partition table binary parsing (with MD5, bounds, and non-entry stop)
function makePartitionEntry(type, subtype, offset, size, label) {
  const buf = new Uint8Array(32);
  const view = new DataView(buf.buffer);
  buf[0] = 0xaa;
  buf[1] = 0x50;
  buf[2] = type;
  buf[3] = subtype;
  view.setUint32(4, offset, true);
  view.setUint32(8, size, true);
  const enc = new TextEncoder().encode(label);
  buf.set(enc.subarray(0, 15), 12);
  return buf;
}

function buildValidPartitionTable(entries) {
  const ptTable = new Uint8Array(0x1000).fill(0xff);
  entries.forEach((e, idx) => ptTable.set(e, idx * 32));
  const md5Off = entries.length * 32;
  ptTable[md5Off] = 0xeb;
  ptTable[md5Off + 1] = 0xeb;
  ptTable.set(md5Bytes(ptTable.subarray(0, md5Off)), md5Off + 16);
  return ptTable;
}

const ptEntries = [
  makePartitionEntry(0x01, 0x02, 0x9000, 0x5000, "nvs"),
  makePartitionEntry(0x01, 0x00, DEFAULT_OTADATA_OFFSET, 0x2000, "otadata"),
  makePartitionEntry(0x00, 0x10, DEFAULT_APP0_OFFSET, 0x640000, "app0"),
  makePartitionEntry(0x00, 0x11, DEFAULT_APP1_OFFSET, 0x640000, "app1"),
];
const ptTable = buildValidPartitionTable(ptEntries);

const parsedPt = parsePartitionTable(ptTable, 16 * 1024 * 1024);
assert.equal(parsedPt.valid, true);
assert.equal(parsedPt.md5Present, true);
assert.equal(parsedPt.md5Valid, true);
assert.equal(parsedPt.partitions.length, 4);
assert.equal(parsedPt.otadata?.offset, 0xe000);
assert.equal(parsedPt.app0?.offset, 0x10000);
assert.equal(parsedPt.app1?.offset, 0x650000);
assert.equal(parsedPt.otaApps.length, 2);

// Corrupted partition table MD5 must be rejected
const badMd5Pt = ptTable.slice();
badMd5Pt[ptEntries.length * 32 + 16] ^= 0xff;
const parsedBadMd5 = parsePartitionTable(badMd5Pt, 16 * 1024 * 1024);
assert.equal(parsedBadMd5.valid, false);
assert.equal(parsedBadMd5.md5Valid, false);
assert.equal(parsedBadMd5.app0, null);

// App partition exceeding flash size must be rejected
const parsedTooSmallFlash = parsePartitionTable(ptTable, 4 * 1024 * 1024);
assert.equal(parsedTooSmallFlash.valid, false);
assert.match(parsedTooSmallFlash.error, /exceeds flash bounds/i);

// App partition below 0x10000 must be rejected
const badAppOffsetPt = buildValidPartitionTable([
  makePartitionEntry(0x00, 0x10, 0x8000, 0x100000, "app0"),
]);
assert.equal(parsePartitionTable(badAppOffsetPt, 16 * 1024 * 1024).valid, false);

// Non-entry garbage stops scanning instead of picking up entries after corruption
const stopPt = new Uint8Array(0x1000).fill(0xff);
stopPt.set(ptEntries[0], 0);
stopPt[32] = 0x12; // garbage entry
stopPt[33] = 0x34;
stopPt.set(ptEntries[2], 64);
const parsedStop = parsePartitionTable(stopPt);
assert.equal(parsedStop.partitions.length, 1);
assert.equal(parsedStop.app0, null);
console.log("PASS: ESP-IDF binary partition table parsing, MD5 & bounds checks");

// 3. Dual-slot otadata parsing & round-trip slot switching
const otaBuf = new Uint8Array(2 * SPI_FLASH_SEC_SIZE).fill(0xff);
let parsedOta = parseOtaData(otaBuf, 2);
assert.equal(parsedOta.activeSlotIdx, -1);
assert.equal(parsedOta.activeOtaPartitionIndex, 0);
assert.equal(parsedOta.activeSeq, 0);

const toApp1 = buildNextOtaDataSector(parsedOta, 1, 2);
assert.equal(toApp1.targetSlot, 0);
assert.equal(toApp1.writeOffsetInOtaData, 0);
assert.equal(toApp1.newSeq, 2);
assert.equal(toApp1.crc, computeOtaSeqCrc(2));
otaBuf.set(toApp1.sectorBytes, toApp1.writeOffsetInOtaData);

parsedOta = parseOtaData(otaBuf, 2);
assert.equal(parsedOta.activeSlotIdx, 0);
assert.equal(parsedOta.activeOtaPartitionIndex, 1);
assert.equal(parsedOta.activeSeq, 2);

const toApp0 = buildNextOtaDataSector(parsedOta, 0, 2);
assert.equal(toApp0.targetSlot, 1);
assert.equal(toApp0.writeOffsetInOtaData, SPI_FLASH_SEC_SIZE);
assert.equal(toApp0.newSeq, 3);
otaBuf.set(toApp0.sectorBytes, toApp0.writeOffsetInOtaData);

parsedOta = parseOtaData(otaBuf, 2);
assert.equal(parsedOta.activeSlotIdx, 1);
assert.equal(parsedOta.activeOtaPartitionIndex, 0);
assert.equal(parsedOta.activeSeq, 3);

new DataView(otaBuf.buffer, SPI_FLASH_SEC_SIZE, 32).setUint32(24, OTA_IMG_INVALID, true);
parsedOta = parseOtaData(otaBuf, 2);
assert.equal(parsedOta.activeSlotIdx, 0);
assert.equal(parsedOta.activeOtaPartitionIndex, 1);
console.log("PASS: Dual-slot otadata round-trip & invalid-slot fallback");

// 4. Build valid ESP32 app image with real segment headers, XOR checksum & SHA-256
function makeValidAppImage(chipId, boardTag, { payloadLen = 512, hashAppended = 1 } = {}) {
  const payload = new Uint8Array(payloadLen);
  for (let i = 0; i < payload.length; i++) payload[i] = (i * 31 + 7) & 0xff;
  if (boardTag) {
    const tagBytes = new TextEncoder().encode(`CROSSPOINT-BOARD-V1:${boardTag};`);
    payload.set(tagBytes, 64);
  }
  const segEnd = 24 + 8 + payload.length;
  const csumPos = ((segEnd + 16) & ~15) - 1;
  const totalLen = csumPos + 1 + (hashAppended ? 32 : 0);
  const buf = new Uint8Array(totalLen);
  const view = new DataView(buf.buffer);
  buf[0] = 0xe9; // ESP_IMAGE_HEADER_MAGIC
  buf[1] = 1;    // 1 segment
  view.setUint16(12, chipId, true);
  buf[23] = hashAppended ? 1 : 0;
  view.setUint32(24, 0x42000020, true); // load_addr
  view.setUint32(28, payload.length, true);
  buf.set(payload, 32);

  let xorSum = 0xef;
  for (let i = 0; i < payload.length; i++) xorSum ^= payload[i];
  buf[csumPos] = xorSum;
  if (hashAppended) {
    buf.set(sha256Bytes(buf.subarray(0, csumPos + 1)), csumPos + 1);
  }
  return buf;
}

const x3Device = { id: "x3", name: "Xteink X3", chip: "ESP32-C3", acceptedBoardTags: ["x3", "x3-x4"] };
const x4ProDevice = { id: "x4-pro", name: "Xteink X4 Pro", chip: "ESP32-S3", acceptedBoardTags: ["x4pro", "x4-pro"] };

const c3App = makeValidAppImage(0x0005, "x3");
const c3Info = inspectFirmwareImage(c3App);
assert.equal(c3Info.validAppImage, true);
assert.equal(c3Info.isFullFlashBackup, false);
assert.equal(c3Info.chipName, "ESP32-C3");
assert.equal(c3Info.boardTag, "x3");

// Matching C3 firmware + X3 device + C3 connected chip -> OK, no warnings
const okRes = validateFirmwareForTarget(c3Info, "ESP32-C3", x3Device);
assert.equal(okRes.ok, true);
assert.equal(okRes.errors.length, 0);
assert.equal(okRes.warnings.length, 0);

// Truncated image (cut in half) -> REJECTED (L-21)
const truncatedApp = c3App.subarray(0, Math.floor(c3App.length / 2));
const truncInfo = inspectFirmwareImage(truncatedApp);
assert.equal(truncInfo.validAppImage, false);
assert.match(truncInfo.imageError, /truncated/i);
assert.equal(validateFirmwareForTarget(truncInfo, "ESP32-C3", x3Device).ok, false);

// 100-byte header-only file with 0xE9 magic -> REJECTED (L-21)
const headerOnly = new Uint8Array(100);
headerOnly[0] = 0xe9;
headerOnly[1] = 7;
new DataView(headerOnly.buffer).setUint16(12, 0x0005, true);
const headerOnlyInfo = inspectFirmwareImage(headerOnly);
assert.equal(headerOnlyInfo.validAppImage, false);
assert.equal(validateFirmwareForTarget(headerOnlyInfo, "ESP32-C3", x3Device).ok, false);

// Truncated right before SHA-256 digest -> REJECTED
const missingShaInfo = inspectFirmwareImage(c3App.subarray(0, c3App.length - 8));
assert.equal(missingShaInfo.validAppImage, false);
assert.match(missingShaInfo.imageError, /SHA-256/i);

// Corrupted SHA-256 byte -> REJECTED
const badShaApp = c3App.slice();
badShaApp[badShaApp.length - 1] ^= 0x01;
const badShaInfo = inspectFirmwareImage(badShaApp);
assert.equal(badShaInfo.validAppImage, false);
assert.match(badShaInfo.imageError, /SHA-256/i);

// Corrupted XOR checksum byte -> REJECTED
const badXorApp = c3App.slice();
badXorApp[badXorApp.length - 33] ^= 0x01;
const badXorInfo = inspectFirmwareImage(badXorApp);
assert.equal(badXorInfo.validAppImage, false);
assert.match(badXorInfo.imageError, /checksum/i);

// Cross-chip flash (C3 binary onto S3 device / S3 connected) -> BLOCKED
const crossChipRes = validateFirmwareForTarget(c3Info, "ESP32-S3", x4ProDevice);
assert.equal(crossChipRes.ok, false);
assert.ok(crossChipRes.errors.length >= 1);

// Connected chip mismatch even if user picked wrong device in UI -> BLOCKED
const wrongHwRes = validateFirmwareForTarget(c3Info, "ESP32-S3", x3Device);
assert.equal(wrongHwRes.ok, false);
assert.ok(wrongHwRes.errors.some((e) => e.includes("Connected hardware mismatch")));

// S3 firmware with wrong board tag ("sticky") for X4 Pro -> HARD STOP by default, allowed ONLY with explicit override (WEB-11)
const stickyS3Info = inspectFirmwareImage(makeValidAppImage(0x0009, "sticky"));
assert.equal(stickyS3Info.validAppImage, true);
assert.equal(stickyS3Info.chipName, "ESP32-S3");
assert.equal(stickyS3Info.boardTag, "sticky");
const blockedBoardRes = validateFirmwareForTarget(stickyS3Info, "ESP32-S3", x4ProDevice);
assert.equal(blockedBoardRes.ok, false);
assert.equal(blockedBoardRes.boardMismatch, true);
assert.equal(blockedBoardRes.errors.length, 1);

const overrideBoardRes = validateFirmwareForTarget(stickyS3Info, "ESP32-S3", x4ProDevice, {
  allowBoardMismatchOverride: true,
});
assert.equal(overrideBoardRes.ok, true);
assert.equal(overrideBoardRes.boardMismatch, true);
assert.equal(overrideBoardRes.warnings.length, 1);

// Untagged image -> allowed with warning (WEB-11)
const untaggedInfo = inspectFirmwareImage(makeValidAppImage(0x0005, null));
const untaggedRes = validateFirmwareForTarget(untaggedInfo, "ESP32-C3", x3Device);
assert.equal(untaggedRes.ok, true);
assert.equal(untaggedRes.warnings.length, 1);
assert.match(untaggedRes.warnings[0], /untagged/i);

// 5. Full flash backup inspection & restore validation (WEB-12)
const fullBackup = new Uint8Array(0x400000);
fullBackup[0] = 0xe9;
new DataView(fullBackup.buffer).setUint16(12, 0x0005, true); // ESP32-C3 bootloader at 0x0
fullBackup.set(buildValidPartitionTable([
  makePartitionEntry(0x01, 0x02, 0x9000, 0x5000, "nvs"),
  makePartitionEntry(0x00, 0x10, DEFAULT_APP0_OFFSET, 0x300000, "app0"),
]), PARTITION_TABLE_OFFSET);
const backupInfo = inspectFirmwareImage(fullBackup);
assert.equal(backupInfo.isFullFlashBackup, true);
assert.equal(backupInfo.validAppImage, false);
assert.equal(backupInfo.chipName, "ESP32-C3");
assert.equal(validateFirmwareForTarget(backupInfo, "ESP32-C3", x3Device).ok, false);

// Full backup restore checks chip & flash size
assert.equal(validateFullBackupForTarget(backupInfo, "ESP32-C3", 16).ok, true);
assert.equal(validateFullBackupForTarget(backupInfo, "ESP32-S3", 16).ok, false);
assert.equal(validateFullBackupForTarget(backupInfo, "ESP32-C3", 2).ok, false);

// 6. JEDEC flash size decoding (WEB-13)
assert.equal(decodeFlashSizeMbFromId(0x1840c8), 16);
assert.equal(decodeFlashSizeMbFromId(0x1740c8), 8);
assert.equal(decodeFlashSizeMbFromId(0x1640c8), 4);
assert.equal(decodeFlashSizeMbFromId(0x1940c8), 32);

// 7. Vendored esptool-js bundle exists offline & flasher.js imports it same-origin (WEB-15)
const vendorBundlePath = path.join(repoRoot, "flasher/vendor/esptool-js.bundle.js");
assert.ok(fs.existsSync(vendorBundlePath), "flasher/vendor/esptool-js.bundle.js must exist");
const flasherSrc = fs.readFileSync(path.join(repoRoot, "flasher/flasher.js"), "utf8");
assert.ok(flasherSrc.includes("./vendor/esptool-js.bundle.js"), "flasher.js must load vendored esptool-js");
assert.ok(!flasherSrc.includes("esm.sh/esptool-js"), "flasher.js must not rely on CDN esptool-js");
assert.ok(flasherSrc.includes("readFlashId()"), "flasher.js must use readFlashId()");
assert.ok(flasherSrc.includes("calculateMD5Hash"), "flasher.js must pass calculateMD5Hash to writeFlash");

console.log("PASS: Firmware integrity, board-tag stop, backup validation, flash ID & offline esptool-js");

// 8. Sleeping-device USB-C wake-up reminder, picker NotFoundError guidance, error copy & troubleshooting tip (#126)
const flasherHtml = fs.readFileSync(path.join(repoRoot, "flasher/index.html"), "utf8");
const flasherCss = fs.readFileSync(path.join(repoRoot, "flasher/style.css"), "utf8");

// Step 3 wake-up reminder markup & styling
const wakeBlockMatch = flasherHtml.match(/<div\s+id="wakeReminder"[^>]*>([\s\S]*?)<\/div>\s*<\/div>/);
assert.ok(wakeBlockMatch, "flasher/index.html must include #wakeReminder callout in Step 3");
assert.ok(
  !/<div\s+id="wakeReminder"[^>]*\bhidden\b/.test(wakeBlockMatch[0]),
  "#wakeReminder must be visible by default before a device is connected"
);
assert.match(wakeBlockMatch[0], /while asleep only charges the battery/i, "#wakeReminder must explain charging-only sleep behavior");
assert.match(wakeBlockMatch[0], /Press\s*<strong>Power<\/strong>/i, "#wakeReminder must instruct user to press Power");
assert.match(wakeBlockMatch[0], /Connect Reader/i, "#wakeReminder must reference Connect Reader");
assert.match(flasherCss, /\.wake-reminder\s*\{/, "flasher/style.css must style .wake-reminder");

// Step 3 subtitle & connection status copy mention waking the reader first
assert.match(
  flasherHtml,
  /<h2>Connect &amp; Flash<\/h2>\s*<p>[^<]*Wake your reader[^<]*USB-C/i,
  "Step 3 subtitle must mention waking the reader before USB-C connect"
);
assert.match(
  flasherHtml,
  /id="connDetail"[^>]*>[^<]*wake your reader/i,
  "Initial #connDetail copy must mention waking the reader"
);

// Wake reminder auto-hides on connect and restores on disconnect via refreshValidationAndControls()
assert.ok(
  flasherSrc.includes('wakeReminder: document.getElementById("wakeReminder")'),
  "flasher.js must bind #wakeReminder"
);
assert.ok(
  flasherSrc.includes('el.wakeReminder?.classList.toggle("hidden", isConnected)'),
  "flasher.js must hide #wakeReminder when connected and restore it on disconnect"
);
assert.match(
  flasherSrc,
  /el\.connDetail\.innerHTML\s*=\s*"[^"]*wake your reader[^"]*USB JTAG\/serial debug unit/i,
  "disconnectDevice() must restore #connDetail copy mentioning waking the reader"
);

// connectDevice() shows dismissible warning banner on NotFoundError and mentions waking on general failure
const connectCatchMatch = flasherSrc.match(/async function connectDevice\([\s\S]*?catch\s*\(err\)\s*\{([\s\S]*?)\}\s*finally/);
assert.ok(connectCatchMatch, "flasher.js must have catch block in connectDevice()");
const connectCatch = connectCatchMatch[1];
assert.match(
  connectCatch,
  /err\?\.name === "NotFoundError"[\s\S]*?showStatus\(\s*"warn",[\s\S]*?Power[\s\S]*?asleep only charges/i,
  "connectDevice() must show a dismissible warn banner reminding to wake the reader on NotFoundError"
);
assert.match(
  connectCatch,
  /showStatus\(\s*"error",[\s\S]*?awake \(press <strong>Power<\/strong>\)/i,
  "connectDevice() general failure error must remind user to make sure the reader is awake"
);
assert.ok(
  flasherSrc.includes('notice-close'),
  "showStatus() banners must include a dismiss button (.notice-close)"
);

// SD Update & Troubleshooting drawer includes Reader Not Appearing Over USB tip
const sdDrawerMatch = flasherHtml.match(/<details id="sd-update"[\s\S]*?<\/details>/);
assert.ok(sdDrawerMatch, "flasher/index.html must contain #sd-update troubleshooting drawer");
assert.match(
  sdDrawerMatch[0],
  /<li><strong>Reader Not Appearing Over USB:<\/strong>[\s\S]*?Deep sleep[\s\S]*?<strong>Power<\/strong>[\s\S]*?USB JTAG\/serial debug unit/i,
  "Troubleshooting drawer must include 'Reader Not Appearing Over USB' tip with deep-sleep and Power wake guidance"
);

console.log("PASS: Sleeping-device USB-C wake-up reminder, NotFoundError guidance, error copy & troubleshooting tip (#126)");
console.log("ALL CrossDeck Web Flasher tests PASSED.");
