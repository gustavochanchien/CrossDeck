/**
 * E-Ink Image Processing & Dithering Pipeline
 *
 * Pure TypedArray implementation designed for fast execution on mobile Safari
 * (iPhone) and desktop browsers, targeting 2-bit (4-shade) and 1-bit e-ink
 * displays such as Xteink X3 (528x792) and X4 (480x800).
 */

export const DITHER_MODES = [
  { id: 'atkinson', label: 'Atkinson', hint: 'Crisp manga & text, clean highlights' },
  { id: 'floyd', label: 'Floyd-Steinberg', hint: 'Smooth tonal gradients & photos' },
  { id: 'sierra', label: 'Sierra Lite', hint: 'Balanced detail with low noise' },
  { id: 'bayer4', label: 'Bayer 4×4', hint: 'Ordered halftone, zero banding' },
  { id: 'bayer8', label: 'Bayer 8×8', hint: 'Fine ordered screen, great for screentones' },
  { id: 'threshold', label: 'Threshold', hint: 'Sharp vector-like B&W / 4-level posterize' },
];

// Realistic e-ink paper tones vs exact 0/85/170/255 values for preview
export const EINK_PALETTE_PAPER = [
  [22, 23, 24],
  [92, 92, 88],
  [168, 166, 158],
  [241, 238, 230],
];

export const EINK_PALETTE_EXACT = [
  [0, 0, 0],
  [85, 85, 85],
  [170, 170, 170],
  [255, 255, 255],
];

const BAYER_4X4 = new Float32Array([
   0,  8,  2, 10,
  12,  4, 14,  6,
   3, 11,  1,  9,
  15,  7, 13,  5,
]).map((v) => (v + 0.5) / 16 - 0.5);

const BAYER_8X8 = new Float32Array([
   0, 32,  8, 40,  2, 34, 10, 42,
  48, 16, 56, 24, 50, 18, 58, 26,
  12, 44,  4, 36, 14, 46,  6, 38,
  60, 28, 52, 20, 62, 30, 54, 22,
   3, 35, 11, 43,  1, 33,  9, 41,
  51, 19, 59, 27, 49, 17, 57, 25,
  15, 47,  7, 39, 13, 45,  5, 37,
  63, 31, 55, 23, 61, 29, 53, 21,
]).map((v) => (v + 0.5) / 64 - 0.5);

/**
 * Convert an HTMLCanvasElement's RGBA ImageData into a Rec.709 grayscale buffer
 * with alpha composited over white (255).
 */
export function rgbaToGray(rgba, width, height) {
  const len = width * height;
  const gray = new Uint8Array(len);
  for (let i = 0, p = 0; i < len; i++, p += 4) {
    const a = rgba[p + 3];
    if (a === 255) {
      gray[i] = (rgba[p] * 54 + rgba[p + 1] * 183 + rgba[p + 2] * 19 + 128) >> 8;
    } else if (a === 0) {
      gray[i] = 255;
    } else {
      const lum = (rgba[p] * 54 + rgba[p + 1] * 183 + rgba[p + 2] * 19 + 128) >> 8;
      gray[i] = ((lum * a) + 255 * (255 - a) + 127) / 255 | 0;
    }
  }
  return gray;
}

/**
 * Detect non-white bounding box to auto-trim margins on PDFs/manga scans.
 * Returns { x, y, w, h } in source coordinates.
 */
