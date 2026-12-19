/**
 * PDF & CBZ / Image-Set Document Loader, Page Slicer, and Text Reflow Extractor
 *
 * Uses offline pdf.js (/app/vendor/pdf.min.mjs + pdf.worker.min.mjs) and JSZip
 * so every conversion runs 100% locally on the user's iPhone over the X3 Hotspot.
 */

import { detectContentBounds, renderFittedCanvas } from './dither.js';
import { ensureJSZip } from './epub-tools.js';

let pdfjsLibPromise = null;

export async function ensurePdfJs() {
  if (pdfjsLibPromise) return pdfjsLibPromise;
  pdfjsLibPromise = (async () => {
    const mod = await import('/app/vendor/pdf.min.mjs');
    const lib = mod.default || mod;
    if (lib.GlobalWorkerOptions) {
      lib.GlobalWorkerOptions.workerSrc = '/app/vendor/pdf.worker.min.mjs';
    }
    return lib;
  })().catch((err) => {
    pdfjsLibPromise = null;
    throw new Error(`Failed to load offline PDF engine: ${err.message}`);
  });
  return pdfjsLibPromise;
}

const IMAGE_EXTS = new Set(['jpg', 'jpeg', 'png', 'webp', 'bmp', 'gif']);
const MAX_CANVAS_PIXELS = 4800000; // ~19 MB RGBA ceiling for iOS Safari safety

export function computeSafeCanvasDims(srcW, srcH, maxEdge = 2200, maxPixels = MAX_CANVAS_PIXELS) {
  const w0 = Math.max(1, Number(srcW) || 1);
  const h0 = Math.max(1, Number(srcH) || 1);
  let scale = Math.min(1, maxEdge / Math.max(w0, h0));
  if (w0 * scale * (h0 * scale) > maxPixels) {
    scale = Math.min(scale, Math.sqrt(maxPixels / (w0 * h0)));
  }
  return {
    w: Math.max(1, Math.round(w0 * scale)),
    h: Math.max(1, Math.round(h0 * scale)),
  };
}

/**
 * Iterate over a range of pages, skipping pages that fail to decode instead of
 * aborting the entire archive. Returns the list of skipped page labels.
 */
export async function processPagesResilient(fromIdx, toIdx, { getPageName, renderPage, onPage, signal }) {
  const skipped = [];
  let processed = 0;
  for (let p = fromIdx; p <= toIdx; p++) {
    if (signal && signal.aborted) {
      throw new DOMException('Cancelled', 'AbortError');
    }
    const label = typeof getPageName === 'function' ? getPageName(p) : `page ${p + 1}`;
    let pageResult;
    try {
      pageResult = await renderPage(p);
    } catch (err) {
      if (err && err.name === 'AbortError') throw err;
      console.warn(`Skipping unreadable page "${label}":`, err);
      skipped.push(label);
      continue;
    }
    await onPage(p, pageResult, label);
    processed++;
  }
  if (processed === 0 && skipped.length > 0) {
    throw new Error(`No readable pages could be decoded (failed: ${skipped.slice(0, 3).join(', ')}).`);
  }
  return { processed, skipped };
}

export function naturalCompare(a, b) {
  return String(a).localeCompare(String(b), undefined, { numeric: true, sensitivity: 'base' });
}

function getExt(name) {
  const dot = String(name).lastIndexOf('.');
  return dot >= 0 ? name.slice(dot + 1).toLowerCase() : '';
}

function cleanFileTitle(filename) {
  return String(filename || 'Untitled')
    .replace(/\.[^.]+$/, '')
    .replace(/[_]+/g, ' ')
    .trim();
}

/**
 * Load a PDF file into a unified document handle with metadata & outline chapters.
 */
