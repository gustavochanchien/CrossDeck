/**
 * Native XTCH (2-bit grayscale) & XTC (1-bit monochrome) Binary Encoder
 *
 * Matches CrossInk's exact binary parser & renderer:
 *   - lib/Xtc/Xtc/XtcTypes.h
 *   - lib/Xtc/Xtc/XtcParser.cpp
 *   - lib/Xtc/Xtc.cpp (XTH_TO_GRAY = {255, 85, 170, 0})
 *   - src/activities/reader/XtcReaderActivity.cpp
 */

const MAGIC_XTC  = 0x00435458; // "XTC\0" (1-bit container)
const MAGIC_XTCH = 0x48435458; // "XTCH"  (2-bit container)
const MAGIC_XTG  = 0x00475458; // "XTG\0" (1-bit page)
const MAGIC_XTH  = 0x00485458; // "XTH\0" (2-bit page)

const FILE_HEADER_SIZE = 56;   // 0x38
const METADATA_SIZE    = 256;  // 0x38..0x137 (128 title + 64 author + 64 pad)
const CHAPTER_ROW_SIZE = 96;   // 80 name + u16 startPage(1-based) + u16 endPage(1-based) + 12 pad
const PAGE_TABLE_ENTRY = 16;   // u64 offset + u32 size + u16 width + u16 height
const PAGE_HEADER_SIZE = 22;   // u32 magic + u16 w + u16 h + u8 color + u8 comp + u32 dataSize + u64 md5

// Non-monotonic XTH shade lookup matching Xtc.cpp XTH_TO_GRAY[4] = {255, 85, 170, 0}:
//   level 0 (Black, 0)       -> XTH 3 (bit1=1, bit2=1)
//   level 1 (Dark Gray, 85)  -> XTH 1 (bit1=0, bit2=1)
//   level 2 (Light Gray,170) -> XTH 2 (bit1=1, bit2=0)
//   level 3 (White, 255)     -> XTH 0 (bit1=0, bit2=0)
const XTH_BIT1 = [1, 0, 1, 0];
const XTH_BIT2 = [1, 1, 0, 0];

const textEncoder = new TextEncoder();

export function writeUtf8Fixed(target, offset, maxBytes, str) {
  if (!str || maxBytes <= 0) return;
  const encoded = textEncoder.encode(String(str));
  const limit = maxBytes - 1;
  let copyLen = Math.min(encoded.length, limit);
  if (encoded.length > limit) {
    // Back up to a valid UTF-8 codepoint boundary so multi-byte characters are
    // never cut mid-sequence before the null terminator.
    while (copyLen > 0 && (encoded[copyLen] & 0xc0) === 0x80) {
      copyLen--;
    }
  }
  target.set(encoded.subarray(0, copyLen), offset);
  target[offset + copyLen] = 0;
}

function writeU64LE(view, offset, value) {
  const lo = value >>> 0;
  const hi = Math.floor(value / 4294967296) >>> 0;
  view.setUint32(offset, lo, true);
  view.setUint32(offset + 4, hi, true);
}

/**
 * Encode a single 1-bit page into an XTG page blob (22-byte header + bitmap).
 * Input `levels`: Uint8Array(width * height), 0 = Black, 1 = White.
 */
export function encodeXtgPage(levels, width, height) {
  const rowBytes = (width + 7) >> 3;
  const bitmapSize = rowBytes * height;
  const out = new Uint8Array(PAGE_HEADER_SIZE + bitmapSize);
  const view = new DataView(out.buffer);

  view.setUint32(0, MAGIC_XTG, true);
  view.setUint16(4, width, true);
  view.setUint16(6, height, true);
  out[8] = 0; // colorMode: monochrome
  out[9] = 0; // compression: uncompressed
  view.setUint32(10, bitmapSize, true);
  writeU64LE(view, 14, 0); // md5 optional

  // Row-major, MSB first: 1 = White, 0 = Black
  for (let y = 0; y < height; y++) {
    const srcRow = y * width;
    const dstRow = PAGE_HEADER_SIZE + y * rowBytes;
    for (let x = 0; x < width; x++) {
      if (levels[srcRow + x]) {
        out[dstRow + (x >> 3)] |= 1 << (7 - (x & 7));
      }
    }
  }
  return out;
}

/**
 * Encode a single 2-bit page into an XTH page blob (22-byte header + 2 bit planes).
 * Input `levels`: Uint8Array(width * height), 0 = Black, 1 = Dark Gray, 2 = Light Gray, 3 = White.
 *
 * NOTE: Column-major right-to-left (colIndex = width - 1 - x), 8 vertical pixels/byte, MSB = top pixel.
 */
export function encodeXthPage(levels, width, height) {
  const colBytes = (height + 7) >> 3;
  const planeSize = ((width * height) + 7) >> 3;
  const actualPlaneBytes = Math.max(planeSize, width * colBytes);
  const bitmapSize = actualPlaneBytes * 2;
  const out = new Uint8Array(PAGE_HEADER_SIZE + bitmapSize);
  const view = new DataView(out.buffer);

  view.setUint32(0, MAGIC_XTH, true);
  view.setUint16(4, width, true);
  view.setUint16(6, height, true);
  out[8] = 0; // colorMode: monochrome
  out[9] = 0; // compression: uncompressed
  view.setUint32(10, bitmapSize, true);
  writeU64LE(view, 14, 0); // md5 optional

  const plane1Base = PAGE_HEADER_SIZE;
  const plane2Base = PAGE_HEADER_SIZE + actualPlaneBytes;

  for (let x = 0; x < width; x++) {
    const colOffset = (width - 1 - x) * colBytes;
    const p1Col = plane1Base + colOffset;
    const p2Col = plane2Base + colOffset;
    for (let y = 0; y < height; y++) {
      const lv = levels[y * width + x] & 3;
      const b1 = XTH_BIT1[lv];
      const b2 = XTH_BIT2[lv];
      if (b1 || b2) {
        const byteIdx = y >> 3;
        const mask = 1 << (7 - (y & 7));
        if (b1) out[p1Col + byteIdx] |= mask;
        if (b2) out[p2Col + byteIdx] |= mask;
      }
    }
  }
  return out;
}

