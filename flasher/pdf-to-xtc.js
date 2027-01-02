// CrossDeck PDF -> HD .xtc Converter (100% client-side ES module)
// Produces byte-accurate 1-bit XTC/XTG binary files matching:
//   - lib/Xtc/Xtc/XtcTypes.h
//   - lib/Xtc/Xtc/XtcParser.cpp
//   - src/util/MangaXtcBuilder.cpp

export const XTC_MAGIC = 0x00435458; // "XTC\0" little-endian (1-bit fast mode)
export const XTG_MAGIC = 0x00475458; // "XTG\0" little-endian (1-bit page block)
export const XTC_HEADER_SIZE = 56; // 0x38
export const XTC_METADATA_OFFSET = 0x38;
export const XTC_METADATA_SIZE = 256; // 128 B title + 64 B author + 64 B padding
export const XTC_PAGE_TABLE_OFFSET = 0x138; // 312
export const XTC_PAGE_ENTRY_SIZE = 16;
export const XTG_HEADER_SIZE = 22; // 0x16

export const PDFJS_VERSION = "4.10.38";
export const PDFJS_MODULE_URL = `https://cdn.jsdelivr.net/npm/pdfjs-dist@${PDFJS_VERSION}/build/pdf.min.mjs`;
export const PDFJS_WORKER_URL = `https://cdn.jsdelivr.net/npm/pdfjs-dist@${PDFJS_VERSION}/build/pdf.worker.min.mjs`;

export const DEVICE_PRESETS = {
  x3: {
    id: "x3",
    label: "X3 Standard (528×792)",
    shortLabel: "X3 Standard",
    width: 528,
    height: 792,
  },
  x3_hd: {
    id: "x3_hd",
    label: "X3 HD 2× (1056×1584 · crisp pan/zoom)",
    shortLabel: "X3 HD 2×",
    width: 1056,
    height: 1584,
  },
  x4: {
    id: "x4",
    label: "X4 / X4 Pro (480×800)",
    shortLabel: "X4 / X4 Pro",
    width: 480,
    height: 800,
  },
  x4_hd: {
    id: "x4_hd",
    label: "X4 HD 2× (960×1600 · crisp pan/zoom)",
    shortLabel: "X4 HD 2×",
    width: 960,
    height: 1600,
  },
};

export const DITHER_MODES = [
  { id: "atkinson", label: "Atkinson (Recommended · e-ink comic/text)" },
  { id: "floyd", label: "Floyd-Steinberg (Photos & scans)" },
  { id: "threshold", label: "Crisp B/W (Pure text & diagrams)" },
];

let pdfjsPromise = null;

/**
 * Lazy-load pdf.js from CDN on first conversion.
 * Returns the pdfjsLib namespace with workerSrc configured.
 */
export async function loadPdfJs() {
  if (!pdfjsPromise) {
    pdfjsPromise = import(PDFJS_MODULE_URL)
      .then((mod) => {
        const pdfjsLib = mod?.getDocument ? mod : mod?.default;
        if (!pdfjsLib || typeof pdfjsLib.getDocument !== "function") {
          throw new Error("Loaded PDF.js module is missing getDocument().");
        }
        if (pdfjsLib.GlobalWorkerOptions) {
          pdfjsLib.GlobalWorkerOptions.workerSrc = PDFJS_WORKER_URL;
        }
        return pdfjsLib;
      })
      .catch((err) => {
        pdfjsPromise = null;
        const offlineHint =
          typeof navigator !== "undefined" && navigator.onLine === false
            ? "You appear to be offline."
            : "Check your internet connection to cdn.jsdelivr.net.";
        throw new Error(
          `Could not load PDF.js renderer. ${offlineHint} Once loaded, PDF conversion runs 100% locally in your browser. (${err?.message || err})`
        );
      });
  }
  return pdfjsPromise;
}

