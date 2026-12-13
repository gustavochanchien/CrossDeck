// Pure ESP32 partition table, otadata slot-switching, and firmware image
// inspection helpers for the CrossDeck Web Flasher.
//
// Binary formats match ESP-IDF and CrossDeck's firmware implementations:
//   - Partition table (0x8000): 32-byte entries starting with magic 0xAA 0x50,
//     terminated by 0xEB 0xEB MD5 checksum entry or 0xFF 0xFF empty slot
//   - otadata (0xE000): two 4096-byte sectors containing 32-byte SelectEntry
//     (see src/network/OtaBootSwitch.{h,cpp})
//   - ESP32 app image: 24-byte header (magic 0xE9) + N segments + 16-byte-aligned
//     XOR checksum (seed 0xEF) + optional 32-byte appended SHA-256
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

export const FLASH_SIZE_ID_MB = {
  0x15: 2,
  0x16: 4,
  0x17: 8,
  0x18: 16,
  0x19: 32,
  0x1a: 64,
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

const SHA256_K = new Uint32Array([
  0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
  0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
  0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
  0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
  0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
  0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
  0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
  0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
]);

const MD5_S = [
  7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
  5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
  4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
  6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
];

const MD5_K = (() => {
  const k = new Uint32Array(64);
  for (let i = 0; i < 64; i++) {
    k[i] = Math.floor(Math.abs(Math.sin(i + 1)) * 0x100000000) >>> 0;
  }
  return k;
})();

function toBytes(input) {
  if (input instanceof Uint8Array) return input;
  if (ArrayBuffer.isView(input)) {
    return new Uint8Array(input.buffer, input.byteOffset, input.byteLength);
  }
  if (typeof input === "string") {
    const out = new Uint8Array(input.length);
    for (let i = 0; i < input.length; i++) out[i] = input.charCodeAt(i) & 0xff;
    return out;
  }
  throw new TypeError("Expected Uint8Array or binary string");
}

function bytesToHex(bytes) {
  let out = "";
  for (let i = 0; i < bytes.length; i++) {
    out += bytes[i].toString(16).padStart(2, "0");
  }
  return out;
}

/**
 * Pure synchronous SHA-256 returning a 32-byte Uint8Array.
 * Used to verify ESP32 app images' appended 32-byte SHA-256 digest.
 */
export function sha256Bytes(input) {
  const bytes = toBytes(input);
  const len = bytes.length;
  const bitLenHi = Math.floor(len / 0x20000000) >>> 0;
  const bitLenLo = (len << 3) >>> 0;

  let h0 = 0x6a09e667;
  let h1 = 0xbb67ae85;
  let h2 = 0x3c6ef372;
  let h3 = 0xa54ff53a;
  let h4 = 0x510e527f;
  let h5 = 0x9b05688c;
  let h6 = 0x1f83d9ab;
  let h7 = 0x5be0cd19;

  const w = new Uint32Array(64);
  const block = new Uint8Array(64);

  const compress = (buf, off) => {
    for (let i = 0; i < 16; i++) {
      const o = off + i * 4;
      w[i] = ((buf[o] << 24) | (buf[o + 1] << 16) | (buf[o + 2] << 8) | buf[o + 3]) >>> 0;
    }
    for (let i = 16; i < 64; i++) {
      const s0 = ((w[i - 15] >>> 7) | (w[i - 15] << 25)) ^ ((w[i - 15] >>> 18) | (w[i - 15] << 14)) ^ (w[i - 15] >>> 3);
      const s1 = ((w[i - 2] >>> 17) | (w[i - 2] << 15)) ^ ((w[i - 2] >>> 19) | (w[i - 2] << 13)) ^ (w[i - 2] >>> 10);
      w[i] = (w[i - 16] + s0 + w[i - 7] + s1) >>> 0;
    }
    let a = h0, b = h1, c = h2, d = h3, e = h4, f = h5, g = h6, h = h7;
    for (let i = 0; i < 64; i++) {
      const S1 = ((e >>> 6) | (e << 26)) ^ ((e >>> 11) | (e << 21)) ^ ((e >>> 25) | (e << 7));
      const ch = (e & f) ^ (~e & g);
      const temp1 = (h + S1 + ch + SHA256_K[i] + w[i]) >>> 0;
      const S0 = ((a >>> 2) | (a << 30)) ^ ((a >>> 13) | (a << 19)) ^ ((a >>> 22) | (a << 10));
      const maj = (a & b) ^ (a & c) ^ (b & c);
      const temp2 = (S0 + maj) >>> 0;
      h = g; g = f; f = e; e = (d + temp1) >>> 0;
      d = c; c = b; b = a; a = (temp1 + temp2) >>> 0;
    }
    h0 = (h0 + a) >>> 0; h1 = (h1 + b) >>> 0; h2 = (h2 + c) >>> 0; h3 = (h3 + d) >>> 0;
    h4 = (h4 + e) >>> 0; h5 = (h5 + f) >>> 0; h6 = (h6 + g) >>> 0; h7 = (h7 + h) >>> 0;
  };

  let offset = 0;
  while (offset + 64 <= len) {
    compress(bytes, offset);
    offset += 64;
  }

  const rem = len - offset;
  block.fill(0);
  block.set(bytes.subarray(offset), 0);
  block[rem] = 0x80;
  if (rem >= 56) {
    compress(block, 0);
    block.fill(0);
  }
  const dv = new DataView(block.buffer);
  dv.setUint32(56, bitLenHi, false);
  dv.setUint32(60, bitLenLo, false);
  compress(block, 0);

  const out = new Uint8Array(32);
  const outView = new DataView(out.buffer);
  outView.setUint32(0, h0, false);
  outView.setUint32(4, h1, false);
  outView.setUint32(8, h2, false);
  outView.setUint32(12, h3, false);
  outView.setUint32(16, h4, false);
  outView.setUint32(20, h5, false);
  outView.setUint32(24, h6, false);
  outView.setUint32(28, h7, false);
  return out;
}

/**
 * Pure synchronous MD5 returning a 16-byte Uint8Array.
 * Used for ESP-IDF partition table checksum verification and esptool-js writeFlash verify.
 */
export function md5Bytes(input) {
  const bytes = toBytes(input);
  const len = bytes.length;
  const bitLenHi = Math.floor(len / 0x20000000) >>> 0;
  const bitLenLo = (len << 3) >>> 0;

  let a0 = 0x67452301;
  let b0 = 0xefcdab89;
  let c0 = 0x98badcfe;
  let d0 = 0x10325476;

  const m = new Uint32Array(16);
  const block = new Uint8Array(64);

  const compress = (buf, off) => {
    for (let i = 0; i < 16; i++) {
      const o = off + i * 4;
      m[i] = (buf[o] | (buf[o + 1] << 8) | (buf[o + 2] << 16) | (buf[o + 3] << 24)) >>> 0;
    }
    let A = a0, B = b0, C = c0, D = d0;
    for (let i = 0; i < 64; i++) {
      let F, g;
      if (i < 16) {
        F = (B & C) | (~B & D);
        g = i;
      } else if (i < 32) {
        F = (D & B) | (~D & C);
        g = (5 * i + 1) & 15;
      } else if (i < 48) {
        F = B ^ C ^ D;
        g = (3 * i + 5) & 15;
      } else {
        F = C ^ (B | ~D);
        g = (7 * i) & 15;
      }
      F = (F + A + MD5_K[i] + m[g]) >>> 0;
      A = D;
      D = C;
      C = B;
      const s = MD5_S[i];
      B = (B + (((F << s) | (F >>> (32 - s))) >>> 0)) >>> 0;
    }
    a0 = (a0 + A) >>> 0;
    b0 = (b0 + B) >>> 0;
    c0 = (c0 + C) >>> 0;
    d0 = (d0 + D) >>> 0;
  };

  let offset = 0;
  while (offset + 64 <= len) {
    compress(bytes, offset);
    offset += 64;
  }

  const rem = len - offset;
  block.fill(0);
  block.set(bytes.subarray(offset), 0);
  block[rem] = 0x80;
  if (rem >= 56) {
    compress(block, 0);
    block.fill(0);
  }
  const dv = new DataView(block.buffer);
  dv.setUint32(56, bitLenLo, true);
  dv.setUint32(60, bitLenHi, true);
  compress(block, 0);

  const out = new Uint8Array(16);
  const outView = new DataView(out.buffer);
  outView.setUint32(0, a0, true);
  outView.setUint32(4, b0, true);
  outView.setUint32(8, c0, true);
  outView.setUint32(12, d0, true);
  return out;
}

export function md5Hex(input) {
  return bytesToHex(md5Bytes(input));
}

export function decodeFlashSizeMbFromId(flashId) {
  if (typeof flashId !== "number" || !Number.isFinite(flashId)) return null;
  const sizeId = (flashId >>> 16) & 0xff;
  return FLASH_SIZE_ID_MB[sizeId] || null;
}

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
 * Stops at the first non-entry, verifies the 0xEB 0xEB MD5 entry when present,
 * and validates app partition bounds (>= 0x10000 and within flashSizeBytes when provided).
 */
export function parsePartitionTable(bytes, flashSizeBytes = 0) {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const partitions = [];
  let md5Present = false;
  let md5Valid = true;
  let error = null;

  for (let off = 0; off + 32 <= bytes.byteLength; off += 32) {
    const magic0 = bytes[off];
    const magic1 = bytes[off + 1];
    if (magic0 === 0xeb && magic1 === 0xeb) {
      md5Present = true;
      const expected = md5Bytes(bytes.subarray(0, off));
      for (let i = 0; i < 16; i++) {
        if (bytes[off + 16 + i] !== expected[i]) {
          md5Valid = false;
          error = "Partition table MD5 checksum mismatch.";
          break;
        }
      }
      break;
    }
    if (magic0 === 0xff && magic1 === 0xff) {
      break;
    }
    if (magic0 !== 0xaa || magic1 !== 0x50) {
      // Stop at the first non-entry instead of skipping into garbage flash.
      break;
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

    if (size === 0 || (flashSizeBytes > 0 && offset + size > flashSizeBytes)) {
      error = `Partition "${label || "unnamed"}" exceeds flash bounds (${formatHexOffset(offset)} + ${formatBytes(size)}).`;
      break;
    }
    if (type === 0x00 && offset < DEFAULT_APP0_OFFSET) {
      error = `App partition "${label || "app"}" starts below 0x10000 (${formatHexOffset(offset)}).`;
      break;
    }

    partitions.push({ type, subtype, offset, size, label, flags });
  }

  const valid = md5Valid && !error && partitions.length > 0;
  const otadata = valid ? (partitions.find((p) => p.type === 0x01 && p.subtype === 0x00) || null) : null;
  const otaApps = valid
    ? partitions
        .filter((p) => p.type === 0x00 && p.subtype >= 0x10 && p.subtype < 0x20)
        .sort((a, b) => a.subtype - b.subtype)
    : [];
  const factoryApp = valid ? (partitions.find((p) => p.type === 0x00 && p.subtype === 0x00) || null) : null;

  return {
    valid,
    error,
    md5Present,
    md5Valid,
    partitions: valid ? partitions : [],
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
 * Validate ESP32 app image structure: header, all segments, 16-byte-aligned XOR
 * checksum, and optional trailing 32-byte SHA-256 digest.
 */
function verifyEspAppImageStructure(bytes) {
  const sizeBytes = bytes.byteLength;
  if (sizeBytes < 24 || bytes[0] !== 0xe9) {
    return { ok: false, error: "Invalid ESP32 firmware binary (missing 0xE9 ESP image header)." };
  }
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const segmentCount = bytes[1];
  const hashAppended = bytes[23];
  if (segmentCount < 1 || segmentCount > 16) {
    return {
      ok: false,
      segmentCount,
      hashAppended,
      error: `Invalid ESP32 image segment count (${segmentCount}; expected 1–16).`,
    };
  }
  if (hashAppended !== 0 && hashAppended !== 1) {
    return {
      ok: false,
      segmentCount,
      hashAppended,
      error: `Invalid ESP32 image hash_appended flag (${hashAppended}).`,
    };
  }

  let pos = 24;
  let xorChecksum = 0xef;
  for (let seg = 0; seg < segmentCount; seg++) {
    if (pos + 8 > sizeBytes) {
      return {
        ok: false,
        segmentCount,
        hashAppended,
        error: `Firmware image is truncated in segment ${seg + 1}/${segmentCount} header.`,
      };
    }
    const segLen = view.getUint32(pos + 4, true);
    pos += 8;
    if (segLen > sizeBytes - pos) {
      return {
        ok: false,
        segmentCount,
        hashAppended,
        error: `Firmware image is truncated (segment ${seg + 1}/${segmentCount} needs ${formatBytes(pos + segLen)}, file has ${formatBytes(sizeBytes)}).`,
      };
    }
    const segEnd = pos + segLen;
    for (let i = pos; i < segEnd; i++) {
      xorChecksum ^= bytes[i];
    }
    pos = segEnd;
  }

  // ESP-IDF pads the image so (offset_of_checksum + 1) is a multiple of 16 bytes.
  const checksumPos = ((pos + 16) & ~15) - 1;
  if (checksumPos >= sizeBytes) {
    return {
      ok: false,
      segmentCount,
      hashAppended,
      error: `Firmware image is truncated before trailing checksum (expected at least ${formatBytes(checksumPos + 1)}).`,
    };
  }
  const storedChecksum = bytes[checksumPos];
  if (storedChecksum !== xorChecksum) {
    return {
      ok: false,
      segmentCount,
      hashAppended,
      error: `Firmware image checksum mismatch (got 0x${storedChecksum.toString(16).padStart(2, "0")}, expected 0x${xorChecksum.toString(16).padStart(2, "0")}). The file may be corrupted.`,
    };
  }

  const imageDataEnd = checksumPos + 1;
  const expectedImageSize = imageDataEnd + (hashAppended === 1 ? 32 : 0);
  if (sizeBytes < expectedImageSize) {
    return {
      ok: false,
      segmentCount,
      hashAppended,
      expectedImageSize,
      error: `Firmware image is truncated before appended SHA-256 digest (expected ${formatBytes(expectedImageSize)}, got ${formatBytes(sizeBytes)}).`,
    };
  }

  if (hashAppended === 1) {
    const calcSha = sha256Bytes(bytes.subarray(0, imageDataEnd));
    for (let i = 0; i < 32; i++) {
      if (bytes[imageDataEnd + i] !== calcSha[i]) {
        return {
          ok: false,
          segmentCount,
          hashAppended,
          expectedImageSize,
          error: "Firmware image SHA-256 verification failed. The download may be corrupted or incomplete.",
        };
      }
    }
  }

  return { ok: true, segmentCount, hashAppended, expectedImageSize, error: null };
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
  let backupPartitionTable = null;
  if (isFullFlashBackup) {
    backupPartitionTable = parsePartitionTable(
      bytes.subarray(PARTITION_TABLE_OFFSET, PARTITION_TABLE_OFFSET + PARTITION_TABLE_SIZE),
      sizeBytes
    );
    // Bootloader starts at 0x0 on C3/S3 or 0x1000 on ESP32/S2; fall back to app0.
    const candidates = [0x0, 0x1000];
    if (backupPartitionTable.app0 && backupPartitionTable.app0.offset + 24 <= sizeBytes) {
      candidates.push(backupPartitionTable.app0.offset);
    }
    for (const off of candidates) {
      if (off + 24 <= sizeBytes && bytes[off] === 0xe9) {
        const view = new DataView(bytes.buffer, bytes.byteOffset + off, 24);
        const cid = view.getUint16(12, true);
        if (CHIP_ID_NAMES[cid]) {
          chipId = cid;
          chipName = CHIP_ID_NAMES[cid];
          break;
        }
      }
    }
  } else if (hasEspMagic) {
    const view = new DataView(bytes.buffer, bytes.byteOffset, 24);
    chipId = view.getUint16(12, true);
    chipName = CHIP_ID_NAMES[chipId] || `Unknown (0x${chipId.toString(16)})`;
  }

  const structure = isFullFlashBackup
    ? { ok: false, segmentCount: 0, hashAppended: 0, expectedImageSize: sizeBytes, error: null }
    : verifyEspAppImageStructure(bytes);

  const boardTag = isFullFlashBackup ? null : scanBoardTag(bytes);
  const validAppImage = !isFullFlashBackup && structure.ok;

  return {
    sizeBytes,
    hasEspMagic,
    validAppImage,
    isFullFlashBackup,
    chipId,
    chipName,
    boardTag,
    imageError: structure.error || null,
    segmentCount: structure.segmentCount || 0,
    hashAppended: structure.hashAppended || 0,
    expectedImageSize: structure.expectedImageSize || 0,
    backupPartitionTable,
  };
}

export function normalizeChipName(name) {
  if (!name) return "";
  return String(name).toUpperCase().replace(/[^A-Z0-9]/g, "");
}

/**
 * Validate whether a firmware binary is safe to flash onto the connected device.
 */
export function validateFirmwareForTarget(imageInfo, connectedChip, selectedDevice, options = {}) {
  const { allowBoardMismatchOverride = false } = options || {};
  const errors = [];
  const warnings = [];
  let boardMismatch = false;

  if (imageInfo.isFullFlashBackup) {
    errors.push(
      "This looks like a full flash backup (contains a partition table at 0x8000). Use 'Restore Full Backup' in Recovery Tools instead of flashing to an app slot."
    );
    return { ok: false, errors, warnings, boardMismatch };
  }

  if (!imageInfo.validAppImage) {
    errors.push(imageInfo.imageError || "Invalid ESP32 firmware binary (missing 0xE9 ESP image header).");
    return { ok: false, errors, warnings, boardMismatch };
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

  if (selectedDevice && selectedDevice.acceptedBoardTags) {
    if (imageInfo.boardTag) {
      if (!selectedDevice.acceptedBoardTags.includes(imageInfo.boardTag)) {
        boardMismatch = true;
        const msg = `Board tag mismatch: firmware is built for "${imageInfo.boardTag}", but ${selectedDevice.name} expects ${selectedDevice.acceptedBoardTags.join(" / ")}.`;
        if (allowBoardMismatchOverride) {
          warnings.push(`${msg} Override enabled by user.`);
        } else {
          errors.push(msg);
        }
      }
    } else {
      warnings.push(
        `Untagged firmware binary (no CROSSPOINT-BOARD-V1 board tag). Verify this custom build matches ${selectedDevice.name} before flashing.`
      );
    }
  }

  return { ok: errors.length === 0, errors, warnings, boardMismatch };
}

/**
 * Validate a full flash backup before restoring at 0x0.
 */
export function validateFullBackupForTarget(backupInfo, connectedChip, flashSizeMb = 0) {
  const errors = [];
  const warnings = [];

  if (!backupInfo || !backupInfo.isFullFlashBackup) {
    errors.push(
      "This file does not look like a full flash backup (expected >= 4 MB with a valid partition table at 0x8000)."
    );
    return { ok: false, errors, warnings };
  }

  if (backupInfo.backupPartitionTable && !backupInfo.backupPartitionTable.valid) {
    errors.push(
      `Backup partition table is invalid: ${backupInfo.backupPartitionTable.error || "corrupted entries"}.`
    );
  }

  if (connectedChip && backupInfo.chipName) {
    const normConnected = normalizeChipName(connectedChip);
    const normBackup = normalizeChipName(backupInfo.chipName);
    if (!normConnected.includes(normBackup) && !normBackup.includes(normConnected)) {
      errors.push(
        `Chip mismatch: backup targets ${backupInfo.chipName}, but connected device is ${connectedChip}. Refusing to overwrite flash.`
      );
    }
  } else if (connectedChip && !backupInfo.chipName) {
    warnings.push(`Could not detect backup chip ID; confirm this backup came from your ${connectedChip} device.`);
  }

  if (flashSizeMb > 0) {
    const maxBytes = flashSizeMb * 1024 * 1024;
    if (backupInfo.sizeBytes > maxBytes) {
      errors.push(
        `Backup size (${formatBytes(backupInfo.sizeBytes)}) exceeds connected flash size (${flashSizeMb} MB).`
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