export function detectContentBounds(canvas, { whiteThreshold = 244, padRatio = 0.012 } = {}) {
  const w = canvas.width;
  const h = canvas.height;
  if (w < 8 || h < 8) return { x: 0, y: 0, w, h };

  const ctx = canvas.getContext('2d', { willReadFrequently: true });
  const data = ctx.getImageData(0, 0, w, h).data;

  // Sample every 2nd pixel on large pages for speed while staying accurate
  const step = Math.max(1, Math.min(3, Math.floor(Math.min(w, h) / 450)));
  // Ignore tiny 1-2px scanner edge speckles by requiring at least a small count of dark pixels per row/col
  const minRowHits = Math.max(2, Math.floor((w / step) * 0.004));
  const minColHits = Math.max(2, Math.floor((h / step) * 0.004));

  const rowHits = new Uint32Array(h);
  const colHits = new Uint32Array(w);

  for (let y = 0; y < h; y += step) {
    const rowOff = y * w * 4;
    for (let x = 0; x < w; x += step) {
      const idx = rowOff + x * 4;
      const a = data[idx + 3];
      if (a < 16) continue;
      const lum = (data[idx] * 54 + data[idx + 1] * 183 + data[idx + 2] * 19) >> 8;
      const eff = a === 255 ? lum : ((lum * a + 255 * (255 - a)) / 255);
      if (eff < whiteThreshold) {
        rowHits[y]++;
        colHits[x]++;
      }
    }
  }

  let top = 0;
  while (top < h && rowHits[top] < minRowHits) top++;
  let bottom = h - 1;
  while (bottom > top && rowHits[bottom] < minRowHits) bottom--;

  let left = 0;
  while (left < w && colHits[left] < minColHits) left++;
  let right = w - 1;
  while (right > left && colHits[right] < minColHits) right--;

  // If page is almost blank or detection collapsed too far, keep full page
  const cw = right - left + 1;
  const ch = bottom - top + 1;
  if (cw < w * 0.12 || ch < h * 0.08) {
    return { x: 0, y: 0, w, h };
  }

  const padX = Math.round(cw * padRatio);
  const padY = Math.round(ch * padRatio);
  const x0 = Math.max(0, left - padX);
  const y0 = Math.max(0, top - padY);
  const x1 = Math.min(w, right + 1 + padX);
  const y1 = Math.min(h, bottom + 1 + padY);
  return { x: x0, y: y0, w: x1 - x0, h: y1 - y0 };
}

/**
 * Render a cropped/fitted region of a source canvas/image onto a target
 * W x H canvas with white background.
 *
 * fitMode:
 *  - 'contain': fit entire content inside target with white letterbox margins
 *  - 'cover':   fill entire target, cropping excess (ideal for sleep screens)
 *  - 'stretch': fill target ignoring aspect ratio
 * rotate: 0 | 90 | 180 | 270 (clockwise degrees)
 */
export function renderFittedCanvas(source, targetW, targetH, options = {}) {
  const {
    crop = null,
    fitMode = 'contain',
    rotate = 0,
    marginPx = 0,
    background = '#ffffff',
  } = options;

  const srcW = source.width || source.naturalWidth;
  const srcH = source.height || source.naturalHeight;
  const sx = crop ? Math.max(0, Math.floor(crop.x)) : 0;
  const sy = crop ? Math.max(0, Math.floor(crop.y)) : 0;
  const sw = crop ? Math.min(srcW - sx, Math.max(1, Math.ceil(crop.w))) : srcW;
  const sh = crop ? Math.min(srcH - sy, Math.max(1, Math.ceil(crop.h))) : srcH;

  const out = document.createElement('canvas');
  out.width = targetW;
  out.height = targetH;
  const ctx = out.getContext('2d', { willReadFrequently: true });
  ctx.fillStyle = background;
  ctx.fillRect(0, 0, targetW, targetH);
  ctx.imageSmoothingEnabled = true;
  ctx.imageSmoothingQuality = 'high';

  const rotNorm = ((rotate % 360) + 360) % 360;
  const swapped = rotNorm === 90 || rotNorm === 270;
  const effSrcW = swapped ? sh : sw;
  const effSrcH = swapped ? sw : sh;

  const availW = Math.max(1, targetW - marginPx * 2);
  const availH = Math.max(1, targetH - marginPx * 2);

  let drawW = availW;
  let drawH = availH;
  if (fitMode === 'contain') {
    const scale = Math.min(availW / effSrcW, availH / effSrcH);
    drawW = effSrcW * scale;
    drawH = effSrcH * scale;
  } else if (fitMode === 'cover') {
    const scale = Math.max(availW / effSrcW, availH / effSrcH);
    drawW = effSrcW * scale;
    drawH = effSrcH * scale;
  }

  ctx.save();
  ctx.translate(targetW / 2, targetH / 2);
  if (rotNorm !== 0) {
    ctx.rotate((rotNorm * Math.PI) / 180);
  }
  const finalW = swapped ? drawH : drawW;
  const finalH = swapped ? drawW : drawH;
  ctx.drawImage(source, sx, sy, sw, sh, -finalW / 2, -finalH / 2, finalW, finalH);
  ctx.restore();

  return out;
}