/**
 * Convert RGBA pixel buffer into a 1-bit MSB-first packed XTG bitmap.
 * Polarity matches XtcParser / MangaXtcBuilder / XtcReaderActivity:
 *   1 = white, 0 = black
 *   Row stride = Math.ceil(width / 8) bytes; trailing row bits are padded to 1 (white).
 *
 * @param {Uint8ClampedArray|Uint8Array} rgba - Length >= width * height * 4
 * @param {number} width - Image width in pixels
 * @param {number} height - Image height in pixels
 * @param {'atkinson'|'floyd'|'threshold'} [mode='atkinson']
 * @param {number} [contrast=1.0] - Contrast multiplier around mid-gray (e.g. 0.5..2.0)
 * @returns {Uint8Array}
 */
export function ditherRgbaTo1Bit(rgba, width, height, mode = "atkinson", contrast = 1.0) {
  const w = width | 0;
  const h = height | 0;
  if (w <= 0 || h <= 0) {
    throw new Error(`Invalid bitmap dimensions: ${width}x${height}`);
  }
  const pixelCount = w * h;
  if (!rgba || rgba.length < pixelCount * 4) {
    throw new Error(`RGBA buffer too small: need ${pixelCount * 4} bytes, got ${rgba?.length ?? 0}`);
  }

  const c = Number.isFinite(Number(contrast)) ? Math.max(0.2, Math.min(4.0, Number(contrast))) : 1.0;
  const ditherMode = mode === "floyd" || mode === "threshold" ? mode : "atkinson";
  const rowBytes = (w + 7) >> 3;
  // Initialize all bits to 1 (white) so trailing padding bits at row end stay white
  const monoBytes = new Uint8Array(rowBytes * h);
  monoBytes.fill(0xff);

  if (ditherMode === "threshold") {
    let src = 0;
    for (let y = 0; y < h; y++) {
      const rowOff = y * rowBytes;
      for (let x = 0; x < w; x++) {
        const r = rgba[src];
        const g = rgba[src + 1];
        const b = rgba[src + 2];
        const a = rgba[src + 3];
        src += 4;

        let lum = (299 * r + 587 * g + 114 * b) / 1000;
        if (a < 255) {
          const alpha = a / 255;
          lum = lum * alpha + 255 * (1 - alpha);
        }
        const val = (lum - 128) * c + 128;
        if (val < 128) {
          monoBytes[rowOff + (x >> 3)] &= ~(1 << (7 - (x & 7)));
        }
      }
    }
    return monoBytes;
  }

  // Float grayscale buffer for error diffusion
  const gray = new Float32Array(pixelCount);
  let src = 0;
  for (let i = 0; i < pixelCount; i++) {
    const r = rgba[src];
    const g = rgba[src + 1];
    const b = rgba[src + 2];
    const a = rgba[src + 3];
    src += 4;

    let lum = (299 * r + 587 * g + 114 * b) / 1000;
    if (a < 255) {
      const alpha = a / 255;
      lum = lum * alpha + 255 * (1 - alpha);
    }
    let val = (lum - 128) * c + 128;
    if (val < 0) val = 0;
    else if (val > 255) val = 255;
    gray[i] = val;
  }

  if (ditherMode === "atkinson") {
    // Bill Atkinson dithering: diffuses 6/8 of quantization error for clean whites & sharp inks
    for (let y = 0; y < h; y++) {
      const rowPix = y * w;
      const rowOff = y * rowBytes;
      const hasY1 = y + 1 < h;
      const hasY2 = y + 2 < h;
      const rowPix1 = rowPix + w;
      const rowPix2 = rowPix + (w << 1);

      for (let x = 0; x < w; x++) {
        const idx = rowPix + x;
        const oldVal = gray[idx];
        const newVal = oldVal >= 128 ? 255 : 0;
        if (newVal === 0) {
          monoBytes[rowOff + (x >> 3)] &= ~(1 << (7 - (x & 7)));
        }
        const e = (oldVal - newVal) * 0.125; // err / 8
        if (e === 0) continue;

        if (x + 1 < w) gray[idx + 1] += e;
        if (x + 2 < w) gray[idx + 2] += e;
        if (hasY1) {
          if (x > 0) gray[rowPix1 + x - 1] += e;
          gray[rowPix1 + x] += e;
          if (x + 1 < w) gray[rowPix1 + x + 1] += e;
        }
        if (hasY2) {
          gray[rowPix2 + x] += e;
        }
      }
    }
  } else {
    // Floyd-Steinberg error diffusion (7/16, 3/16, 5/16, 1/16)
    for (let y = 0; y < h; y++) {
      const rowPix = y * w;
      const rowOff = y * rowBytes;
      const hasY1 = y + 1 < h;
      const rowPix1 = rowPix + w;

      for (let x = 0; x < w; x++) {
        const idx = rowPix + x;
        const oldVal = gray[idx];
        const newVal = oldVal >= 128 ? 255 : 0;
        if (newVal === 0) {
          monoBytes[rowOff + (x >> 3)] &= ~(1 << (7 - (x & 7)));
        }
        const err = oldVal - newVal;
        if (err === 0) continue;

        if (x + 1 < w) gray[idx + 1] += err * (7 / 16);
        if (hasY1) {
          if (x > 0) gray[rowPix1 + x - 1] += err * (3 / 16);
          gray[rowPix1 + x] += err * (5 / 16);
          if (x + 1 < w) gray[rowPix1 + x + 1] += err * (1 / 16);
        }
      }
    }
  }

  return monoBytes;
}

