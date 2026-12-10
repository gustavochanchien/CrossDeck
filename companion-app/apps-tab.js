// CrossInk App Platform & WASM App Installer tab.
// Lets users manage installed native/WASM apps on the X3 and install new .wasm apps over Wi-Fi.

export const MAX_WASM_BYTES = 65536;

export function sanitizeAppId(raw) {
  const s = String(raw || '').toLowerCase();
  let out = '';
  let lastSep = false;
  for (let i = 0; i < s.length; i++) {
    const ch = s[i];
    if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) {
      out += ch;
      lastSep = false;
    } else if (ch === '-' || ch === '_') {
      if (out.length > 0 && !lastSep) {
        out += ch;
        lastSep = true;
      }
    } else if (out.length > 0 && !lastSep) {
      out += '_';
      lastSep = true;
    }
    if (out.length >= 36) break;
  }
  out = out.replace(/[_-]+$/, '');
  return out || 'app';
}

export function isValidWasmBytes(bytes) {
  if (!bytes || bytes.length < 8 || bytes.length > MAX_WASM_BYTES) return false;
  return bytes[0] === 0x00 && bytes[1] === 0x61 && bytes[2] === 0x73 && bytes[3] === 0x6d;
}

export function bytesToBase64(bytes) {
  if (typeof Buffer !== 'undefined' && typeof btoa === 'undefined') {
    return Buffer.from(bytes).toString('base64');
  }
  let bin = '';
  const chunk = 8192;
  for (let i = 0; i < bytes.length; i += chunk) {
    const slice = bytes.subarray(i, Math.min(bytes.length, i + chunk));
    bin += String.fromCharCode(...slice);
  }
  return btoa(bin);
}

export function buildInstallPayload({ id, name, subtitle, author, version, category, wasmBytes, manifest }) {
  if (!isValidWasmBytes(wasmBytes)) {
    throw new Error('Invalid .wasm binary (missing \\0asm magic header or exceeds 64 KB limit).');
  }
  const cleanId = sanitizeAppId(id || (manifest && manifest.id) || name || 'app');
  const cleanName = String(name || (manifest && manifest.name) || cleanId).trim().slice(0, 36) || cleanId;
  const mergedManifest = {
    ...(manifest && typeof manifest === 'object' ? manifest : {}),
    id: cleanId,
    name: cleanName,
    subtitle: String(subtitle || (manifest && manifest.subtitle) || 'WASM App').trim().slice(0, 64),
    author: String(author || (manifest && manifest.author) || '').trim().slice(0, 36),
    version: String(version || (manifest && manifest.version) || '1.0').trim().slice(0, 16),
    category: String(category || (manifest && manifest.category) || 'wasm').toLowerCase(),
    entry: 'app.wasm',
  };
  return {
    id: cleanId,
    name: cleanName,
    subtitle: mergedManifest.subtitle,
    author: mergedManifest.author,
    version: mergedManifest.version,
    category: mergedManifest.category,
    manifest: mergedManifest,
    wasmBase64: bytesToBase64(wasmBytes),
  };
}

function formatKb(bytes) {
  const n = Number(bytes) || 0;
  if (n <= 0) return 'Built-in';
  if (n < 1024) return `${n} B`;
  return `${(n / 1024).toFixed(1)} KB`;
}

