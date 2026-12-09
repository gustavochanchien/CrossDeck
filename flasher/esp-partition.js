// Pure ESP32 partition table, otadata slot-switching, and firmware image
// inspection helpers for the CrossDeck Web Flasher.
//
// Binary formats match ESP-IDF and CrossDeck's firmware implementations:
//   - Partition table (0x8000): 32-byte entries starting with magic 0xAA 0x50
//   - otadata (0xE000): two 4096-byte sectors containing 32-byte SelectEntry
//     (see src/network/OtaBootSwitch.{h,cpp})
//   - Board tag: "CROSSPOINT-BOARD-V1:<board>;" (see src/network/FirmwareBoardTag.h)

export const PARTITION_TABLE_OFFSET = 0x8000;
export const PARTITION_TABLE_SIZE = 0x1000;
export const DEFAULT_OTADATA_OFFSET = 0xe000;
export const DEFAULT_APP0_OFFSET = 0x10000;
export const DEFAULT_APP1_OFFSET = 0x650000;
export const SPI_FLASH_SEC_SIZE = 0x1000;

export const OTA_IMG_NEW = 0;
export const OTA_IMG_PENDING_VERIFY = 1;
export const OTA_IMG_VALID = 2;
export const OTA_IMG_INVALID = 3;
export const OTA_IMG_ABORTED = 4;
export const OTA_IMG_UNDEFINED = 0xffffffff;

export const CHIP_ID_NAMES = {
  0x0000: "ESP32",
  0x0002: "ESP32-S2",
  0x0005: "ESP32-C3",
  0x0009: "ESP32-S3",
  0x000c: "ESP32-C2",
  0x000d: "ESP32-C6",
  0x0010: "ESP32-H2",
};

// Precomputed standard reflected IEEE 802.3 CRC32 table (polynomial 0xEDB88320).
const CRC32_TABLE = (() => {
  const table = new Uint32Array(256);
  for (let i = 0; i < 256; i++) {
    let c = i;
    for (let k = 0; k < 8; k++) {
      c = (c & 1) ? (0xedb88320 ^ (c >>> 1)) : (c >>> 1);
    }
    table[i] = c >>> 0;
  }
  return table;
})();

/**
 * Matches ESP-IDF ROM `esp_rom_crc32_le(seed, data, len)` (identical to zlib crc32).
 */
export function espRomCrc32Le(seed, bytes) {
  let crc = (~seed) >>> 0;
  for (let i = 0; i < bytes.length; i++) {
    crc = (CRC32_TABLE[(crc ^ bytes[i]) & 0xff] ^ (crc >>> 8)) >>> 0;
  }
  return (~crc) >>> 0;
}

/**
 * Compute otadata SelectEntry CRC over the 4-byte little-endian ota_seq,
 * seeded with 0xFFFFFFFF (matches src/network/OtaBootSwitch.cpp::computeSeqCrc).
 */
export function computeOtaSeqCrc(seq) {
  const buf = new Uint8Array(4);
  const view = new DataView(buf.buffer);
  view.setUint32(0, seq >>> 0, true);
  return espRomCrc32Le(0xffffffff, buf);
}

/**
 * Parse a raw ESP-IDF binary partition table (typically 0x1000 bytes from 0x8000).
 */
export function parsePartitionTable(bytes) {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const partitions = [];

  for (let off = 0; off + 32 <= bytes.byteLength; off += 32) {
    const magic0 = bytes[off];
    const magic1 = bytes[off + 1];
    if (magic0 === 0xeb && magic1 === 0xeb) {
      // MD5 checksum entry terminates partition list.
      break;
    }
    if (magic0 === 0xff && magic1 === 0xff) {
      break;
    }
    if (magic0 !== 0xaa || magic1 !== 0x50) {
      continue;
    }

    const type = bytes[off + 2];
    const subtype = bytes[off + 3];
    const offset = view.getUint32(off + 4, true);
    const size = view.getUint32(off + 8, true);

    let labelEnd = off + 12;
    while (labelEnd < off + 28 && bytes[labelEnd] !== 0) {
      labelEnd++;
    }
    const label = new TextDecoder("ascii").decode(bytes.subarray(off + 12, labelEnd));
    const flags = view.getUint32(off + 28, true);

    partitions.push({ type, subtype, offset, size, label, flags });
  }

  const otadata = partitions.find((p) => p.type === 0x01 && p.subtype === 0x00) || null;
  const otaApps = partitions
    .filter((p) => p.type === 0x00 && p.subtype >= 0x10 && p.subtype < 0x20)
    .sort((a, b) => a.subtype - b.subtype);
  const factoryApp = partitions.find((p) => p.type === 0x00 && p.subtype === 0x00) || null;

  return {
    partitions,
    otadata,
    otaApps,
    factoryApp,
    app0: otaApps.find((p) => p.subtype === 0x10) || null,
    app1: otaApps.find((p) => p.subtype === 0x11) || null,
  };
}

