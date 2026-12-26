// CrossInk Companion Hub Tools:
//   1) To-Do List with offline localStorage + automatic sync on update
//   2) QR Wallet creator + offline Photo QR Cleaner (vendor/jsQR.js + vendor/qrcode.min.js)
//   3) Daily Quotes / Dictionary (/quotes SD folder) multi-file & rotation schedule manager

export const TODO_STORAGE_KEY = 'crossink_todos_v1';
export const TODO_TOMBSTONES_KEY = 'crossink_todo_tombstones_v1';
export const MAX_TODO_ITEMS = 64;
export const MAX_TODO_TEXT_LEN = 120;
export const MAX_TODO_TOMBSTONES = 128;
export const MAX_QR_ITEMS = 40;
export const MAX_QR_PAYLOAD_BYTES = 512;

const utf8Encoder = new TextEncoder();

export function utf8ByteLength(str) {
  return utf8Encoder.encode(String(str || '')).length;
}

function escapeWifiField(raw) {
  return String(raw || '').replace(/([\\;,:""])/g, '\\$1');
}

export function formatWifiQrPayload(ssid, password = '', auth = 'WPA') {
  const sec = !password ? 'nopass' : auth || 'WPA';
  return `WIFI:T:${sec};S:${escapeWifiField(ssid)};P:${escapeWifiField(password)};;`;
}

// Multi-pass offline QR decoder for cleaning up photos/screenshots of messy QR codes.
export function decodeQrFromImageData(rgba, width, height, jsQrFn) {
  if (!rgba || !width || !height || typeof jsQrFn !== 'function') return null;

  // Pass 1: native luminance + attemptBoth (handles inverted / dark-mode screenshots too)
  const hit1 = jsQrFn(rgba, width, height, { inversionAttempts: 'attemptBoth' });
  if (hit1 && hit1.data) return { text: hit1.data, pass: 'direct' };

  // Pass 2: high-contrast grayscale stretch + midpoint binarization for glare/low-contrast photos
  const pxCount = width * height;
  const lum = new Uint8Array(pxCount);
  let minL = 255;
  let maxL = 0;
  let sumL = 0;
  for (let i = 0; i < pxCount; i++) {
    const o = i * 4;
    const g = (rgba[o] * 77 + rgba[o + 1] * 150 + rgba[o + 2] * 29) >> 8;
    lum[i] = g;
    if (g < minL) minL = g;
    if (g > maxL) maxL = g;
    sumL += g;
  }
  const meanL = sumL / Math.max(1, pxCount);
  const threshold = Math.round((minL + maxL) * 0.35 + meanL * 0.3);
  const cleaned = new Uint8ClampedArray(rgba.length);
  for (let i = 0; i < pxCount; i++) {
    const v = lum[i] < threshold ? 0 : 255;
    const o = i * 4;
    cleaned[o] = v;
    cleaned[o + 1] = v;
    cleaned[o + 2] = v;
    cleaned[o + 3] = 255;
  }
  const hit2 = jsQrFn(cleaned, width, height, { inversionAttempts: 'attemptBoth' });
  if (hit2 && hit2.data) return { text: hit2.data, pass: 'cleaned-binarized' };

  return null;
}