/**
 * Assemble a complete .xtch (2-bit) or .xtc (1-bit) binary file from pre-encoded pages.
 *
 * @param {Array<{ data: Uint8Array, width: number, height: number }>} pages
 * @param {Object} meta
 * @param {number} meta.bitDepth       1 or 2
 * @param {string} [meta.title]
 * @param {string} [meta.author]
 * @param {number} [meta.readDirection] 0 = LTR, 1 = RTL
 * @param {Array<{ name: string, startPage: number, endPage: number }>} [meta.chapters]
 *        0-based inclusive startPage/endPage (converted to 1-based on write)
 * @returns {Uint8Array}
 */
export function buildXtcFile(pages, meta = {}) {
  if (!pages || pages.length === 0) {
    throw new Error('Cannot build XTC file with 0 pages');
  }
  if (pages.length > 65535) {
    throw new Error('XTC format supports at most 65,535 pages');
  }

  const bitDepth = meta.bitDepth === 1 ? 1 : 2;
  const pageCount = pages.length;
  const readDirection = meta.readDirection ? 1 : 0;

  // Sanitize chapters (0-based input -> 1-based stored in XTC)
  const validChapters = (meta.chapters || [])
    .filter((ch) => ch && ch.name && ch.startPage >= 0 && ch.startPage < pageCount)
    .map((ch) => ({
      name: String(ch.name).trim().slice(0, 79),
      startPage: Math.max(0, Math.min(pageCount - 1, ch.startPage)),
      endPage: Math.max(
        Math.max(0, Math.min(pageCount - 1, ch.startPage)),
        Math.min(pageCount - 1, ch.endPage ?? (pageCount - 1))
      ),
    }))
    .filter((ch) => ch.name.length > 0);

  const hasChapters = validChapters.length > 0;
  const metadataOffset = FILE_HEADER_SIZE; // 0x38
  const chapterOffset = hasChapters ? (metadataOffset + METADATA_SIZE) : 0; // 0x138
  const chaptersBytes = validChapters.length * CHAPTER_ROW_SIZE;
  const pageTableOffset = metadataOffset + METADATA_SIZE + chaptersBytes;
  const pageTableBytes = pageCount * PAGE_TABLE_ENTRY;
  const dataOffset = pageTableOffset + pageTableBytes;

  let totalPageBytes = 0;
  for (let i = 0; i < pageCount; i++) {
    totalPageBytes += pages[i].data.byteLength;
  }

  const totalSize = dataOffset + totalPageBytes;
  const out = new Uint8Array(totalSize);
  const view = new DataView(out.buffer);

  // 1) 56-byte file header
  view.setUint32(0x00, bitDepth === 2 ? MAGIC_XTCH : MAGIC_XTC, true);
  out[0x04] = 1; // versionMajor
  out[0x05] = 0; // versionMinor
  view.setUint16(0x06, pageCount, true);
  out[0x08] = readDirection;
  out[0x09] = 1; // hasMetadata
  out[0x0A] = 0; // hasThumbnails
  out[0x0B] = hasChapters ? 1 : 0;
  view.setUint32(0x0C, 0, true); // currentPage
  writeU64LE(view, 0x10, metadataOffset);
  writeU64LE(view, 0x18, pageTableOffset);
  writeU64LE(view, 0x20, dataOffset);
  writeU64LE(view, 0x28, 0); // thumbOffset
  writeU64LE(view, 0x30, chapterOffset); // u64 in XtcParser::readChapterTableInfo

  // 2) 256-byte metadata block at 0x38
  writeUtf8Fixed(out, 0x38, 128, meta.title || 'Untitled');
  writeUtf8Fixed(out, 0xB8, 64, meta.author || '');

  // 3) Optional chapter table at 0x138 (96 bytes per row)
  if (hasChapters) {
    let chOff = chapterOffset;
    for (const ch of validChapters) {
      writeUtf8Fixed(out, chOff, 80, ch.name);
      view.setUint16(chOff + 0x50, ch.startPage + 1, true); // 1-based
      view.setUint16(chOff + 0x52, ch.endPage + 1, true);   // 1-based
      chOff += CHAPTER_ROW_SIZE;
    }
  }

  // 4) Page table + page payloads
  let cursor = dataOffset;
  for (let i = 0; i < pageCount; i++) {
    const p = pages[i];
    const entryOff = pageTableOffset + i * PAGE_TABLE_ENTRY;
    writeU64LE(view, entryOff + 0x00, cursor);
    view.setUint32(entryOff + 0x08, p.data.byteLength, true);
    view.setUint16(entryOff + 0x0C, p.width, true);
    view.setUint16(entryOff + 0x0E, p.height, true);

    out.set(p.data, cursor);
    cursor += p.data.byteLength;
  }

  return out;
}

/**
 * Estimate byte size of an XTC/XTCH file for UI preview feedback.
 */
export function estimateXtcSize(pageCount, width, height, bitDepth) {
  const bitmapBytes = bitDepth === 1
    ? (((width + 7) >> 3) * height)
    : ((((width * height) + 7) >> 3) * 2);
  return FILE_HEADER_SIZE + METADATA_SIZE + pageCount * (PAGE_TABLE_ENTRY + PAGE_HEADER_SIZE + bitmapBytes);
}
