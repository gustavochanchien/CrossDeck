// Offline PWA helpers: localStorage notice + cross-origin Hotspot URL hash handoff.

export const OFFLINE_STORAGE_KEY = 'crossink.offlineNotice';
export const WEATHER_STORAGE_KEY = 'crossink_cached_weather_v1';
export const DEFAULT_OFFLINE_MSG = "Please turn on your device's Hotspot and connect.";
export const DEFAULT_HOTSPOT_SSID = 'CrossDeck-XXXX';
export const DEFAULT_HOTSPOT_URL = 'http://192.168.4.1/';
export const DEFAULT_LOCAL_URL = 'http://crosspoint.local/';
export const MAX_HANDOFF_BYTES = 6144;

function bytesToBase64Url(bytes) {
  let bin = '';
  for (let i = 0; i < bytes.length; i++) bin += String.fromCharCode(bytes[i]);
  return btoa(bin).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
}

function base64UrlToBytes(b64) {
  const pad = b64.length % 4 ? '='.repeat(4 - (b64.length % 4)) : '';
  const std = b64.replace(/-/g, '+').replace(/_/g, '/') + pad;
  const bin = atob(std);
  const out = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
  return out;
}

function finiteNumber(v, fallback = 0) {
  const n = Number(v);
  return Number.isFinite(n) ? n : fallback;
}

export function sanitizeWeatherForHandoff(weatherObj, nowEpoch = Math.floor(Date.now() / 1000)) {
  if (!weatherObj || typeof weatherObj !== 'object' || !Array.isArray(weatherObj.days) || !weatherObj.days.length) {
    return null;
  }
  const rawEpoch = Math.round(finiteNumber(weatherObj.fetchedEpoch, 0));
  const clampedEpoch = rawEpoch > 0 ? Math.min(rawEpoch, Math.max(0, Math.round(nowEpoch))) : 0;
  const slim = {
    location: String(weatherObj.location || '').slice(0, 64),
    lat: Math.max(-90, Math.min(90, finiteNumber(weatherObj.lat, 0))),
    lon: Math.max(-180, Math.min(180, finiteNumber(weatherObj.lon, 0))),
    unit: weatherObj.unit === 'C' ? 'C' : 'F',
    fetchedDay: String(weatherObj.fetchedDay || '').slice(0, 16),
    fetchedEpoch: clampedEpoch,
    currentTemp: Math.round(finiteNumber(weatherObj.currentTemp, 0)),
    currentCode: Math.round(finiteNumber(weatherObj.currentCode, 0)),
    days: weatherObj.days.slice(0, 14).map((d) => {
      const entry = {
        d: String((d && d.d) || '').slice(0, 16),
        c: Math.round(finiteNumber(d && d.c, 0)),
        hi: Math.round(finiteNumber(d && d.hi, 0)),
        lo: Math.round(finiteNumber(d && d.lo, 0)),
        p: Math.max(0, Math.min(100, Math.round(finiteNumber(d && d.p, 0)))),
      };
      if (d && d.uv != null && Number.isFinite(Number(d.uv))) {
        entry.uv = Math.max(0, Math.min(30, Math.round(Number(d.uv))));
      }
      return entry;
    }),
  };
  if (weatherObj.aqi != null && Number.isFinite(Number(weatherObj.aqi))) {
    slim.aqi = Math.max(0, Math.min(500, Math.round(Number(weatherObj.aqi))));
  }
  if (weatherObj.uvMax != null && Number.isFinite(Number(weatherObj.uvMax))) {
    slim.uvMax = Math.max(0, Math.min(30, Math.round(Number(weatherObj.uvMax))));
  }
  if (weatherObj.pollenLevel != null && Number.isFinite(Number(weatherObj.pollenLevel)) && Number(weatherObj.pollenLevel) > 0) {
    slim.pollenLevel = Math.max(0, Math.min(4, Math.round(Number(weatherObj.pollenLevel))));
  }
  return slim;
}