/**
 * Apply black/white point stretch, contrast, gamma, and invert to grayscale
 * values using a precomputed 256-entry LUT.
 */
export function buildToneLut({
  contrast = 0,     // -50 .. +100
  gamma = 1.0,      // 0.4 .. 2.5
  blackPoint = 0,   // 0 .. 120
  whitePoint = 255, // 135 .. 255
  invert = false,
} = {}) {
  const lut = new Float32Array(256);
  const bp = Math.max(0, Math.min(200, blackPoint));
  const wp = Math.max(bp + 1, Math.min(255, whitePoint));
  const invRange = 1 / (wp - bp);
  const cVal = (contrast / 100) * 128;
  const cFactor = (259 * (cVal + 255)) / (255 * (259 - cVal));
  const invGamma = 1 / Math.max(0.2, gamma);

  for (let i = 0; i < 256; i++) {
    // 1) Black / white point normalization
    let v = (i - bp) * invRange;
    if (v < 0) v = 0;
    else if (v > 1) v = 1;

    // 2) Gamma correction (< 1 darkens midtones/text, > 1 brightens)
    v = Math.pow(v, invGamma) * 255;

    // 3) Contrast around midpoint
    v = cFactor * (v - 128) + 128;
    if (v < 0) v = 0;
    else if (v > 255) v = 255;

    if (invert) v = 255 - v;
    lut[i] = v;
  }
  return lut;
}

/**
 * Fast 3x3 unsharp mask on a Float32Array grayscale buffer (in-place output).
 * Amount: 0..100 (0 = disabled).
 */
export function applySharpen(grayFloat, width, height, amount) {
  if (!amount || amount <= 0) return grayFloat;
  const strength = (amount / 100) * 1.4;
  const out = new Float32Array(grayFloat.length);
  // Copy border pixels unchanged
  for (let x = 0; x < width; x++) {
    out[x] = grayFloat[x];
    out[(height - 1) * width + x] = grayFloat[(height - 1) * width + x];
  }
  for (let y = 1; y < height - 1; y++) {
    const row = y * width;
    out[row] = grayFloat[row];
    out[row + width - 1] = grayFloat[row + width - 1];
    for (let x = 1; x < width - 1; x++) {
      const idx = row + x;
      const blur = (
        grayFloat[idx - width - 1] + 2 * grayFloat[idx - width] + grayFloat[idx - width + 1] +
        2 * grayFloat[idx - 1]     + 4 * grayFloat[idx]         + 2 * grayFloat[idx + 1] +
        grayFloat[idx + width - 1] + 2 * grayFloat[idx + width] + grayFloat[idx + width + 1]
      ) * 0.0625;
      let v = grayFloat[idx] + strength * (grayFloat[idx] - blur);
      if (v < 0) v = 0;
      else if (v > 255) v = 255;
      out[idx] = v;
    }
  }
  return out;
}

/**
 * Quantize and dither a grayscale buffer into `levels` (Uint8Array of 0..maxLevel).
 *  - bitDepth = 2 -> values 0 (black), 1 (dark gray), 2 (light gray), 3 (white)
 *  - bitDepth = 1 -> values 0 (black), 1 (white)
 *
 * Returns { levels: Uint8Array, grayOut: Uint8Array } where grayOut holds 0..255 values.
 */