export function mergeTodoState(
  { items: localItems = [], deleted: localDeleted = {} } = {},
  { items: remoteItems = [], deleted: remoteDeleted = {} } = {}
) {
  const deleted = {};
  for (const src of [remoteDeleted, localDeleted]) {
    if (!src || typeof src !== 'object') continue;
    for (const [id, rawTs] of Object.entries(src)) {
      const ts = Number(rawTs || 0);
      if (!id || !Number.isFinite(ts) || ts <= 0) continue;
      deleted[id] = Math.max(deleted[id] || 0, ts);
    }
  }

  const byId = new Map();
  const order = [];
  for (const item of [...remoteItems, ...localItems]) {
    if (!item || !item.id || !String(item.text || '').trim()) continue;
    const existing = byId.get(item.id);
    if (!existing) {
      byId.set(item.id, { ...item });
      order.push(item.id);
    } else if (Number(item.updatedAt || 0) >= Number(existing.updatedAt || 0)) {
      byId.set(item.id, { ...item });
    }
  }

  const merged = [];
  for (const id of order) {
    const item = byId.get(id);
    const delTs = deleted[id] || 0;
    if (delTs > 0 && delTs >= Number(item.updatedAt || 0)) continue;
    merged.push(item);
  }
  merged.sort((a, b) => {
    if (Boolean(a.done) !== Boolean(b.done)) return a.done ? 1 : -1;
    if (!a.done && Number(a.priority || 0) !== Number(b.priority || 0)) {
      return Number(b.priority || 0) - Number(a.priority || 0);
    }
    return 0;
  });

  // Bound tombstone map to the newest MAX_TODO_TOMBSTONES entries.
  const delEntries = Object.entries(deleted).sort((a, b) => b[1] - a[1]).slice(0, MAX_TODO_TOMBSTONES);
  const trimmedDeleted = Object.fromEntries(delEntries);

  return { items: merged.slice(0, MAX_TODO_ITEMS), deleted: trimmedDeleted };
}

export function mergeTodoItems(localItems = [], remoteItems = [], localDeleted = {}, remoteDeleted = {}) {
  return mergeTodoState(
    { items: localItems, deleted: localDeleted },
    { items: remoteItems, deleted: remoteDeleted }
  ).items;
}

function loadScriptOnce(src, globalCheck) {
  if (globalCheck()) return Promise.resolve();
  return new Promise((resolve, reject) => {
    const existing = document.querySelector(`script[data-vendor="${src}"]`);
    if (existing) {
      existing.addEventListener('load', () => resolve());
      existing.addEventListener('error', () => reject(new Error(`Failed to load ${src}`)));
      return;
    }
    const s = document.createElement('script');
    s.src = src;
    s.dataset.vendor = src;
    s.onload = () => resolve();
    s.onerror = () => reject(new Error(`Failed to load ${src}`));
    document.head.appendChild(s);
  });
}

function loadLocalTodos() {
  try {
    const raw = localStorage.getItem(TODO_STORAGE_KEY);
    if (!raw) return [];
    const parsed = JSON.parse(raw);
    return Array.isArray(parsed) ? parsed : [];
  } catch (_) {
    return [];
  }
}

function loadLocalTombstones() {
  try {
    const raw = localStorage.getItem(TODO_TOMBSTONES_KEY);
    if (!raw) return {};
    const parsed = JSON.parse(raw);
    return parsed && typeof parsed === 'object' && !Array.isArray(parsed) ? parsed : {};
  } catch (_) {
    return {};
  }
}

function saveLocalTodos(items, tombstones = null) {
  try {
    localStorage.setItem(TODO_STORAGE_KEY, JSON.stringify(items));
    if (tombstones && typeof tombstones === 'object') {
      localStorage.setItem(TODO_TOMBSTONES_KEY, JSON.stringify(tombstones));
    }
    if (typeof window !== 'undefined' && typeof window.dispatchEvent === 'function') {
      window.dispatchEvent(new Event('crossink:todos-updated'));
    }
  } catch (_) {}
}