export async function loadPdfDocument(file) {
  const pdfjs = await ensurePdfJs();
  const data = new Uint8Array(await file.arrayBuffer());
  const loadingTask = pdfjs.getDocument({
    data,
    cMapUrl: '/app/vendor/cmaps/',
    cMapPacked: true,
    useSystemFonts: true,
    isEvalSupported: false,
  });
  const pdfDoc = await loadingTask.promise;

  let title = cleanFileTitle(file.name);
  let author = '';
  try {
    const meta = await pdfDoc.getMetadata();
    if (meta && meta.info) {
      if (meta.info.Title && String(meta.info.Title).trim()) {
        title = String(meta.info.Title).trim();
      }
      if (meta.info.Author && String(meta.info.Author).trim()) {
        author = String(meta.info.Author).trim();
      }
    }
  } catch {
    // Metadata optional
  }

  // Extract top-level PDF outline (Table of Contents) for native XTCH chapters!
  const outlineEntries = [];
  try {
    const outline = await pdfDoc.getOutline();
    if (Array.isArray(outline) && outline.length > 0) {
      const walk = async (items, depth) => {
        for (const item of items) {
          if (outlineEntries.length >= 250) return;
          let pageIdx = -1;
          try {
            let dest = item.dest;
            if (typeof dest === 'string') {
              dest = await pdfDoc.getDestination(dest);
            }
            if (Array.isArray(dest) && dest[0]) {
              pageIdx = await pdfDoc.getPageIndex(dest[0]);
            }
          } catch {
            // Skip unresolved link
          }
          if (pageIdx >= 0 && item.title) {
            const prefix = depth > 0 ? '  '.repeat(Math.min(depth, 2)) : '';
            outlineEntries.push({
              name: `${prefix}${String(item.title).trim()}`,
              srcPage: pageIdx, // 0-based PDF page index
            });
          }
          if (depth < 1 && Array.isArray(item.items) && item.items.length > 0) {
            await walk(item.items, depth + 1);
          }
        }
      };
      await walk(outline, 0);
    }
  } catch {
    // Outline optional
  }

  return {
    kind: 'pdf',
    file,
    pdfDoc,
    title,
    author,
    pageCount: pdfDoc.numPages,
    outlineEntries,

    getPageName(pageIndex) {
      return `page ${pageIndex + 1}`;
    },

    /**
     * Render a 0-based PDF page to an HTMLCanvasElement scaled cleanly for the
     * target display resolution (supersampled ~1.6x for crisp downscaling).
     */
    async renderSourceCanvas(pageIndex, targetLongEdge = 1200) {
      const page = await pdfDoc.getPage(pageIndex + 1);
      const baseVp = page.getViewport({ scale: 1.0 });
      const longSide = Math.max(baseVp.width, baseVp.height, 1);
      // Supersample slightly for crisp fonts & clean auto-crop without blowing iOS canvas RAM
      let scale = Math.max(0.75, Math.min(3.0, targetLongEdge / longSide));
      const area = baseVp.width * baseVp.height;
      if (area * scale * scale > MAX_CANVAS_PIXELS) {
        scale = Math.max(0.25, Math.sqrt(MAX_CANVAS_PIXELS / Math.max(1, area)));
      }
      const vp = page.getViewport({ scale });

      const canvas = document.createElement('canvas');
      canvas.width = Math.max(1, Math.round(vp.width));
      canvas.height = Math.max(1, Math.round(vp.height));
      const ctx = canvas.getContext('2d', { willReadFrequently: true });
      ctx.fillStyle = '#ffffff';
      ctx.fillRect(0, 0, canvas.width, canvas.height);

      await page.render({ canvasContext: ctx, viewport: vp }).promise;
      page.cleanup();
      return canvas;
    },

    dispose() {
      try {
        pdfDoc.destroy();
      } catch {
        // ignore
      }
    },
  };
}

/**
 * Load a .cbz / .zip comic archive OR a list of image Files into the same
 * unified document interface as loadPdfDocument().
 */