/**
 * Parse the 8 KB (two 4096-byte sectors) otadata partition.
 */
export function parseOtaData(bytes, otaCount = 2) {
  if (bytes.byteLength < 2 * SPI_FLASH_SEC_SIZE) {
    throw new Error(`otadata buffer too small (${bytes.byteLength} bytes, expected >= 8192)`);
  }

  const slots = [0, 1].map((slotIdx) => {
    const base = slotIdx * SPI_FLASH_SEC_SIZE;
    const view = new DataView(bytes.buffer, bytes.byteOffset + base, 32);
    const otaSeq = view.getUint32(0, true);
    const otaState = view.getUint32(24, true);
    const crc = view.getUint32(28, true);
    const crcValid = otaSeq !== 0xffffffff && crc === computeOtaSeqCrc(otaSeq);
    const usable = crcValid && otaState !== OTA_IMG_INVALID && otaState !== OTA_IMG_ABORTED;
    return { slotIdx, otaSeq, otaState, crc, crcValid, usable };
  });

  let activeSlotIdx = -1;
  let activeSeq = 0;
  for (const s of slots) {
    if (!s.usable) continue;
    if (activeSlotIdx < 0 || s.otaSeq > activeSeq) {
      activeSlotIdx = s.slotIdx;
      activeSeq = s.otaSeq;
    }
  }

  const effectiveCount = Math.max(1, otaCount);
  const activeOtaPartitionIndex =
    activeSlotIdx >= 0 ? ((activeSeq - 1) % effectiveCount) : 0;

  return {
    slots,
    activeSlotIdx,
    activeSeq,
    activeOtaPartitionIndex,
  };
}

/**
 * Build a fresh 4096-byte otadata sector selecting `targetOtaPartitionIndex`
 * (0 = ota_0/app0, 1 = ota_1/app1), written into the inactive otadata slot so
 * the bootloader picks the higher sequence number cleanly.
 */
export function buildNextOtaDataSector(parsedOta, targetOtaPartitionIndex, otaCount = 2) {
  const effectiveCount = Math.max(1, otaCount);
  const destIdx = targetOtaPartitionIndex % effectiveCount;

  let newSeq = (parsedOta.activeSeq >>> 0) + 1;
  while (((newSeq - 1) % effectiveCount) !== destIdx) {
    newSeq = (newSeq + 1) >>> 0;
  }

  const crc = computeOtaSeqCrc(newSeq);
  const targetSlot = parsedOta.activeSlotIdx === 0 ? 1 : 0;
  const writeOffsetInOtaData = targetSlot * SPI_FLASH_SEC_SIZE;

  const sectorBytes = new Uint8Array(SPI_FLASH_SEC_SIZE);
  sectorBytes.fill(0xff);
  const view = new DataView(sectorBytes.buffer);
  view.setUint32(0, newSeq, true);
  // bytes 4..23 remain 0xFF (seq_label)
  view.setUint32(24, OTA_IMG_NEW, true);
  view.setUint32(28, crc, true);

  return {
    targetSlot,
    writeOffsetInOtaData,
    newSeq,
    crc,
    sectorBytes,
  };
}

/**
 * Scan binary firmware image for the embedded "CROSSPOINT-BOARD-V1:<board>;" tag.
 */
export function scanBoardTag(bytes) {
  const prefix = new TextEncoder().encode("CROSSPOINT-BOARD-V1:");
  const maxBoardLen = 32;
  outer: for (let i = 0; i <= bytes.length - prefix.length - 2; i++) {
    if (bytes[i] !== prefix[0]) continue;
    for (let j = 1; j < prefix.length; j++) {
      if (bytes[i + j] !== prefix[j]) continue outer;
    }
    const start = i + prefix.length;
    for (let k = 0; k < maxBoardLen && start + k < bytes.length; k++) {
      const ch = bytes[start + k];
      if (ch === 0x3b) { // ';'
        return new TextDecoder("ascii").decode(bytes.subarray(start, start + k));
      }
      if (ch < 0x20 || ch > 0x7e) break;
    }
  }
  return null;
}

