// Companion App Hub: Anki deck import/creation + 14-day Weather & RTC Clock sync.
import { buildStarterDeck, parseAnkiFile, sanitizeDeckId, uploadDeckToReader } from './anki-tools.js';

const WEATHER_STORAGE_KEY = 'crossink_cached_weather_v1';
const QUICK_DECK_STORAGE_KEY = 'crossink_quick_cards_v1';

const WMO_LABELS = {
  0: 'Clear',
  1: 'Mostly Clear',
  2: 'Partly Cloudy',
  3: 'Cloudy',
  45: 'Foggy',
  48: 'Foggy',
  51: 'Drizzle',
  53: 'Drizzle',
  55: 'Drizzle',
  61: 'Rain',
  63: 'Rain',
  65: 'Heavy Rain',
  71: 'Snow',
  73: 'Snow',
  75: 'Heavy Snow',
  80: 'Showers',
  81: 'Showers',
  82: 'Heavy Rain',
  95: 'Storm',
  96: 'Storm',
  99: 'Storm',
};

function wmoLabel(code) {
  return WMO_LABELS[Number(code)] || 'Weather';
}

function loadPhoneWeatherCache() {
  try {
    const raw = localStorage.getItem(WEATHER_STORAGE_KEY);
    return raw ? JSON.parse(raw) : null;
  } catch (_) {
    return null;
  }
}

function savePhoneWeatherCache(obj) {
  try {
    localStorage.setItem(WEATHER_STORAGE_KEY, JSON.stringify(obj));
    if (typeof window !== 'undefined' && typeof window.dispatchEvent === 'function') {
      window.dispatchEvent(new Event('crossink:weather-updated'));
    }
  } catch (_) {}
}

function loadQuickCards() {
  try {
    const raw = localStorage.getItem(QUICK_DECK_STORAGE_KEY);
    return raw ? JSON.parse(raw) : [];
  } catch (_) {
    return [];
  }
}

function saveQuickCards(cards) {
  try {
    localStorage.setItem(QUICK_DECK_STORAGE_KEY, JSON.stringify(cards));
  } catch (_) {}
}

function formatBytesGb(bytes) {
  const n = Number(bytes) || 0;
  if (n <= 0) return '0 GB';
  const gb = n / (1024 * 1024 * 1024);
  return gb >= 1 ? `${gb.toFixed(1)} GB` : `${Math.round(n / (1024 * 1024))} MB`;
}

function classifyPollenLevel(maxGrains) {
  if (!Number.isFinite(maxGrains) || maxGrains < 0) return 0;
  if (maxGrains < 10) return 1;
  if (maxGrains < 50) return 2;
  if (maxGrains < 200) return 3;
  return 4;
}

const POLLEN_LABELS = ['', 'Low', 'Mod', 'High', 'V.High'];