/**
 * Find the tight non-white content bounding box in an RGBA image for auto-margin trimming.
 * Returns { x, y, width, height } with a small breathing margin.
 */
export function trimWhiteMarginsBounds(rgba, width, height, whiteThreshold = 244, padRatio = 0.015) {
  const w = width | 0;
  const h = height | 0;
  let minX = w;
  let minY = h;
  let maxX = -1;
  let maxY = -1;

  for (let y = 0; y < h; y++) {
    let off = y * w * 4;
    for (let x = 0; x < w; x++) {
      const a = rgba[off + 3];
      if (a > 16) {
        const lum = (299 * rgba[off] + 587 * rgba[off + 1] + 114 * rgba[off + 2]) / 1000;
        if (lum < whiteThreshold) {
          if (x < minX) minX = x;
          if (x > maxX) maxX = x;
          if (y < minY) minY = y;
          if (y > maxY) maxY = y;
        }
      }
      off += 4;
    }
  }

  if (maxX < minX || maxY < minY) {
    return { x: 0, y: 0, width: w, height: h };
  }

  const pad = Math.max(2, Math.round(Math.min(w, h) * padRatio));
  const x0 = Math.max(0, minX - pad);
  const y0 = Math.max(0, minY - pad);
  const x1 = Math.min(w - 1, maxX + pad);
  const y1 = Math.min(h - 1, maxY + pad);
  return {
    x: x0,
    y: y0,
    width: Math.max(1, x1 - x0 + 1),
    height: Math.max(1, y1 - y0 + 1),
  };
}

function writeUtf8CString(dst, offset, slotBytes, text) {
  if (!text || slotBytes <= 1) return;
  const maxBytes = slotBytes - 1;
  const encoded = new TextEncoder().encode(String(text));
  let len = Math.min(encoded.length, maxBytes);
  // Avoid cutting inside a multi-byte UTF-8 character
  while (len > 0 && (encoded[len] & 0xc0) === 0x80) {
    len--;
  }
  dst.set(encoded.subarray(0, len), offset);
  dst[offset + len] = 0;
}

/**
 * Pack 1-bit MSB-first page bitmaps into a complete, byte-accurate CrossDeck .xtc binary.
 *
 * Binary layout (little-endian, packed, matching XtcTypes.h & MangaXtcBuilder.cpp):
 *   0x000..0x037 (56 B)   : XtcHeader
 *   0x038..0x137 (256 B)  : Metadata block (128 B UTF-8 title + 64 B UTF-8 author + 64 B zero pad)
 *   0x138..               : pageCount * 16 B PageTableEntry[]
 *   dataOffset..EOF       : pageCount * (22 B XtgPageHeader + monoBytes)
 *
 * @param {Array<{ width: number, height: number, monoBytes: Uint8Array }>} pages
 * @param {{ title?: string, author?: string, readDirection?: number }} [meta]
 * @returns {Uint8Array}
 */