/**
 * Inspect an uploaded/fetched ESP32 firmware binary.
 */
export function inspectFirmwareImage(bytes) {
  const sizeBytes = bytes.byteLength;
  const hasEspMagic = sizeBytes >= 24 && bytes[0] === 0xe9;

  // Detect full flash dump: >= 4 MB AND partition table magic 0xAA 0x50 at 0x8000.
  const isFullFlashBackup =
    sizeBytes >= 0x400000 &&
    bytes[PARTITION_TABLE_OFFSET] === 0xaa &&
    bytes[PARTITION_TABLE_OFFSET + 1] === 0x50;

  let chipId = null;
  let chipName = null;
  if (hasEspMagic) {
    const view = new DataView(bytes.buffer, bytes.byteOffset, 24);
    chipId = view.getUint16(12, true);
    chipName = CHIP_ID_NAMES[chipId] || `Unknown (0x${chipId.toString(16)})`;
  }

  const boardTag = isFullFlashBackup ? null : scanBoardTag(bytes);
  const validAppImage = hasEspMagic && !isFullFlashBackup;

  return {
    sizeBytes,
    hasEspMagic,
    validAppImage,
    isFullFlashBackup,
    chipId,
    chipName,
    boardTag,
  };
}

export function normalizeChipName(name) {
  if (!name) return "";
  return String(name).toUpperCase().replace(/[^A-Z0-9]/g, "");
}

/**
 * Validate whether a firmware binary is safe to flash onto the connected device.
 */
export function validateFirmwareForTarget(imageInfo, connectedChip, selectedDevice) {
  const errors = [];
  const warnings = [];

  if (imageInfo.isFullFlashBackup) {
    errors.push(
      "This looks like a full flash backup (contains a partition table at 0x8000). Use 'Restore Full Backup' in Recovery Tools instead of flashing to an app slot."
    );
    return { ok: false, errors, warnings };
  }

  if (!imageInfo.validAppImage) {
    errors.push("Invalid ESP32 firmware binary (missing 0xE9 ESP image header).");
    return { ok: false, errors, warnings };
  }

  if (selectedDevice && imageInfo.chipName) {
    if (normalizeChipName(imageInfo.chipName) !== normalizeChipName(selectedDevice.chip)) {
      errors.push(
        `Chip mismatch: binary is built for ${imageInfo.chipName}, but selected device (${selectedDevice.name}) uses ${selectedDevice.chip}.`
      );
    }
  }

  if (connectedChip && imageInfo.chipName) {
    const normConnected = normalizeChipName(connectedChip);
    const normImage = normalizeChipName(imageInfo.chipName);
    if (!normConnected.includes(normImage) && !normImage.includes(normConnected)) {
      errors.push(
        `Connected hardware mismatch: detected ${connectedChip} over USB, but binary targets ${imageInfo.chipName}. Refusing to flash.`
      );
    }
  }

  if (selectedDevice && imageInfo.boardTag && selectedDevice.acceptedBoardTags) {
    if (!selectedDevice.acceptedBoardTags.includes(imageInfo.boardTag)) {
      warnings.push(
        `Firmware board tag is "${imageInfo.boardTag}" (expected one of: ${selectedDevice.acceptedBoardTags.join(", ")}). Double-check your device selection before flashing.`
      );
    }
  }

  return { ok: errors.length === 0, errors, warnings };
}

/**
 * Stack-safe Uint8Array -> binary string conversion for esptool-js writeFlash.
 */
export function uint8ArrayToBinaryString(bytes) {
  const chunkSize = 0x8000;
  const chunks = [];
  for (let i = 0; i < bytes.length; i += chunkSize) {
    const slice = bytes.subarray(i, Math.min(i + chunkSize, bytes.length));
    chunks.push(String.fromCharCode(...slice));
  }
  return chunks.join("");
}

export function formatHexOffset(offset) {
  return `0x${(offset >>> 0).toString(16)}`;
}

export function formatBytes(n) {
  if (n >= 1024 * 1024) return `${(n / (1024 * 1024)).toFixed(2)} MB`;
  if (n >= 1024) return `${(n / 1024).toFixed(1)} KB`;
  return `${n} B`;
}
