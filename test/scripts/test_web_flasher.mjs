// Automated Node unit tests for the CrossDeck Web Flasher core module:
//   - ESP-IDF ROM CRC32 vectors (verified against test/ota_boot_switch/OtaBootSwitchTest.cpp)
//   - ESP-IDF partition table binary parsing (0x8000)
//   - Dual-slot otadata parsing and next-sector toggling (app0 <-> app1)
//   - Firmware image inspection (ESP32-C3 vs S3 chip ID, CROSSPOINT-BOARD-V1 tag, full flash dump)
//   - Hardware safety validation (blocking cross-chip flashes and full dumps into app slots)

import assert from "node:assert/strict";
import {
  DEFAULT_APP0_OFFSET,
  DEFAULT_APP1_OFFSET,
  DEFAULT_OTADATA_OFFSET,
  OTA_IMG_INVALID,
  OTA_IMG_NEW,
  PARTITION_TABLE_OFFSET,
  SPI_FLASH_SEC_SIZE,
  buildNextOtaDataSector,
  computeOtaSeqCrc,
  inspectFirmwareImage,
  parseOtaData,
  parsePartitionTable,
  validateFirmwareForTarget,
} from "../../flasher/esp-partition.js";

// 1. Exact ESP-IDF ROM CRC32 vectors from OtaBootSwitchTest.cpp
assert.equal(computeOtaSeqCrc(0), 0xffffffff, "seq 0 CRC mismatch");
assert.equal(computeOtaSeqCrc(1), 0x4743989a, "seq 1 CRC mismatch");
assert.equal(computeOtaSeqCrc(2), 0x55f63774, "seq 2 CRC mismatch");
assert.equal(computeOtaSeqCrc(0x12345678), 0x71d6a731, "seq 0x12345678 CRC mismatch");
assert.equal(computeOtaSeqCrc(0xfffffffe), 0x99f8b879, "seq 0xfffffffe CRC mismatch");
console.log("PASS: ESP-IDF otadata CRC32 vectors (5/5 exact matches)");

// 2. Partition table binary parsing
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

const ptTable = new Uint8Array(0x1000).fill(0xff);
const entries = [
  makePartitionEntry(0x01, 0x02, 0x9000, 0x5000, "nvs"),
  makePartitionEntry(0x01, 0x00, DEFAULT_OTADATA_OFFSET, 0x2000, "otadata"),
  makePartitionEntry(0x00, 0x10, DEFAULT_APP0_OFFSET, 0x640000, "app0"),
  makePartitionEntry(0x00, 0x11, DEFAULT_APP1_OFFSET, 0x640000, "app1"),
];
entries.forEach((e, idx) => ptTable.set(e, idx * 32));
// Add MD5 terminator marker
ptTable[entries.length * 32] = 0xeb;
ptTable[entries.length * 32 + 1] = 0xeb;

const parsedPt = parsePartitionTable(ptTable);
assert.equal(parsedPt.partitions.length, 4);
assert.equal(parsedPt.otadata?.offset, 0xe000);
assert.equal(parsedPt.app0?.offset, 0x10000);
assert.equal(parsedPt.app1?.offset, 0x650000);
assert.equal(parsedPt.otaApps.length, 2);
console.log("PASS: ESP-IDF binary partition table parsing");

// 3. Dual-slot otadata parsing & round-trip slot switching
const otaBuf = new Uint8Array(2 * SPI_FLASH_SEC_SIZE).fill(0xff);
let parsedOta = parseOtaData(otaBuf, 2);
assert.equal(parsedOta.activeSlotIdx, -1);
assert.equal(parsedOta.activeOtaPartitionIndex, 0);
assert.equal(parsedOta.activeSeq, 0);

// Switch blank otadata -> app1 (ota_1)
const toApp1 = buildNextOtaDataSector(parsedOta, 1, 2);
assert.equal(toApp1.targetSlot, 0);
assert.equal(toApp1.writeOffsetInOtaData, 0);
assert.equal(toApp1.newSeq, 2);
assert.equal(toApp1.crc, computeOtaSeqCrc(2));
assert.equal(toApp1.sectorBytes.length, SPI_FLASH_SEC_SIZE);
otaBuf.set(toApp1.sectorBytes, toApp1.writeOffsetInOtaData);