export function packXtcBinary(pages, meta = {}) {
  if (!Array.isArray(pages) || pages.length === 0) {
    throw new Error("Cannot pack an XTC file with zero pages.");
  }
  if (pages.length > 65535) {
    throw new Error(`XTC supports at most 65535 pages (got ${pages.length}).`);
  }

  let totalPageDataBytes = 0;
  for (let i = 0; i < pages.length; i++) {
    const p = pages[i];
    if (!p || !Number.isInteger(p.width) || !Number.isInteger(p.height) || p.width <= 0 || p.height <= 0) {
      throw new Error(`Invalid dimensions on page ${i + 1}`);
    }
    if (p.width > 65535 || p.height > 65535) {
      throw new Error(`Page ${i + 1} dimensions exceed uint16 limits (${p.width}x${p.height})`);
    }
    const expectedBitmapBytes = ((p.width + 7) >> 3) * p.height;
    if (!(p.monoBytes instanceof Uint8Array) || p.monoBytes.length !== expectedBitmapBytes) {
      throw new Error(
        `Page ${i + 1} bitmap size mismatch: expected ${expectedBitmapBytes} bytes for ${p.width}x${p.height}, got ${p.monoBytes?.length ?? 0}`
      );
    }
    totalPageDataBytes += XTG_HEADER_SIZE + expectedBitmapBytes;
  }

  const pageTableBytes = pages.length * XTC_PAGE_ENTRY_SIZE;
  const firstDataOffset = XTC_PAGE_TABLE_OFFSET + pageTableBytes;
  const totalBytes = firstDataOffset + totalPageDataBytes;

  const out = new Uint8Array(totalBytes);
  const view = new DataView(out.buffer, out.byteOffset, out.byteLength);

  // 1. XtcHeader (56 bytes at 0x00)
  view.setUint32(0x00, XTC_MAGIC, true); // magic: "XTC\0"
  view.setUint8(0x04, 1); // versionMajor
  view.setUint8(0x05, 0); // versionMinor
  view.setUint16(0x06, pages.length, true); // pageCount
  view.setUint8(0x08, meta?.readDirection ? 1 : 0); // readDirection (0=LTR, 1=RTL)
  view.setUint8(0x09, 1); // hasMetadata
  view.setUint8(0x0a, 0); // hasThumbnails
  view.setUint8(0x0b, 0); // hasChapters
  view.setUint32(0x0c, 0, true); // currentPage
  view.setBigUint64(0x10, BigInt(XTC_METADATA_OFFSET), true); // metadataOffset (0x38)
  view.setBigUint64(0x18, BigInt(XTC_PAGE_TABLE_OFFSET), true); // pageTableOffset (0x138)
  view.setBigUint64(0x20, BigInt(firstDataOffset), true); // dataOffset
  view.setBigUint64(0x28, 0n, true); // thumbOffset
  view.setUint32(0x30, 0, true); // chapterOffset
  view.setUint32(0x34, 0, true); // padding

  // 2. Metadata block (256 bytes at 0x38: 128 B title + 64 B author + 64 B zero pad)
  writeUtf8CString(out, XTC_METADATA_OFFSET, 128, meta?.title || "");
  writeUtf8CString(out, XTC_METADATA_OFFSET + 128, 64, meta?.author || "");

  // 3. Page Table (at 0x138) + Sequential XTG Page Blocks (starting at firstDataOffset)
  let cursor = firstDataOffset;
  for (let i = 0; i < pages.length; i++) {
    const p = pages[i];
    const bitmapBytes = p.monoBytes.length;
    const blockBytes = XTG_HEADER_SIZE + bitmapBytes;
    const entryOff = XTC_PAGE_TABLE_OFFSET + i * XTC_PAGE_ENTRY_SIZE;

    // PageTableEntry (16 bytes)
    view.setBigUint64(entryOff + 0x00, BigInt(cursor), true); // dataOffset
    view.setUint32(entryOff + 0x08, blockBytes, true); // dataSize (XtgPageHeader + bitmap)
    view.setUint16(entryOff + 0x0c, p.width, true); // width
    view.setUint16(entryOff + 0x0e, p.height, true); // height

    // XtgPageHeader (22 bytes)
    view.setUint32(cursor + 0x00, XTG_MAGIC, true); // magic: "XTG\0"
    view.setUint16(cursor + 0x04, p.width, true); // width
    view.setUint16(cursor + 0x06, p.height, true); // height
    view.setUint8(cursor + 0x08, 0); // colorMode (0 = monochrome)
    view.setUint8(cursor + 0x09, 0); // compression (0 = uncompressed)
    view.setUint32(cursor + 0x0a, bitmapBytes, true); // dataSize (raw bitmap bytes only)
    view.setBigUint64(cursor + 0x0e, 0n, true); // md5 (optional, 0)

    // Raw 1-bit bitmap data
    out.set(p.monoBytes, cursor + XTG_HEADER_SIZE);
    cursor += blockBytes;
  }

  return out;
}