async function fetchOpenMeteo14Day(lat, lon, location, unit = 'F') {
  const tempUnit = unit === 'C' ? 'celsius' : 'fahrenheit';
  const url =
    `https://api.open-meteo.com/v1/forecast?latitude=${encodeURIComponent(lat)}` +
    `&longitude=${encodeURIComponent(lon)}` +
    `&current=temperature_2m,weather_code` +
    `&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max,uv_index_max` +
    `&forecast_days=14&timezone=auto&temperature_unit=${tempUnit}`;

  const res = await fetch(url);
  if (!res.ok) throw new Error(`Weather API failed (${res.status}). Make sure your phone has internet.`);
  const data = await res.json();
  const times = (data.daily && data.daily.time) || [];
  const codes = (data.daily && data.daily.weather_code) || [];
  const highs = (data.daily && data.daily.temperature_2m_max) || [];
  const lows = (data.daily && data.daily.temperature_2m_min) || [];
  const precips = (data.daily && data.daily.precipitation_probability_max) || [];
  const uvs = (data.daily && data.daily.uv_index_max) || [];

  const days = [];
  for (let i = 0; i < Math.min(14, times.length); i++) {
    const entry = {
      d: times[i],
      c: Number(codes[i] || 0),
      hi: Math.round(Number(highs[i] || 0)),
      lo: Math.round(Number(lows[i] || 0)),
      p: Math.round(Number(precips[i] || 0)),
    };
    if (uvs[i] != null && Number.isFinite(Number(uvs[i]))) {
      entry.uv = Math.round(Number(uvs[i]));
    }
    days.push(entry);
  }

  let aqi = null;
  let uvMax = days[0] && days[0].uv != null ? days[0].uv : null;
  let pollenLevel = 0;
  try {
    const aqUrl =
      `https://air-quality-api.open-meteo.com/v1/air-quality?latitude=${encodeURIComponent(lat)}` +
      `&longitude=${encodeURIComponent(lon)}` +
      `&current=us_aqi,uv_index,alder_pollen,birch_pollen,grass_pollen,mugwort_pollen,olive_pollen,ragweed_pollen` +
      `&timezone=auto`;
    const aqRes = await fetch(aqUrl);
    if (aqRes.ok) {
      const aq = await aqRes.json();
      const cur = aq && aq.current;
      if (cur) {
        if (cur.us_aqi != null && Number.isFinite(Number(cur.us_aqi))) aqi = Math.round(Number(cur.us_aqi));
        if (uvMax == null && cur.uv_index != null && Number.isFinite(Number(cur.uv_index))) {
          uvMax = Math.round(Number(cur.uv_index));
        }
        const pollenVals = [
          cur.alder_pollen,
          cur.birch_pollen,
          cur.grass_pollen,
          cur.mugwort_pollen,
          cur.olive_pollen,
          cur.ragweed_pollen,
        ]
          .map((v) => (v == null ? NaN : Number(v)))
          .filter((v) => Number.isFinite(v) && v >= 0);
        if (pollenVals.length > 0) {
          pollenLevel = classifyPollenLevel(Math.max(...pollenVals));
        }
      }
    }
  } catch (_) {
    // Non-fatal: forecast still works without air quality data
  }

  const now = new Date();
  const localYmd = `${now.getFullYear()}-${String(now.getMonth() + 1).padStart(2, '0')}-${String(now.getDate()).padStart(2, '0')}`;
  return {
    location: location || `${Number(lat).toFixed(2)}, ${Number(lon).toFixed(2)}`,
    lat: Number(lat),
    lon: Number(lon),
    unit: unit === 'C' ? 'C' : 'F',
    fetchedDay: days[0] ? days[0].d : localYmd,
    fetchedEpoch: Math.floor(Date.now() / 1000),
    currentTemp: data.current ? Math.round(Number(data.current.temperature_2m)) : days[0] ? days[0].hi : 0,
    currentCode: data.current ? Number(data.current.weather_code || 0) : days[0] ? days[0].c : 0,
    ...(aqi != null ? { aqi } : {}),
    ...(uvMax != null ? { uvMax } : {}),
    ...(pollenLevel > 0 ? { pollenLevel } : {}),
    days,
  };
}

