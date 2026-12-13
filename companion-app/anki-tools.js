// Offline Anki (.apkg / .colpkg / .csv / .tsv) parser & chunked X3 uploader.
// Runs 100% locally in Safari/Chrome using vendor/jszip.min.js + vendor/sql-wasm.{js,wasm}.

let sqlPromise = null;

function ensureScriptLoaded(src, globalCheck) {
  if (globalCheck()) return Promise.resolve();
  return new Promise((resolve, reject) => {
    const s = document.createElement('script');
    s.src = src;
    s.onload = () => (globalCheck() ? resolve() : reject(new Error(`Failed to load ${src}`)));
    s.onerror = () => reject(new Error(`Could not load ${src}`));
    document.head.appendChild(s);
  });
}

async function getJSZip() {
  await ensureScriptLoaded('/app/vendor/jszip.min.js', () => typeof window.JSZip !== 'undefined');
  return window.JSZip;
}

async function getSqlJs() {
  if (!sqlPromise) {
    sqlPromise = (async () => {
      await ensureScriptLoaded('/app/vendor/sql-wasm.js', () => typeof window.initSqlJs === 'function');
      return window.initSqlJs({
        locateFile: (file) => `/app/vendor/${file}`,
      });
    })();
  }
  return sqlPromise;
}