function makeOutputFileName(sourceName, fromPage, toPage, totalPdfPages) {
  const base = String(sourceName || "document")
    .replace(/\.pdf$/i, "")
    .replace(/[<>:"/\\|?*\u0000-\u001f]+/g, "_")
    .replace(/\s+/g, " ")
    .trim() || "document";
  const isPartial = fromPage > 1 || toPage < totalPdfPages;
  const suffix = isPartial ? `_p${fromPage}-${toPage}` : "";
  return `${base}${suffix}.xtc`;
}

function resolveDimensions(options) {
  if (Number.isInteger(options?.width) && Number.isInteger(options?.height) && options.width > 0 && options.height > 0) {
    return { width: options.width, height: options.height, presetId: options.preset || "custom" };
  }
  const presetKey = options?.preset && DEVICE_PRESETS[options.preset] ? options.preset : "x3_hd";
  const p = DEVICE_PRESETS[presetKey];
  return { width: p.width, height: p.height, presetId: p.id };
}

function createCanvas(width, height) {
  if (typeof document !== "undefined" && typeof document.createElement === "function") {
    const canvas = document.createElement("canvas");
    canvas.width = width;
    canvas.height = height;
    return canvas;
  }
  if (typeof OffscreenCanvas !== "undefined") {
    return new OffscreenCanvas(width, height);
  }
  throw new Error("No Canvas API available in this environment.");
}

/**
 * Convert a PDF File/Blob/Uint8Array into a CrossDeck HD .xtc binary.
 *
 * @param {File|Blob|Uint8Array|ArrayBuffer} file
 * @param {{
 *   preset?: 'x3'|'x3_hd'|'x4'|'x4_hd',
 *   width?: number,
 *   height?: number,
 *   ditherMode?: 'atkinson'|'floyd'|'threshold',
 *   contrast?: number,
 *   autoTrim?: boolean,
 *   fromPage?: number|string|null,
 *   toPage?: number|string|null,
 *   title?: string,
 *   author?: string,
 *   readDirection?: number,
 *   signal?: AbortSignal,
 * }} [options]
 * @param {(info: { stage: string, page: number, total: number, pdfPage?: number, pct: number, message: string }) => void} [onProgress]
 * @returns {Promise<{ bytes: Uint8Array, fileName: string, pageCount: number, totalPdfPages: number, width: number, height: number, title: string, author: string }>}
 */
export async function convertPdfToXtc(file, options = {}, onProgress = null) {
  if (!file) {
    throw new Error("Please choose a PDF file first.");
  }

  const checkAborted = () => {
    if (options?.signal?.aborted) {
      const err = new Error("PDF conversion cancelled.");
      err.name = "AbortError";
      throw err;
    }
  };

  checkAborted();
  onProgress?.({ stage: "init", page: 0, total: 0, pct: 2, message: "Loading PDF.js renderer…" });

  const pdfjsLib = await loadPdfJs();
  checkAborted();

  let rawBytes;
  if (file instanceof Uint8Array) {
    rawBytes = file;
  } else if (file instanceof ArrayBuffer) {
    rawBytes = new Uint8Array(file);
  } else if (typeof file.arrayBuffer === "function") {
    rawBytes = new Uint8Array(await file.arrayBuffer());
  } else {
    throw new Error("Unsupported PDF input type.");
  }

  if (rawBytes.length === 0) {
    throw new Error("The selected PDF file is empty.");
  }

  onProgress?.({ stage: "open", page: 0, total: 0, pct: 5, message: "Parsing PDF document…" });

  const loadingTask = pdfjsLib.getDocument({ data: rawBytes });
  let pdfDoc;
  try {
    pdfDoc = await loadingTask.promise;
  } catch (err) {
    throw new Error(`Could not open PDF: ${err?.message || err}`);
  }

  try {
    checkAborted();
    const numPages = pdfDoc.numPages;
    if (!numPages || numPages <= 0) {
      throw new Error("PDF contains zero pages.");
    }

    const parsedFrom =
      options?.fromPage !== undefined && options?.fromPage !== null && String(options.fromPage).trim() !== ""
        ? Number.parseInt(String(options.fromPage), 10)
        : 1;
    const parsedTo =
      options?.toPage !== undefined && options?.toPage !== null && String(options.toPage).trim() !== ""
        ? Number.parseInt(String(options.toPage), 10)
        : numPages;

    if (!Number.isInteger(parsedFrom) || !Number.isInteger(parsedTo)) {
      throw new Error("Page range values must be whole numbers.");
    }

    const startPage = Math.max(1, Math.min(numPages, parsedFrom));
    const endPage = Math.max(1, Math.min(numPages, parsedTo));
    if (startPage > endPage) {
      throw new Error(`Invalid page range: start page (${startPage}) is greater than end page (${endPage}).`);
    }

    const { width: targetW, height: targetH } = resolveDimensions(options);
    const ditherMode = options?.ditherMode || "atkinson";
    const contrast = Number.isFinite(Number(options?.contrast)) ? Number(options.contrast) : 1.0;
    const autoTrim = Boolean(options?.autoTrim);

    // Extract PDF metadata for XTC header
    let pdfTitle = "";
    let pdfAuthor = "";
    try {
      const meta = await pdfDoc.getMetadata();
      pdfTitle = String(meta?.info?.Title || "").trim();
      pdfAuthor = String(meta?.info?.Author || "").trim();
    } catch {}

    const sourceName = typeof file?.name === "string" ? file.name : "document.pdf";
    const fallbackTitle = sourceName.replace(/\.pdf$/i, "").trim() || "Untitled PDF";
    const title = String(options?.title || pdfTitle || fallbackTitle).trim();
    const author = String(options?.author || pdfAuthor || "").trim();

    const total = endPage - startPage + 1;
    const outCanvas = createCanvas(targetW, targetH);
    const outCtx = outCanvas.getContext("2d", { willReadFrequently: true });
    if (!outCtx) {
      throw new Error("Could not acquire 2D canvas context.");
    }

    const renderCanvas = createCanvas(targetW, targetH);
    const renderCtx = renderCanvas.getContext("2d", { willReadFrequently: true });
    if (!renderCtx) {
      throw new Error("Could not acquire offscreen 2D canvas context.");
    }

    const pages = [];

    for (let idx = 0; idx < total; idx++) {
      checkAborted();
      const pdfPageNum = startPage + idx;
      const pct = 6 + Math.round((idx / total) * 89);
      onProgress?.({
        stage: "render",
        page: idx + 1,
        total,
        pdfPage: pdfPageNum,
        pct,
        message: `Rendering page ${idx + 1} / ${total}…`,
      });

      const page = await pdfDoc.getPage(pdfPageNum);
      try {
        const baseVp = page.getViewport({ scale: 1 });
        const fitScale = Math.min(targetW / Math.max(1, baseVp.width), targetH / Math.max(1, baseVp.height));

        // Render slightly oversized when auto-trimming so trimmed content stays razor sharp
        let renderScale = autoTrim ? fitScale * 1.35 : fitScale;
        const maxSide = 2600;
        const rawMax = Math.max(baseVp.width * renderScale, baseVp.height * renderScale);
        if (rawMax > maxSide) {
          renderScale *= maxSide / rawMax;
        }
        renderScale = Math.max(0.25, renderScale);

        const vp = page.getViewport({ scale: renderScale });
        const rw = Math.max(1, Math.round(vp.width));
        const rh = Math.max(1, Math.round(vp.height));

        if (renderCanvas.width !== rw || renderCanvas.height !== rh) {
          renderCanvas.width = rw;
          renderCanvas.height = rh;
        }
        renderCtx.fillStyle = "#ffffff";
        renderCtx.fillRect(0, 0, rw, rh);

        const renderTask = page.render({
          canvasContext: renderCtx,
          viewport: vp,
          background: "rgb(255,255,255)",
        });
        await renderTask.promise;
        checkAborted();

        let crop = { x: 0, y: 0, width: rw, height: rh };
        if (autoTrim) {
          const srcImg = renderCtx.getImageData(0, 0, rw, rh);
          crop = trimWhiteMarginsBounds(srcImg.data, rw, rh);
        }

        // Compose cleanly onto solid-white targetW x targetH e-ink canvas
        outCtx.fillStyle = "#ffffff";
        outCtx.fillRect(0, 0, targetW, targetH);
        outCtx.imageSmoothingEnabled = true;
        outCtx.imageSmoothingQuality = "high";

        // Give auto-trimmed pages a subtle 2% bezel breathing margin
        const padPx = autoTrim ? Math.round(Math.min(targetW, targetH) * 0.02) : 0;
        const availW = Math.max(1, targetW - padPx * 2);
        const availH = Math.max(1, targetH - padPx * 2);
        const scale = Math.min(availW / crop.width, availH / crop.height);
        const drawW = Math.max(1, Math.round(crop.width * scale));
        const drawH = Math.max(1, Math.round(crop.height * scale));
        const dx = Math.floor((targetW - drawW) / 2);
        const dy = Math.floor((targetH - drawH) / 2);

        outCtx.drawImage(renderCanvas, crop.x, crop.y, crop.width, crop.height, dx, dy, drawW, drawH);

        const finalImg = outCtx.getImageData(0, 0, targetW, targetH);
        const monoBytes = ditherRgbaTo1Bit(finalImg.data, targetW, targetH, ditherMode, contrast);
        pages.push({ width: targetW, height: targetH, monoBytes });
      } finally {
        page.cleanup();
      }

      // Yield to browser paint loop so progress UI stays responsive
      await new Promise((resolve) => setTimeout(resolve, 0));
    }

    checkAborted();
    onProgress?.({
      stage: "pack",
      page: total,
      total,
      pct: 97,
      message: `Packing ${total} page${total === 1 ? "" : "s"} into .xtc…`,
    });

    const xtcBytes = packXtcBinary(pages, {
      title,
      author,
      readDirection: options?.readDirection ? 1 : 0,
    });
    const fileName = makeOutputFileName(sourceName, startPage, endPage, numPages);

    onProgress?.({
      stage: "done",
      page: total,
      total,
      pct: 100,
      message: `Ready · ${total} page${total === 1 ? "" : "s"} (${targetW}×${targetH})`,
    });

    return {
      bytes: xtcBytes,
      fileName,
      pageCount: total,
      totalPdfPages: numPages,
      width: targetW,
      height: targetH,
      title,
      author,
    };
  } finally {
    try {
      await pdfDoc.destroy();
    } catch {}
  }
}
