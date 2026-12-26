#!/usr/bin/env node
// Node tests for Companion PWA Service Worker deploy refresh, stale-while-revalidate,
// navigation shell safety + timeout, and Firebase Hosting security headers (#76).

import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const repoRoot = path.resolve(__dirname, '../..');
const swTemplate = fs.readFileSync(path.join(repoRoot, 'companion-app/sw.js'), 'utf8');
const firebaseJson = JSON.parse(fs.readFileSync(path.join(repoRoot, 'firebase/firebase.json'), 'utf8'));

function makeResponse(body, ok = true, status = 200) {
  return {
    ok,
    status,
    body,
    clone() {
      return makeResponse(this.body, this.ok, this.status);
    },
    async text() {
      return this.body;
    },
  };
}

function createCacheStorage() {
  const stores = new Map();
  const normKey = (req) => {
    const raw = typeof req === 'string' ? req : req.url;
    const u = new URL(raw, 'https://crossdeck.web.app');
    return u.pathname + u.search;
  };
  return {
    stores,
    async open(name) {
      if (!stores.has(name)) stores.set(name, new Map());
      const bucket = stores.get(name);
      return {
        async put(req, res) {
          bucket.set(normKey(req), res);
        },
        async addAll(urls) {
          for (const u of urls) {
            const res = await this._fetch(u);
            bucket.set(normKey(u), res);
          }
        },
        _fetch: null,
      };
    },
    async keys() {
      return Array.from(stores.keys());
    },
    async delete(name) {
      return stores.delete(name);
    },
    async match(req, opts = {}) {
      assert.ok(!opts.ignoreSearch, 'sw.js must not pass ignoreSearch: true to caches.match()');
      const key = normKey(req);
      for (const bucket of stores.values()) {
        if (bucket.has(key)) return bucket.get(key);
      }
      return undefined;
    },
  };
}

function bootWorker(swCode, cacheStorage, fetchImpl) {
  const listeners = new Map();
  const wrappedCaches = {
    async open(name) {
      const c = await cacheStorage.open(name);
      c._fetch = fetchImpl;
      return c;
    },
    keys: () => cacheStorage.keys(),
    delete: (name) => cacheStorage.delete(name),
    match: (req, opts) => cacheStorage.match(req, opts),
  };

  const sandbox = {
    URL,
    AbortController,
    setTimeout,
    clearTimeout,
    fetch: fetchImpl,
    caches: wrappedCaches,
    self: null,
    clients: { async claim() {} },
    skipWaiting: async () => {},
    location: new URL('https://crossdeck.web.app/sw.js'),
    addEventListener(type, fn) {
      listeners.set(type, fn);
    },
  };
  sandbox.self = sandbox;
  vm.runInNewContext(swCode, sandbox, { filename: 'sw.js' });

  async function dispatchLifecycle(type) {
    const waitPromises = [];
    listeners.get(type)({ waitUntil: (p) => waitPromises.push(p) });
    await Promise.all(waitPromises);
  }

  async function dispatchFetch(urlPath, { mode = 'cors', method = 'GET' } = {}) {
    const waitPromises = [];
    let responsePromise = null;
    const req = { url: `https://crossdeck.web.app${urlPath}`, mode, method };
    listeners.get('fetch')({
      request: req,
      respondWith: (p) => {
        responsePromise = p;
      },
      waitUntil: (p) => waitPromises.push(p),
    });
    const res = responsePromise ? await responsePromise : null;
    await Promise.all(waitPromises);
    return res;
  }

  return { dispatchLifecycle, dispatchFetch };
}

