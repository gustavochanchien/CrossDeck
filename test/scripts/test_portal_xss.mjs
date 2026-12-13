#!/usr/bin/env node
// Regression tests for device portal and Web Flasher XSS fixes (L-03, WEB-01, WEB-16).

import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import vm from "node:vm";
import { fileURLToPath } from "node:url";

const REPO = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..", "..");
const FILES_PAGE = fs.readFileSync(path.join(REPO, "src", "network", "html", "FilesPage.html"), "utf8");
const OPTIMIZER_JS = fs.readFileSync(path.join(REPO, "src", "network", "html", "js", "epub-optimizer.js"), "utf8");
const FLASHER_JS = fs.readFileSync(path.join(REPO, "flasher", "flasher.js"), "utf8");

// Minimal DOM mock that fails immediately if untrusted HTML is ever pushed to innerHTML.
class MockNode {
  constructor(nodeType, tagName = null) {
    this.nodeType = nodeType;
    this.tagName = tagName;
    this.children = [];
    this.style = {};
    this.className = "";
    this._text = "";
    this._innerHTML = "";
    this.scrollTop = 0;
    this.scrollHeight = 0;
    this.attributes = {};
  }
  appendChild(child) {
    if (child && child.nodeType === 11) {
      for (const c of child.children) this.children.push(c);
      child.children = [];
      return child;
    }
    this.children.push(child);
    return child;
  }
  set textContent(v) {
    this._text = String(v);
    this.children = [];
  }
  get textContent() {
    if (this.children.length === 0) return this._text;
    return this._text + this.children.map((c) => c.textContent).join("");
  }
  set innerHTML(v) {
    const s = String(v);
    // Allow clearing or static lock icon SVG, never untrusted injection payloads.
    if (s !== "" && s !== "<svg>lock</svg>") {
      throw new Error(`Unexpected innerHTML assignment on <${this.tagName}>: ${s}`);
    }
    this._innerHTML = s;
    this.children = [];
  }
  get innerHTML() {
    return this._innerHTML;
  }
}

function collectElements(node, out = []) {
  if (node.nodeType === 1) out.push(node);
  for (const c of node.children) collectElements(c, out);
  return out;
}

function extractFunction(src, name) {
  const marker = `function ${name}(`;
  const start = src.indexOf(marker);
  assert.notEqual(start, -1, `Could not find ${marker} in FilesPage.html`);
  let braceStart = src.indexOf("{", start);
  let depth = 0;
  for (let i = braceStart; i < src.length; i++) {
    const ch = src[i];
    if (ch === "{") depth++;
    else if (ch === "}") {
      depth--;
      if (depth === 0) return src.slice(start, i + 1);
    }
  }
  throw new Error(`Unterminated function ${name}`);
}

const XSS_PAYLOAD = `<img src=x onerror="window.__xss=1">"><svg onload=alert(1)>`;

// 1. Test log(), logRich(), logImage(), logFix(), logSkip(), logError() from FilesPage.html
{
  const logContainer = new MockNode(1, "div");
  const document = {
    createElement: (tag) => new MockNode(1, tag),
    createTextNode: (text) => {
      const n = new MockNode(3, "#text");
      n._text = String(text);
      return n;
    },
    createDocumentFragment: () => new MockNode(11, "#fragment"),
  };

  const fns = [
    extractFunction(FILES_PAGE, "log"),
    extractFunction(FILES_PAGE, "logRich"),
    extractFunction(FILES_PAGE, "logImage"),
    extractFunction(FILES_PAGE, "logFix"),
    extractFunction(FILES_PAGE, "logSkip"),
    extractFunction(FILES_PAGE, "logError"),
  ].join("\n\n");

  const ctx = {
    document,
    logContainer,
    getTimestamp: () => "[00:00.0]",
    formatBytes: (n) => `${n} B`,
    conversionStats: { images: 0, splits: 0, splitParts: 0, fixes: 0, skipped: 0, errors: 0 },
  };
  vm.runInNewContext(fns, ctx);

  ctx.log(XSS_PAYLOAD, "", "INFO");
  ctx.logRich(XSS_PAYLOAD + ".epub", "(123 B)", "", "INFO", true);
  ctx.logFix("SVG cover", XSS_PAYLOAD + ".xhtml");
  ctx.logSkip(XSS_PAYLOAD, XSS_PAYLOAD);
  ctx.logError("Conversion failed: " + XSS_PAYLOAD);
  ctx.logImage(XSS_PAYLOAD + ".png", 100, 100, XSS_PAYLOAD, 2000, 80, 80, 1000, true, 2, [
    { suffix: "_1", width: 80, height: 80, size: 500 },
  ], 1);

  const allNodes = collectElements(logContainer);
  // No injected <img> or <svg> elements should exist anywhere inside logContainer.
  for (const el of allNodes) {
    assert.notEqual(el.tagName, "img", "XSS injected an <img> element into the log!");
    assert.notEqual(el.tagName, "svg", "XSS injected an <svg> element into the log!");
  }
  assert.ok(logContainer.textContent.includes(XSS_PAYLOAD), "Payload must be preserved as literal text");
}

