/**
 * EPUB Builder (for PDF Text Reflow) & EPUB Optimizer (for ESP32-C3 / X3 / X4)
 *
 * Uses CrossInk's built-in /js/jszip.min.js (zero extra SD space on device)
 * with automatic fallback to /app/vendor/jszip.min.js for standalone preview.
 */

let jszipPromise = null;

export function ensureJSZip() {
  if (typeof window !== 'undefined' && window.JSZip) {
    return Promise.resolve(window.JSZip);
  }
  if (jszipPromise) return jszipPromise;

  jszipPromise = new Promise((resolve, reject) => {
    const urls = ['/js/jszip.min.js', '/app/vendor/jszip.min.js'];
    let idx = 0;
    const tryNext = () => {
      if (idx >= urls.length) {
        jszipPromise = null;
        reject(new Error('Could not load JSZip library'));
        return;
      }
      const script = document.createElement('script');
      script.src = urls[idx++];
      script.async = true;
      script.onload = () => {
        if (window.JSZip) resolve(window.JSZip);
        else tryNext();
      };
      script.onerror = tryNext;
      document.head.appendChild(script);
    };
    tryNext();
  });
  return jszipPromise;
}

export function escapeXml(str) {
  return String(str || '')
    // Strip illegal XML 1.0 control chars (keeping TAB 0x09, LF 0x0A, CR 0x0D) and noncharacters.
    .replace(/[\x00-\x08\x0B\x0C\x0E-\x1F\uFFFE\uFFFF]/g, '')
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;')
    .replace(/'/g, '&apos;');
}

function normalizeArchivePath(p) {
  const parts = [];
  for (const seg of String(p || '').replace(/\\/g, '/').split('/')) {
    if (!seg || seg === '.') continue;
    if (seg === '..') {
      if (parts.length > 0) parts.pop();
    } else {
      parts.push(seg);
    }
  }
  return parts.join('/');
}

function safeDecodeUriPath(raw) {
  try {
    return decodeURIComponent(raw);
  } catch {
    return raw;
  }
}

function encodeRelativeUriPath(pathStr) {
  return String(pathStr || '')
    .split('/')
    .map((seg) => (seg === '.' || seg === '..' ? seg : encodeURIComponent(seg)))
    .join('/');
}

function computeRelativeArchivePath(fromDir, toPath) {
  const fromParts = fromDir ? fromDir.split('/').filter(Boolean) : [];
  const toParts = toPath ? toPath.split('/').filter(Boolean) : [];
  let common = 0;
  while (common < fromParts.length && common < toParts.length && fromParts[common] === toParts[common]) {
    common++;
  }
  const ups = Array(fromParts.length - common).fill('..');
  const rest = toParts.slice(common);
  return [...ups, ...rest].join('/');
}

/**
 * Rewrite href / src / xlink:href / CSS url() references inside an EPUB text
 * file using exact resolved full archive paths so percent-encoded names,
 * prefix collisions (1.png vs 11.png), and duplicate basenames in different
 * folders are rewritten accurately.
 */
export function rewriteEpubResourceLinks(text, filePath, renamedPaths, ext = '') {
  if (!text || !renamedPaths || renamedPaths.size === 0) return text;

  const normalizedRenames = new Map();
  for (const [oldP, newP] of renamedPaths.entries()) {
    normalizedRenames.set(normalizeArchivePath(oldP), normalizeArchivePath(newP));
  }

  const normFile = normalizeArchivePath(filePath);
  const slashIdx = normFile.lastIndexOf('/');
  const fileDir = slashIdx >= 0 ? normFile.slice(0, slashIdx) : '';

  const rewriteRef = (rawRef) => {
    const trimmed = String(rawRef || '').trim();
    if (!trimmed || trimmed.startsWith('#') || /^[a-z][a-z0-9+.-]*:/i.test(trimmed)) {
      return null;
    }
    const splitIdx = trimmed.search(/[?#]/);
    const rawPath = splitIdx >= 0 ? trimmed.slice(0, splitIdx) : trimmed;
    const suffix = splitIdx >= 0 ? trimmed.slice(splitIdx) : '';
    if (!rawPath) return null;

    const decodedPath = safeDecodeUriPath(rawPath);
    const resolved = decodedPath.startsWith('/')
      ? normalizeArchivePath(decodedPath)
      : normalizeArchivePath(fileDir ? `${fileDir}/${decodedPath}` : decodedPath);

    const newFull = normalizedRenames.get(resolved);
    if (!newFull) return null;

    const newRel = decodedPath.startsWith('/') ? `/${newFull}` : computeRelativeArchivePath(fileDir, newFull);
    // Preserve percent-encoding when the original reference was encoded or the path has spaces/non-ASCII.
    const needsEncode = /%[0-9a-f]{2}/i.test(rawPath) || /[^A-Za-z0-9._~/-]/.test(newRel);
    const encodedRel = needsEncode
      ? (newRel.startsWith('/') ? `/${encodeRelativeUriPath(newRel.slice(1))}` : encodeRelativeUriPath(newRel))
      : newRel;
    return `${encodedRel}${suffix}`;
  };

  let out = text.replace(
    /(\b(?:href|src|xlink:href)\s*=\s*)(["'])([^"']+)\2/gi,
    (match, prefix, quote, ref) => {
      const next = rewriteRef(ref);
      return next != null ? `${prefix}${quote}${next}${quote}` : match;
    }
  );

  out = out.replace(
    /(url\(\s*)(["']?)([^"')]+)\2(\s*\))/gi,
    (match, prefix, quote, ref, suffix) => {
      const next = rewriteRef(ref);
      return next != null ? `${prefix}${quote}${next}${quote}${suffix}` : match;
    }
  );

  if (ext === 'opf') {
    const renamedTargets = new Set(normalizedRenames.values());
    out = out.replace(/<item\b[^>]*>/gi, (tag) => {
      const hrefMatch = tag.match(/\bhref\s*=\s*(["'])([^"']+)\1/i);
      if (!hrefMatch) return tag;
      const decodedHref = safeDecodeUriPath(hrefMatch[2].split(/[?#]/)[0]);
      const resolved = decodedHref.startsWith('/')
        ? normalizeArchivePath(decodedHref)
        : normalizeArchivePath(fileDir ? `${fileDir}/${decodedHref}` : decodedHref);
      if (!renamedTargets.has(resolved) || !resolved.toLowerCase().endsWith('.jpg')) return tag;
      return tag.replace(/(\bmedia-type\s*=\s*)(["'])[^"']+\2/i, '$1$2image/jpeg$2');
    });
  }

  return out;
}

function generateUuid() {
  if (typeof crypto !== 'undefined' && crypto.randomUUID) {
    return crypto.randomUUID();
  }
  return 'xxxxxxxx-xxxx-4xxx-yxxx-xxxxxxxxxxxx'.replace(/[xy]/g, (c) => {
    const r = (Math.random() * 16) | 0;
    return (c === 'x' ? r : (r & 0x3) | 0x8).toString(16);
  });
}

/**
 * Build a clean, lightweight EPUB 2.0/3-compatible book optimized for CrossInk.
 *
 * @param {Object} book
 * @param {string} book.title
 * @param {string} [book.author]
 * @param {string} [book.language='en']
 * @param {Array<{ title: string, blocks: Array<{ type: 'h1'|'h2'|'p', text: string }> }>} book.chapters
 * @param {Uint8Array|null} [book.coverJpeg]
 * @returns {Promise<Uint8Array>}
 */
export async function buildEpubFromChapters({
  title = 'Untitled',
  author = 'Unknown',
  language = 'en',
  chapters = [],
  coverJpeg = null,
}) {
  const JSZip = await ensureJSZip();
  const zip = new JSZip();
  const uid = `urn:uuid:${generateUuid()}`;

  // EPUB spec requires uncompressed mimetype as first zip entry
  zip.file('mimetype', 'application/epub+zip', { compression: 'STORE' });

  zip.file(
    'META-INF/container.xml',
    `<?xml version="1.0" encoding="UTF-8"?>
<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
  <rootfiles>
    <rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/>
  </rootfiles>
</container>`
  );

  zip.file(
    'OEBPS/style.css',
    `body { margin: 0; padding: 0; line-height: 1.5; }
h1 { font-size: 1.4em; margin: 1.2em 0 0.6em; page-break-after: avoid; }
h2 { font-size: 1.18em; margin: 1em 0 0.45em; page-break-after: avoid; }
p { margin: 0 0 0.65em; text-indent: 1.1em; }
h1 + p, h2 + p { text-indent: 0; }
`
  );

  const manifestItems = [
    `<item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>`,
    `<item id="css" href="style.css" media-type="text/css"/>`,
  ];
  const spineItems = [];
  const navPoints = [];
  let playOrder = 1;

  if (coverJpeg && coverJpeg.byteLength > 0) {
    zip.file('OEBPS/cover.jpg', coverJpeg, { compression: 'STORE' });
    zip.file(
      'OEBPS/cover.xhtml',
      `<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE html PUBLIC "-//W3C//DTD XHTML 1.1//EN" "http://www.w3.org/TR/xhtml11/DTD/xhtml11.dtd">
<html xmlns="http://www.w3.org/1999/xhtml">
<head><title>Cover</title><style type="text/css">body{margin:0;padding:0;text-align:center;}img{max-width:100%;max-height:100%;}</style></head>
<body><div><img src="cover.jpg" alt="Cover"/></div></body>
</html>`
    );
    manifestItems.push(`<item id="cover-img" href="cover.jpg" media-type="image/jpeg" properties="cover-image"/>`);
    manifestItems.push(`<item id="cover" href="cover.xhtml" media-type="application/xhtml+xml"/>`);
    spineItems.push(`<itemref idref="cover" linear="no"/>`);
  }

  const safeChapters = chapters.length > 0
    ? chapters
    : [{ title: title || 'Document', blocks: [{ type: 'p', text: '(No selectable text found in PDF. Try Visual XTCH mode for scanned documents.)' }] }];

  safeChapters.forEach((ch, idx) => {
    const id = `ch${String(idx + 1).padStart(4, '0')}`;
    const href = `${id}.xhtml`;
    const chTitle = ch.title || `Section ${idx + 1}`;

    const bodyParts = [];
    for (const blk of ch.blocks || []) {
      const txt = escapeXml(blk.text);
      if (!txt) continue;
      if (blk.type === 'h1') bodyParts.push(`<h1>${txt}</h1>`);
      else if (blk.type === 'h2') bodyParts.push(`<h2>${txt}</h2>`);
      else bodyParts.push(`<p>${txt}</p>`);
    }

    const xhtml = `<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE html PUBLIC "-//W3C//DTD XHTML 1.1//EN" "http://www.w3.org/TR/xhtml11/DTD/xhtml11.dtd">
<html xmlns="http://www.w3.org/1999/xhtml" xml:lang="${escapeXml(language)}">
<head>
  <title>${escapeXml(chTitle)}</title>
  <link rel="stylesheet" type="text/css" href="style.css"/>
</head>
<body>
${bodyParts.join('\n')}
</body>
</html>`;

    zip.file(`OEBPS/${href}`, xhtml);
    manifestItems.push(`<item id="${id}" href="${href}" media-type="application/xhtml+xml"/>`);
    spineItems.push(`<itemref idref="${id}"/>`);
    navPoints.push(
      `    <navPoint id="nav-${idx + 1}" playOrder="${playOrder++}">
      <navLabel><text>${escapeXml(chTitle)}</text></navLabel>
      <content src="${href}"/>
    </navPoint>`
    );
  });

  const coverMeta = coverJpeg ? `\n    <meta name="cover" content="cover-img"/>` : '';
  const opf = `<?xml version="1.0" encoding="UTF-8"?>
<package xmlns="http://www.idpf.org/2007/opf" unique-identifier="bookid" version="2.0">
  <metadata xmlns:dc="http://purl.org/dc/elements/1.1/" xmlns:opf="http://www.idpf.org/2007/opf">
    <dc:title>${escapeXml(title)}</dc:title>
    <dc:creator opf:role="aut">${escapeXml(author || 'Unknown')}</dc:creator>
    <dc:language>${escapeXml(language)}</dc:language>
    <dc:identifier id="bookid">${escapeXml(uid)}</dc:identifier>${coverMeta}
  </metadata>
  <manifest>
    ${manifestItems.join('\n    ')}
  </manifest>
  <spine toc="ncx">
    ${spineItems.join('\n    ')}
  </spine>
</package>`;

  const ncx = `<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE ncx PUBLIC "-//NISO//DTD ncx 2005-1//EN" "http://www.daisy.org/z3986/2005/ncx-2005-1.dtd">
<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" version="2005-1">
  <head>
    <meta name="dtb:uid" content="${escapeXml(uid)}"/>
    <meta name="dtb:depth" content="1"/>
    <meta name="dtb:totalPageCount" content="0"/>
    <meta name="dtb:maxPageNumber" content="0"/>
  </head>
  <docTitle><text>${escapeXml(title)}</text></docTitle>
  <navMap>
${navPoints.join('\n')}
  </navMap>
</ncx>`;

  zip.file('OEBPS/content.opf', opf);
  zip.file('OEBPS/toc.ncx', ncx);

  return zip.generateAsync({
    type: 'uint8array',
    compression: 'DEFLATE',
    compressionOptions: { level: 6 },
    mimeType: 'application/epub+zip',
  });
}

/**
 * Inspect raw JPEG bytes to detect progressive (SOF2 = 0xFF 0xC2) or arithmetic
 * coding (SOF10/SOF9) which ESP32-C3 JPEGDEC cannot decode.
 */
export function isProgressiveJpeg(bytes) {
  if (!bytes || bytes.length < 4 || bytes[0] !== 0xFF || bytes[1] !== 0xD8) {
    return false;
  }
  let i = 2;
  while (i + 3 < bytes.length) {
    if (bytes[i] !== 0xFF) {
      i++;
      continue;
    }
    while (i < bytes.length && bytes[i] === 0xFF) i++;
    if (i >= bytes.length) break;
    const marker = bytes[i++];
    if (marker === 0xD9 || marker === 0xDA) break; // EOI or SOS
    if (marker === 0x01 || (marker >= 0xD0 && marker <= 0xD7)) continue; // standalone
    if (marker === 0xC2 || marker === 0xC6 || marker === 0xCA || marker === 0xCE) {
      return true; // Progressive SOF
    }
    if (marker === 0xC0 || marker === 0xC1) {
      return false; // Baseline / Extended sequential
    }
    if (i + 1 >= bytes.length) break;
    const segLen = (bytes[i] << 8) | bytes[i + 1];
    if (segLen < 2) break;
    i += segLen;
  }
  return false;
}

function decodeBlobToImage(blob) {
  return new Promise((resolve, reject) => {
    const url = URL.createObjectURL(blob);
    const img = new Image();
    img.onload = () => {
      URL.revokeObjectURL(url);
      resolve(img);
    };
    img.onerror = (err) => {
      URL.revokeObjectURL(url);
      reject(err || new Error('Image decode failed'));
    };
    img.src = url;
  });
}

async function reencodeImageToBaselineJpeg(bytes, mimeType, { maxWidth, maxHeight, grayscale, quality }) {
  const blob = new Blob([bytes], { type: mimeType });
  const img = await decodeBlobToImage(blob);
  const srcW = img.naturalWidth || img.width;
  const srcH = img.naturalHeight || img.height;
  if (!srcW || !srcH) return null;

  const scale = Math.min(1, maxWidth / srcW, maxHeight / srcH);
  const dstW = Math.max(1, Math.round(srcW * scale));
  const dstH = Math.max(1, Math.round(srcH * scale));

  const canvas = document.createElement('canvas');
  canvas.width = dstW;
  canvas.height = dstH;
  const ctx = canvas.getContext('2d', { willReadFrequently: true });
  // White backdrop for transparent PNG/WebP
  ctx.fillStyle = '#ffffff';
  ctx.fillRect(0, 0, dstW, dstH);
  ctx.imageSmoothingEnabled = true;
  ctx.imageSmoothingQuality = 'high';
  ctx.drawImage(img, 0, 0, dstW, dstH);

  if (grayscale) {
    const id = ctx.getImageData(0, 0, dstW, dstH);
    const d = id.data;
    for (let i = 0; i < d.length; i += 4) {
      const y = (d[i] * 54 + d[i + 1] * 183 + d[i + 2] * 19 + 128) >> 8;
      d[i] = d[i + 1] = d[i + 2] = y;
    }
    ctx.putImageData(id, 0, 0);
  }

  const outBlob = await new Promise((resolve) => canvas.toBlob(resolve, 'image/jpeg', quality));
  if (!outBlob) return null;
  const arr = new Uint8Array(await outBlob.arrayBuffer());
  return { bytes: arr, srcW, srcH, dstW, dstH };
}

function getExt(path) {
  const dot = path.lastIndexOf('.');
  return dot >= 0 ? path.slice(dot + 1).toLowerCase() : '';
}

function replaceBasenameExt(path, newExt) {
  const dot = path.lastIndexOf('.');
  return dot >= 0 ? `${path.slice(0, dot)}.${newExt}` : `${path}.${newExt}`;
}

/**
 * Pure-JS RFC 1321 MD5 (matches firmware MD5Builder byte-for-byte, works offline in browser & Node).
 */
function md5Bytes(input) {
  const bytes = input instanceof Uint8Array ? input : new Uint8Array(input);
  const len = bytes.length;
  const bitLen = len * 8;
  const paddedLen = (((len + 8) >> 6) + 1) << 6;
  const buf = new Uint8Array(paddedLen);
  buf.set(bytes);
  buf[len] = 0x80;
  const dv = new DataView(buf.buffer);
  dv.setUint32(paddedLen - 8, bitLen >>> 0, true);
  dv.setUint32(paddedLen - 4, Math.floor(bitLen / 0x100000000) >>> 0, true);

  const K = new Uint32Array(64);
  for (let i = 0; i < 64; i++) {
    K[i] = Math.floor(Math.abs(Math.sin(i + 1)) * 0x100000000) >>> 0;
  }
  const S = [
    7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
    5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
    4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
    6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
  ];

  let a0 = 0x67452301;
  let b0 = 0xefcdab89;
  let c0 = 0x98badcfe;
  let d0 = 0x10325476;
  const M = new Uint32Array(16);

  for (let off = 0; off < paddedLen; off += 64) {
    for (let j = 0; j < 16; j++) M[j] = dv.getUint32(off + j * 4, true);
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
      const sum = (A + F + K[i] + M[g]) >>> 0;
      A = D;
      D = C;
      C = B;
      B = (B + ((sum << S[i]) | (sum >>> (32 - S[i])))) >>> 0;
    }
    a0 = (a0 + A) >>> 0;
    b0 = (b0 + B) >>> 0;
    c0 = (c0 + C) >>> 0;
    d0 = (d0 + D) >>> 0;
  }

  const out = new Uint8Array(16);
  const odv = new DataView(out.buffer);
  odv.setUint32(0, a0, true);
  odv.setUint32(4, b0, true);
  odv.setUint32(8, c0, true);
  odv.setUint32(12, d0, true);
  return Array.from(out, (b) => b.toString(16).padStart(2, '0')).join('');
}

/**
 * Compute KOReader's exact partial-MD5 document ID (matches lib/KOReaderSync/KOReaderDocumentId.cpp):
 * 1024-byte samples at offsets 0 and 1024 * 4^i for i = 0..10 (12 offsets total).
 */
export function computeKosyncPartialMd5(fileBytes) {
  const data = fileBytes instanceof Uint8Array ? fileBytes : new Uint8Array(fileBytes);
  const CHUNK_SIZE = 1024;
  const chunks = [];
  let total = 0;
  for (let i = -1; i < 11; i++) {
    const offset = i < 0 ? 0 : CHUNK_SIZE * Math.pow(4, i);
    if (offset >= data.length) continue;
    const end = Math.min(data.length, offset + CHUNK_SIZE);
    const slice = data.subarray(offset, end);
    chunks.push(slice);
    total += slice.length;
  }
  const combined = new Uint8Array(total);
  let pos = 0;
  for (const ch of chunks) {
    combined.set(ch, pos);
    pos += ch.length;
  }
  return md5Bytes(combined);
}

/**
 * Build (or merge into an existing) <book>.meta.json sidecar with kosync_doc_id.
 */
export function buildKosyncSidecarJson(kosyncDocId, existingJsonText = null) {
  if (!/^[0-9a-f]{32}$/.test(String(kosyncDocId || ''))) {
    throw new Error('Invalid KoSync document ID (expected 32 lowercase hex chars).');
  }
  let base = {};
  if (typeof existingJsonText === 'string' && existingJsonText.trim().length > 0) {
    try {
      const parsed = JSON.parse(existingJsonText);
      if (parsed && typeof parsed === 'object' && !Array.isArray(parsed)) {
        base = { ...parsed };
      }
    } catch {
      base = {};
    }
  }
  base.kosync_doc_id = kosyncDocId;
  return JSON.stringify(base, null, 2) + '\n';
}

/**
 * Optimize an existing EPUB for ESP32-C3 / CrossInk:
 *  - Converts progressive JPEGs (which fail in JPEGDEC) -> baseline JPEG
 *  - Converts unsupported WebP images -> baseline JPEG
 *  - Downscales oversized images to target screen bounds & optional grayscale
 *  - Optionally strips embedded fonts (.ttf/.otf/.woff/.woff2) to slash file size & RAM
 */
export async function optimizeEpubForReader(file, options = {}, onProgress = null) {
  const {
    maxWidth = 528,
    maxHeight = 792,
    grayscaleImages = true,
    jpegQuality = 0.82,
    stripFonts = false,
  } = options;

  const JSZip = await ensureJSZip();
  const origBuffer = await file.arrayBuffer();
  const originalKosyncMd5 = computeKosyncPartialMd5(new Uint8Array(origBuffer));
  const inZip = await JSZip.loadAsync(origBuffer);
  const outZip = new JSZip();

  const stats = {
    origBytes: origBuffer.byteLength,
    newBytes: 0,
    imagesFixed: 0,
    progressiveFixed: 0,
    webpFixed: 0,
    imagesDownscaled: 0,
    fontsStripped: 0,
  };

  // Preserve uncompressed mimetype first
  outZip.file('mimetype', 'application/epub+zip', { compression: 'STORE' });

  const entries = [];
  inZip.forEach((relPath, zipObj) => {
    if (!zipObj.dir && relPath !== 'mimetype') {
      entries.push({ relPath, zipObj });
    }
  });

  const renamedPaths = new Map(); // oldRelPath -> newRelPath
  const removedPaths = new Set();
  const textQueue = [];

  for (let i = 0; i < entries.length; i++) {
    const { relPath, zipObj } = entries[i];
    if (onProgress) {
      onProgress({
        phase: 'optimize',
        current: i + 1,
        total: entries.length,
        detail: `Inspecting ${relPath.split('/').pop()}`,
      });
    }

    const ext = getExt(relPath);

    // Strip embedded fonts if enabled
    if (stripFonts && (ext === 'ttf' || ext === 'otf' || ext === 'woff' || ext === 'woff2')) {
      removedPaths.add(relPath);
      stats.fontsStripped++;
      continue;
    }

    // Defer text/xml/css/opf files so we can rewrite renamed image paths & stripped fonts
    if (['opf', 'ncx', 'xhtml', 'html', 'htm', 'css', 'svg', 'xml'].includes(ext)) {
      textQueue.push({ relPath, ext, zipObj });
      continue;
    }

    // Optimize raster images
    if (['jpg', 'jpeg', 'png', 'webp', 'bmp'].includes(ext)) {
      const raw = await zipObj.async('uint8array');
      const isJpg = ext === 'jpg' || ext === 'jpeg';
      const isWebp = ext === 'webp';
      const isProg = isJpg && isProgressiveJpeg(raw);
      const mime = isJpg
        ? 'image/jpeg'
        : ext === 'png'
          ? 'image/png'
          : isWebp
            ? 'image/webp'
            : 'image/bmp';

      let shouldReencode = isProg || isWebp || grayscaleImages || raw.byteLength > 180 * 1024;
      try {
        if (shouldReencode) {
          const res = await reencodeImageToBaselineJpeg(raw, mime, {
            maxWidth,
            maxHeight,
            grayscale: grayscaleImages,
            quality: jpegQuality,
          });
          if (res) {
            const resized = res.dstW < res.srcW || res.dstH < res.srcH;
            const mustReplace = isProg || isWebp || resized || (grayscaleImages && ext !== 'png') || res.bytes.byteLength < raw.byteLength;
            // Keep small PNGs (icons/formulas < 220px) as PNG unless WebP or oversized
            const isSmallPng = ext === 'png' && res.srcW <= 220 && res.srcH <= 220 && !resized;
            if (mustReplace && !isSmallPng) {
              const targetPath = (isWebp || ext === 'png' || ext === 'bmp')
                ? replaceBasenameExt(relPath, 'jpg')
                : relPath;
              if (targetPath !== relPath) {
                renamedPaths.set(relPath, targetPath);
              }
              outZip.file(targetPath, res.bytes, { compression: 'STORE' });
              stats.imagesFixed++;
              if (isProg) stats.progressiveFixed++;
              if (isWebp) stats.webpFixed++;
              if (resized) stats.imagesDownscaled++;
              continue;
            }
          }
        }
      } catch (err) {
        console.warn('EPUB image re-encode skipped for', relPath, err);
      }

      // Copy original image untouched
      outZip.file(relPath, raw, { compression: isJpg ? 'STORE' : 'DEFLATE' });
      continue;
    }

    // Pass through any other binary file
    const raw = await zipObj.async('uint8array');
    outZip.file(relPath, raw);
  }

  // Rewrite references in XHTML/CSS/OPF/NCX if images were converted or fonts stripped
  const removedFontBases = new Set(Array.from(removedPaths).map((p) => p.split('/').pop()));

  for (const { relPath, ext, zipObj } of textQueue) {
    let text = await zipObj.async('string');

    if (renamedPaths.size > 0) {
      text = rewriteEpubResourceLinks(text, relPath, renamedPaths, ext);
    }

    if (stripFonts && removedFontBases.size > 0) {
      if (ext === 'css') {
        text = text.replace(/@font-face\s*\{[^}]*\}/gi, '/* font stripped for e-ink */');
      } else if (ext === 'opf') {
        text = text.replace(/<item\b[^>]*href="[^"]*\.(?:ttf|otf|woff2?)"[^>]*\/?>/gi, '');
      }
    }

    outZip.file(relPath, text);
  }

  const outBytes = await outZip.generateAsync({
    type: 'uint8array',
    compression: 'DEFLATE',
    compressionOptions: { level: 6 },
    mimeType: 'application/epub+zip',
  });
  stats.newBytes = outBytes.byteLength;
  stats.originalKosyncMd5 = originalKosyncMd5;

  return { bytes: outBytes, stats, originalKosyncMd5 };
}
