#!/usr/bin/env node
// Automated Node test for CrossInk Companion App Anki (.apkg SQLite + CSV/TSV) & chunking.
// Builds a real Anki .apkg ZIP containing an authentic SQLite collection.anki21 database
// using the exact offline vendor/sql-wasm.{js,wasm} and vendor/jszip.min.js bundled for the X3.

import assert from 'node:assert/strict';
import fs from 'node:fs';
import { createRequire } from 'node:module';
import path from 'node:path';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';

import {
  MAX_ANKI_DECK_BYTES,
  MAX_CARD_LINE_BYTES,
  buildStarterDeck,
  cardsToJsonlChunks,
  cleanAnkiHtml,
  fitCardToLineLimit,
  parseApkgBuffer,
  parseCsvTsvText,
  sanitizeDeckId,
  uploadDeckToReader,
} from '../../companion-app/anki-tools.js';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const vendorDir = path.resolve(__dirname, '../../companion-app/vendor');

// Provide minimal browser globals so anki-tools.js loads the real bundled vendor JS/WASM offline.
const jszipSrc = fs.readFileSync(path.join(vendorDir, 'jszip.min.js'), 'utf8');
const sqlJsSrc = fs.readFileSync(path.join(vendorDir, 'sql-wasm.js'), 'utf8');
const sqlWasmBytes = fs.readFileSync(path.join(vendorDir, 'sql-wasm.wasm'));

const sandboxGlobals = globalThis;
sandboxGlobals.window = sandboxGlobals;
sandboxGlobals.require = createRequire(import.meta.url);
sandboxGlobals.__dirname = vendorDir;
vm.runInThisContext(jszipSrc, { filename: 'jszip.min.js' });
vm.runInThisContext(sqlJsSrc, { filename: 'sql-wasm.js' });

// Wrap initSqlJs so WASM loads directly from local disk instead of HTTP '/app/vendor/sql-wasm.wasm'.
const origInitSqlJs = globalThis.initSqlJs;
globalThis.initSqlJs = (opts = {}) => origInitSqlJs({ ...opts, wasmBinary: sqlWasmBytes });