// 2. Test renderImageGrid() from FilesPage.html with crafted image names across all 3 branches
{
  const imageGrid = new MockNode(1, "div");
  const document = {
    createElement: (tag) => new MockNode(1, tag),
    createTextNode: (text) => {
      const n = new MockNode(3, "#text");
      n._text = String(text);
      return n;
    },
    createDocumentFragment: () => new MockNode(11, "#fragment"),
    getElementById: (id) => (id === "imageGrid" ? imageGrid : null),
  };

  const renderFn = extractFunction(FILES_PAGE, "renderImageGrid");
  const ctx = {
    document,
    epubImagesCache: [
      { path: "OEBPS/cover.jpg", name: XSS_PAYLOAD + "_cover.jpg", width: 600, height: 800, dataUrl: "data:image/jpeg;base64,AA", isCover: true, isSeparator: false },
      { path: "OEBPS/sep.png", name: XSS_PAYLOAD + "_sep.png", width: 400, height: 20, dataUrl: "data:image/png;base64,AA", isCover: false, isSeparator: true },
      { path: "OEBPS/ch1.png", name: XSS_PAYLOAD + "_ch1.png", width: 1200, height: 800, dataUrl: "data:image/png;base64,AA", isCover: false, isSeparator: false },
    ],
    imageStates: { "OEBPS/ch1.png": 1 },
    fileIcon: () => "<svg>lock</svg>",
    cycleImageState: () => {},
    HANDEDNESS: "right",
    MAX_HEIGHT: 800,
    MAX_WIDTH: 480,
    OVERLAP_PERCENT: 10,
    ENABLE_AUTO_CROP: false,
  };
  vm.runInNewContext(renderFn, ctx);
  ctx.renderImageGrid();

  assert.equal(imageGrid.children.length, 3);
  for (const item of imageGrid.children) {
    const imgs = collectElements(item).filter((el) => el.tagName === "img");
    assert.equal(imgs.length, 1, "Each image card must contain exactly one controlled <img> element");
    assert.ok(imgs[0].alt.includes(XSS_PAYLOAD), "alt attribute must hold raw filename safely");
    assert.ok(item.textContent.includes(XSS_PAYLOAD), "image-name div must show filename as literal text");
  }
}

// 3. Static guards: epub-optimizer.js must not inject raw HTML tags into log(), and flasher.js must escape asset.name
assert.equal(
  OPTIMIZER_JS.includes("log(`<strong>"),
  false,
  "epub-optimizer.js must not pass HTML markup to log()"
);
assert.equal(
  FLASHER_JS.includes("`<strong>${asset.name}</strong>"),
  false,
  "flasher/flasher.js must escape asset.name before inserting into showStatus HTML (WEB-16)"
);
assert.ok(
  FLASHER_JS.includes("`<strong>${escapeHtml(asset.name)}</strong>"),
  "flasher/flasher.js must use escapeHtml(asset.name)"
);
assert.equal(
  FLASHER_JS.includes('showStatus("error", check.errors.join('),
  false,
  "flasher/flasher.js must escape check.errors before showStatus()"
);

console.log("PortalXssTest PASSED (log/logRich/logImage/logFix/logSkip/logError, renderImageGrid, epub-optimizer, flasher)");