export function sanitizeTodosForHandoff(todoState, nowEpoch = Math.floor(Date.now() / 1000)) {
  if (!todoState || typeof todoState !== 'object') return null;
  const rawItems = Array.isArray(todoState.items) ? todoState.items : [];
  const items = [];
  for (const it of rawItems.slice(0, 64)) {
    if (!it || typeof it !== 'object') continue;
    const id = String(it.id || '').replace(/[^A-Za-z0-9_-]/g, '').slice(0, 32);
    const text = String(it.text || '').trim().slice(0, 120);
    if (!id || !text) continue;
    const ts = Math.max(0, Math.min(Math.round(nowEpoch), Math.round(finiteNumber(it.updatedAt, 0))));
    items.push({
      id,
      text,
      done: Boolean(it.done),
      priority: it.priority ? 1 : 0,
      updatedAt: ts,
    });
  }
  const deleted = {};
  if (todoState.deleted && typeof todoState.deleted === 'object' && !Array.isArray(todoState.deleted)) {
    let count = 0;
    for (const [k, v] of Object.entries(todoState.deleted)) {
      if (count >= 128) break;
      const id = String(k || '').replace(/[^A-Za-z0-9_-]/g, '').slice(0, 32);
      const ts = Math.max(0, Math.min(Math.round(nowEpoch), Math.round(finiteNumber(v, 0))));
      if (id && ts > 0) {
        deleted[id] = ts;
        count++;
      }
    }
  }
  if (!items.length && !Object.keys(deleted).length) return null;
  return { items, deleted };
}

/**
 * Rebuild and validate an untrusted handoff object field-by-field.
 */
export function validateHandoffPayload(parsed, nowEpoch = Math.floor(Date.now() / 1000)) {
  if (!parsed || typeof parsed !== 'object' || Array.isArray(parsed)) return null;
  const weather = sanitizeWeatherForHandoff(parsed.weather, nowEpoch);
  const todos = sanitizeTodosForHandoff(parsed.todos, nowEpoch);
  if (!weather && !todos) return null;
  const out = { v: 1 };
  if (weather) out.weather = weather;
  if (todos) out.todos = todos;
  return out;
}

/**
 * Encode a small JSON handoff payload (e.g. cached 14-day weather & to-dos) into a URL-safe
 * base64url fragment so the HTTPS PWA can pass offline data to http://192.168.4.1/
 * without a cloud backend or Mixed Content fetch.
 */
export function encodeHandoffPayload(payload) {
  const json = JSON.stringify(payload);
  const bytes = new TextEncoder().encode(json);
  return bytesToBase64Url(bytes);
}

export function decodeHandoffHash(hash, nowEpoch = Math.floor(Date.now() / 1000)) {
  if (!hash || typeof hash !== 'string') return null;
  const cleaned = hash.startsWith('#') ? hash.slice(1) : hash;
  const match = cleaned.match(/(?:^|&)handoff=([A-Za-z0-9_-]+)/);
  if (!match || match[1].length > 16384) return null;
  try {
    const bytes = base64UrlToBytes(match[1]);
    if (bytes.length > MAX_HANDOFF_BYTES * 2) return null;
    const parsed = JSON.parse(new TextDecoder().decode(bytes));
    return validateHandoffPayload(parsed, nowEpoch);
  } catch (_) {
    return null;
  }
}

export function buildHandoffUrl(baseUrl, weatherObj, todoState = null) {
  const cleanBase = String(baseUrl || DEFAULT_HOTSPOT_URL).split('#')[0];
  const nowEpoch = Math.floor(Date.now() / 1000);
  const weather = sanitizeWeatherForHandoff(weatherObj, nowEpoch);
  const todos = sanitizeTodosForHandoff(todoState, nowEpoch);
  if (!weather && !todos) return cleanBase;

  const payload = { v: 1 };
  if (weather) payload.weather = weather;
  if (todos) payload.todos = todos;
  let encoded = encodeHandoffPayload(payload);
  if (encoded.length > MAX_HANDOFF_BYTES && weather && todos) {
    // Keep weather intact and trim todos if the fragment would exceed safe URL limits.
    delete payload.todos;
    encoded = encodeHandoffPayload(payload);
  }
  return `${cleanBase}#handoff=${encoded}`;
}