export function initSyncHub({ showBanner, isConnected, getDevice }) {
  const $ = (id) => document.getElementById(id);
  const WEATHER_DISABLED_SYNC_MSG = 'Synced clock! Enable Weather in Settings → Connectivity to sync weather.';
  const WEATHER_DISABLED_DEVICE_MSG =
    'Weather is disabled on device. Enable it in Settings → Connectivity → Weather.';

  let quickCards = loadQuickCards();
  let autoSyncedOnce = false;
  let knownDeviceDecks = [];

  function confirmDeckOverwriteIfCollision(deckId, deckName) {
    const existing = knownDeviceDecks.find((d) => d.id === deckId);
    if (existing && existing.name && existing.name !== deckName) {
      return window.confirm(
        `Deck ID "${deckId}" is already used on your X3 by "${existing.name}". Replace it with "${deckName}"?`
      );
    }
    return true;
  }

  // --- Clock & automatic cached weather sync on connect ---
  async function syncClockAndCachedWeather(quiet = true) {
    if (!isConnected()) return;
    try {
      const now = new Date();
      await fetch('/api/time', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
          epoch: Math.floor(now.getTime() / 1000),
          utcOffsetMin: -now.getTimezoneOffset(),
        }),
      });
    } catch (_) {}

    const dev = typeof getDevice === 'function' ? getDevice() : null;
    if (quiet && dev && dev.weatherEnabled === false) return;

    const cached = loadPhoneWeatherCache();
    if (cached && cached.days && cached.days.length) {
      try {
        const curRes = await fetch('/api/weather');
        const onDevice = curRes.ok ? await curRes.json() : {};
        if (onDevice.enabled === false) {
          if (!quiet) showBanner(WEATHER_DISABLED_SYNC_MSG, 'info');
          return;
        }
        const devEpoch = Number(onDevice.fetchedEpoch || 0);
        if (!devEpoch || Number(cached.fetchedEpoch || 0) > devEpoch) {
          const pushRes = await fetch('/api/weather', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify(cached),
          });
          if (pushRes.ok && !quiet) {
            showBanner(`Synced 14-day weather (${cached.location}) & clock to reader!`, 'success');
          }
        }
      } catch (_) {}
    }
  }

  // --- Anki View ---
  async function refreshAnkiView() {
    const listEl = $('ankiDeckList');
    const summaryEl = $('ankiSummaryChip');
    if (!listEl) return;
    if (!isConnected()) {
      listEl.innerHTML = '<div class="muted-center">Connect to your X3 Hotspot to view decks on device.</div>';
      return;
    }
    try {
      const res = await fetch('/api/anki/decks');
      if (!res.ok) throw new Error('Could not read Anki decks');
      const data = await res.json();
      const st = data.stats || {};
      const decks = data.decks || [];
      knownDeviceDecks = decks;
      if (summaryEl) {
        summaryEl.textContent = `${st.doneToday || 0}/${st.dailyGoal || 20} today · ${st.streakDays || 0}d streak`;
      }
      const goalInput = $('ankiDailyGoalInput');
      if (goalInput && st.dailyGoal) goalInput.value = String(st.dailyGoal);

      if (decks.length === 0) {
        listEl.innerHTML =
          '<div class="muted-center">No decks on reader yet. Drop an .apkg/.csv above or tap Load Starter Deck.</div>';
        return;
      }

      listEl.innerHTML = '';
      for (const d of decks) {
        const row = document.createElement('div');
        row.className = 'file-item';
        row.innerHTML = `
          <div class="file-item-meta">
            <div class="file-item-name"></div>
            <div class="file-item-sub"></div>
          </div>
          <button class="btn btn-sm btn-danger" type="button">Delete</button>
        `;
        row.querySelector('.file-item-name').textContent = d.name;
        row.querySelector('.file-item-sub').textContent = `${d.due || 0} due · ${d.newCount || 0} new · ${d.total || 0} total`;
        row.querySelector('button').addEventListener('click', async () => {
          if (!window.confirm(`Delete deck "${d.name}" from your X3?`)) return;
          const del = await fetch(`/api/anki/deck?id=${encodeURIComponent(d.id)}`, { method: 'DELETE' });
          if (del.ok) {
            showBanner(`Deleted deck "${d.name}"`, 'success');
            refreshAnkiView();
          }
        });
        listEl.appendChild(row);
      }
    } catch (err) {
      listEl.textContent = '';
      const msg = document.createElement('div');
      msg.className = 'muted-center';
      msg.textContent = err.message || 'Error loading decks';
      listEl.appendChild(msg);
    }
  }

  function renderQuickCardDrafts() {
    const box = $('quickCardDraftList');
    const sendBtn = $('sendQuickDeckBtn');
    if (!box) return;
    if (sendBtn) sendBtn.textContent = `Send Deck to X3 (${quickCards.length} cards)`;
    if (quickCards.length === 0) {
      box.innerHTML = '<div class="muted-center" style="padding:10px 0;">No draft cards yet. Add Front & Back above.</div>';
      return;
    }
    box.innerHTML = '';
    quickCards.forEach((c, idx) => {
      const row = document.createElement('div');
      row.className = 'file-item';
      row.innerHTML = `
        <div class="file-item-meta">
          <div class="file-item-name"></div>
          <div class="file-item-sub"></div>
        </div>
        <button class="btn btn-sm" type="button">✕</button>
      `;
      row.querySelector('.file-item-name').textContent = c.f;
      row.querySelector('.file-item-sub').textContent = c.b || '(cloze card)';
      row.querySelector('button').addEventListener('click', () => {
        quickCards.splice(idx, 1);
        saveQuickCards(quickCards);
        renderQuickCardDrafts();
      });
      box.appendChild(row);
    });
  }

  const ankiInput = $('ankiFileInput');
  if (ankiInput) {
    ankiInput.addEventListener('change', async (e) => {
      const file = e.target.files && e.target.files[0];
      e.target.value = '';
      if (!file) return;
      if (!isConnected()) {
        showBanner('Connect to your X3 Hotspot first to upload decks.', 'error');
        return;
      }
      const statusEl = $('ankiImportStatus');
      try {
        if (statusEl) statusEl.textContent = `Unpacking ${file.name} offline…`;
        const decks = await parseAnkiFile(file);
        if (!decks.length) throw new Error('No cards found in file.');
        let totalCards = 0;
        let totalDropped = 0;
        let uploadedDecks = 0;
        for (const deck of decks) {
          if (!confirmDeckOverwriteIfCollision(deck.id, deck.name)) continue;
          if (statusEl) statusEl.textContent = `Uploading "${deck.name}" (${deck.cards.length} cards)…`;
          const resp = await uploadDeckToReader(deck.id, deck.name, deck.cards, (pct) => {
            if (statusEl) statusEl.textContent = `Uploading "${deck.name}" (${pct}%)…`;
          });
          uploadedDecks++;
          totalCards += typeof resp?.total === 'number' ? resp.total : deck.cards.length;
          if (resp?.dropped) totalDropped += resp.dropped;
        }
        if (uploadedDecks === 0) {
          if (statusEl) statusEl.textContent = 'Import cancelled.';
          return;
        }
        if (totalDropped > 0) {
          if (statusEl) {
            statusEl.textContent = `Uploaded ${uploadedDecks} deck(s) (${totalCards} cards; ${totalDropped} skipped).`;
          }
          showBanner(`Imported ${totalCards} cards (${totalDropped} card(s) could not be stored on device).`, 'error');
        } else {
          if (statusEl) statusEl.textContent = `Uploaded ${uploadedDecks} deck(s) (${totalCards} cards)!`;
          showBanner(`Imported ${totalCards} Anki cards to your X3!`, 'success');
        }
        refreshAnkiView();
      } catch (err) {
        if (statusEl) statusEl.textContent = '';
        showBanner(err.message || 'Anki import failed', 'error');
      }
    });
  }

  const starterBtn = $('loadStarterDeckBtn');
  if (starterBtn) {
    starterBtn.addEventListener('click', async () => {
      if (!isConnected()) {
        showBanner('Connect to your X3 Hotspot first.', 'error');
        return;
      }
      try {
        const deck = buildStarterDeck();
        await uploadDeckToReader(deck.id, deck.name, deck.cards);
        showBanner(`Loaded "${deck.name}" (${deck.cards.length} cards) onto your X3!`, 'success');
        refreshAnkiView();
      } catch (err) {
        showBanner(err.message || 'Failed to upload starter deck', 'error');
      }
    });
  }

  const addQuickBtn = $('addQuickCardBtn');
  if (addQuickBtn) {
    addQuickBtn.addEventListener('click', () => {
      const f = ($('quickFrontInput')?.value || '').trim();
      const b = ($('quickBackInput')?.value || '').trim();
      if (!f) {
        showBanner('Enter at least a Front / Question (or {{c1::cloze}} text).', 'error');
        return;
      }
      quickCards.push({ id: quickCards.length + 1, cid: 0, f, b, due: 0, ivl: 0, ease: 250, reps: 0, lapses: 0 });
      saveQuickCards(quickCards);
      if ($('quickFrontInput')) $('quickFrontInput').value = '';
      if ($('quickBackInput')) $('quickBackInput').value = '';
      renderQuickCardDrafts();
    });
  }

  const sendQuickBtn = $('sendQuickDeckBtn');
  if (sendQuickBtn) {
    sendQuickBtn.addEventListener('click', async () => {
      if (!quickCards.length) {
        showBanner('Add at least one card first.', 'error');
        return;
      }
      if (!isConnected()) {
        showBanner('Connect to your X3 Hotspot to upload your deck.', 'error');
        return;
      }
      const deckName = ($('quickDeckNameInput')?.value || '').trim() || 'My Flashcards';
      const deckId = sanitizeDeckId(deckName);
      if (!confirmDeckOverwriteIfCollision(deckId, deckName)) return;
      try {
        const numbered = quickCards.map((c, i) => ({ ...c, id: i + 1 }));
        const resp = await uploadDeckToReader(deckId, deckName, numbered);
        if (resp?.dropped) {
          showBanner(`Sent "${deckName}" (${resp.total} stored, ${resp.dropped} skipped).`, 'error');
        } else {
          showBanner(`Sent "${deckName}" (${numbered.length} cards) to your X3!`, 'success');
        }
        refreshAnkiView();
      } catch (err) {
        showBanner(err.message || 'Upload failed', 'error');
      }
    });
  }

  const saveGoalBtn = $('saveAnkiGoalBtn');
  if (saveGoalBtn) {
    saveGoalBtn.addEventListener('click', async () => {
      const goal = Number($('ankiDailyGoalInput')?.value || 20);
      try {
        const res = await fetch('/api/anki/stats', {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({ dailyGoal: goal }),
        });
        if (!res.ok) throw new Error('Could not save daily goal');
        showBanner(`Daily Anki goal updated to ${goal} cards.`, 'success');
        refreshAnkiView();
      } catch (err) {
        showBanner(err.message || 'Goal update failed', 'error');
      }
    });
  }

  const exportRevBtn = $('exportAnkiReviewsBtn');
  if (exportRevBtn) {
    exportRevBtn.addEventListener('click', async () => {
      try {
        const res = await fetch('/api/anki/reviews');
        const text = await res.text();
        if (!text.trim()) {
          showBanner('No study reviews recorded yet.', 'info');
          return;
        }
        const blob = new Blob([text], { type: 'application/x-ndjson' });
        const a = document.createElement('a');
        a.href = URL.createObjectURL(blob);
        a.download = 'crossdeck-anki-reviews.jsonl';
        a.click();
        URL.revokeObjectURL(a.href);
      } catch (err) {
        showBanner(err.message || 'Export failed', 'error');
      }
    });
  }

  // --- Weather & Sync View ---
  function renderWeatherSummary(boxId, w) {
    const box = $(boxId);
    if (!box) return;
    box.textContent = '';
    if (w && w.enabled === false) {
      const disabled = document.createElement('div');
      disabled.className = 'muted-center';
      disabled.textContent = WEATHER_DISABLED_DEVICE_MSG;
      box.appendChild(disabled);
      return;
    }
    if (!w || !w.days || !w.days.length) {
      const empty = document.createElement('div');
      empty.className = 'muted-center';
      empty.textContent = 'No 14-day forecast cached yet.';
      box.appendChild(empty);
      return;
    }
    const unit = w.unit === 'C' ? '°C' : '°F';
    const envBits = [];
    if (w.aqi != null && Number.isFinite(Number(w.aqi))) envBits.push(`AQI ${w.aqi}`);
    if (w.uvMax != null && Number.isFinite(Number(w.uvMax))) envBits.push(`UV ${w.uvMax}`);
    if (w.pollenLevel && POLLEN_LABELS[w.pollenLevel]) envBits.push(`Pollen ${POLLEN_LABELS[w.pollenLevel]}`);
    const envMeta = envBits.length ? ` · ${envBits.join(' · ')}` : '';

    const title = document.createElement('div');
    title.style.fontWeight = '600';
    title.style.marginBottom = '4px';
    title.textContent = `${w.location || 'Saved Location'} · ${w.currentTemp ?? w.days[0].hi}${unit} ${wmoLabel(w.currentCode ?? w.days[0].c)}`;

    const sub = document.createElement('div');
    sub.className = 'field-sub';
    sub.style.marginBottom = '8px';
    sub.textContent = `${w.days.length}-day cache (fetched ${w.fetchedDay || 'today'})${envMeta}`;

    const tags = document.createElement('div');
    tags.className = 'format-tags';
    for (const d of w.days.slice(0, 5)) {
      const tag = document.createElement('span');
      tag.className = 'format-tag';
      const dayLabel = typeof d.d === 'string' ? d.d.slice(5) : '';
      tag.textContent = `${dayLabel}: ${d.hi}/${d.lo}${unit} ${wmoLabel(d.c)}`;
      tags.appendChild(tag);
    }

    box.appendChild(title);
    box.appendChild(sub);
    box.appendChild(tags);
  }

  async function refreshSyncView() {
    const cached = loadPhoneWeatherCache();
    renderWeatherSummary('phoneWeatherBox', cached);
    if (cached) {
      if ($('weatherCityInput') && !$('weatherCityInput').value) $('weatherCityInput').value = cached.location || '';
      if ($('weatherUnitSelect')) $('weatherUnitSelect').value = cached.unit || 'F';
    }

    if (!isConnected()) {
      renderWeatherSummary('deviceWeatherBox', null);
      return;
    }

    try {
      const [wRes, sRes] = await Promise.all([fetch('/api/weather'), fetch('/api/status')]);
      if (wRes.ok) {
        const devW = await wRes.json();
        renderWeatherSummary('deviceWeatherBox', devW);
        if (devW.location && $('weatherCityInput') && !$('weatherCityInput').value) {
          $('weatherCityInput').value = devW.location;
        }
      }
      if (sRes.ok) {
        const st = await sRes.json();
        const storageEl = $('syncStorageSummary');
        if (storageEl && st.sdTotalBytes) {
          const free = Math.max(0, Number(st.sdTotalBytes) - Number(st.sdUsedBytes || 0));
          storageEl.textContent = `${formatBytesGb(st.sdUsedBytes)} / ${formatBytesGb(st.sdTotalBytes)} used (${formatBytesGb(free)} free)`;
        }
      }
    } catch (_) {}
  }

  const fetchCityBtn = $('fetchWeatherCityBtn');
  if (fetchCityBtn) {
    fetchCityBtn.addEventListener('click', async () => {
      const city = ($('weatherCityInput')?.value || '').trim();
      const unit = $('weatherUnitSelect')?.value || 'F';
      if (!city) {
        showBanner('Enter a city name (e.g. New York or Seattle), or tap Use GPS.', 'error');
        return;
      }
      try {
        showBanner(`Looking up "${city}" & fetching 14-day forecast…`, 'info');
        const geoRes = await fetch(
          `https://geocoding-api.open-meteo.com/v1/search?name=${encodeURIComponent(city)}&count=1&language=en&format=json`
        );
        if (!geoRes.ok) throw new Error('City lookup failed — make sure phone has internet first.');
        const geo = await geoRes.json();
        if (!geo.results || !geo.results.length) throw new Error(`Could not find city "${city}".`);
        const hit = geo.results[0];
        const label = hit.admin1 ? `${hit.name}, ${hit.admin1}` : hit.name;
        const forecast = await fetchOpenMeteo14Day(hit.latitude, hit.longitude, label, unit);
        savePhoneWeatherCache(forecast);
        renderWeatherSummary('phoneWeatherBox', forecast);
        if (isConnected()) {
          await syncClockAndCachedWeather(false);
          refreshSyncView();
        } else {
          showBanner(`Saved 14-day forecast for ${label} on your phone! Connect to X3 Hotspot to auto-push.`, 'success');
        }
      } catch (err) {
        showBanner(err.message || 'Weather fetch failed (phone needs internet while fetching).', 'error');
      }
    });
  }

  const gpsBtn = $('fetchWeatherGpsBtn');
  if (gpsBtn) {
    gpsBtn.addEventListener('click', () => {
      if (!navigator.geolocation) {
        showBanner('GPS geolocation is not available in this browser.', 'error');
        return;
      }
      const unit = $('weatherUnitSelect')?.value || 'F';
      showBanner('Getting GPS coordinates…', 'info');
      navigator.geolocation.getCurrentPosition(
        async (pos) => {
          try {
            const label = ($('weatherCityInput')?.value || '').trim() || 'Local Weather';
            const forecast = await fetchOpenMeteo14Day(pos.coords.latitude, pos.coords.longitude, label, unit);
            savePhoneWeatherCache(forecast);
            renderWeatherSummary('phoneWeatherBox', forecast);
            if (isConnected()) {
              await syncClockAndCachedWeather(false);
              refreshSyncView();
            } else {
              showBanner('Saved 14-day local forecast! Connect to X3 Hotspot to push.', 'success');
            }
          } catch (err) {
            showBanner(err.message || 'Could not fetch Open-Meteo forecast', 'error');
          }
        },
        (err) => showBanner(`GPS error: ${err.message}`, 'error'),
        { timeout: 10000 }
      );
    });
  }

  const pushWeatherBtn = $('pushWeatherClockBtn');
  if (pushWeatherBtn) {
    pushWeatherBtn.addEventListener('click', async () => {
      if (!isConnected()) {
        showBanner('Connect to your X3 Hotspot first.', 'error');
        return;
      }
      const cached = loadPhoneWeatherCache();
      const now = new Date();
      try {
        await fetch('/api/time', {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({ epoch: Math.floor(now.getTime() / 1000), utcOffsetMin: -now.getTimezoneOffset() }),
        });
        if (cached && cached.days && cached.days.length) {
          const res = await fetch('/api/weather', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify(cached),
          });
          if (res.status === 403) {
            showBanner(WEATHER_DISABLED_SYNC_MSG, 'info');
          } else if (!res.ok) {
            throw new Error('Reader rejected weather payload');
          } else {
            showBanner(`Pushed 14-day weather (${cached.location}) & exact clock to X3!`, 'success');
          }
        } else {
          showBanner('Synced exact clock to X3! Fetch a city forecast while online to push weather.', 'success');
        }
        refreshSyncView();
      } catch (err) {
        showBanner(err.message || 'Sync failed', 'error');
      }
    });
  }

  renderQuickCardDrafts();

  return {
    onConnected() {
      if (!autoSyncedOnce) {
        autoSyncedOnce = true;
        syncClockAndCachedWeather(true).then(() => {
          refreshSyncView();
          refreshAnkiView();
        });
      } else {
        refreshSyncView();
        refreshAnkiView();
      }
    },
    refreshAnkiView,
    refreshSyncView,
  };
}