export function initHubTools({ showBanner, isConnected, uploadFile }) {
  const $ = (id) => document.getElementById(id);

  // =========================================================================
  // 1. To-Do List (Offline-first + Sync on Update)
  // =========================================================================
  let todos = loadLocalTodos();
  let todoTombstones = loadLocalTombstones();

  function renderTodoList() {
    const listEl = $('todoListBox');
    const chipEl = $('todoSummaryChip');
    if (!listEl) return;
    const open = todos.filter((t) => !t.done).length;
    const done = todos.length - open;
    if (chipEl) chipEl.textContent = `${open} open · ${done} done`;

    if (!todos.length) {
      listEl.innerHTML = '<div class="muted-center">No tasks yet. Add one above — syncs automatically on update!</div>';
      return;
    }

    listEl.innerHTML = '';
    for (const item of todos) {
      const row = document.createElement('div');
      row.className = 'file-row';

      const main = document.createElement('div');
      main.className = 'file-row-main';
      main.style.cursor = 'pointer';
      const title = document.createElement('div');
      title.className = 'file-row-name';
      title.textContent = `${item.done ? '☑ ' : '☐ '}${item.priority && !item.done ? '★ ' : ''}${item.text}`;
      if (item.done) title.style.textDecoration = 'line-through';
      main.appendChild(title);
      main.addEventListener('click', () => {
        item.done = !item.done;
        item.updatedAt = Math.floor(Date.now() / 1000);
        commitTodoUpdate(false);
      });

      const actions = document.createElement('div');
      actions.style.display = 'flex';
      actions.style.gap = '6px';

      const starBtn = document.createElement('button');
      starBtn.type = 'button';
      starBtn.className = 'btn btn-sm';
      starBtn.textContent = item.priority ? '★' : '☆';
      starBtn.title = 'Toggle priority';
      starBtn.addEventListener('click', () => {
        item.priority = item.priority ? 0 : 1;
        item.updatedAt = Math.floor(Date.now() / 1000);
        commitTodoUpdate(false);
      });
      actions.appendChild(starBtn);

      const delBtn = document.createElement('button');
      delBtn.type = 'button';
      delBtn.className = 'btn btn-sm btn-danger';
      delBtn.textContent = '×';
      delBtn.title = 'Delete task';
      delBtn.addEventListener('click', () => {
        const now = Math.floor(Date.now() / 1000);
        todoTombstones[item.id] = Math.max(now, Number(item.updatedAt || 0) + 1);
        todos = todos.filter((t) => t.id !== item.id);
        commitTodoUpdate(true);
      });
      actions.appendChild(delBtn);

      row.appendChild(main);
      row.appendChild(actions);
      listEl.appendChild(row);
    }
  }

  async function commitTodoUpdate(replaceAll) {
    const merged = mergeTodoState({ items: todos, deleted: todoTombstones }, {});
    todos = merged.items;
    todoTombstones = merged.deleted;
    saveLocalTodos(todos, todoTombstones);
    renderTodoList();

    if (!isConnected()) return;
    try {
      const res = await fetch('/api/todos', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
          replace: Boolean(replaceAll),
          updatedAt: Math.floor(Date.now() / 1000),
          items: todos,
          deleted: todoTombstones,
        }),
      });
      if (res.ok) {
        const data = await res.json();
        if (Array.isArray(data.items)) {
          todos = data.items;
          if (data.deleted && typeof data.deleted === 'object') {
            todoTombstones = data.deleted;
          }
          saveLocalTodos(todos, todoTombstones);
          renderTodoList();
        }
      } else {
        const errJson = await res.json().catch(() => ({}));
        showBanner(errJson.error || `Could not sync to-dos (HTTP ${res.status})`, 'error');
      }
    } catch (_) {
      // Offline edit already saved to localStorage; will sync on reconnect.
    }
  }

  async function syncTodosWithDevice() {
    todos = loadLocalTodos();
    todoTombstones = loadLocalTombstones();
    renderTodoList();
    if (!isConnected()) return;
    try {
      const res = await fetch('/api/todos', { cache: 'no-store' });
      if (!res.ok) return;
      const remote = await res.json();
      const remoteItems = Array.isArray(remote.items) ? remote.items : [];
      const remoteDeleted = remote.deleted && typeof remote.deleted === 'object' ? remote.deleted : {};
      const merged = mergeTodoState(
        { items: todos, deleted: todoTombstones },
        { items: remoteItems, deleted: remoteDeleted }
      );
      const changed =
        JSON.stringify(merged.items) !== JSON.stringify(remoteItems) ||
        JSON.stringify(merged.deleted) !== JSON.stringify(remoteDeleted);
      todos = merged.items;
      todoTombstones = merged.deleted;
      saveLocalTodos(todos, todoTombstones);
      renderTodoList();
      if (changed) {
        await fetch('/api/todos', {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({
            replace: false,
            updatedAt: Math.floor(Date.now() / 1000),
            items: todos,
            deleted: todoTombstones,
          }),
        });
      }
    } catch (_) {}
  }

  const addTodoForm = () => {
    const input = $('todoTextInput');
    const prioCb = $('todoPriorityInput');
    const text = (input && input.value ? input.value : '').trim();
    if (!text) return;
    if (todos.length >= MAX_TODO_ITEMS) {
      showBanner(`To-do list is full (max ${MAX_TODO_ITEMS} items). Delete or clear completed tasks first.`, 'error');
      return;
    }
    const now = Math.floor(Date.now() / 1000);
    todos.push({
      id: `t_${now}_${Math.random().toString(36).slice(2, 7)}`,
      text: text.slice(0, MAX_TODO_TEXT_LEN),
      done: false,
      priority: prioCb && prioCb.checked ? 1 : 0,
      updatedAt: now,
    });
    if (input) input.value = '';
    if (prioCb) prioCb.checked = false;
    commitTodoUpdate(false);
  };

  if ($('addTodoBtn')) $('addTodoBtn').addEventListener('click', addTodoForm);
  if ($('todoTextInput')) {
    $('todoTextInput').addEventListener('keydown', (e) => {
      if (e.key === 'Enter') {
        e.preventDefault();
        addTodoForm();
      }
    });
  }
  if ($('clearDoneTodosBtn')) {
    $('clearDoneTodosBtn').addEventListener('click', () => {
      const now = Math.floor(Date.now() / 1000);
      for (const t of todos) {
        if (t.done) {
          todoTombstones[t.id] = Math.max(now, Number(t.updatedAt || 0) + 1);
        }
      }
      todos = todos.filter((t) => !t.done);
      commitTodoUpdate(true);
    });
  }

  // =========================================================================
  // 2. QR Wallet Creator & Offline Photo QR Cleaner
  // =========================================================================
  async function drawCleanQrPreview(payloadText) {
    const canvas = $('qrPreviewCanvas');
    const wrap = $('qrPreviewWrap');
    if (!canvas || !wrap) return;
    if (!payloadText) {
      wrap.classList.add('hidden');
      return;
    }
    try {
      await loadScriptOnce('/app/vendor/qrcode.min.js', () => typeof window.qrcode === 'function');
      const qr = window.qrcode(0, 'M');
      qr.addData(payloadText);
      qr.make();
      const count = qr.getModuleCount();
      const scale = Math.max(3, Math.floor(200 / (count + 8)));
      const size = (count + 8) * scale;
      canvas.width = size;
      canvas.height = size;
      const ctx = canvas.getContext('2d');
      ctx.fillStyle = '#ffffff';
      ctx.fillRect(0, 0, size, size);
      ctx.fillStyle = '#000000';
      for (let r = 0; r < count; r++) {
        for (let c = 0; c < count; c++) {
          if (qr.isDark(r, c)) {
            ctx.fillRect((c + 4) * scale, (r + 4) * scale, scale, scale);
          }
        }
      }
      wrap.classList.remove('hidden');
    } catch (_) {
      wrap.classList.add('hidden');
    }
  }

  function currentQrPayload() {
    const mode = $('qrModeSelect') ? $('qrModeSelect').value : 'link';
    if (mode === 'wifi') {
      const ssid = ($('qrWifiSsidInput')?.value || '').trim();
      const pass = $('qrWifiPassInput')?.value || '';
      return ssid ? formatWifiQrPayload(ssid, pass, 'WPA') : '';
    }
    return ($('qrPayloadInput')?.value || '').trim();
  }

  const syncQrModeFields = () => {
    const mode = $('qrModeSelect') ? $('qrModeSelect').value : 'link';
    const wifiFields = $('qrWifiFields');
    const textFields = $('qrTextFields');
    if (wifiFields) wifiFields.classList.toggle('hidden', mode !== 'wifi');
    if (textFields) textFields.classList.toggle('hidden', mode === 'wifi');
    drawCleanQrPreview(currentQrPayload());
  };

  if ($('qrModeSelect')) $('qrModeSelect').addEventListener('change', syncQrModeFields);
  if ($('qrPayloadInput')) $('qrPayloadInput').addEventListener('input', () => drawCleanQrPreview(currentQrPayload()));
  if ($('qrWifiSsidInput')) $('qrWifiSsidInput').addEventListener('input', () => drawCleanQrPreview(currentQrPayload()));
  if ($('qrWifiPassInput')) $('qrWifiPassInput').addEventListener('input', () => drawCleanQrPreview(currentQrPayload()));

  // Photo QR Cleaner: pick a photo/screenshot of a messy QR code -> decode offline via jsQR -> clean 1-bit QR!
  if ($('qrPhotoInput')) {
    $('qrPhotoInput').addEventListener('change', async (e) => {
      const file = e.target.files && e.target.files[0];
      e.target.value = '';
      if (!file) return;
      const statusEl = $('qrPhotoStatus');
      if (statusEl) statusEl.textContent = 'Scanning photo for QR code…';
      try {
        await loadScriptOnce('/app/vendor/jsQR.js', () => typeof window.jsQR === 'function');
        const imgUrl = URL.createObjectURL(file);
        const img = await new Promise((resolve, reject) => {
          const el = new Image();
          el.onload = () => resolve(el);
          el.onerror = () => reject(new Error('Could not decode image'));
          el.src = imgUrl;
        });
        URL.revokeObjectURL(imgUrl);

        // Try up to 1200px wide for fast accurate decoding on mobile
        const maxDim = 1200;
        const scale = Math.min(1, maxDim / Math.max(img.naturalWidth || 1, img.naturalHeight || 1));
        const w = Math.max(1, Math.round((img.naturalWidth || 1) * scale));
        const h = Math.max(1, Math.round((img.naturalHeight || 1) * scale));
        const off = document.createElement('canvas');
        off.width = w;
        off.height = h;
        const ctx = off.getContext('2d');
        ctx.drawImage(img, 0, 0, w, h);
        const imgData = ctx.getImageData(0, 0, w, h);

        const decoded = decodeQrFromImageData(imgData.data, w, h, window.jsQR);
        if (!decoded) {
          throw new Error('No QR code detected in photo. Try cropping closer to the QR code.');
        }
        if ($('qrModeSelect')) $('qrModeSelect').value = 'link';
        syncQrModeFields();
        if ($('qrPayloadInput')) $('qrPayloadInput').value = decoded.text;
        if ($('qrLabelInput') && !$('qrLabelInput').value.trim()) {
          $('qrLabelInput').value = file.name.replace(/\.[^.]+$/, '').slice(0, 36);
        }
        await drawCleanQrPreview(decoded.text);
        if (statusEl) statusEl.textContent = `Cleaned QR (${decoded.pass}): ${decoded.text.slice(0, 72)}`;
        showBanner('QR code extracted & cleaned! Tap Save to X3 QR Wallet.', 'success');
      } catch (err) {
        if (statusEl) statusEl.textContent = err.message || 'QR scan failed';
        showBanner(err.message || 'Could not scan QR from photo', 'error');
      }
    });
  }

  async function refreshQrWallet() {
    const listEl = $('qrWalletList');
    if (!listEl) return;
    if (!isConnected()) {
      listEl.innerHTML = '<div class="muted-center">Connect to your X3 to view saved QR codes.</div>';
      return;
    }
    try {
      const res = await fetch('/api/qr', { cache: 'no-store' });
      if (!res.ok) throw new Error(`HTTP ${res.status}`);
      const data = await res.json();
      const items = Array.isArray(data.items) ? data.items : [];
      if (!items.length) {
        listEl.innerHTML = '<div class="muted-center">No QR codes saved on your X3 yet.</div>';
        return;
      }
      listEl.innerHTML = '';
      for (const item of items) {
        const row = document.createElement('div');
        row.className = 'file-row';
        const main = document.createElement('div');
        main.className = 'file-row-main';
        const nm = document.createElement('div');
        nm.className = 'file-row-name';
        nm.textContent = `${item.pinned ? '★ ' : ''}${item.label}`;
        const sub = document.createElement('div');
        sub.className = 'file-row-sub';
        sub.textContent = `${item.category} · ${item.payload.slice(0, 64)}`;
        main.appendChild(nm);
        main.appendChild(sub);

        const delBtn = document.createElement('button');
        delBtn.type = 'button';
        delBtn.className = 'btn btn-sm btn-danger';
        delBtn.textContent = 'Delete';
        delBtn.addEventListener('click', async () => {
          try {
            const delRes = await fetch(`/api/qr?id=${encodeURIComponent(item.id)}`, { method: 'DELETE' });
            if (!delRes.ok) {
              const errJson = await delRes.json().catch(() => ({}));
              throw new Error(errJson.error || `Delete failed (HTTP ${delRes.status})`);
            }
            refreshQrWallet();
          } catch (err) {
            showBanner(err.message || 'Could not delete QR code', 'error');
          }
        });
        row.appendChild(main);
        row.appendChild(delBtn);
        listEl.appendChild(row);
      }
    } catch (err) {
      listEl.textContent = '';
      const msg = document.createElement('div');
      msg.className = 'muted-center';
      msg.textContent = err.message || 'Could not load QR Wallet';
      listEl.appendChild(msg);
    }
  }

  if ($('saveQrBtn')) {
    $('saveQrBtn').addEventListener('click', async () => {
      if (!isConnected()) {
        showBanner('Connect to your X3 Hotspot to save QR codes.', 'error');
        return;
      }
      const mode = $('qrModeSelect') ? $('qrModeSelect').value : 'link';
      const payload = currentQrPayload();
      const label =
        ($('qrLabelInput')?.value || '').trim() ||
        (mode === 'wifi' ? `Wi-Fi: ${($('qrWifiSsidInput')?.value || '').trim()}` : 'Saved QR');
      if (!payload) {
        showBanner('Enter a link/text, Wi-Fi SSID, or scan a QR photo first.', 'error');
        return;
      }
      if (utf8ByteLength(payload) > MAX_QR_PAYLOAD_BYTES) {
        showBanner(`QR payload is too long (${utf8ByteLength(payload)} B; max ${MAX_QR_PAYLOAD_BYTES} B).`, 'error');
        return;
      }
      try {
        const res = await fetch('/api/qr', {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({ label, category: mode, payload }),
        });
        const json = await res.json().catch(() => ({}));
        if (!res.ok) throw new Error(json.error || `Save failed (${res.status})`);
        showBanner(`Saved "${json.label}" to X3 QR Wallet!`, 'success');
        refreshQrWallet();
      } catch (err) {
        showBanner(err.message || 'Could not save QR code', 'error');
      }
    });
  }

  // =========================================================================
  // 3. Daily Quotes / Dictionary (/quotes SD Folder)
  // =========================================================================
  let quoteFilesState = [];

  function renderQuotesPanel(data) {
    const previewEl = $('quotesCurrentBox');
    const filesEl = $('quotesFilesList');
    const cadSel = $('quotesCadenceSelect');
    const sleepCb = $('quotesShowOnSleepInput');

    if (cadSel && data.cadence) cadSel.value = data.cadence;
    if (sleepCb && typeof data.showOnSleep === 'boolean') sleepCb.checked = data.showOnSleep;

    if (previewEl) {
      const cur = data.current;
      if (cur && cur.valid) {
        previewEl.innerHTML = '';
        const src = document.createElement('div');
        src.className = 'field-sub';
        src.textContent = `${cur.sourceLabel} · #${(cur.index || 0) + 1}/${cur.totalEntries || 1}`;
        previewEl.appendChild(src);
        if (cur.title) {
          const t = document.createElement('div');
          t.style.fontWeight = '700';
          t.style.marginTop = '4px';
          t.textContent = cur.title;
          previewEl.appendChild(t);
        }
        const b = document.createElement('div');
        b.style.marginTop = '4px';
        b.textContent = cur.body;
        previewEl.appendChild(b);
        if (cur.attribution) {
          const a = document.createElement('div');
          a.className = 'field-sub';
          a.style.marginTop = '4px';
          a.textContent = `— ${cur.attribution}`;
          previewEl.appendChild(a);
        }
      } else {
        previewEl.innerHTML = '<div class="muted-center">Enable at least one file in /quotes/ below.</div>';
      }
    }

    if (filesEl) {
      quoteFilesState = Array.isArray(data.files) ? data.files.map((f) => ({ ...f })) : [];
      if (!quoteFilesState.length) {
        filesEl.innerHTML = '<div class="muted-center">No files in /quotes/ yet.</div>';
        return;
      }
      filesEl.innerHTML = '';
      for (const f of quoteFilesState) {
        const row = document.createElement('label');
        row.className = 'file-row';
        row.style.cursor = 'pointer';

        const cb = document.createElement('input');
        cb.type = 'checkbox';
        cb.checked = Boolean(f.enabled);
        cb.style.width = '18px';
        cb.style.height = '18px';
        cb.addEventListener('change', () => {
          f.enabled = cb.checked;
          saveQuotesConfig();
        });

        const main = document.createElement('div');
        main.className = 'file-row-main';
        const nm = document.createElement('div');
        nm.className = 'file-row-name';
        nm.textContent = f.label;
        const sub = document.createElement('div');
        sub.className = 'file-row-sub';
        sub.textContent = `/quotes/${f.fileName} · ${f.entryCount} entries`;
        main.appendChild(nm);
        main.appendChild(sub);

        row.appendChild(cb);
        row.appendChild(main);
        filesEl.appendChild(row);
      }
    }
  }

  async function refreshQuotesView() {
    if (!isConnected()) {
      const box = $('quotesCurrentBox');
      if (box) box.innerHTML = '<div class="muted-center">Connect to your X3 to choose /quotes files & schedule.</div>';
      return;
    }
    try {
      const res = await fetch('/api/quotes', { cache: 'no-store' });
      if (!res.ok) throw new Error(`HTTP ${res.status}`);
      renderQuotesPanel(await res.json());
    } catch (err) {
      const box = $('quotesCurrentBox');
      if (box) {
        box.textContent = '';
        const msg = document.createElement('div');
        msg.className = 'muted-center';
        msg.textContent = err.message || 'Could not load /quotes files';
        box.appendChild(msg);
      }
    }
  }

  async function saveQuotesConfig() {
    if (!isConnected()) return;
    try {
      const res = await fetch('/api/quotes/config', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
          cadence: $('quotesCadenceSelect')?.value || 'Daily',
          showOnSleep: $('quotesShowOnSleepInput') ? $('quotesShowOnSleepInput').checked : true,
          enabledFiles: quoteFilesState.filter((f) => f.enabled).map((f) => f.fileName),
        }),
      });
      if (res.ok) renderQuotesPanel(await res.json());
    } catch (err) {
      showBanner(err.message || 'Could not update quote settings', 'error');
    }
  }

  if ($('quotesCadenceSelect')) $('quotesCadenceSelect').addEventListener('change', saveQuotesConfig);
  if ($('quotesShowOnSleepInput')) $('quotesShowOnSleepInput').addEventListener('change', saveQuotesConfig);
  if ($('quotesNextBtn')) {
    $('quotesNextBtn').addEventListener('click', async () => {
      if (!isConnected()) return;
      try {
        const res = await fetch('/api/quotes/next', { method: 'POST' });
        if (!res.ok) throw new Error(`Could not advance quote (HTTP ${res.status})`);
        renderQuotesPanel(await res.json());
      } catch (err) {
        showBanner(err.message || 'Could not advance quote', 'error');
      }
    });
  }
  if ($('quotesUploadInput') && typeof uploadFile === 'function') {
    $('quotesUploadInput').addEventListener('change', async (e) => {
      const file = e.target.files && e.target.files[0];
      e.target.value = '';
      if (!file) return;
      if (!isConnected()) {
        showBanner('Connect to your X3 first to upload to /quotes.', 'error');
        return;
      }
      try {
        const bytes = new Uint8Array(await file.arrayBuffer());
        await uploadFile(bytes, file.name, '/quotes');
        showBanner(`Uploaded ${file.name} to /quotes!`, 'success');
        await refreshQuotesView();
      } catch (err) {
        showBanner(err.message || 'Upload to /quotes failed', 'error');
      }
    });
  }

  renderTodoList();

  return {
    onConnected() {
      syncTodosWithDevice();
    },
    refreshToolsView() {
      syncTodosWithDevice();
      refreshQrWallet();
      refreshQuotesView();
    },
  };
}