export async function loadImageDocument(files) {
  const list = Array.isArray(files) ? files : [files];
  const first = list[0];

  if (list.length === 1 && ['cbz', 'zip'].includes(getExt(first.name))) {
    const JSZip = await ensureJSZip();
    const zip = await JSZip.loadAsync(await first.arrayBuffer());
    const imageEntries = [];
    zip.forEach((relPath, zipObj) => {
      if (zipObj.dir) return;
      const base = relPath.split('/').pop() || '';
      if (relPath.startsWith('__MACOSX/') || base.startsWith('.')) return;
      if (IMAGE_EXTS.has(getExt(base))) {
        imageEntries.push({ relPath, zipObj });
      }
    });
    imageEntries.sort((a, b) => naturalCompare(a.relPath, b.relPath));
    if (imageEntries.length === 0) {
      throw new Error('No images found inside this CBZ/ZIP archive');
    }

    return {
      kind: 'cbz',
      file: first,
      title: cleanFileTitle(first.name),
      author: '',
      pageCount: imageEntries.length,
      outlineEntries: [],
      getPageName(pageIndex) {
        const entry = imageEntries[pageIndex];
        return entry ? entry.relPath : `page ${pageIndex + 1}`;
      },
      async renderSourceCanvas(pageIndex) {
        const entry = imageEntries[pageIndex];
        const blob = await entry.zipObj.async('blob');
        return blobToCanvas(blob);
      },
      dispose() {},
    };
  }

  // Single or multiple image files
  const sorted = list
    .filter((f) => IMAGE_EXTS.has(getExt(f.name)) || (f.type && f.type.startsWith('image/')))
    .sort((a, b) => naturalCompare(a.name, b.name));

  if (sorted.length === 0) {
    throw new Error('No supported image files selected');
  }

  return {
    kind: sorted.length === 1 ? 'image' : 'images',
    file: sorted[0],
    files: sorted,
    title: cleanFileTitle(sorted[0].name),
    author: '',
    pageCount: sorted.length,
    outlineEntries: [],
    getPageName(pageIndex) {
      const f = sorted[pageIndex];
      return f ? f.name : `image ${pageIndex + 1}`;
    },
    async renderSourceCanvas(pageIndex) {
      return blobToCanvas(sorted[pageIndex]);
    },
    dispose() {},
  };
}

function blobToCanvas(blob) {
  return new Promise((resolve, reject) => {
    const url = URL.createObjectURL(blob);
    const img = new Image();
    img.onload = () => {
      URL.revokeObjectURL(url);
      // Cap gigantic iPhone 12MP/48MP photos and extreme webtoon strips to protect Safari memory
      const srcW = img.naturalWidth || img.width;
      const srcH = img.naturalHeight || img.height;
      const { w, h } = computeSafeCanvasDims(srcW, srcH, 2200, MAX_CANVAS_PIXELS);
      const canvas = document.createElement('canvas');
      canvas.width = w;
      canvas.height = h;
      const ctx = canvas.getContext('2d', { willReadFrequently: true });
      ctx.fillStyle = '#ffffff';
      ctx.fillRect(0, 0, w, h);
      ctx.drawImage(img, 0, 0, w, h);
      resolve(canvas);
    };
    img.onerror = () => {
      URL.revokeObjectURL(url);
      reject(new Error('Could not decode image'));
    };
    img.src = url;
  });
}

function cropSubCanvas(source, rect) {
  const c = document.createElement('canvas');
  c.width = Math.max(1, Math.round(rect.w));
  c.height = Math.max(1, Math.round(rect.h));
  const ctx = c.getContext('2d', { willReadFrequently: true });
  ctx.fillStyle = '#ffffff';
  ctx.fillRect(0, 0, c.width, c.height);
  ctx.drawImage(source, rect.x, rect.y, rect.w, rect.h, 0, 0, c.width, c.height);
  return c;
}

/**
 * Transform one source page canvas into 1..N target-resolution canvases according
 * to spread splitting, auto-margin trim, and portrait / cover / landscape-2half mode.
 */