async function runTests() {
  // 1. HTML cleaning & Cloze preservation
  assert.equal(
    cleanAnkiHtml('<style>.x{color:red}</style><div>Capital:<br><b>{{c1::Paris}}</b> &amp; Lyon [sound:a.mp3]</div>'),
    'Capital:\n{{c1::Paris}} & Lyon'
  );
  assert.equal(sanitizeDeckId('Japanese::Core 2k/6k!'), 'japanese_core_2k_6k');

  // 2. CSV & TSV parsing (with quoted commas + header skipping)
  const csvDecks = parseCsvTsvText(
    'Front,Back\n"Hello, world","Hola, mundo"\n"{{c1::Water}}","H2O"\n',
    'Spanish'
  );
  assert.equal(csvDecks.length, 1);
  assert.equal(csvDecks[0].id, 'spanish');
  assert.equal(csvDecks[0].cards.length, 2);
  assert.equal(csvDecks[0].cards[0].f, 'Hello, world');
  assert.equal(csvDecks[0].cards[0].b, 'Hola, mundo');

  const tsvDecks = parseCsvTsvText('Term\tDefinition\nE-Ink\tElectrophoretic display\n', 'Hardware');
  assert.equal(tsvDecks.length, 1);
  assert.equal(tsvDecks[0].cards.length, 1);
  assert.equal(tsvDecks[0].cards[0].f, 'E-Ink');

  // 3. Starter deck & 14KB JSONL chunking
  const starter = buildStarterDeck();
  assert.equal(starter.cards.length, 6);
  const chunks = cardsToJsonlChunks(starter.cards, 400);
  assert.ok(chunks.length >= 2, 'Expected multiple chunks when maxChunkBytes=400');
  const reparsed = chunks
    .join('')
    .trim()
    .split('\n')
    .map((l) => JSON.parse(l));
  assert.equal(reparsed.length, 6);

  // 4. Full real .apkg SQLite ZIP round-trip via bundled sql-wasm.wasm + JSZip
  const SQL = await globalThis.initSqlJs();
  const db = new SQL.Database();
  const colCrtSec = 1700000000;
  const colCrtDay = Math.floor(colCrtSec / 86400);
  const decksJson = JSON.stringify({
    '10': { id: 10, name: 'Biology 101' },
    '20': { id: 20, name: 'History' },
  });

  db.run(`
    CREATE TABLE col (crt INTEGER, decks TEXT);
    CREATE TABLE notes (id INTEGER PRIMARY KEY, flds TEXT);
    CREATE TABLE cards (
      id INTEGER PRIMARY KEY, nid INTEGER, did INTEGER,
      type INTEGER, queue INTEGER, due INTEGER,
      ivl INTEGER, factor INTEGER, reps INTEGER, lapses INTEGER
    );
  `);
  db.run('INSERT INTO col VALUES (?, ?)', [colCrtSec, decksJson]);
  db.run('INSERT INTO notes VALUES (100, ?)', ['What is the powerhouse of the cell?\x1f<b>Mitochondria</b>']);
  db.run('INSERT INTO notes VALUES (101, ?)', ['{{c1::DNA::molecule}} carries genetic info.\x1fDeoxyribonucleic acid']);
  db.run('INSERT INTO notes VALUES (102, ?)', ['Suspended question\x1fShould be skipped']);
  db.run('INSERT INTO notes VALUES (103, ?)', ['Year of Magna Carta?\x1f1215']);

  // Card 1: Review card due 50 days after col.crt, ease 2.60 (2600)
  db.run('INSERT INTO cards VALUES (9001, 100, 10, 2, 2, 50, 14, 2600, 5, 1)');
  // Card 2: New cloze card
  db.run('INSERT INTO cards VALUES (9002, 101, 10, 0, 0, 1, 0, 0, 0, 0)');
  // Card 3: Suspended (queue = -1) -> must be excluded!
  db.run('INSERT INTO cards VALUES (9003, 102, 10, 0, -1, 2, 0, 0, 0, 0)');
  // Card 4: Second deck ("History")
  db.run('INSERT INTO cards VALUES (9004, 103, 20, 0, 0, 3, 0, 2500, 0, 0)');

  const sqliteBytes = db.export();
  db.close();

  const zip = new globalThis.JSZip();
  zip.file('collection.anki21', sqliteBytes);
  const apkgBuf = await zip.generateAsync({ type: 'arraybuffer' });

  const parsedDecks = await parseApkgBuffer(apkgBuf, 'Bundle.apkg');
  assert.equal(parsedDecks.length, 2, 'Expected 2 decks unpacked from .apkg');

  const bio = parsedDecks.find((d) => d.id === 'biology_101');
  const hist = parsedDecks.find((d) => d.id === 'history');
  assert.ok(bio && hist, 'Expected Biology 101 and History decks');
  assert.equal(bio.cards.length, 2, 'Suspended card must be excluded');
  assert.equal(bio.cards[0].cid, 9001);
  assert.equal(bio.cards[0].b, 'Mitochondria');
  assert.equal(bio.cards[0].due, colCrtDay + 50);
  assert.equal(bio.cards[0].ivl, 14);
  assert.equal(bio.cards[0].ease, 260);
  assert.equal(bio.cards[1].f, '{{c1::DNA::molecule}} carries genetic info.');
  assert.equal(hist.cards.length, 1);
  assert.equal(hist.cards[0].b, '1215');

  // 5. Helpful error when given zstd-only .anki21b archive OR modern archive with placeholder collection.anki2 stub
  const zstdZip = new globalThis.JSZip();
  zstdZip.file('collection.anki21b', new Uint8Array([0x28, 0xb5, 0x2f, 0xfd]));
  const zstdBuf = await zstdZip.generateAsync({ type: 'arraybuffer' });
  await assert.rejects(() => parseApkgBuffer(zstdBuf, 'Modern.apkg'), /older Anki versions/i);

  const zstdWithStubZip = new globalThis.JSZip();
  zstdWithStubZip.file('collection.anki21b', new Uint8Array([0x28, 0xb5, 0x2f, 0xfd]));
  zstdWithStubZip.file('collection.anki2', sqliteBytes);
  const zstdWithStubBuf = await zstdWithStubZip.generateAsync({ type: 'arraybuffer' });
  await assert.rejects(() => parseApkgBuffer(zstdWithStubBuf, 'ModernWithStub.apkg'), /older Anki versions/i);

  // 5b. Deck ID uniqueness for non-Latin & long names, idempotency, UTF-8 byte capping, CSV multi-line & '#' fronts, 512 KB check
  const jpId = sanitizeDeckId('日本語::語彙');
  const ruId = sanitizeDeckId('Русский язык');
  const longId1 = sanitizeDeckId('Medical_Terminology_Chapter_01_Anatomy');
  const longId2 = sanitizeDeckId('Medical_Terminology_Chapter_01_Physiology');
  assert.notEqual(jpId, 'deck');
  assert.notEqual(ruId, 'deck');
  assert.notEqual(jpId, ruId);
  assert.notEqual(longId1, longId2);
  assert.ok(jpId.length <= 32 && ruId.length <= 32 && longId1.length <= 32 && longId2.length <= 32);
  assert.equal(sanitizeDeckId(jpId), jpId);
  assert.equal(sanitizeDeckId(ruId), ruId);
  assert.equal(sanitizeDeckId(longId1), longId1);
  assert.equal(sanitizeDeckId(longId2), longId2);

  // Multi-line quoted CSV fields + Anki #separator/#html header + '#' card fronts
  const complexCsv =
    '#separator:comma\n#html:false\nFront,Back\n"Line 1\nLine 2","Answer 1\nAnswer 2"\n"#1 rule of Git","Check ""git status"""\n#include <stdio.h>,C standard I/O\n';
  const complexDecks = parseCsvTsvText(complexCsv, 'Git & C');
  assert.equal(complexDecks.length, 1);
  assert.equal(complexDecks[0].cards.length, 3);
  assert.equal(complexDecks[0].cards[0].f, 'Line 1\nLine 2');
  assert.equal(complexDecks[0].cards[0].b, 'Answer 1\nAnswer 2');
  assert.equal(complexDecks[0].cards[1].f, '#1 rule of Git');
  assert.equal(complexDecks[0].cards[1].b, 'Check "git status"');
  assert.equal(complexDecks[0].cards[2].f, '#include <stdio.h>');

  // Card starting with '#' on line 1 (no metadata header) must NOT be dropped
  const hashFirst = parseCsvTsvText('#1 priority,Ship safe code\n', 'Priorities');
  assert.equal(hashFirst.length, 1);
  assert.equal(hashFirst[0].cards.length, 1);
  assert.equal(hashFirst[0].cards[0].f, '#1 priority');

  // Long CJK cards stay within UTF-8 byte cap & chunking measures UTF-8 bytes
  const encoder = new TextEncoder();
  const cjkLong = '漢'.repeat(500);  // 1500 UTF-8 bytes raw
  const cleanedCjk = cleanAnkiHtml(cjkLong);
  assert.ok(encoder.encode(cleanedCjk).length <= 600, 'cleanAnkiHtml must cap by UTF-8 bytes');

  const escapeHeavyCard = fitCardToLineLimit({
    id: 1,
    cid: 0,
    f: '漢'.repeat(400),
    b: '"\\\n'.repeat(400),
    due: 0,
    ivl: 0,
    ease: 250,
    reps: 0,
    lapses: 0,
  });
  assert.ok(
    encoder.encode(JSON.stringify(escapeHeavyCard) + '\n').length <= MAX_CARD_LINE_BYTES,
    'fitCardToLineLimit must bound encoded JSONL UTF-8 bytes'
  );

  const cjkCards = Array.from({ length: 12 }, (_, i) => ({
    id: i + 1,
    cid: 0,
    f: '日'.repeat(120),
    b: '語'.repeat(120),
    due: 0,
    ivl: 0,
    ease: 250,
    reps: 0,
    lapses: 0,
  }));
  const cjkChunks = cardsToJsonlChunks(cjkCards, 2000);
  assert.ok(cjkChunks.length >= 4, 'Expected byte-counted chunks for CJK cards');
  for (const ch of cjkChunks) {
    assert.ok(encoder.encode(ch).length <= 2000, 'Every chunk must stay within maxChunkBytes in UTF-8 bytes');
  }

  // Upload pre-check rejects >512 KB decks before making any HTTP requests, and surfaces dropped counts
  const origFetch = globalThis.fetch;
  try {
    let fetchCalls = 0;
    globalThis.fetch = async () => {
      fetchCalls++;
      return { ok: true, json: async () => ({ ok: true, total: 1, skipped: 1 }) };
    };
    const hugeDeck = Array.from({ length: 1200 }, (_, i) => ({
      id: i + 1,
      cid: 0,
      f: 'Q'.repeat(250),
      b: 'A'.repeat(250),
      due: 0,
      ivl: 0,
      ease: 250,
      reps: 0,
      lapses: 0,
    }));
    await assert.rejects(() => uploadDeckToReader('huge', 'Huge Deck', hugeDeck), /512 KB/i);
    assert.equal(fetchCalls, 0, 'Must reject oversized deck before sending chunk 0');

    const partialResp = await uploadDeckToReader('small', 'Small Deck', cjkCards.slice(0, 2));
    assert.equal(fetchCalls, 1);
    assert.equal(partialResp.dropped, 1);
  } finally {
    globalThis.fetch = origFetch;
  }

  // 6. Offline PWA Hotspot handoff & Service Worker precache parity
  const handoffMod = await import('../../companion-app/pwa-handoff.js');
  const sampleWeather = {
    location: 'São Paulo',
    lat: -23.55,
    lon: -46.63,
    unit: 'C',
    fetchedDay: '2026-12-08',
    fetchedEpoch: 1796740000,
    currentTemp: 24,
    currentCode: 2,
    aqi: 38,
    uvMax: 7,
    pollenLevel: 2,
    days: Array.from({ length: 14 }, (_, i) => ({
      d: `2026-12-${String(8 + i).padStart(2, '0')}`,
      c: i % 3,
      hi: 26,
      lo: 18,
      p: 20,
      uv: 6,
    })),
  };
  assert.equal(handoffMod.buildHandoffUrl('http://192.168.4.1/', null), 'http://192.168.4.1/');
  const handedUrl = handoffMod.buildHandoffUrl('http://192.168.4.1/', sampleWeather);
  assert.ok(handedUrl.startsWith('http://192.168.4.1/#handoff='));
  const decoded = handoffMod.decodeHandoffHash(handedUrl.slice(handedUrl.indexOf('#')));
  assert.ok(decoded && decoded.weather);
  assert.equal(decoded.weather.location, 'São Paulo');
  assert.equal(decoded.weather.unit, 'C');
  assert.equal(decoded.weather.aqi, 38);
  assert.equal(decoded.weather.uvMax, 7);
  assert.equal(decoded.weather.pollenLevel, 2);
  assert.equal(decoded.weather.days.length, 14);
  assert.equal(handoffMod.decodeHandoffHash('#handoff=!!!invalid!!!'), null);
  assert.equal(handoffMod.decodeHandoffHash(''), null);

  const appDir = path.resolve(__dirname, '../../companion-app');
  const indexHtml = fs.readFileSync(path.join(appDir, 'index.html'), 'utf8');
  const swSrc = fs.readFileSync(path.join(appDir, 'sw.js'), 'utf8');
  const cssRef = indexHtml.match(/\/app\/app\.css\?v=\d+/)?.[0];
  const jsRef = indexHtml.match(/\/app\/app\.js\?v=\d+/)?.[0];
  assert.ok(cssRef && swSrc.includes(`'${cssRef}'`), `sw.js must precache ${cssRef}`);
  assert.ok(jsRef && swSrc.includes(`'${jsRef}'`), `sw.js must precache ${jsRef}`);
  assert.ok(swSrc.includes("'/app/apps-tab.js'"), 'sw.js must precache /app/apps-tab.js');
  assert.ok(swSrc.includes("'/app/hub-tools.js'"), 'sw.js must precache /app/hub-tools.js');
  assert.ok(swSrc.includes("'/app/vendor/jsQR.js'"), 'sw.js must precache /app/vendor/jsQR.js');
  assert.ok(swSrc.includes("'/app/vendor/qrcode.min.js'"), 'sw.js must precache /app/vendor/qrcode.min.js');
  assert.ok(indexHtml.includes('id="tabApps"') && indexHtml.includes('id="tabTools"'), 'index.html must include Apps & Tools tabs');

  // 7. WASM App Installer helpers (companion-app/apps-tab.js)
  const appsTab = await import('../../companion-app/apps-tab.js');
  assert.equal(appsTab.sanitizeAppId('Hello Counter!! v2'), 'hello_counter_v2');
  assert.equal(appsTab.sanitizeAppId('   '), 'app');
  assert.equal(appsTab.isValidWasmBytes(new Uint8Array([1, 2, 3, 4, 5, 6, 7, 8])), false);
  const sampleWasmPath = path.resolve(__dirname, '../../examples/wasm-hello-counter/app.wasm');
  const sampleWasm = new Uint8Array(fs.readFileSync(sampleWasmPath));
  assert.equal(appsTab.isValidWasmBytes(sampleWasm), true);
  const installPayload = appsTab.buildInstallPayload({
    id: 'Hello Counter',
    name: 'Hello Counter',
    subtitle: 'Starter WASM app',
    category: 'tools',
    wasmBytes: sampleWasm,
  });
  assert.equal(installPayload.id, 'hello_counter');
  assert.equal(installPayload.category, 'tools');
  assert.deepEqual(new Uint8Array(Buffer.from(installPayload.wasmBase64, 'base64')), sampleWasm);

  // 8. Phase 2 Hub Tools: To-Do merge, Wi-Fi QR formatting, and REAL offline Photo QR Cleaner (qrcode + jsQR)
  const hubTools = await import('../../companion-app/hub-tools.js');
  assert.equal(hubTools.formatWifiQrPayload('Cafe;Guest', 'a:b\\c', 'WPA'), 'WIFI:T:WPA;S:Cafe\\;Guest;P:a\\:b\\\\c;;');
  const mergedTodos = hubTools.mergeTodoItems(
    [
      { id: 't1', text: 'Local old', done: false, priority: 0, updatedAt: 10 },
      { id: 't2', text: 'Local urgent', done: false, priority: 1, updatedAt: 50 },
    ],
    [{ id: 't1', text: 'Remote done', done: true, priority: 0, updatedAt: 40 }]
  );
  assert.equal(mergedTodos[0].id, 't2');
  assert.equal(mergedTodos[1].id, 't1');
  assert.equal(mergedTodos[1].done, true);

  // Load real bundled qrcode.min.js + jsQR.js offline and test low-contrast QR photo cleaning!
  vm.runInThisContext(fs.readFileSync(path.join(vendorDir, 'qrcode.min.js'), 'utf8'), { filename: 'qrcode.min.js' });
  vm.runInThisContext(fs.readFileSync(path.join(vendorDir, 'jsQR.js'), 'utf8'), { filename: 'jsQR.js' });
  const qrGen = globalThis.qrcode(0, 'M');
  const targetQrText = 'https://crossink.dev/hello?v=2';
  qrGen.addData(targetQrText);
  qrGen.make();
  const nMod = qrGen.getModuleCount();
  const scale = 6;
  const pad = 4;
  const dim = (nMod + pad * 2) * scale;
  const messyRgba = new Uint8ClampedArray(dim * dim * 4);
  for (let y = 0; y < dim; y++) {
    for (let x = 0; x < dim; x++) {
      const mr = Math.floor(y / scale) - pad;
      const mc = Math.floor(x / scale) - pad;
      const isDark = mr >= 0 && mc >= 0 && mr < nMod && mc < nMod && qrGen.isDark(mr, mc);
      // Simulate a dim, low-contrast photo (dark gray 72 on hazy gray 138)
      const lum = isDark ? 72 : 138;
      const o = (y * dim + x) * 4;
      messyRgba[o] = lum;
      messyRgba[o + 1] = lum;
      messyRgba[o + 2] = lum;
      messyRgba[o + 3] = 255;
    }
  }
  const cleanedQr = hubTools.decodeQrFromImageData(messyRgba, dim, dim, globalThis.jsQR);
  assert.ok(cleanedQr && cleanedQr.text === targetQrText, `Expected decoded QR ${targetQrText}, got ${JSON.stringify(cleanedQr)}`);

  console.log('ALL Companion App Anki/SQLite/CSV/APKG/PWA/Apps/Phase2-Tools tests PASSED (8/8 suites).');
}

runTests().catch((err) => {
  console.error('TEST FAILED:', err);
  process.exit(1);
});