export function processAndDither(grayBytes, width, height, options = {}) {
  const {
    bitDepth = 2,
    dither = 'atkinson',
    contrast = 0,
    gamma = 1.0,
    blackPoint = 0,
    whitePoint = 255,
    sharpen = 0,
    invert = false,
  } = options;

  const len = width * height;
  const lut = buildToneLut({ contrast, gamma, blackPoint, whitePoint, invert });
  let buf = new Float32Array(len);
  for (let i = 0; i < len; i++) {
    buf[i] = lut[grayBytes[i]];
  }

  if (sharpen > 0) {
    buf = applySharpen(buf, width, height, sharpen);
  }

  const levels = new Uint8Array(len);
  const grayOut = new Uint8Array(len);

  // Full 8-bit grayscale passthrough (used for optional non-dithered BMP sleep screens)
  if (bitDepth === 8) {
    for (let i = 0; i < len; i++) {
      const v = Math.max(0, Math.min(255, Math.round(buf[i])));
      levels[i] = v;
      grayOut[i] = v;
    }
    return { levels, grayOut, bitDepth: 8 };
  }

  const maxLevel = bitDepth === 1 ? 1 : 3;
  const step = 255 / maxLevel; // 255 for 1-bit, 85 for 2-bit
  const invStep = maxLevel / 255;

  if (dither === 'threshold') {
    for (let i = 0; i < len; i++) {
      const q = Math.max(0, Math.min(maxLevel, Math.round(buf[i] * invStep)));
      levels[i] = q;
      grayOut[i] = Math.round(q * step);
    }
    return { levels, grayOut, bitDepth };
  }

  if (dither === 'bayer4' || dither === 'bayer8') {
    const matrix = dither === 'bayer4' ? BAYER_4X4 : BAYER_8X8;
    const size = dither === 'bayer4' ? 4 : 8;
    const mask = size - 1;
    for (let y = 0; y < height; y++) {
      const row = y * width;
      const mRow = (y & mask) * size;
      for (let x = 0; x < width; x++) {
        const idx = row + x;
        const biased = buf[idx] + matrix[mRow + (x & mask)] * step;
        const q = Math.max(0, Math.min(maxLevel, Math.round(biased * invStep)));
        levels[idx] = q;
        grayOut[idx] = Math.round(q * step);
      }
    }
    return { levels, grayOut, bitDepth };
  }

  // Error diffusion (serpentine scan eliminates directional diagonal streaks)
  if (dither === 'atkinson') {
    for (let y = 0; y < height; y++) {
      const row = y * width;
      const ltr = (y & 1) === 0;
      const xStart = ltr ? 0 : width - 1;
      const xEnd = ltr ? width : -1;
      const dx = ltr ? 1 : -1;
      for (let x = xStart; x !== xEnd; x += dx) {
        const idx = row + x;
        const oldVal = buf[idx];
        const q = Math.max(0, Math.min(maxLevel, Math.round(oldVal * invStep)));
        const newVal = q * step;
        levels[idx] = q;
        grayOut[idx] = Math.round(newVal);
        // Atkinson propagates 6/8 of the error (keeps highlights pure & crisp!)
        const err = (oldVal - newVal) * 0.125;
        if (err === 0) continue;

        const x1 = x + dx;
        const x2 = x + dx * 2;
        const xm1 = x - dx;
        if (x1 >= 0 && x1 < width) buf[idx + dx] += err;
        if (x2 >= 0 && x2 < width) buf[idx + dx * 2] += err;
        if (y + 1 < height) {
          const r1 = idx + width;
          if (xm1 >= 0 && xm1 < width) buf[r1 - dx] += err;
          buf[r1] += err;
          if (x1 >= 0 && x1 < width) buf[r1 + dx] += err;
        }
        if (y + 2 < height) {
          buf[idx + width * 2] += err;
        }
      }
    }
    return { levels, grayOut, bitDepth };
  }

  if (dither === 'sierra') {
    // Sierra Lite: [ * 2 ; 1 1 0 ] / 4 — very fast, low noise
    for (let y = 0; y < height; y++) {
      const row = y * width;
      const ltr = (y & 1) === 0;
      const xStart = ltr ? 0 : width - 1;
      const xEnd = ltr ? width : -1;
      const dx = ltr ? 1 : -1;
      for (let x = xStart; x !== xEnd; x += dx) {
        const idx = row + x;
        const oldVal = buf[idx];
        const q = Math.max(0, Math.min(maxLevel, Math.round(oldVal * invStep)));
        const newVal = q * step;
        levels[idx] = q;
        grayOut[idx] = Math.round(newVal);
        const err = (oldVal - newVal) * 0.25;
        if (err === 0) continue;

        const x1 = x + dx;
        const xm1 = x - dx;
        if (x1 >= 0 && x1 < width) buf[idx + dx] += err * 2;
        if (y + 1 < height) {
          const r1 = idx + width;
          if (xm1 >= 0 && xm1 < width) buf[r1 - dx] += err;
          buf[r1] += err;
        }
      }
    }
    return { levels, grayOut, bitDepth };
  }

  // Default: Floyd-Steinberg serpentine [ * 7 ; 3 5 1 ] / 16
  for (let y = 0; y < height; y++) {
    const row = y * width;
    const ltr = (y & 1) === 0;
    const xStart = ltr ? 0 : width - 1;
    const xEnd = ltr ? width : -1;
    const dx = ltr ? 1 : -1;
    for (let x = xStart; x !== xEnd; x += dx) {
      const idx = row + x;
      const oldVal = buf[idx];
      const q = Math.max(0, Math.min(maxLevel, Math.round(oldVal * invStep)));
      const newVal = q * step;
      levels[idx] = q;
      grayOut[idx] = Math.round(newVal);
      const err = (oldVal - newVal) * 0.0625;
      if (err === 0) continue;

      const x1 = x + dx;
      const xm1 = x - dx;
      if (x1 >= 0 && x1 < width) buf[idx + dx] += err * 7;
      if (y + 1 < height) {
        const r1 = idx + width;
        if (xm1 >= 0 && xm1 < width) buf[r1 - dx] += err * 3;
        buf[r1] += err * 5;
        if (x1 >= 0 && x1 < width) buf[r1 + dx] += err;
      }
    }
  }
  return { levels, grayOut, bitDepth };
}