export function cleanAnkiHtml(raw) {
  if (!raw) return '';
  let s = String(raw);
  // Strip <style> and <script> blocks
  s = s.replace(/<style[\s\S]*?<\/style>/gi, '');
  s = s.replace(/<script[\s\S]*?<\/script>/gi, '');
  // Convert breaks & block endings to newlines
  s = s.replace(/<br\s*\/?>/gi, '\n');
  s = s.replace(/<\/(div|p|li|tr|h[1-6])>/gi, '\n');
  s = s.replace(/<li[^>]*>/gi, '• ');
  // Remove sound / image placeholders cleanly
  s = s.replace(/\[sound:[^\]]+\]/gi, '');
  s = s.replace(/<img[^>]*alt="([^"]+)"[^>]*>/gi, '[$1]');
  s = s.replace(/<img[^>]*>/gi, '');
  // Strip remaining HTML tags
  s = s.replace(/<[^>]+>/g, '');
  // Decode common HTML entities
  s = s
    .replace(/&nbsp;/gi, ' ')
    .replace(/&amp;/gi, '&')
    .replace(/&lt;/gi, '<')
    .replace(/&gt;/gi, '>')
    .replace(/&quot;/gi, '"')
    .replace(/&#39;|&apos;/gi, "'")
    .replace(/&#(\d+);/g, (_, n) => String.fromCharCode(Number(n)))
    .replace(/&#x([0-9a-f]+);/gi, (_, h) => String.fromCharCode(parseInt(h, 16)));
  // Collapse excess whitespace while keeping intentional newlines
  s = s
    .split('\n')
    .map((line) => line.replace(/\s+/g, ' ').trim())
    .filter((line, idx, arr) => line.length > 0 || (idx > 0 && arr[idx - 1].length > 0))
    .join('\n')
    .trim();
  return s.slice(0, 600);
}

export function sanitizeDeckId(name) {
  const cleaned = String(name || 'deck')
    .toLowerCase()
    .replace(/[^a-z0-9_-]+/g, '_')
    .replace(/^_+|_+$/g, '')
    .slice(0, 32);
  return cleaned || 'deck';
}

export function parseCsvTsvText(text, fallbackDeckName = 'Imported Deck') {
  const lines = String(text || '').replace(/\r\n/g, '\n').replace(/\r/g, '\n').split('\n');
  const nonEmpty = lines.filter((l) => l.trim().length > 0 && !l.trim().startsWith('#'));
  if (nonEmpty.length === 0) return [];

  // Detect delimiter (tab vs comma vs semicolon)
  const sample = nonEmpty[0];
  const delim = sample.includes('\t') ? '\t' : sample.includes(',') ? ',' : ';';

  const parseRow = (line) => {
    const cols = [];
    let cur = '';
    let inQuotes = false;
    for (let i = 0; i < line.length; i++) {
      const ch = line[i];
      if (inQuotes) {
        if (ch === '"' && line[i + 1] === '"') {
          cur += '"';
          i++;
        } else if (ch === '"') {
          inQuotes = false;
        } else {
          cur += ch;
        }
      } else if (ch === '"') {
        inQuotes = true;
      } else if (ch === delim) {
        cols.push(cur);
        cur = '';
      } else {
        cur += ch;
      }
    }
    cols.push(cur);
    return cols;
  };

  const cards = [];
  let idCounter = 1;
  for (let i = 0; i < nonEmpty.length; i++) {
    const cols = parseRow(nonEmpty[i]);
    if (cols.length < 2) continue;
    const f = cleanAnkiHtml(cols[0]);
    const b = cleanAnkiHtml(cols[1]);
    // Skip obvious header rows
    if (i === 0 && /^(front|question|term)$/i.test(f) && /^(back|answer|definition)$/i.test(b)) {
      continue;
    }
    if (!f) continue;
    cards.push({ id: idCounter++, cid: 0, f, b, due: 0, ivl: 0, ease: 250, reps: 0, lapses: 0 });
  }

  return cards.length ? [{ id: sanitizeDeckId(fallbackDeckName), name: fallbackDeckName, cards }] : [];
}

export async function parseApkgBuffer(arrayBuffer, filename = 'Deck.apkg') {
  const JSZip = await getJSZip();
  const zip = await JSZip.loadAsync(arrayBuffer);

  const dbEntry = zip.file('collection.anki21') || zip.file('collection.anki2');
  if (!dbEntry) {
    if (zip.file('collection.anki21b')) {
      throw new Error(
        'This .apkg uses newer zstd compression (collection.anki21b). In Anki Desktop Export, enable "Support older Anki versions" or use scripts/sync_anki_x3.py.'
      );
    }
    throw new Error('Could not find Anki database inside this .apkg file.');
  }

  const dbBytes = await dbEntry.async('uint8array');
  const SQL = await getSqlJs();
  const db = new SQL.Database(dbBytes);

  try {
    // Map deck IDs -> deck names (supports both legacy col.decks JSON and newer decks table)
    const deckNames = new Map();
    let colCrtSec = Math.floor(Date.now() / 1000);

    try {
      const colRes = db.exec('SELECT crt, decks FROM col LIMIT 1');
      if (colRes.length && colRes[0].values.length) {
        colCrtSec = Number(colRes[0].values[0][0]) || colCrtSec;
        const decksJson = JSON.parse(colRes[0].values[0][1] || '{}');
        for (const [did, info] of Object.entries(decksJson)) {
          if (info && info.name) deckNames.set(String(did), String(info.name));
        }
      }
    } catch (_) {
      // Modern schema may store decks in its own table
    }

    if (deckNames.size === 0) {
      try {
        const dRes = db.exec('SELECT id, name FROM decks');
        if (dRes.length) {
          for (const row of dRes[0].values) {
            deckNames.set(String(row[0]), String(row[1]).replace(/\x1f/g, '::'));
          }
        }
      } catch (_) {}
    }

    const colCrtDay = Math.floor(colCrtSec / 86400);
    const notesRes = db.exec(
      'SELECT c.id, c.did, c.type, c.queue, c.due, c.ivl, c.factor, c.reps, c.lapses, n.flds ' +
        'FROM cards c JOIN notes n ON c.nid = n.id ORDER BY c.did, c.id'
    );
    if (!notesRes.length || !notesRes[0].values.length) {
      throw new Error('No flashcards found inside this .apkg file.');
    }

    const fallbackName = filename.replace(/\.(apkg|colpkg)$/i, '') || 'Anki Deck';
    const byDeck = new Map();

    for (const row of notesRes[0].values) {
      const [cid, did, type, queue, rawDue, rawIvl, factor, reps, lapses, flds] = row;
      // Skip suspended cards (queue === -1)
      if (Number(queue) === -1) continue;

      const fields = String(flds || '').split('\x1f');
      const front = cleanAnkiHtml(fields[0] || '');
      let back = cleanAnkiHtml(fields[1] || '');
      if (!front) continue;
      if (!back && fields.length > 2) {
        back = cleanAnkiHtml(fields.slice(2).join('\n'));
      }

      const rawDeckName = deckNames.get(String(did)) || fallbackName;
      const deckName = rawDeckName === 'Default' && deckNames.size <= 1 ? fallbackName : rawDeckName;
      const deckId = sanitizeDeckId(deckName);

      if (!byDeck.has(deckId)) {
        byDeck.set(deckId, { id: deckId, name: deckName, cards: [] });
      }
      const bucket = byDeck.get(deckId);

      // Convert Anki scheduling into X3 epoch-day SM-2 representation
      const cardType = Number(type) || 0;
      const ivl = Math.max(0, Number(rawIvl) || 0);
      let dueEpochDay = 0;
      if (cardType === 2 && Number(rawDue) > 0) {
        // Review card: Anki stores due as days since collection creation day
        dueEpochDay = colCrtDay + Number(rawDue);
      } else if (cardType === 1 || cardType === 3) {
        // Learning / relearning: make due today
        dueEpochDay = Math.floor(Date.now() / 86400000);
      }

      const ease = factor && Number(factor) >= 1300 ? Math.min(350, Math.round(Number(factor) / 10)) : 250;
      bucket.cards.push({
        id: bucket.cards.length + 1,
        cid: Number(cid) || 0,
        f: front,
        b: back,
        due: dueEpochDay,
        ivl: Math.min(3650, ivl),
        ease,
        reps: Math.max(0, Number(reps) || 0),
        lapses: Math.max(0, Number(lapses) || 0),
      });
    }

    return Array.from(byDeck.values()).filter((d) => d.cards.length > 0);
  } finally {
    db.close();
  }
}

export async function parseAnkiFile(file) {
  const name = file.name || 'Deck';
  if (/\.(apkg|colpkg)$/i.test(name)) {
    const buf = await file.arrayBuffer();
    return parseApkgBuffer(buf, name);
  }
  const text = await file.text();
  const baseName = name.replace(/\.(csv|tsv|txt)$/i, '') || 'Imported Deck';
  return parseCsvTsvText(text, baseName);
}

export function buildStarterDeck() {
  const items = [
    ['What does spaced repetition optimize?', 'Reviewing each card right before you would forget it (SM-2 scheduling).'],
    ['How do you reveal an answer on the X3?', 'Press Select (or Right/Down), then rate Again, Hard, Good, or Easy.'],
    ['The capital of Japan is {{c1::Tokyo}}.', 'Tokyo — cloze cards hide {{c1::...}} automatically on the front!'],
    ['What does the 1.2s settle pass in Fast UI Refresh do?', 'Runs a subtle non-flashing waveform pass to clear menu ghosting automatically.'],
    ['Why does your X3 park the e-ink charge pump after 1.5s?', 'E-ink holds text at 0 mA — turning off the high-voltage rails saves battery while reading.'],
    ['How many days of weather does CrossDeck cache?', '14 days ahead from Open-Meteo (max 1 home Wi-Fi fetch per day, or pushed from this app).'],
  ];
  return {
    id: 'quickstart',
    name: 'X3 Quickstart',
    cards: items.map(([f, b], i) => ({
      id: i + 1,
      cid: 0,
      f,
      b,
      due: 0,
      ivl: 0,
      ease: 250,
      reps: 0,
      lapses: 0,
    })),
  };
}

export function cardsToJsonlChunks(cards, maxChunkBytes = 14000) {
  const chunks = [];
  let cur = '';
  for (const c of cards) {
    const line = JSON.stringify(c) + '\n';
    if (cur.length > 0 && cur.length + line.length > maxChunkBytes) {
      chunks.push(cur);
      cur = '';
    }
    cur += line;
  }
  if (cur.length > 0) chunks.push(cur);
  return chunks;
}

export async function uploadDeckToReader(deckId, deckName, cards, onProgress = null, { timeoutMs = 20000 } = {}) {
  const safeId = sanitizeDeckId(deckId || deckName);
  const chunks = cardsToJsonlChunks(cards, 14000);
  if (chunks.length === 0) throw new Error('Deck has no valid cards.');

  let lastResp = null;
  for (let i = 0; i < chunks.length; i++) {
    const isFirst = i === 0;
    const isLast = i === chunks.length - 1;
    const params = new URLSearchParams({
      id: safeId,
      name: deckName || safeId,
      append: isFirst ? '0' : '1',
      finalize: isLast ? '1' : '0',
    });
    const ctrl = new AbortController();
    const timer = setTimeout(() => ctrl.abort(), timeoutMs);
    let res;
    try {
      res = await fetch(`/api/anki/deck?${params.toString()}`, {
        method: 'POST',
        headers: { 'Content-Type': 'application/x-ndjson' },
        body: chunks[i],
        signal: ctrl.signal,
      });
    } catch (err) {
      if (err && err.name === 'AbortError') {
        throw new Error(`Upload timed out on chunk ${i + 1}/${chunks.length}`);
      }
      throw err;
    } finally {
      clearTimeout(timer);
    }
    if (!res.ok) {
      const txt = await res.text();
      throw new Error(`Upload failed (${res.status}): ${txt}`);
    }
    lastResp = await res.json();
    if (onProgress) onProgress(Math.round(((i + 1) / chunks.length) * 100));
  }
  return lastResp;
}