async function run() {
  // 1. Simulate two deploys: deploy 2 replaces deploy 1's cache and serves new modules
  const cacheStorage = createCacheStorage();
  let serverVersion = 'deploy-1';
  let extraFetchCount = 0;

  const fetchImpl = async (req, opts = {}) => {
    const raw = typeof req === 'string' ? req : req.url;
    const u = new URL(raw, 'https://crossdeck.web.app');
    if (u.pathname === '/slow-nav') {
      return new Promise((_, reject) => {
        opts.signal?.addEventListener('abort', () => reject(Object.assign(new Error('Aborted'), { name: 'AbortError' })));
      });
    }
    extraFetchCount++;
    return makeResponse(`${serverVersion}:${u.pathname}${u.search}`);
  };

  const sw1Code = swTemplate
    .replace(/const CACHE_NAME = ['"][^'"]+['"];/, "const CACHE_NAME = 'crossdeck-pwa-build111';")
    .replace(/const NAV_TIMEOUT_MS = \d+;/, 'const NAV_TIMEOUT_MS = 80;');
  const w1 = bootWorker(sw1Code, cacheStorage, fetchImpl);
  await w1.dispatchLifecycle('install');
  await w1.dispatchLifecycle('activate');

  const r1 = await w1.dispatchFetch('/app/anki-tools.js');
  assert.equal(await r1.text(), 'deploy-1:/app/anki-tools.js');

  // Deploy 2 with a new stamped cache name serves updated module and evicts build111
  serverVersion = 'deploy-2';
  const sw2Code = swTemplate
    .replace(/const CACHE_NAME = ['"][^'"]+['"];/, "const CACHE_NAME = 'crossdeck-pwa-build222';")
    .replace(/const NAV_TIMEOUT_MS = \d+;/, 'const NAV_TIMEOUT_MS = 80;');
  const w2 = bootWorker(sw2Code, cacheStorage, fetchImpl);
  await w2.dispatchLifecycle('install');
  await w2.dispatchLifecycle('activate');

  assert.deepEqual(await cacheStorage.keys(), ['crossdeck-pwa-build222']);
  const r2 = await w2.dispatchFetch('/app/anki-tools.js');
  assert.equal(await r2.text(), 'deploy-2:/app/anki-tools.js');

  // 2. Stale-while-revalidate updates module even within the same cache version
  serverVersion = 'deploy-2-hotfix';
  const staleRes = await w2.dispatchFetch('/app/anki-tools.js');
  assert.equal(await staleRes.text(), 'deploy-2:/app/anki-tools.js');
  const refreshedRes = await w2.dispatchFetch('/app/anki-tools.js');
  assert.equal(await refreshedRes.text(), 'deploy-2-hotfix:/app/anki-tools.js');

  // 3. Query-string change does NOT falsely return older cached version (no ignoreSearch).
  // Uses a version that is never precached so the check survives app.js?v= bumps.
  const bumpedRes = await w2.dispatchFetch('/app/app.js?v=uncached');
  assert.equal(await bumpedRes.text(), 'deploy-2-hotfix:/app/app.js?v=uncached');

  // 4. Non-root navigation does NOT overwrite cached '/' shell
  await w2.dispatchFetch('/some-other-page', { mode: 'navigate' });
  const rootCached = await cacheStorage.match('/');
  assert.equal(await rootCached.text(), 'deploy-2:/');

  // 5. Slow/hung navigation times out quickly and falls back to cached '/'
  const t0 = Date.now();
  const fallbackNav = await w2.dispatchFetch('/slow-nav', { mode: 'navigate' });
  const elapsed = Date.now() - t0;
  assert.equal(await fallbackNav.text(), 'deploy-2:/');
  assert.ok(elapsed < 1000, `Navigation timeout took too long (${elapsed}ms)`);

  // 6. Firebase Hosting headers include CSP + nosniff and do NOT mark unversioned vendor immutable
  const headerRules = firebaseJson.hosting.headers || [];
  const globalRule = headerRules.find((h) => h.source === '**');
  assert.ok(globalRule, 'firebase.json must define global security headers for "**"');
  const csp = globalRule.headers.find((h) => h.key === 'Content-Security-Policy')?.value || '';
  assert.ok(csp.includes("default-src 'self'"), 'CSP must restrict default-src to self');
  assert.ok(csp.includes('https://*.open-meteo.com'), 'CSP must allow Open-Meteo API');
  assert.ok(csp.includes("'wasm-unsafe-eval'"), 'CSP must allow WASM execution');
  assert.equal(globalRule.headers.find((h) => h.key === 'X-Content-Type-Options')?.value, 'nosniff');

  const vendorRule = headerRules.find((h) => h.source === '/app/vendor/**');
  assert.ok(vendorRule, 'firebase.json must keep vendor Cache-Control rule');
  const vendorCc = vendorRule.headers.find((h) => h.key === 'Cache-Control')?.value || '';
  assert.ok(!vendorCc.includes('immutable'), 'Unversioned /app/vendor/** must not be marked immutable');

  console.log('CompanionServiceWorkerAndHostingTest PASSED (6/6 checks)');
}

run().catch((err) => {
  console.error('TEST FAILED:', err);
  process.exit(1);
});
