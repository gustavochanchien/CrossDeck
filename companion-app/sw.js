// Offline-first Service Worker for the CrossDeck HTTPS PWA (Firebase Hosting).
// Caches the entire Companion App (including pdf.js, JSZip, and sql.js WASM)
// so opening the app from your phone/laptop Home Screen always works offline.

const CACHE_NAME = 'crossdeck-pwa-v2';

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

self.addEventListener('install', (event) => {
  event.waitUntil(
    caches.open(CACHE_NAME).then((cache) => cache.addAll(PRECACHE_URLS)).then(() => self.skipWaiting())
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

  // Navigation requests: serve cached shell immediately when offline, and keep fresh when online.
  if (req.mode === 'navigate') {
    event.respondWith(
      fetch(req)
        .then((res) => {
          if (res && res.ok) {
            const copy = res.clone();
            caches.open(CACHE_NAME).then((cache) => cache.put('/', copy)).catch(() => {});
          }
          return res;
        })
        .catch(() => caches.match('/'))
    );
    return;
  }

  // Static app & vendor assets: cache-first with background refresh when online.
  event.respondWith(
    caches.match(req).then((cached) => {
      if (cached) return cached;
      return caches.match(req, { ignoreSearch: true }).then((fallback) => {
        if (fallback) return fallback;
        return fetch(req).then((res) => {
          if (res && res.ok) {
            const copy = res.clone();
            caches.open(CACHE_NAME).then((cache) => cache.put(req, copy)).catch(() => {});
          }
          return res;
        });
      });
    })
  );
});