export function slicePageToTargetCanvases(sourceCanvas, targetW, targetH, options = {}) {
  const {
    autoTrim = true,
    trimThreshold = 244,
    spreadSplit = 'off',       // 'off' | 'rtl' | 'ltr'
    layoutMode = 'portrait',   // 'portrait' | 'cover' | 'landscape-2half'
    overlapRatio = 0.08,       // vertical overlap for landscape-2half textbook mode
    marginPx = 0,
  } = options;

  // Step 1: Optional 2-page spread split (only triggers on wide landscape pages)
  let subCanvases = [sourceCanvas];
  const createdSubs = [];
  if (spreadSplit !== 'off' && sourceCanvas.width > sourceCanvas.height * 1.15) {
    const mid = Math.floor(sourceCanvas.width / 2);
    const left = cropSubCanvas(sourceCanvas, { x: 0, y: 0, w: mid, h: sourceCanvas.height });
    const right = cropSubCanvas(sourceCanvas, { x: mid, y: 0, w: sourceCanvas.width - mid, h: sourceCanvas.height });
    createdSubs.push(left, right);
    subCanvases = spreadSplit === 'rtl' ? [right, left] : [left, right];
  }

  // Step 2: Trim + Fit / Slice each sub-page onto exact targetW x targetH
  const results = [];
  try {
    for (const sub of subCanvases) {
      const bounds = autoTrim
        ? detectContentBounds(sub, { whiteThreshold: trimThreshold })
        : { x: 0, y: 0, w: sub.width, h: sub.height };

      if (layoutMode === 'landscape-2half') {
        // Slice vertically into Top + Bottom overlapping halves, rotate 90deg CW
        // so the full page width spans targetH (e.g. 792px on X3 -> 1.5x larger textbook print!)
        const halfH = bounds.h * (0.5 + overlapRatio * 0.5);
        const topRect = { x: bounds.x, y: bounds.y, w: bounds.w, h: Math.min(bounds.h, halfH) };
        const botY = Math.max(bounds.y, bounds.y + bounds.h - halfH);
        const botRect = { x: bounds.x, y: botY, w: bounds.w, h: Math.min(bounds.h, bounds.y + bounds.h - botY) };

        results.push(
          renderFittedCanvas(sub, targetW, targetH, {
            crop: topRect,
            fitMode: 'contain',
            rotate: 90,
            marginPx,
          })
        );
        results.push(
          renderFittedCanvas(sub, targetW, targetH, {
            crop: botRect,
            fitMode: 'contain',
            rotate: 90,
            marginPx,
          })
        );
      } else {
        results.push(
          renderFittedCanvas(sub, targetW, targetH, {
            crop: bounds,
            fitMode: layoutMode === 'cover' ? 'cover' : 'contain',
            rotate: 0,
            marginPx,
          })
        );
      }
    }
  } finally {
    // Release temporary spread-split canvases promptly to avoid holding RAM on mobile.
    for (const c of createdSubs) {
      c.width = 0;
      c.height = 0;
    }
  }
  return results;
}

/**
 * Extract reflowable text chapters from a PDF for EPUB output.
 * Reconstructs lines from text-item coordinates, un-hyphenates wrapped words,
 * filters isolated page-number footers, and detects headings by font size.
 */
