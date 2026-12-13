// Offline-first Service Worker for the CrossDeck HTTPS PWA (Firebase Hosting).
// Caches the entire Companion App (including pdf.js, JSZip, and sql.js WASM)
// so opening the app from your phone/laptop Home Screen always works offline.
// `firebase/prepare_hosting.py` stamps a content hash into CACHE_NAME at deploy time.

const CACHE_NAME = 'crossdeck-pwa-v3';
const NAV_TIMEOUT_MS = 2500;

const PRECACHE_URLS = [
  '/',
  '/manifest.json',
  '/apple-touch-icon.png',
  '/app/app.css?v=4',
  '/app/app.js?v=6',
  '/app/apps-tab.js',
  '/app/hub-tools.js',
  '/app/pwa-handoff.js',
  '/app/anki-tools.js',
  '/app/bmp-encoder.js',
  '/app/dither.js',
  '/app/epub-tools.js',
  '/app/icon.svg',
  '/app/pdf-cbz.js',
  '/app/sync-hub.js',
  '/app/uploader.js',
  '/app/xtc-encoder.js',
  '/app/vendor/jsQR.js',
  '/app/vendor/jszip.min.js',
  '/app/vendor/pdf.min.mjs',
  '/app/vendor/pdf.worker.min.mjs',
  '/app/vendor/qrcode.min.js',
  '/app/vendor/sql-wasm.js',
  '/app/vendor/sql-wasm.wasm',
];

function fetchWithTimeout(req, timeoutMs) {
  if (typeof AbortController !== 'function') {
    return fetch(req);
  }
  const ctrl = new AbortController();
  const timer = setTimeout(() => ctrl.abort(), timeoutMs);
  return fetch(req, { signal: ctrl.signal }).finally(() => clearTimeout(timer));
}

self.addEventListener('install', (event) => {
  event.waitUntil(
    caches
      .open(CACHE_NAME)
      .then((cache) => cache.addAll(PRECACHE_URLS))
      .then(() => self.skipWaiting())
  );
});

self.addEventListener('activate', (event) => {
  event.waitUntil(
    caches
      .keys()
      .then((keys) => Promise.all(keys.filter((k) => k !== CACHE_NAME).map((k) => caches.delete(k))))
      .then(() => self.clients.claim())
  );
});

self.addEventListener('fetch', (event) => {
  const req = event.request;
  if (req.method !== 'GET') return;

  const url = new URL(req.url);
  if (url.origin !== self.location.origin) return;
  // Never cache live reader APIs or legacy firmware pages.
  if (url.pathname.startsWith('/api/') || url.pathname === '/legacy') return;

  // Navigation requests: race network against a short timeout so offline launch is snappy,
  // and only update the cached root shell when navigating to '/'.
  if (req.mode === 'navigate') {
    event.respondWith(
      fetchWithTimeout(req, NAV_TIMEOUT_MS)
        .then((res) => {
          if (res && res.ok && (url.pathname === '/' || url.pathname === '/index.html')) {
            const copy = res.clone();
            event.waitUntil(caches.open(CACHE_NAME).then((cache) => cache.put('/', copy)).catch(() => {}));
          }
          return res;
        })
        .catch(() => caches.match('/'))
    );
    return;
  }

  // Static app & vendor assets: exact-URL match (no ignoreSearch) with stale-while-revalidate
  // so updated modules refresh in the background after a deploy while staying instant offline.
  const revalidate = () =>
    fetch(req).then((res) => {
      if (res && res.ok) {
        const copy = res.clone();
        caches.open(CACHE_NAME).then((cache) => cache.put(req, copy)).catch(() => {});
      }
      return res;
    });

  event.respondWith(
    caches.match(req).then((cached) => {
      const networkFetch = revalidate();
      if (cached) {
        event.waitUntil(networkFetch.catch(() => {}));
        return cached;
      }
      return networkFetch;
    })
  );
});
