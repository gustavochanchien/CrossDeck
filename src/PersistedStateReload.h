#pragma once

// Reloads every SD-persisted store (settings, controls, recents, credentials,
// OPDS, LCP) and derived UI state (timezones, I18N, UITheme, plugin events).
// Single canonical owner shared by boot setup() and in-process bulk SD edits
// (such as UsbSerialTransferActivity::onExit()).
// Call under RenderLock after startup.
void reloadPersistedStores(bool reloadAppState);
