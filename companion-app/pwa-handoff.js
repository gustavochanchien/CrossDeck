// Offline PWA helpers: localStorage notice + cross-origin Hotspot URL hash handoff.

export const OFFLINE_STORAGE_KEY = 'crossink.offlineNotice';
export const WEATHER_STORAGE_KEY = 'crossink_cached_weather_v1';
export const DEFAULT_OFFLINE_MSG = "Please turn on your device's Hotspot and connect.";
export const DEFAULT_HOTSPOT_SSID = 'CrossPoint-Reader';
export const DEFAULT_HOTSPOT_URL = 'http://192.168.4.1/';
export const DEFAULT_LOCAL_URL = 'http://crosspoint.local/';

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

/**
 * Encode a small JSON handoff payload (e.g. cached 14-day weather) into a URL-safe
 * base64url fragment so the HTTPS PWA can pass cached weather to http://192.168.4.1/
 * without a cloud backend or Mixed Content fetch.
 */
export function encodeHandoffPayload(payload) {
  const json = JSON.stringify(payload);
  const bytes = new TextEncoder().encode(json);
  return bytesToBase64Url(bytes);
}

export function decodeHandoffHash(hash) {
  if (!hash || typeof hash !== 'string') return null;
  const cleaned = hash.startsWith('#') ? hash.slice(1) : hash;
  const match = cleaned.match(/(?:^|&)handoff=([A-Za-z0-9_-]+)/);
  if (!match) return null;
  try {
    const bytes = base64UrlToBytes(match[1]);
    const parsed = JSON.parse(new TextDecoder().decode(bytes));
    if (!parsed || typeof parsed !== 'object') return null;
    return parsed;
  } catch (_) {
    return null;
  }
}

export function buildHandoffUrl(baseUrl, weatherObj) {
  const cleanBase = String(baseUrl || DEFAULT_HOTSPOT_URL).split('#')[0];
  if (weatherObj && Array.isArray(weatherObj.days) && weatherObj.days.length > 0) {
    const slimWeather = {
      location: String(weatherObj.location || ''),
      lat: Number(weatherObj.lat || 0),
      lon: Number(weatherObj.lon || 0),
      unit: weatherObj.unit === 'C' ? 'C' : 'F',
      fetchedDay: String(weatherObj.fetchedDay || ''),
      fetchedEpoch: Number(weatherObj.fetchedEpoch || 0),
      currentTemp: Math.round(Number(weatherObj.currentTemp || 0)),
      currentCode: Number(weatherObj.currentCode || 0),
      ...(weatherObj.aqi != null && Number.isFinite(Number(weatherObj.aqi)) ? { aqi: Math.round(Number(weatherObj.aqi)) } : {}),
      ...(weatherObj.uvMax != null && Number.isFinite(Number(weatherObj.uvMax)) ? { uvMax: Math.round(Number(weatherObj.uvMax)) } : {}),
      ...(weatherObj.pollenLevel ? { pollenLevel: Number(weatherObj.pollenLevel) } : {}),
      days: weatherObj.days.slice(0, 14).map((d) => ({
        d: String(d.d || ''),
        c: Number(d.c || 0),
        hi: Math.round(Number(d.hi || 0)),
        lo: Math.round(Number(d.lo || 0)),
        p: Math.round(Number(d.p || 0)),
        ...(d.uv != null && Number.isFinite(Number(d.uv)) ? { uv: Math.round(Number(d.uv)) } : {}),
      })),
    };
    return `${cleanBase}#handoff=${encodeHandoffPayload({ v: 1, weather: slimWeather })}`;
  }
  return cleanBase;
}