export async function extractPdfTextChapters(docHandle, options = {}) {
  const {
    startPage = 0,
    endPage = docHandle.pageCount - 1,
    onProgress = null,
    signal = null,
  } = options;

  const pdfDoc = docHandle.pdfDoc;
  const from = Math.max(0, Math.min(docHandle.pageCount - 1, startPage));
  const to = Math.max(from, Math.min(docHandle.pageCount - 1, endPage));
  const total = to - from + 1;

  // Map outline page numbers -> chapter title triggers
  const outlineByPage = new Map();
  for (const ent of docHandle.outlineEntries || []) {
    if (ent.srcPage >= from && ent.srcPage <= to && !outlineByPage.has(ent.srcPage)) {
      outlineByPage.set(ent.srcPage, ent.name.trim());
    }
  }

  const allPagesLines = [];
  const fontSizeHistogram = new Map();

  for (let p = from; p <= to; p++) {
    if (signal && signal.aborted) throw new DOMException('Cancelled', 'AbortError');
    if (onProgress) {
      onProgress({
        phase: 'extract',
        current: p - from + 1,
        total,
        detail: `Extracting text: page ${p + 1} / ${to + 1}`,
      });
    }

    const page = await pdfDoc.getPage(p + 1);
    const vp = page.getViewport({ scale: 1.0 });
    const tc = await page.getTextContent();
    page.cleanup();

    // Group spans into horizontal lines by Y coordinate
    const lines = [];
    for (const item of tc.items) {
      if (!item || typeof item.str !== 'string') continue;
      const text = item.str;
      if (!text.trim()) continue;
      const tx = item.transform || [12, 0, 0, 12, 0, 0];
      const fontSize = Math.max(4, Math.round(Math.hypot(tx[0], tx[1]) || Math.abs(tx[3]) || 11));
      const x = tx[4];
      const y = tx[5];

      // Bucket font sizes for median body size estimation
      fontSizeHistogram.set(fontSize, (fontSizeHistogram.get(fontSize) || 0) + text.length);

      let line = lines.find((ln) => Math.abs(ln.y - y) <= Math.max(2.5, fontSize * 0.45));
      if (!line) {
        line = { y, fontSize, parts: [] };
        lines.push(line);
      } else if (fontSize > line.fontSize) {
        line.fontSize = fontSize;
      }
      line.parts.push({ x, str: text, width: item.width || 0 });
    }

    // Sort top-to-bottom (PDF Y grows upward) and left-to-right within each line
    lines.sort((a, b) => b.y - a.y);
    const mergedLines = [];
    for (const ln of lines) {
      ln.parts.sort((a, b) => a.x - b.x);
      let str = '';
      let prevEnd = null;
      for (const part of ln.parts) {
        if (prevEnd !== null && part.x - prevEnd > ln.fontSize * 0.22 && !str.endsWith(' ') && !part.str.startsWith(' ')) {
          str += ' ';
        }
        str += part.str;
        prevEnd = part.x + part.width;
      }
      str = str.replace(/\s+/g, ' ').trim();
      if (!str) continue;

      // Filter standalone numeric page headers/footers near top or bottom 7% of page
      const isEdge = ln.y < vp.height * 0.075 || ln.y > vp.height * 0.925;
      if (isEdge && /^(?:page\s*)?\d{1,5}$/i.test(str)) continue;

      mergedLines.push({ y: ln.y, fontSize: ln.fontSize, text: str });
    }
    allPagesLines.push({ pageIndex: p, lines: mergedLines });
  }

  // Determine dominant body font size
  let bodyFontSize = 11;
  let maxChars = -1;
  for (const [sz, count] of fontSizeHistogram.entries()) {
    if (count > maxChars) {
      maxChars = count;
      bodyFontSize = sz;
    }
  }

  const chapters = [];
  let currentChapter = { title: docHandle.title || 'Chapter 1', blocks: [] };
  let paraBuf = '';

  const flushPara = () => {
    const clean = paraBuf.replace(/\s+/g, ' ').trim();
    if (clean) currentChapter.blocks.push({ type: 'p', text: clean });
    paraBuf = '';
  };

  for (const pg of allPagesLines) {
    if (outlineByPage.has(pg.pageIndex)) {
      flushPara();
      if (currentChapter.blocks.length > 0) {
        chapters.push(currentChapter);
      }
      const chTitle = outlineByPage.get(pg.pageIndex);
      currentChapter = { title: chTitle, blocks: [{ type: 'h1', text: chTitle }] };
    }

    let prevLine = null;
    for (const ln of pg.lines) {
      const isH1 = ln.fontSize >= bodyFontSize * 1.45 && ln.text.length <= 120;
      const isH2 = !isH1 && ln.fontSize >= bodyFontSize * 1.2 && ln.text.length <= 120;

      if (isH1 || isH2) {
        flushPara();
        // Start a new chapter on H1 if no outline exists and current chapter has substantial text
        if (isH1 && outlineByPage.size === 0 && currentChapter.blocks.length >= 12) {
          chapters.push(currentChapter);
          currentChapter = { title: ln.text, blocks: [{ type: 'h1', text: ln.text }] };
        } else {
          currentChapter.blocks.push({ type: isH1 ? 'h1' : 'h2', text: ln.text });
        }
        prevLine = ln;
        continue;
      }

      // Detect paragraph break via larger vertical gap or terminal punctuation + short previous line
      const gap = prevLine ? (prevLine.y - ln.y) : 0;
      const isNewPara = prevLine && (gap > bodyFontSize * 1.65);
      if (isNewPara) flushPara();

      // Join hyphenated words across line wraps
      if (paraBuf.endsWith('-') && /^[a-z]/.test(ln.text)) {
        paraBuf = paraBuf.slice(0, -1) + ln.text;
      } else {
        paraBuf = paraBuf ? `${paraBuf} ${ln.text}` : ln.text;
      }

      // Flush cleanly if chapter gets huge (> ~120 KB text) so ESP32-C3 layout stays instant
      if (currentChapter.blocks.length > 260) {
        flushPara();
        chapters.push(currentChapter);
        currentChapter = { title: `Part ${chapters.length + 1}`, blocks: [] };
      }

      prevLine = ln;
    }
  }

  flushPara();
  if (currentChapter.blocks.length > 0) {
    chapters.push(currentChapter);
  }

  // Render first PDF page as a small baseline grayscale JPEG cover
  let coverJpeg = null;
  try {
    const coverCanvas = await docHandle.renderSourceCanvas(from, 720);
    const coverBlob = await new Promise((resolve) => coverCanvas.toBlob(resolve, 'image/jpeg', 0.8));
    if (coverBlob) {
      coverJpeg = new Uint8Array(await coverBlob.arrayBuffer());
    }
  } catch {
    // Cover optional
  }

  return { chapters, coverJpeg };
}