/**
 * Paint processed dithered levels onto a preview HTMLCanvasElement using
 * either realistic warm e-ink paper tones or exact grayscale.
 */
export function drawPreviewToCanvas(canvas, levels, width, height, bitDepth, realisticPaper = true) {
  if (canvas.width !== width || canvas.height !== height) {
    canvas.width = width;
    canvas.height = height;
  }
  const ctx = canvas.getContext('2d');
  const imgData = ctx.createImageData(width, height);
  const out = imgData.data;
  const pal = realisticPaper ? EINK_PALETTE_PAPER : EINK_PALETTE_EXACT;
  const len = width * height;

  if (bitDepth === 8) {
    for (let i = 0, p = 0; i < len; i++, p += 4) {
      const v = levels[i];
      if (realisticPaper) {
        const t = v / 255;
        out[p]     = (22  + (241 - 22)  * t) | 0;
        out[p + 1] = (23  + (238 - 23)  * t) | 0;
        out[p + 2] = (24  + (230 - 24)  * t) | 0;
      } else {
        out[p] = out[p + 1] = out[p + 2] = v;
      }
      out[p + 3] = 255;
    }
  } else if (bitDepth === 1) {
    const black = pal[0];
    const white = pal[3];
    for (let i = 0, p = 0; i < len; i++, p += 4) {
      const rgb = levels[i] ? white : black;
      out[p] = rgb[0];
      out[p + 1] = rgb[1];
      out[p + 2] = rgb[2];
      out[p + 3] = 255;
    }
  } else {
    for (let i = 0, p = 0; i < len; i++, p += 4) {
      const rgb = pal[levels[i] & 3];
      out[p] = rgb[0];
      out[p + 1] = rgb[1];
      out[p + 2] = rgb[2];
      out[p + 3] = 255;
    }
  }

  ctx.putImageData(imgData, 0, 0);
}