parsedOta = parseOtaData(otaBuf, 2);
assert.equal(parsedOta.activeSlotIdx, 0);
assert.equal(parsedOta.activeOtaPartitionIndex, 1);
assert.equal(parsedOta.activeSeq, 2);

// Switch app1 -> app0 (ota_0): must write to slot 1 with seq 3
const toApp0 = buildNextOtaDataSector(parsedOta, 0, 2);
assert.equal(toApp0.targetSlot, 1);
assert.equal(toApp0.writeOffsetInOtaData, SPI_FLASH_SEC_SIZE);
assert.equal(toApp0.newSeq, 3);
assert.equal(toApp0.crc, computeOtaSeqCrc(3));
otaBuf.set(toApp0.sectorBytes, toApp0.writeOffsetInOtaData);

parsedOta = parseOtaData(otaBuf, 2);
assert.equal(parsedOta.activeSlotIdx, 1);
assert.equal(parsedOta.activeOtaPartitionIndex, 0);
assert.equal(parsedOta.activeSeq, 3);

// Invalidated slot must be ignored in favor of the remaining valid slot
new DataView(otaBuf.buffer, SPI_FLASH_SEC_SIZE, 32).setUint32(24, OTA_IMG_INVALID, true);
parsedOta = parseOtaData(otaBuf, 2);
assert.equal(parsedOta.activeSlotIdx, 0);
assert.equal(parsedOta.activeOtaPartitionIndex, 1);
assert.equal(parsedOta.activeSeq, 2);
console.log("PASS: Dual-slot otadata round-trip & invalid-slot fallback");

// 4. Firmware image inspection & safety guardrails
function makeFakeApp(chipId, boardTag) {
  const buf = new Uint8Array(1024);
  buf[0] = 0xe9; // ESP_IMAGE_HEADER_MAGIC
  new DataView(buf.buffer).setUint16(12, chipId, true);
  if (boardTag) {
    const tagBytes = new TextEncoder().encode(`CROSSPOINT-BOARD-V1:${boardTag};`);
    buf.set(tagBytes, 256);
  }
  return buf;
}

const x3Device = { id: "x3", name: "Xteink X3", chip: "ESP32-C3", acceptedBoardTags: ["x3", "x3-x4"] };
const x4ProDevice = { id: "x4-pro", name: "Xteink X4 Pro", chip: "ESP32-S3", acceptedBoardTags: ["x4-pro"] };

const c3App = makeFakeApp(0x0005, "x3");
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

// Cross-chip flash (C3 binary onto S3 device / S3 connected) -> BLOCKED
const crossChipRes = validateFirmwareForTarget(c3Info, "ESP32-S3", x4ProDevice);
assert.equal(crossChipRes.ok, false);
assert.ok(crossChipRes.errors.length >= 1);

// Connected chip mismatch even if user picked wrong device in UI -> BLOCKED
const wrongHwRes = validateFirmwareForTarget(c3Info, "ESP32-S3", x3Device);
assert.equal(wrongHwRes.ok, false);
assert.ok(wrongHwRes.errors.some((e) => e.includes("Connected hardware mismatch")));

// S3 firmware with wrong board tag for X4 Pro -> allowed with warning
const stickyS3Info = inspectFirmwareImage(makeFakeApp(0x0009, "sticky"));
assert.equal(stickyS3Info.chipName, "ESP32-S3");
assert.equal(stickyS3Info.boardTag, "sticky");
const warnRes = validateFirmwareForTarget(stickyS3Info, "ESP32-S3", x4ProDevice);
assert.equal(warnRes.ok, true);
assert.equal(warnRes.warnings.length, 1);

// Full flash backup (4 MB with partition table at 0x8000) -> BLOCKED from app slot
const fullBackup = new Uint8Array(0x400000);
fullBackup[0] = 0xe9;
fullBackup[PARTITION_TABLE_OFFSET] = 0xaa;
fullBackup[PARTITION_TABLE_OFFSET + 1] = 0x50;
const backupInfo = inspectFirmwareImage(fullBackup);
assert.equal(backupInfo.isFullFlashBackup, true);
assert.equal(backupInfo.validAppImage, false);
const backupGuard = validateFirmwareForTarget(backupInfo, "ESP32-C3", x3Device);
assert.equal(backupGuard.ok, false);
assert.ok(backupGuard.errors[0].includes("full flash backup"));

console.log("PASS: Firmware inspection & anti-brick validation guardrails");
console.log("ALL CrossDeck Web Flasher tests PASSED.");
