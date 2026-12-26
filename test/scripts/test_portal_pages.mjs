// Automated Node regression tests for #77 (web portal path decoding, OPDS/Wi-Fi device index,
// settings save error recovery, and WebSocket START > 512B HTTP fallback).

import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const repoRoot = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "../..");
const filesHtml = fs.readFileSync(path.join(repoRoot, "src/network/html/FilesPage.html"), "utf8");
const settingsHtml = fs.readFileSync(path.join(repoRoot, "src/network/html/SettingsPage.html"), "utf8");

// 1. WEB-02: ?path= must be decoded only once (URLSearchParams already decodes).
assert.ok(
  !filesHtml.includes("decodeURIComponent(new URLSearchParams(window.location.search).get('path')"),
  "FilesPage.html must not double-decode ?path="
);
assert.ok(
  filesHtml.includes("new URLSearchParams(window.location.search).get('path') || '/'"),
  "FilesPage.html must read ?path= directly from URLSearchParams"
);
const p1 = new URLSearchParams("?path=" + encodeURIComponent("/100% Wolf")).get("path");
const p2 = new URLSearchParams("?path=" + encodeURIComponent("/a%41b")).get("path");
assert.equal(p1, "/100% Wolf");
assert.equal(p2, "/a%41b");
console.log("PASS: FilesPage.html single-decodes ?path= (100% Wolf, a%41b)");

// 2. WEB-03: SettingsPage.html uses device-returned net.index / srv.index instead of array position.
assert.ok(
  settingsHtml.includes("typeof net.index === 'number' ? net.index : idx"),
  "renderWifiSection must use net.index"
);
assert.ok(
  settingsHtml.includes("typeof srv.index === 'number' ? srv.index : idx"),
  "renderOpdsSection must use srv.index"
);
console.log("PASS: SettingsPage.html uses device index for Wi-Fi and OPDS cards");

// 3. WEB-04: Save button re-enabled on error, Wi-Fi load failure renders error card.
const saveCatchMatch = settingsHtml.match(/async function saveSettings\(\)[\s\S]*?catch \(e\) \{([\s\S]*?)\}/);
assert.ok(saveCatchMatch && saveCatchMatch[1].includes("btn.disabled = false"), "saveSettings catch must re-enable Save");
assert.ok(
  settingsHtml.includes("Failed to load Wi-Fi networks"),
  "renderWifiSection must surface Wi-Fi load failures"
);
console.log("PASS: SettingsPage.html re-enables Save on error and surfaces Wi-Fi load errors");

// 4. WEB-05: WS START > 512 bytes / Invalid control message falls back to HTTP, partial delete reloads.
assert.ok(filesHtml.includes("wsStartTooLong"), "FilesPage.html must pre-check WS START byte length > 512");
assert.ok(
  filesHtml.includes("error.message === 'Invalid control message'"),
  "FilesPage.html must fall back to HTTP on Invalid control message"
);
const confirmDeleteMatch = filesHtml.match(/function confirmDelete\(\)[\s\S]*?\n  \}/);
assert.ok(
  confirmDeleteMatch && confirmDeleteMatch[0].split("window.location.reload()").length >= 3,
  "confirmDelete must reload on both success and partial failure"
);
console.log("PASS: FilesPage.html handles WS START > 512B fallback and partial-delete reload");
console.log("ALL Portal Page tests PASSED.");