export function initAppsTab({ showBanner, isConnected }) {
  const $ = (id) => document.getElementById(id);

  const els = {
    runtimeBadge: $('appsRuntimeBadge'),
    refreshBtn: $('refreshAppsBtn'),
    appsList: $('installedAppsList'),
    wasmFileInput: $('wasmFileInput'),
    manifestFileInput: $('manifestFileInput'),
    wasmFileLabel: $('wasmFileLabel'),
    appIdInput: $('wasmAppIdInput'),
    appNameInput: $('wasmAppNameInput'),
    appSubtitleInput: $('wasmAppSubtitleInput'),
    appAuthorInput: $('wasmAppAuthorInput'),
    appCategorySelect: $('wasmAppCategorySelect'),
    installBtn: $('installWasmAppBtn'),
  };

  let selectedWasmBytes = null;
  let selectedWasmName = '';
  let loadedManifest = null;

  function renderApps(payload) {
    if (!els.appsList) return;
    if (els.runtimeBadge) {
      els.runtimeBadge.textContent = payload.wasmEnabled ? 'WASM Ready' : 'Native Only';
    }
    const apps = Array.isArray(payload.apps) ? payload.apps : [];
    if (!apps.length) {
      els.appsList.innerHTML = '<div class="muted-center">No apps registered on device.</div>';
      return;
    }

    els.appsList.innerHTML = '';
    for (const app of apps) {
      const row = document.createElement('div');
      row.className = 'file-row';

      const main = document.createElement('div');
      main.className = 'file-row-main';
      const title = document.createElement('div');
      title.className = 'file-row-name';
      title.textContent = `${app.pinned ? '★ ' : ''}${app.name}`;
      const sub = document.createElement('div');
      sub.className = 'file-row-sub';
      const srcTag = app.source === 'wasm' ? `WASM · ${formatKb(app.wasmBytes)}` : 'Native';
      const statusTag = app.enabled ? 'Visible' : 'Hidden';
      sub.textContent = `${srcTag} · ${app.category} · ${statusTag}`;
      main.appendChild(title);
      main.appendChild(sub);

      const actions = document.createElement('div');
      actions.style.display = 'flex';
      actions.style.gap = '6px';
      actions.style.flexWrap = 'wrap';

      const pinBtn = document.createElement('button');
      pinBtn.type = 'button';
      pinBtn.className = 'btn btn-sm';
      pinBtn.textContent = app.pinned ? 'Unpin' : 'Pin';
      pinBtn.addEventListener('click', () => updateAppConfig(app.id, { pinned: !app.pinned }));
      actions.appendChild(pinBtn);

      const toggleBtn = document.createElement('button');
      toggleBtn.type = 'button';
      toggleBtn.className = 'btn btn-sm';
      toggleBtn.textContent = app.enabled ? 'Hide' : 'Show';
      toggleBtn.addEventListener('click', () => updateAppConfig(app.id, { enabled: !app.enabled }));
      actions.appendChild(toggleBtn);

      if (app.source === 'wasm') {
        const delBtn = document.createElement('button');
        delBtn.type = 'button';
        delBtn.className = 'btn btn-sm btn-danger';
        delBtn.textContent = 'Remove';
        delBtn.addEventListener('click', async () => {
          if (!window.confirm(`Uninstall WASM app "${app.name}" and its saved data?`)) return;
          try {
            const res = await fetch(`/api/apps?id=${encodeURIComponent(app.id)}`, { method: 'DELETE' });
            const json = await res.json().catch(() => ({}));
            if (!res.ok) throw new Error(json.error || `Delete failed (${res.status})`);
            showBanner(`Removed "${app.name}".`, 'success');
            await refreshAppsView();
          } catch (err) {
            showBanner(err.message || 'Could not remove app', 'error');
          }
        });
        actions.appendChild(delBtn);
      }

      row.appendChild(main);
      row.appendChild(actions);
      els.appsList.appendChild(row);
    }
  }

  async function updateAppConfig(id, patch) {
    try {
      const res = await fetch('/api/apps/config', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ id, ...patch }),
      });
      const json = await res.json().catch(() => ({}));
      if (!res.ok) throw new Error(json.error || `Update failed (${res.status})`);
      await refreshAppsView();
    } catch (err) {
      showBanner(err.message || 'Could not update app setting', 'error');
    }
  }

  async function refreshAppsView() {
    if (!els.appsList) return;
    if (!isConnected()) {
      els.appsList.innerHTML = '<div class="muted-center">Connect to your X3 to view and install apps.</div>';
      return;
    }
    try {
      const res = await fetch('/api/apps', { cache: 'no-store' });
      if (!res.ok) throw new Error(`HTTP ${res.status}`);
      const payload = await res.json();
      renderApps(payload);
    } catch (err) {
      els.appsList.textContent = '';
      const msg = document.createElement('div');
      msg.className = 'muted-center';
      msg.textContent = err.message || 'Could not load apps';
      els.appsList.appendChild(msg);
    }
  }

  if (els.refreshBtn) {
    els.refreshBtn.addEventListener('click', () => refreshAppsView());
  }

  if (els.wasmFileInput) {
    els.wasmFileInput.addEventListener('change', async (e) => {
      const file = e.target.files && e.target.files[0];
      e.target.value = '';
      if (!file) return;
      try {
        const buf = new Uint8Array(await file.arrayBuffer());
        if (!isValidWasmBytes(buf)) {
          throw new Error('File must be a valid .wasm module (\\0asm header) under 64 KB.');
        }
        selectedWasmBytes = buf;
        selectedWasmName = file.name;
        if (els.wasmFileLabel) {
          els.wasmFileLabel.textContent = `${file.name} (${formatKb(buf.length)})`;
        }
        const stem = file.name.replace(/\.wasm$/i, '');
        if (els.appIdInput && !els.appIdInput.value.trim()) {
          els.appIdInput.value = sanitizeAppId(stem);
        }
        if (els.appNameInput && !els.appNameInput.value.trim()) {
          els.appNameInput.value = stem
            .replace(/[_-]+/g, ' ')
            .replace(/\b\w/g, (m) => m.toUpperCase())
            .slice(0, 36);
        }
      } catch (err) {
        selectedWasmBytes = null;
        if (els.wasmFileLabel) els.wasmFileLabel.textContent = '';
        showBanner(err.message || 'Invalid .wasm file', 'error');
      }
    });
  }

  if (els.manifestFileInput) {
    els.manifestFileInput.addEventListener('change', async (e) => {
      const file = e.target.files && e.target.files[0];
      e.target.value = '';
      if (!file) return;
      try {
        const parsed = JSON.parse(await file.text());
        loadedManifest = parsed;
        if (els.appIdInput && parsed.id) els.appIdInput.value = sanitizeAppId(parsed.id);
        if (els.appNameInput && parsed.name) els.appNameInput.value = String(parsed.name).slice(0, 36);
        if (els.appSubtitleInput && parsed.subtitle) els.appSubtitleInput.value = String(parsed.subtitle).slice(0, 64);
        if (els.appAuthorInput && parsed.author) els.appAuthorInput.value = String(parsed.author).slice(0, 36);
        if (els.appCategorySelect && parsed.category) {
          const cat = String(parsed.category).toLowerCase();
          if (['study', 'tools', 'games', 'wasm'].includes(cat)) {
            els.appCategorySelect.value = cat;
          }
        }
        showBanner(`Loaded manifest ${file.name}.`, 'success');
      } catch (_) {
        showBanner('Invalid app.json manifest file.', 'error');
      }
    });
  }

  if (els.installBtn) {
    els.installBtn.addEventListener('click', async () => {
      if (!isConnected()) {
        showBanner('Connect to your X3 first to install apps.', 'error');
        return;
      }
      if (!selectedWasmBytes) {
        showBanner('Pick a .wasm binary file first.', 'error');
        return;
      }
      try {
        const payload = buildInstallPayload({
          id: els.appIdInput ? els.appIdInput.value.trim() : '',
          name: els.appNameInput ? els.appNameInput.value.trim() : selectedWasmName,
          subtitle: els.appSubtitleInput ? els.appSubtitleInput.value.trim() : '',
          author: els.appAuthorInput ? els.appAuthorInput.value.trim() : '',
          category: els.appCategorySelect ? els.appCategorySelect.value : 'wasm',
          wasmBytes: selectedWasmBytes,
          manifest: loadedManifest,
        });
        els.installBtn.disabled = true;
        const res = await fetch('/api/apps/install', {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify(payload),
        });
        const json = await res.json().catch(() => ({}));
        if (!res.ok) throw new Error(json.error || `Install failed (${res.status})`);
        showBanner(
          json.wasmEnabled
            ? `Installed "${json.name}" (${formatKb(json.wasmBytes)}) to Apps Drawer!`
            : `Saved "${json.name}" to SD card (flash X3 WASM firmware to run it).`,
          'success'
        );
        selectedWasmBytes = null;
        loadedManifest = null;
        if (els.wasmFileLabel) els.wasmFileLabel.textContent = '';
        await refreshAppsView();
      } catch (err) {
        showBanner(err.message || 'Install failed', 'error');
      } finally {
        els.installBtn.disabled = false;
      }
    });
  }

  return { refreshAppsView };
}
