#include "FreeBooksActivity.h"

#include "util/CompactSort.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <BlePageTurner.h>
#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <LibraryBuilder.h>
#include <Logging.h>
#include <Memory.h>
#include <PersistableStore.h>
#include <WiFi.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "CrossPointState.h"
#include "ListScrollHelper.h"
#include "SilentRestart.h"
#include "WifiCredentialStore.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/EfficientUi.h"
#include "util/TaskWatchdog.h"

namespace apps {

namespace {

constexpr const char* kFreeBooksDir = "/.crossink/freebooks";
constexpr const char* kConfigPath = "/.crossink/freebooks/config.json";
constexpr const char* kConfigTmpPath = "/.crossink/freebooks/config.json.tmp";
constexpr const char* kConfigBakPath = "/.crossink/freebooks/config.json.bak";
constexpr const char* kStarredPath = "/.crossink/freebooks/starred.json";
constexpr const char* kStarredTmpPath = "/.crossink/freebooks/starred.json.tmp";
constexpr const char* kStarredBakPath = "/.crossink/freebooks/starred.json.bak";
constexpr const char* kBooksRootDir = "/Books/FreeBooks";

constexpr int kOuterX = 34;
constexpr int kHomeCardCount = 6;
constexpr size_t kMaxStarredBooks = 48;
constexpr size_t kMaxDownloadedScan = 256;
constexpr size_t kMaxConfigBytes = 2048;
constexpr size_t kMaxStarredBytes = 16384;
constexpr unsigned long kWifiReconnectTimeoutMs = 15000;

bool endsWithIgnoreCase(const std::string& s, const char* suffix) {
  const size_t slen = std::strlen(suffix);
  if (s.size() < slen) return false;
  const size_t off = s.size() - slen;
  for (size_t i = 0; i < slen; ++i) {
    char a = s[off + i];
    char b = suffix[i];
    if (a >= 'A' && a <= 'Z') a = static_cast<char>(a + 32);
    if (b >= 'A' && b <= 'Z') b = static_cast<char>(b + 32);
    if (a != b) return false;
  }
  return true;
}

std::string stripSuffixIgnoreCase(const std::string& s, const char* suffix) {
  const size_t slen = std::strlen(suffix);
  if (endsWithIgnoreCase(s, suffix)) {
    return s.substr(0, s.size() - slen);
  }
  return s;
}

std::string formatSpeed(uint64_t bytesPerSec) {
  char buf[24];
  if (bytesPerSec >= 1024ULL * 1024ULL) {
    std::snprintf(buf, sizeof(buf), "%.1f MB/s", static_cast<double>(bytesPerSec) / (1024.0 * 1024.0));
  } else if (bytesPerSec >= 1024ULL) {
    std::snprintf(buf, sizeof(buf), "%u KB/s", static_cast<unsigned>(bytesPerSec / 1024ULL));
  } else {
    std::snprintf(buf, sizeof(buf), "%u B/s", static_cast<unsigned>(bytesPerSec));
  }
  return buf;
}

std::string formatEta(uint64_t seconds) {
  char buf[24];
  if (seconds >= 3600ULL) {
    std::snprintf(buf, sizeof(buf), "%uh %um", static_cast<unsigned>(seconds / 3600ULL),
                  static_cast<unsigned>((seconds % 3600ULL) / 60ULL));
  } else if (seconds >= 60ULL) {
    std::snprintf(buf, sizeof(buf), "%um %us", static_cast<unsigned>(seconds / 60ULL),
                  static_cast<unsigned>(seconds % 60ULL));
  } else {
    std::snprintf(buf, sizeof(buf), "%us", static_cast<unsigned>(seconds));
  }
  return buf;
}

std::string formatBookMetaLine(const freebooks::BookSummary& b) {
  std::string out;
  if (!b.author.empty()) {
    out = b.author;
  } else {
    out = freebooks::sourceName(b.source);
  }
  if (b.year > 0) {
    out += " · " + std::to_string(b.year);
  }
  if (!b.author.empty()) {
    out += " · ";
    out += freebooks::sourceName(b.source);
  }
  if (b.downloads > 0) {
    out += " · " + freebooks::formatDownloadCount(b.downloads) + " dl";
  }
  return out;
}

// ---------------------------------------------------------------------------
// Crisp 1-bit e-ink monochrome vector icons (pixel-aligned, polarity-aware)
// ---------------------------------------------------------------------------
enum class FreeBooksGlyph : uint8_t {
  SEARCH = 0,
  CHARTS,
  CATEGORIES,
  STARRED,
  DOWNLOADS,
  SOURCE,
  RECENT,
  CANON,
  SHORT_READS,
  CHECK,
  ALERT,
};

void drawGlyphIcon(const GfxRenderer& renderer, FreeBooksGlyph glyph, int x, int y, int size, bool fg) {
  const int r = efficientui::radius(size >= 40 ? 8 : 6);
  // Subtle framed icon tile (hollow outline keeps pixel flips minimal on e-ink)
  if (r > 0) {
    renderer.drawRoundedRect(x, y, size, size, 1, r, fg);
  } else {
    renderer.drawRect(x, y, size, size, 1, fg);
  }

  const int cx = x + size / 2;
  const int cy = y + size / 2;

  switch (glyph) {
    case FreeBooksGlyph::SEARCH: {
      // Magnifying glass lens + diagonal handle
      const int lens = (size >= 40) ? 16 : 12;
      const int lx = x + (size >= 40 ? 9 : 7);
      const int ly = y + (size >= 40 ? 9 : 7);
      renderer.drawRoundedRect(lx, ly, lens, lens, 2, lens / 2, fg);
      renderer.drawLine(lx + lens - 2, ly + lens - 2, x + size - 7, y + size - 7, 2, fg);
      break;
    }
    case FreeBooksGlyph::CHARTS: {
      // Three ascending bar-chart columns + baseline
      const int base = y + size - 7;
      renderer.drawLine(x + 6, base, x + size - 6, base, 1, fg);
      renderer.fillRect(x + 8, base - 7, 4, 6, fg);
      renderer.fillRect(cx - 2, base - 12, 4, 11, fg);
      renderer.fillRect(x + size - 12, base - 17, 4, 16, fg);
      break;
    }
    case FreeBooksGlyph::CATEGORIES: {
      // Clean 2x2 shelf grid
      const int cell = (size >= 40) ? 10 : 7;
      const int gap = 3;
      const int gx = cx - cell - gap / 2;
      const int gy = cy - cell - gap / 2;
      renderer.fillRect(gx, gy, cell, cell, fg);
      renderer.drawRect(gx + cell + gap, gy, cell, cell, 2, fg);
      renderer.drawRect(gx, gy + cell + gap, cell, cell, 2, fg);
      renderer.fillRect(gx + cell + gap, gy + cell + gap, cell, cell, fg);
      break;
    }
    case FreeBooksGlyph::STARRED: {
      // Bookmark ribbon with clean V-notch
      const int bw = (size >= 40) ? 16 : 12;
      const int bh = (size >= 40) ? 24 : 18;
      const int bx = cx - bw / 2;
      const int by = cy - bh / 2;
      renderer.fillRect(bx, by, bw, bh, fg);
      const int notchRows = (size >= 40) ? 6 : 5;
      for (int row = 0; row < notchRows; ++row) {
        const int span = row * 2 + 2;
        renderer.fillRect(cx - span / 2, by + bh - 1 - (notchRows - 1 - row), span, 1, !fg);
      }
      break;
    }
    case FreeBooksGlyph::DOWNLOADS: {
      // Downward arrow + crisp SD tray
      const int top = y + (size >= 40 ? 8 : 6);
      const int tipY = y + size - (size >= 40 ? 14 : 11);
      const int wing = (size >= 40) ? 7 : 5;
      renderer.drawLine(cx, top, cx, tipY, 2, fg);
      renderer.drawLine(cx - wing, tipY - wing, cx, tipY, 2, fg);
      renderer.drawLine(cx + wing, tipY - wing, cx, tipY, 2, fg);
      const int trayY = y + size - 7;
      renderer.drawLine(x + 7, trayY, x + size - 7, trayY, 2, fg);
      renderer.drawLine(x + 7, trayY - 4, x + 7, trayY, 2, fg);
      renderer.drawLine(x + size - 7, trayY - 4, x + size - 7, trayY, 2, fg);
      break;
    }
    case FreeBooksGlyph::SOURCE: {
      // Stacked catalog layers (3 horizontal shelves)
      const int pad = (size >= 40) ? 9 : 7;
      const int w = size - pad * 2;
      renderer.drawRect(x + pad, y + pad, w, 5, 1, fg);
      renderer.fillRect(x + pad, cy - 2, w, 4, fg);
      renderer.drawRect(x + pad, y + size - pad - 5, w, 5, 1, fg);
      break;
    }
    case FreeBooksGlyph::RECENT: {
      // Crisp '+' new-additions badge
      const int arm = (size >= 40) ? 9 : 7;
      renderer.drawLine(cx - arm, cy, cx + arm, cy, 2, fg);
      renderer.drawLine(cx, cy - arm, cx, cy + arm, 2, fg);
      break;
    }
    case FreeBooksGlyph::CANON: {
      // Open classic book spine + pages
      const int pad = 6;
      const int w = size - pad * 2;
      const int h = size - pad * 2 - 2;
      renderer.drawRect(x + pad, y + pad + 1, w, h, 2, fg);
      renderer.drawLine(cx, y + pad + 1, cx, y + pad + h, 2, fg);
      renderer.drawLine(x + pad + 3, cy - 2, cx - 3, cy - 2, 1, fg);
      renderer.drawLine(x + pad + 3, cy + 2, cx - 3, cy + 2, 1, fg);
      renderer.drawLine(cx + 3, cy - 2, x + pad + w - 3, cy - 2, 1, fg);
      renderer.drawLine(cx + 3, cy + 2, x + pad + w - 3, cy + 2, 1, fg);
      break;
    }
    case FreeBooksGlyph::SHORT_READS: {
      // Clean 3-line short page emblem
      const int pad = 7;
      renderer.drawLine(x + pad, y + 9, x + size - pad, y + 9, 2, fg);
      renderer.drawLine(x + pad, cy, x + size - pad, cy, 2, fg);
      renderer.drawLine(x + pad, y + size - 9, cx + 2, y + size - 9, 2, fg);
      break;
    }
    case FreeBooksGlyph::CHECK: {
      // Bold confirmation checkmark
      renderer.drawLine(x + 11, cy + 1, cx - 2, y + size - 12, 3, fg);
      renderer.drawLine(cx - 2, y + size - 12, x + size - 10, y + 12, 3, fg);
      break;
    }
    case FreeBooksGlyph::ALERT: {
      // Crisp exclamation mark
      renderer.fillRect(cx - 2, y + 9, 4, size - 23, fg);
      renderer.fillRect(cx - 2, y + size - 11, 4, 4, fg);
      break;
    }
  }
}

void drawChevronTriangle(const GfxRenderer& renderer, int cx, int cy, bool down) {
  // Crisp geometric triangle independent of font glyph coverage
  const int xs[3] = {cx - 4, cx + 4, cx};
  const int ys[3] = {down ? (cy - 2) : (cy + 2), down ? (cy - 2) : (cy + 2), down ? (cy + 3) : (cy - 3)};
  renderer.fillPolygon(xs, ys, 3, true);
}

}  // namespace

void FreeBooksActivity::onEnter() {
  Activity::onEnter();
  state = State::HOME;
  returnState = State::HOME;
  pendingAction = PendingAction::NONE;
  homeSelected = 0;
  popularChartSelected = 0;
  categoryTab = 0;
  categorySelected = 0;
  activeTopicIdx = 0;
  bookSelected = 0;
  detailSelected = 0;
  downloadSelected = 0;
  downloadActionSelected = 0;
  wifiUsed = isWifiConnected();
  if (wifiUsed) {
    captureWifiCredentials();
  }
  restartingToReader = false;
  enteringSleep = false;
  cancelByPowerOrHome = false;
  lastRenderedState = State::ERROR;
  lastRenderedPage = -1;
  forceCleanRefresh = true;
  progressPulseStep = 0;
  statusMetrics.clear();
  listWarning.clear();

  loadConfig();
  loadStarredBooks();
  scanDownloadedBooks(true);
  requestUpdate();
}

void FreeBooksActivity::onExit() {
  Activity::onExit();
  if (!enteringSleep && !restartingToReader && (wifiUsed || WiFi.getMode() != WIFI_MODE_NULL)) {
    WiFi.disconnect(false);
    WiFi.mode(WIFI_OFF);
    delay(30);
    silentRestart();
  }
}

bool FreeBooksActivity::isWifiConnected() {
  return WiFi.status() == WL_CONNECTED && WiFi.localIP() != IPAddress(0, 0, 0, 0);
}

void FreeBooksActivity::captureWifiCredentials() {
  if (!isWifiConnected()) return;
  const String curSsid = WiFi.SSID();
  if (curSsid.length() > 0) {
    cachedWifiSsid = curSsid.c_str();
    const String curPass = WiFi.psk();
    cachedWifiPass = curPass.c_str();
    if (cachedWifiPass.empty()) {
      if (const auto cred = WIFI_STORE.findCredential(cachedWifiSsid)) {
        cachedWifiPass = cred->password;
      }
    }
    return;
  }
  const std::string lastSsid = WIFI_STORE.getLastConnectedSsid();
  if (!lastSsid.empty()) {
    if (const auto cred = WIFI_STORE.findCredential(lastSsid)) {
      cachedWifiSsid = cred->ssid;
      cachedWifiPass = cred->password;
    }
  }
}

bool FreeBooksActivity::reconnectWifiForDownload(bool& cancelled) {
  if (isWifiConnected()) return true;
  if (cachedWifiSsid.empty()) {
    const std::string lastSsid = WIFI_STORE.getLastConnectedSsid();
    if (!lastSsid.empty()) {
      if (const auto cred = WIFI_STORE.findCredential(lastSsid)) {
        cachedWifiSsid = cred->ssid;
        cachedWifiPass = cred->password;
      }
    }
  }
  if (cachedWifiSsid.empty()) return false;

  {
    RenderLock lock(*this);
    statusDetail = "Wi-Fi dropped - reconnecting...";
  }
  requestUpdateAndWait();

  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  if (cachedWifiPass.empty()) {
    WiFi.begin(cachedWifiSsid.c_str());
  } else {
    WiFi.begin(cachedWifiSsid.c_str(), cachedWifiPass.c_str());
  }

  const unsigned long t0 = millis();
  while (!isWifiConnected() && (millis() - t0) < kWifiReconnectTimeoutMs) {
    if (pollCancel(cancelled)) {
      WiFi.disconnect(true);
      WiFi.mode(WIFI_OFF);
      return false;
    }
    delay(25);
  }
  if (!isWifiConnected()) {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    return false;
  }
  wifiUsed = true;
  return true;
}

void FreeBooksActivity::loadConfig() {
  activeSource = freebooks::Source::ALL;
  sePatronEmail.clear();
  std::string raw;
  if (!Storage.readFileToString("FREEBOOKS", kConfigPath, kMaxConfigBytes, raw)) {
    if (!Storage.readFileToString("FREEBOOKS", kConfigBakPath, kMaxConfigBytes, raw)) {
      return;
    }
    LOG_INF("FREEBOOKS", "Recovered config.json from .bak");
  }

  JsonDocument doc;
  if (!PersistableStoreBase::parseJson(doc, raw.c_str(), raw.size())) return;
  if (const char* src = doc["source"].as<const char*>()) {
    activeSource = freebooks::parseSourceKey(src);
  }
  if (const char* email = doc["se_patron_email"].as<const char*>()) {
    sePatronEmail.assign(email, std::min<size_t>(std::strlen(email), 96));
  }
}

void FreeBooksActivity::saveConfig() const {
  if (!Storage.ensureDirectoryExists(kFreeBooksDir)) return;

  JsonDocument doc;
  doc["version"] = 1;
  doc["source"] = freebooks::sourceKey(activeSource);
  if (!sePatronEmail.empty()) {
    doc["se_patron_email"] = sePatronEmail;
  }

  std::string out;
  PersistableStoreBase::stringifyJson(doc, out);

  HalFile f;
  if (!Storage.openFileForWrite("FREEBOOKS", kConfigTmpPath, f)) {
    LOG_ERR("FREEBOOKS", "Failed opening config.json.tmp");
    return;
  }
  const size_t written = f.write(reinterpret_cast<const uint8_t*>(out.data()), out.size());
  f.flush();
  f.close();
  if (written != out.size()) {
    Storage.remove(kConfigTmpPath);
    return;
  }
  if (!Storage.replaceFile(kConfigTmpPath, kConfigPath)) {
    LOG_ERR("FREEBOOKS", "Failed atomic replace for config.json");
    Storage.remove(kConfigTmpPath);
  }
}

void FreeBooksActivity::loadStarredBooks() {
  starredBooks.clear();
  std::string raw;
  if (!Storage.readFileToString("FREEBOOKS", kStarredPath, kMaxStarredBytes, raw)) {
    if (!Storage.readFileToString("FREEBOOKS", kStarredBakPath, kMaxStarredBytes, raw)) {
      return;
    }
    LOG_INF("FREEBOOKS", "Recovered starred.json from .bak");
  }

  JsonDocument doc;
  if (!PersistableStoreBase::parseJson(doc, raw.c_str(), raw.size())) return;
  JsonArrayConst arr = doc["books"].as<JsonArrayConst>();
  if (arr.isNull()) return;

  starredBooks.reserve(std::min<size_t>(arr.size(), kMaxStarredBooks));
  for (JsonObjectConst obj : arr) {
    if (starredBooks.size() >= kMaxStarredBooks) break;
    const char* title = obj["title"].as<const char*>();
    const char* epubUrl = obj["epubUrl"].as<const char*>();
    if (!title || !epubUrl || title[0] == '\0' || !freebooks::isSafeHttpsUrl(epubUrl)) continue;

    freebooks::BookSummary b;
    b.source = freebooks::parseSourceKey(obj["source"] | "gutenberg");
    if (b.source == freebooks::Source::ALL) b.source = freebooks::Source::GUTENBERG;
    b.id = obj["id"] | "";
    b.title = title;
    b.author = obj["author"] | "";
    b.subject = obj["subject"] | "";
    b.language = obj["lang"] | "en";
    b.epubUrl = epubUrl;
    const char* noImg = obj["noImgUrl"].as<const char*>();
    if (noImg && freebooks::isSafeHttpsUrl(noImg)) {
      b.epubNoImagesUrl = noImg;
    }
    b.year = obj["year"] | 0;
    b.downloads = obj["downloads"] | 0U;
    starredBooks.push_back(std::move(b));
  }
}

void FreeBooksActivity::saveStarredBooks() const {
  if (!Storage.ensureDirectoryExists(kFreeBooksDir)) return;

  JsonDocument doc;
  doc["version"] = 1;
  JsonArray arr = doc["books"].to<JsonArray>();
  for (const auto& b : starredBooks) {
    JsonObject obj = arr.add<JsonObject>();
    obj["source"] = freebooks::sourceKey(b.source);
    obj["id"] = b.id;
    obj["title"] = b.title;
    if (!b.author.empty()) obj["author"] = b.author;
    if (!b.subject.empty()) obj["subject"] = b.subject;
    if (!b.language.empty()) obj["lang"] = b.language;
    obj["epubUrl"] = b.epubUrl;
    if (!b.epubNoImagesUrl.empty()) obj["noImgUrl"] = b.epubNoImagesUrl;
    if (b.year > 0) obj["year"] = b.year;
    if (b.downloads > 0) obj["downloads"] = b.downloads;
  }

  std::string out;
  PersistableStoreBase::stringifyJson(doc, out);

  HalFile f;
  if (!Storage.openFileForWrite("FREEBOOKS", kStarredTmpPath, f)) {
    LOG_ERR("FREEBOOKS", "Failed opening starred.json.tmp");
    return;
  }
  const size_t written = f.write(reinterpret_cast<const uint8_t*>(out.data()), out.size());
  f.flush();
  f.close();
  if (written != out.size()) {
    Storage.remove(kStarredTmpPath);
    return;
  }
  if (!Storage.replaceFile(kStarredTmpPath, kStarredPath)) {
    LOG_ERR("FREEBOOKS", "Failed atomic replace for starred.json");
    Storage.remove(kStarredTmpPath);
  }
}

bool FreeBooksActivity::isStarred(const freebooks::BookSummary& book) const {
  for (const auto& s : starredBooks) {
    if (s.source == book.source && ((!s.id.empty() && s.id == book.id) || s.epubUrl == book.epubUrl)) {
      return true;
    }
  }
  return false;
}

void FreeBooksActivity::toggleStarred(const freebooks::BookSummary& book) {
  for (auto it = starredBooks.begin(); it != starredBooks.end(); ++it) {
    if (it->source == book.source && ((!it->id.empty() && it->id == book.id) || it->epubUrl == book.epubUrl)) {
      starredBooks.erase(it);
      saveStarredBooks();
      return;
    }
  }
  if (starredBooks.size() < kMaxStarredBooks && !book.title.empty() && freebooks::isSafeHttpsUrl(book.epubUrl)) {
    starredBooks.push_back(book);
    saveStarredBooks();
  }
}

void FreeBooksActivity::refreshSdFreeSpace() {
  sdSpaceKnown = false;
  sdFreeBytes = 0;
  const uint64_t totalBytes = Storage.sdTotalBytes();
  uint64_t usedBytes = 0;
  if (totalBytes > 0 && Storage.sdUsedBytes(usedBytes)) {
    sdSpaceKnown = true;
    sdFreeBytes = (totalBytes > usedBytes) ? (totalBytes - usedBytes) : 0ULL;
  }
}

void FreeBooksActivity::scanDownloadedBooks(const bool refreshFreeSpace) {
  downloadedBooks.clear();
  completeDownloadCount = 0;
  partialDownloadCount = 0;
  totalDownloadedBytes = 0;
  if (refreshFreeSpace) {
    refreshSdFreeSpace();
  }

  if (!Storage.exists(kBooksRootDir)) {
    downloadSelected = 0;
    return;
  }

  HalFile dir = Storage.open(kBooksRootDir, O_RDONLY);
  if (!dir || !dir.isDirectory()) {
    downloadSelected = 0;
    return;
  }

  std::vector<std::string> bakRecoveries;
  std::vector<std::string> orphanMetaPaths;
  char nameBuf[128];
  while (downloadedBooks.size() < kMaxDownloadedScan) {
    HalFile entry = dir.openNextFile();
    if (!entry) break;
    if (entry.isDirectory()) {
      entry.close();
      continue;
    }
    nameBuf[0] = '\0';
    entry.getName(nameBuf, sizeof(nameBuf));
    const uint64_t fsz = entry.fileSize64();
    entry.close();

    const std::string fn = nameBuf;
    if (fn.empty() || fn[0] == '.') continue;

    if (endsWithIgnoreCase(fn, ".epub.bak")) {
      bakRecoveries.push_back(fn);
      continue;
    }
    if (endsWithIgnoreCase(fn, ".epub.part.meta") || endsWithIgnoreCase(fn, ".epub.part.meta.tmp")) {
      orphanMetaPaths.push_back(fn);
      continue;
    }
    if (endsWithIgnoreCase(fn, ".epub.part")) {
      const std::string targetName = stripSuffixIgnoreCase(fn, ".part");
      DownloadedBook db;
      db.filename = fn;
      db.displayTitle = stripSuffixIgnoreCase(targetName, ".epub");
      db.fullPath = std::string(kBooksRootDir) + "/" + targetName;
      db.sizeBytes = fsz;
      db.isPartial = true;
      partialDownloadCount++;
      totalDownloadedBytes += fsz;
      downloadedBooks.push_back(std::move(db));
      continue;
    }
    if (!endsWithIgnoreCase(fn, ".epub")) continue;

    DownloadedBook db;
    db.filename = fn;
    db.displayTitle = stripSuffixIgnoreCase(fn, ".epub");
    db.fullPath = std::string(kBooksRootDir) + "/" + fn;
    db.sizeBytes = fsz;
    db.isPartial = false;
    completeDownloadCount++;
    totalDownloadedBytes += fsz;
    downloadedBooks.push_back(std::move(db));
  }
  dir.close();

  // Recover any .epub.bak left behind if power failed mid-Storage.replaceFile().
  bool recoveredAny = false;
  for (const auto& bakName : bakRecoveries) {
    const std::string targetName = stripSuffixIgnoreCase(bakName, ".bak");
    const std::string bakPath = std::string(kBooksRootDir) + "/" + bakName;
    const std::string targetPath = std::string(kBooksRootDir) + "/" + targetName;
    if (!Storage.exists(targetPath.c_str())) {
      if (Storage.rename(bakPath.c_str(), targetPath.c_str())) {
        LOG_INF("FREEBOOKS", "Recovered interrupted replace backup -> %s", targetPath.c_str());
        recoveredAny = true;
      }
    } else {
      Storage.remove(bakPath.c_str());
    }
  }

  // Sweep orphaned .part.meta / .part.meta.tmp files whose matching .part file no longer exists.
  for (const auto& metaName : orphanMetaPaths) {
    const std::string fullMeta = std::string(kBooksRootDir) + "/" + metaName;
    if (endsWithIgnoreCase(metaName, ".tmp")) {
      Storage.remove(fullMeta.c_str());
      continue;
    }
    const std::string matchingPart =
        std::string(kBooksRootDir) + "/" + stripSuffixIgnoreCase(metaName, ".meta");
    if (!Storage.exists(matchingPart.c_str())) {
      Storage.remove(fullMeta.c_str());
    }
  }

  if (recoveredAny) {
    library::markLibraryIndexDirty();
    scanDownloadedBooks(false);
    return;
  }

  // Sort complete EPUBs first alphabetically, followed by partial downloads.
  compact::sort(downloadedBooks.begin(), downloadedBooks.end(), [](const DownloadedBook& a, const DownloadedBook& b) {
    if (a.isPartial != b.isPartial) return !a.isPartial;
    return a.displayTitle < b.displayTitle;
  });
  if (downloadSelected >= static_cast<int>(downloadedBooks.size())) {
    downloadSelected = downloadedBooks.empty() ? 0 : static_cast<int>(downloadedBooks.size()) - 1;
  }
}

std::vector<int> FreeBooksActivity::filteredCategoryIndices() const {
  size_t count = 0;
  const auto* topics = freebooks::curatedTopics(count);
  const auto tabGroup = static_cast<freebooks::CategoryGroup>(categoryTab);
  std::vector<int> out;
  out.reserve(count);
  for (size_t i = 0; i < count; ++i) {
    if (tabGroup == freebooks::CategoryGroup::ALL || topics[i].group == tabGroup) {
      out.push_back(static_cast<int>(i));
    }
  }
  return out;
}

void FreeBooksActivity::refreshBookRowStatuses() {
  bookRowStatuses.clear();
  bookRowStatuses.reserve(bookList.size());
  for (const auto& b : bookList) {
    const std::string stdPath = freebooks::buildBookEpubPath(b.author, b.title, false);
    const std::string txtPath = freebooks::buildBookEpubPath(b.author, b.title, true);
    if (Storage.exists(stdPath.c_str()) || Storage.exists(txtPath.c_str())) {
      bookRowStatuses.push_back(BookRowStatus::ON_SD);
    } else if (Storage.exists(freebooks::buildPartPath(stdPath).c_str()) ||
               Storage.exists(freebooks::buildPartPath(txtPath).c_str())) {
      bookRowStatuses.push_back(BookRowStatus::PARTIAL);
    } else {
      bookRowStatuses.push_back(BookRowStatus::NONE);
    }
  }
}

std::string FreeBooksActivity::resolveExistingLocalPath(const freebooks::BookSummary& book, uint64_t* outSize) const {
  if (outSize) *outSize = 0;
  const std::string stdPath = freebooks::buildBookEpubPath(book.author, book.title, false);
  if (Storage.exists(stdPath.c_str())) {
    if (outSize) {
      HalFile f;
      if (Storage.openFileForRead("FREEBOOKS", stdPath.c_str(), f)) {
        *outSize = f.fileSize64();
        f.close();
      }
    }
    return stdPath;
  }
  const std::string txtPath = freebooks::buildBookEpubPath(book.author, book.title, true);
  if (Storage.exists(txtPath.c_str())) {
    if (outSize) {
      HalFile f;
      if (Storage.openFileForRead("FREEBOOKS", txtPath.c_str(), f)) {
        *outSize = f.fileSize64();
        f.close();
      }
    }
    return txtPath;
  }
  return {};
}

void FreeBooksActivity::rebuildDetailActions() {
  detailActions.clear();
  detailLocalSize = 0;
  detailLocalPath = resolveExistingLocalPath(selectedBook, &detailLocalSize);
  detailLocalDamaged = !detailLocalPath.empty() && !freebooks::validateEpubFile(detailLocalPath);

  // Check for any resumable partial transfer (standard or text-only variant).
  detailPartial = freebooks::PartialInfo{};
  detailPartialNoImages = false;
  const std::string stdPath = freebooks::buildBookEpubPath(selectedBook.author, selectedBook.title, false);
  const std::string txtPath = freebooks::buildBookEpubPath(selectedBook.author, selectedBook.title, true);
  if (freebooks::inspectPartialDownload(stdPath, detailPartial)) {
    detailPartialNoImages = false;
  } else if (freebooks::inspectPartialDownload(txtPath, detailPartial)) {
    detailPartialNoImages = true;
  }

  const bool onSdValid = !detailLocalPath.empty() && !detailLocalDamaged;
  const bool starred = isStarred(selectedBook);

  if (detailPartial.exists) {
    std::string resumeTitle = "Resume Download (" + freebooks::formatByteSize(detailPartial.downloadedBytes);
    if (detailPartial.totalBytes > 0) {
      resumeTitle += " / " + freebooks::formatByteSize(detailPartial.totalBytes);
    }
    resumeTitle += ")";
    detailActions.push_back(DetailAction{DetailActionKind::RESUME_PARTIAL, std::move(resumeTitle),
                                         "Continue via HTTP Range from saved progress"});
  }

  if (onSdValid) {
    detailActions.push_back(DetailAction{DetailActionKind::READ_NOW, "Read Now",
                                         "Open in EPUB Reader (" + freebooks::formatByteSize(detailLocalSize) + ")"});
  }

  if (detailPartial.exists) {
    detailActions.push_back(DetailAction{DetailActionKind::DOWNLOAD_STD, "Restart Download",
                                         "Discard partial and download fresh from byte 0"});
    detailActions.push_back(DetailAction{DetailActionKind::DISCARD_PARTIAL, "Discard Partial",
                                         "Frees " + freebooks::formatByteSize(detailPartial.downloadedBytes) + " on SD"});
  } else if (detailLocalDamaged) {
    detailActions.push_back(DetailAction{DetailActionKind::DOWNLOAD_STD, "Repair / Redownload EPUB",
                                         "Local file is truncated or damaged - fetch clean copy"});
  } else if (onSdValid) {
    detailActions.push_back(
        DetailAction{DetailActionKind::DOWNLOAD_STD, "Redownload EPUB", "Fetch a fresh copy over Wi-Fi"});
  } else {
    detailActions.push_back(DetailAction{DetailActionKind::DOWNLOAD_STD, "Download EPUB",
                                         "Save to /Books/FreeBooks/ (resumable if interrupted)"});
    if (selectedBook.source == freebooks::Source::GUTENBERG && !selectedBook.epubNoImagesUrl.empty() &&
        selectedBook.epubNoImagesUrl != selectedBook.epubUrl) {
      detailActions.push_back(DetailAction{DetailActionKind::DOWNLOAD_TEXT_ONLY, "Download Text-Only EPUB",
                                           "No images · smaller & faster over Wi-Fi"});
    }
  }

  detailActions.push_back(
      DetailAction{DetailActionKind::TOGGLE_STAR, starred ? "Remove Star" : "Star This Book",
                   starred ? "Remove from Starred Books on SD" : "Bookmark in Starred Books on SD"});

  if (!detailLocalPath.empty() && !detailPartial.exists) {
    detailActions.push_back(DetailAction{DetailActionKind::DELETE_LOCAL,
                                         detailLocalDamaged ? "Delete Damaged EPUB" : "Delete Local EPUB",
                                         "Frees " + freebooks::formatByteSize(detailLocalSize) + " from SD card"});
  }

  if (detailSelected >= static_cast<int>(detailActions.size())) {
    detailSelected = detailActions.empty() ? 0 : static_cast<int>(detailActions.size()) - 1;
  }
}

void FreeBooksActivity::setError(const std::string& msg, State backTarget) {
  {
    RenderLock lock(*this);
    errorMsg = msg;
    returnState = backTarget;
    state = State::ERROR;
  }
  requestUpdate();
}

void FreeBooksActivity::ensureWifiThen(PendingAction action, const char* loadingTitle, const char* loadingDetail) {
  // Release cached SD font glyph slabs before bringing up Wi-Fi/wolfSSL so TLS
  // always has maximum contiguous heap headroom on ESP32-C3.
  if (auto* fc = renderer.getFontCacheManager()) {
    fc->releaseSdFontCaches();
  }

  if (isWifiConnected()) {
    wifiUsed = true;
    captureWifiCredentials();
    {
      RenderLock lock(*this);
      pendingAction = action;
      state = State::LOADING;
      statusTitle = loadingTitle;
      statusDetail = loadingDetail;
      statusMetrics.clear();
      statusBadge = freebooks::sourceShortTag(activeSource);
    }
    requestUpdateAndWait();
    return;
  }

  wifiUsed = true;
  bleturner::stopNow(1000);
  WiFi.mode(WIFI_STA);
  auto wifi = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput);
  if (!wifi) {
    setError("Out of memory starting Wi-Fi setup", State::HOME);
    return;
  }
  const std::string lt = loadingTitle;
  const std::string ld = loadingDetail;
  startActivityForResult(std::move(wifi), [this, action, lt, ld](const ActivityResult& result) {
    if (result.isCancelled || !isWifiConnected()) {
      setError("Wi-Fi connection cancelled", State::HOME);
      return;
    }
    captureWifiCredentials();
    {
      RenderLock lock(*this);
      pendingAction = action;
      state = State::LOADING;
      statusTitle = lt;
      statusDetail = ld;
      statusMetrics.clear();
      statusBadge = freebooks::sourceShortTag(activeSource);
    }
    requestUpdate();
  });
}

void FreeBooksActivity::launchSearchKeyboard() {
  auto kb = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, "Search FreeBooks", searchQuery, 64);
  if (!kb) {
    setError("Out of memory opening keyboard", State::HOME);
    return;
  }
  startActivityForResult(std::move(kb), [this](const ActivityResult& result) {
    if (result.isCancelled) {
      requestUpdate();
      return;
    }
    const std::string q = std::get<KeyboardResult>(result.data).text;
    if (q.empty()) {
      requestUpdate();
      return;
    }
    searchQuery = q;
    listMode = ListMode::SEARCH;
    currentPage = 1;
    bookSelected = 0;
    ensureWifiThen(PendingAction::FETCH_BOOKS, "Searching Free Books...",
                   activeSource == freebooks::Source::ALL ? "Querying Gutenberg, Archive & Wikisource"
                                                          : freebooks::sourceName(activeSource));
  });
}

void FreeBooksActivity::launchPatronEmailKeyboard() {
  auto kb = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, "Std Ebooks Patron Email", sePatronEmail,
                                                     96, InputType::Url);
  if (!kb) {
    setError("Out of memory opening keyboard", State::HOME);
    return;
  }
  startActivityForResult(std::move(kb), [this](const ActivityResult& result) {
    if (!result.isCancelled) {
      sePatronEmail = std::get<KeyboardResult>(result.data).text;
      saveConfig();
    }
    requestUpdate();
  });
}

void FreeBooksActivity::openEpubInReader(const std::string& epubPath) {
  if (epubPath.empty() || !Storage.exists(epubPath.c_str())) {
    setError("EPUB file not found on SD card", State::HOME);
    return;
  }
  if (!freebooks::validateEpubFile(epubPath)) {
    setError("EPUB file is incomplete or damaged - please redownload it.", State::BOOK_DETAIL);
    return;
  }
  if (wifiUsed || WiFi.getMode() != WIFI_MODE_NULL) {
    // Reclaim Wi-Fi/TLS heap cleanly so EpubReaderActivity starts with pristine RAM.
    restartingToReader = true;
    APP_STATE.openEpubPath = epubPath;
    APP_STATE.saveToFile();
    WiFi.disconnect(false);
    WiFi.mode(WIFI_OFF);
    delay(30);
    silentRestartToReader();
    return;
  }
  onSelectBook(epubPath);
}

bool FreeBooksActivity::pollCancel(bool& cancelled) {
  if (cancelled) return true;
  const unsigned long now = millis();
  if (lastCancelPollMs != 0 && (now - lastCancelPollMs) < 25) {
    return false;
  }
  lastCancelPollMs = now;
  resetTaskWatchdogIfSubscribed();
  mappedInput.update(true);
  const bool powerOrHome =
      mappedInput.powerSleepRequested() || mappedInput.powerSleepClick() || mappedInput.wasHomeGesture();
  if (powerOrHome || mappedInput.isPressed(MappedInputManager::Button::Back) ||
      mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    cancelled = true;
    cancelByPowerOrHome = cancelByPowerOrHome || powerOrHome;
    return true;
  }
  return false;
}

void FreeBooksActivity::runPendingAction() {
  const PendingAction act = pendingAction;
  pendingAction = PendingAction::NONE;
  if (act == PendingAction::FETCH_BOOKS) {
    doFetchBooks();
  } else if (act == PendingAction::DOWNLOAD_BOOK) {
    doDownloadBook();
  }
}

void FreeBooksActivity::doFetchBooks() {
  bool cancelled = false;
  cancelByPowerOrHome = false;
  lastCancelPollMs = 0;
  auto shouldCancel = [this, &cancelled]() -> bool { return pollCancel(cancelled); };

  freebooks::SearchResponse resp;
  std::string err;
  bool ok = false;

  if (listMode == ListMode::SEARCH) {
    ok = freebooks::searchBooks(
        activeSource, searchQuery, currentPage, sePatronEmail, resp, err, shouldCancel, [this](const char* stage) {
          {
            RenderLock lock(*this);
            statusDetail = stage;
          }
          requestUpdateAndWait();
        });
  } else if (listMode == ListMode::TOPIC) {
    size_t topicCount = 0;
    const auto* topics = freebooks::curatedTopics(topicCount);
    const size_t idx = std::min<size_t>(static_cast<size_t>(std::max(0, activeTopicIdx)), topicCount - 1);
    ok = freebooks::fetchTopicBooks(activeSource, topics[idx], currentPage, sePatronEmail, resp, err, shouldCancel);
  } else {
    const auto chart = static_cast<freebooks::PopularChart>(
        std::clamp(popularChartSelected, 0, static_cast<int>(freebooks::PopularChart::COUNT) - 1));
    ok = freebooks::fetchPopularBooks(activeSource, currentPage, sePatronEmail, resp, err, shouldCancel, chart);
  }

  const State backTarget = (listMode == ListMode::TOPIC)     ? State::CATEGORIES
                           : (listMode == ListMode::POPULAR) ? State::POPULAR_CHARTS
                                                             : State::HOME;
  if (cancelled) {
    if (cancelByPowerOrHome) return;
    {
      RenderLock lock(*this);
      state = backTarget;
    }
    requestUpdate();
    return;
  }

  if (!ok) {
    setError(err.empty() ? "Catalog request failed" : err, backTarget);
    return;
  }

  if (resp.books.empty()) {
    const std::string emptyMsg =
        (listMode == ListMode::SEARCH) ? ("No public-domain EPUBs found for \"" + searchQuery + "\"")
                                       : "No public-domain EPUBs returned for this selection";
    setError(emptyMsg, backTarget);
    return;
  }

  {
    RenderLock lock(*this);
    bookList = std::move(resp.books);
    refreshBookRowStatuses();
    totalEstimate = resp.totalEstimate;
    hasNextPage = resp.hasNextPage;
    listWarning = std::move(resp.partialWarning);
    bookSelected = 0;
    forceCleanRefresh = true;
    state = State::BOOK_LIST;
  }
  requestUpdate();
}

void FreeBooksActivity::doDownloadBook() {
  bool cancelled = false;
  cancelByPowerOrHome = false;
  lastCancelPollMs = 0;
  auto shouldCancel = [this, &cancelled]() -> bool { return pollCancel(cancelled); };

  const std::string destPath = freebooks::buildBookEpubPath(selectedBook.author, selectedBook.title, downloadNoImages);
  const unsigned long startMs = millis();
  unsigned long lastUiMs = 0;
  int lastPct = -1;
  size_t sessionStartBytes = 0;
  bool sessionStartSet = false;

  {
    RenderLock lock(*this);
    state = State::DOWNLOADING;
    statusTitle = selectedBook.title;
    statusDetail = std::string("Downloading from ") + freebooks::sourceName(selectedBook.source) + "...";
    statusMetrics = "Connecting...";
    statusBadge = freebooks::sourceShortTag(selectedBook.source);
    progressDownloaded = 0;
    progressTotal = static_cast<size_t>(selectedBook.sizeBytes);
  }
  requestUpdateAndWait();

  uint64_t savedBytes = 0;
  std::string err;
  const bool ok = freebooks::downloadEpubToFile(
      selectedBook, downloadNoImages, downloadResumeAllowed, sePatronEmail, destPath, savedBytes, err,
      [&](size_t downloaded, size_t total) {
        if (!sessionStartSet) {
          sessionStartBytes = downloaded;
          sessionStartSet = true;
        }
        const unsigned long now = millis();
        const int pct = (total > 0) ? static_cast<int>((static_cast<uint64_t>(downloaded) * 100ULL) / total) : -1;
        const bool shouldRedraw = (lastUiMs == 0) || (now - lastUiMs >= 650) || (pct >= 0 && pct >= lastPct + 8);
        if (!shouldRedraw) return;
        lastUiMs = now;
        lastPct = pct;

        const unsigned long elapsedMs = std::max<unsigned long>(1, now - startMs);
        const size_t sessionDelta = (downloaded >= sessionStartBytes) ? (downloaded - sessionStartBytes) : downloaded;
        const uint64_t bps = (static_cast<uint64_t>(sessionDelta) * 1000ULL) / elapsedMs;
        std::string metrics = freebooks::formatByteSize(downloaded);
        if (total > 0) {
          metrics += " / " + freebooks::formatByteSize(total);
        }
        if (bps > 0) {
          metrics += " · " + formatSpeed(bps);
          if (total > downloaded) {
            metrics += " · ETA " + formatEta((total - downloaded) / bps);
          }
        }

        {
          RenderLock lock(*this);
          progressDownloaded = downloaded;
          progressTotal = total;
          progressPulseStep = static_cast<uint8_t>((progressPulseStep + 1) & 0x0F);
          statusMetrics = std::move(metrics);
        }
        requestUpdate();
      },
      shouldCancel,
      [this](const char* stage) {
        {
          RenderLock lock(*this);
          statusDetail = stage;
        }
        requestUpdateAndWait();
      },
      [this, &cancelled]() -> bool { return reconnectWifiForDownload(cancelled); });

  if (cancelled) {
    if (cancelByPowerOrHome) return;
    scanDownloadedBooks(true);
    refreshBookRowStatuses();
    detailSelected = 0;
    rebuildDetailActions();
    {
      RenderLock lock(*this);
      state = State::BOOK_DETAIL;
    }
    requestUpdate();
    return;
  }

  if (!ok) {
    scanDownloadedBooks(true);
    refreshBookRowStatuses();
    rebuildDetailActions();
    setError(err.empty() ? "EPUB download failed" : err, State::BOOK_DETAIL);
    return;
  }

  library::markLibraryIndexDirty();
  scanDownloadedBooks(true);
  refreshBookRowStatuses();
  detailSelected = 0;
  rebuildDetailActions();

  {
    RenderLock lock(*this);
    readyEpubPath = destPath;
    readyEpubBytes = savedBytes;
    state = State::DONE;
  }
  requestUpdate();
}

void FreeBooksActivity::loop() {
  if (pendingAction != PendingAction::NONE && state == State::LOADING) {
    runPendingAction();
    return;
  }

  const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
  const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
  const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
  const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);

  if (state == State::ERROR) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
        mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      if (returnState == State::HOME) {
        scanDownloadedBooks();
      } else if (returnState == State::BOOK_DETAIL) {
        rebuildDetailActions();
      }
      {
        RenderLock lock(*this);
        state = returnState;
      }
      requestUpdate();
    }
    return;
  }

  if (state == State::DONE) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      if (!readyEpubPath.empty()) {
        openEpubInReader(readyEpubPath);
      }
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      rebuildDetailActions();
      {
        RenderLock lock(*this);
        state = State::BOOK_DETAIL;
      }
      requestUpdate();
    }
    return;
  }

  if (state == State::HOME) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      finish();
      return;
    }
    if (mappedInput.wasPressed(navDown)) {
      homeSelected = (homeSelected + 1) % kHomeCardCount;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navUp)) {
      homeSelected = (homeSelected + kHomeCardCount - 1) % kHomeCardCount;
      requestUpdate();
      return;
    }
    if (homeSelected == 5 && (mappedInput.wasPressed(navLeft) || mappedInput.wasPressed(navRight))) {
      activeSource = freebooks::cycleSource(activeSource, mappedInput.wasPressed(navLeft) ? -1 : 1);
      saveConfig();
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      if (homeSelected == 0) {
        launchSearchKeyboard();
      } else if (homeSelected == 1) {
        {
          RenderLock lock(*this);
          state = State::POPULAR_CHARTS;
        }
        requestUpdate();
      } else if (homeSelected == 2) {
        {
          RenderLock lock(*this);
          state = State::CATEGORIES;
        }
        requestUpdate();
      } else if (homeSelected == 3) {
        listMode = ListMode::STARRED;
        bookList = starredBooks;
        refreshBookRowStatuses();
        totalEstimate = static_cast<int>(bookList.size());
        hasNextPage = false;
        listWarning.clear();
        currentPage = 1;
        bookSelected = 0;
        {
          RenderLock lock(*this);
          state = State::BOOK_LIST;
        }
        requestUpdate();
      } else if (homeSelected == 4) {
        scanDownloadedBooks(true);
        {
          RenderLock lock(*this);
          state = State::DOWNLOADS;
        }
        requestUpdate();
      } else {
        if (activeSource == freebooks::Source::STANDARD_EBOOKS) {
          launchPatronEmailKeyboard();
        } else {
          activeSource = freebooks::cycleSource(activeSource, 1);
          saveConfig();
          requestUpdate();
        }
      }
    }
    return;
  }

  if (state == State::POPULAR_CHARTS) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      {
        RenderLock lock(*this);
        state = State::HOME;
      }
      requestUpdate();
      return;
    }
    constexpr int kChartCount = static_cast<int>(freebooks::PopularChart::COUNT);
    if (mappedInput.wasPressed(navDown)) {
      popularChartSelected = (popularChartSelected + 1) % kChartCount;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navUp)) {
      popularChartSelected = (popularChartSelected + kChartCount - 1) % kChartCount;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navLeft) || mappedInput.wasPressed(navRight)) {
      activeSource = freebooks::cycleSource(activeSource, mappedInput.wasPressed(navLeft) ? -1 : 1);
      saveConfig();
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      listMode = ListMode::POPULAR;
      currentPage = 1;
      bookSelected = 0;
      const auto chart = static_cast<freebooks::PopularChart>(popularChartSelected);
      const freebooks::Source eff =
          (activeSource == freebooks::Source::ALL) ? freebooks::Source::GUTENBERG : activeSource;
      ensureWifiThen(PendingAction::FETCH_BOOKS, freebooks::popularChartTitle(chart), freebooks::sourceName(eff));
    }
    return;
  }

  if (state == State::CATEGORIES) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      {
        RenderLock lock(*this);
        state = State::HOME;
      }
      requestUpdate();
      return;
    }
    constexpr int kTabCount = static_cast<int>(freebooks::CategoryGroup::COUNT);
    if (mappedInput.wasPressed(navRight)) {
      categoryTab = (categoryTab + 1) % kTabCount;
      categorySelected = 0;
      forceCleanRefresh = true;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navLeft)) {
      categoryTab = (categoryTab + kTabCount - 1) % kTabCount;
      categorySelected = 0;
      forceCleanRefresh = true;
      requestUpdate();
      return;
    }

    const std::vector<int> indices = filteredCategoryIndices();
    const int n = static_cast<int>(indices.size());
    if (n <= 0) return;
    if (categorySelected >= n) categorySelected = n - 1;

    if (mappedInput.wasPressed(navDown)) {
      categorySelected = (categorySelected + 1) % n;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navUp)) {
      categorySelected = (categorySelected + n - 1) % n;
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      size_t topicCount = 0;
      const auto* topics = freebooks::curatedTopics(topicCount);
      activeTopicIdx = indices[static_cast<size_t>(categorySelected)];
      listMode = ListMode::TOPIC;
      currentPage = 1;
      bookSelected = 0;
      const freebooks::Source eff =
          (activeSource == freebooks::Source::ALL) ? freebooks::Source::GUTENBERG : activeSource;
      ensureWifiThen(PendingAction::FETCH_BOOKS, topics[activeTopicIdx].label, freebooks::sourceName(eff));
    }
    return;
  }

  if (state == State::BOOK_LIST) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      scanDownloadedBooks();
      {
        RenderLock lock(*this);
        state = (listMode == ListMode::TOPIC)     ? State::CATEGORIES
                : (listMode == ListMode::POPULAR) ? State::POPULAR_CHARTS
                                                  : State::HOME;
      }
      requestUpdate();
      return;
    }
    const int count = static_cast<int>(bookList.size());
    if (count == 0) return;
    if (bookSelected >= count) bookSelected = count - 1;

    if (mappedInput.wasPressed(navDown)) {
      bookSelected = (bookSelected + 1) % count;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navUp)) {
      bookSelected = (bookSelected + count - 1) % count;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navRight)) {
      if (listMode != ListMode::STARRED && hasNextPage) {
        currentPage++;
        ensureWifiThen(PendingAction::FETCH_BOOKS, "Loading Next Page...", freebooks::sourceName(activeSource));
      } else {
        const auto book = bookList[static_cast<size_t>(bookSelected)];
        toggleStarred(book);
        if (listMode == ListMode::STARRED) {
          bookList.erase(bookList.begin() + bookSelected);
          if (bookSelected < static_cast<int>(bookRowStatuses.size())) {
            bookRowStatuses.erase(bookRowStatuses.begin() + bookSelected);
          }
          totalEstimate = static_cast<int>(bookList.size());
          if (bookSelected >= static_cast<int>(bookList.size()) && bookSelected > 0) bookSelected--;
        }
        requestUpdate();
      }
      return;
    }
    if (mappedInput.wasPressed(navLeft)) {
      if (listMode != ListMode::STARRED && currentPage > 1) {
        currentPage--;
        ensureWifiThen(PendingAction::FETCH_BOOKS, "Loading Previous Page...", freebooks::sourceName(activeSource));
      } else {
        const auto book = bookList[static_cast<size_t>(bookSelected)];
        toggleStarred(book);
        if (listMode == ListMode::STARRED) {
          bookList.erase(bookList.begin() + bookSelected);
          if (bookSelected < static_cast<int>(bookRowStatuses.size())) {
            bookRowStatuses.erase(bookRowStatuses.begin() + bookSelected);
          }
          totalEstimate = static_cast<int>(bookList.size());
          if (bookSelected >= static_cast<int>(bookList.size()) && bookSelected > 0) bookSelected--;
        }
        requestUpdate();
      }
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      selectedBook = bookList[static_cast<size_t>(bookSelected)];
      detailSelected = 0;
      rebuildDetailActions();
      {
        RenderLock lock(*this);
        state = State::BOOK_DETAIL;
      }
      requestUpdate();
    }
    return;
  }

  if (state == State::BOOK_DETAIL) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      if (listMode == ListMode::STARRED) {
        bookList = starredBooks;
        refreshBookRowStatuses();
        totalEstimate = static_cast<int>(bookList.size());
        if (bookSelected >= static_cast<int>(bookList.size()) && bookSelected > 0) bookSelected--;
      } else {
        refreshBookRowStatuses();
      }
      {
        RenderLock lock(*this);
        state = State::BOOK_LIST;
      }
      requestUpdate();
      return;
    }
    const int n = static_cast<int>(detailActions.size());
    if (n <= 0) return;

    if (mappedInput.wasPressed(navDown)) {
      detailSelected = (detailSelected + 1) % n;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navUp)) {
      detailSelected = (detailSelected + n - 1) % n;
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      const auto kind = detailActions[static_cast<size_t>(detailSelected)].kind;
      if (kind == DetailActionKind::READ_NOW) {
        openEpubInReader(detailLocalPath);
      } else if (kind == DetailActionKind::RESUME_PARTIAL) {
        downloadNoImages = detailPartialNoImages;
        downloadResumeAllowed = true;
        ensureWifiThen(PendingAction::DOWNLOAD_BOOK, selectedBook.title.c_str(), "Resuming EPUB download...");
      } else if (kind == DetailActionKind::DOWNLOAD_STD) {
        downloadNoImages = false;
        downloadResumeAllowed = false;
        ensureWifiThen(PendingAction::DOWNLOAD_BOOK, selectedBook.title.c_str(), "Preparing EPUB download...");
      } else if (kind == DetailActionKind::DOWNLOAD_TEXT_ONLY) {
        downloadNoImages = true;
        downloadResumeAllowed = false;
        ensureWifiThen(PendingAction::DOWNLOAD_BOOK, selectedBook.title.c_str(), "Preparing text-only EPUB...");
      } else if (kind == DetailActionKind::DISCARD_PARTIAL) {
        const std::string targetPath =
            freebooks::buildBookEpubPath(selectedBook.author, selectedBook.title, detailPartialNoImages);
        freebooks::removePartialDownload(targetPath);
        scanDownloadedBooks(true);
        detailSelected = 0;
        rebuildDetailActions();
        requestUpdate();
      } else if (kind == DetailActionKind::TOGGLE_STAR) {
        toggleStarred(selectedBook);
        rebuildDetailActions();
        requestUpdate();
      } else if (kind == DetailActionKind::DELETE_LOCAL) {
        if (!detailLocalPath.empty()) {
          Storage.remove(detailLocalPath.c_str());
          library::markLibraryIndexDirty();
        }
        scanDownloadedBooks(true);
        detailSelected = 0;
        rebuildDetailActions();
        requestUpdate();
      }
    }
    return;
  }

  if (state == State::DOWNLOADS) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      {
        RenderLock lock(*this);
        state = State::HOME;
      }
      requestUpdate();
      return;
    }
    const int count = static_cast<int>(downloadedBooks.size());
    if (count == 0) return;
    if (downloadSelected >= count) downloadSelected = count - 1;

    if (mappedInput.wasPressed(navDown)) {
      downloadSelected = (downloadSelected + 1) % count;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navUp)) {
      downloadSelected = (downloadSelected + count - 1) % count;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navLeft) || mappedInput.wasPressed(navRight)) {
      downloadActionSelected = 0;
      {
        RenderLock lock(*this);
        state = State::DOWNLOAD_ACTION;
      }
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      const auto& db = downloadedBooks[static_cast<size_t>(downloadSelected)];
      if (db.isPartial) {
        downloadActionSelected = 0;
        {
          RenderLock lock(*this);
          state = State::DOWNLOAD_ACTION;
        }
        requestUpdate();
      } else {
        openEpubInReader(db.fullPath);
      }
    }
    return;
  }

  if (state == State::DOWNLOAD_ACTION) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back) || downloadedBooks.empty()) {
      {
        RenderLock lock(*this);
        state = State::DOWNLOADS;
      }
      requestUpdate();
      return;
    }
    const auto& db = downloadedBooks[static_cast<size_t>(downloadSelected)];
    const int optCount = db.isPartial ? (partialDownloadCount > 1 ? 2 : 1) : 2;
    if (downloadActionSelected >= optCount) downloadActionSelected = optCount - 1;

    if (mappedInput.wasPressed(navDown)) {
      downloadActionSelected = (downloadActionSelected + 1) % optCount;
      requestUpdate();
      return;
    }
    if (mappedInput.wasPressed(navUp)) {
      downloadActionSelected = (downloadActionSelected + optCount - 1) % optCount;
      requestUpdate();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      const auto copy = db;
      if (copy.isPartial) {
        if (downloadActionSelected == 0) {
          freebooks::removePartialDownload(copy.fullPath);
        } else {
          for (const auto& item : downloadedBooks) {
            if (item.isPartial) freebooks::removePartialDownload(item.fullPath);
          }
        }
        scanDownloadedBooks(true);
        {
          RenderLock lock(*this);
          state = State::DOWNLOADS;
        }
        requestUpdate();
        return;
      }

      if (downloadActionSelected == 0) {
        openEpubInReader(copy.fullPath);
      } else {
        Storage.remove(copy.fullPath.c_str());
        library::markLibraryIndexDirty();
        scanDownloadedBooks(true);
        {
          RenderLock lock(*this);
          state = State::DOWNLOADS;
        }
        requestUpdate();
      }
    }
    return;
  }
}

void FreeBooksActivity::finishRender(bool allowCleanTransition, int activePage) const {
  // Use a clean, ghost-free refresh on screen transitions, tab switches, and list
  // page flips; keep single-row cursor moves and download progress ticks on fast
  // refresh so interaction stays snappy with minimal e-ink flashing.
  const bool stateChanged = (state != lastRenderedState);
  const bool pageChanged =
      (!stateChanged && activePage >= 0 && lastRenderedPage >= 0 && activePage != lastRenderedPage);
  const bool clean = allowCleanTransition && (forceCleanRefresh || stateChanged || pageChanged);
  forceCleanRefresh = false;
  lastRenderedState = state;
  lastRenderedPage = activePage;
  if (clean) {
    renderer.suppressFastUiForNextRefresh();
  }
  renderer.displayBuffer(efficientui::uiRefreshMode(clean));
}

int FreeBooksActivity::drawPillBadge(int rightEdgeX, int y, const char* text, bool fg) const {
  if (!text || text[0] == '\0') return 0;
  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  const int tw = renderer.getTextWidth(SMALL_FONT_ID, text, EpdFontFamily::BOLD);
  const int pillH = std::max(20, smallH + 4);
  const int pillW = tw + 14;
  const int pillX = rightEdgeX - pillW;
  const int r = efficientui::radius(5);
  if (r > 0) {
    renderer.drawRoundedRect(pillX, y, pillW, pillH, 1, r, fg);
  } else {
    renderer.drawRect(pillX, y, pillW, pillH, 1, fg);
  }
  const int textY = y + std::max(1, (pillH - smallH) / 2);
  renderer.drawText(SMALL_FONT_ID, pillX + 7, textY, text, fg, EpdFontFamily::BOLD);
  return pillW + 10;
}

void FreeBooksActivity::drawHeader(const Rect& safe, const char* title, const std::string& rightBadge) const {
  const int ui12H = renderer.getLineHeight(UI_12_FONT_ID);
  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  const int headerY = safe.y + 8;
  const int contentW = safe.width - kOuterX * 2;
  int badgeW = 0;
  if (!rightBadge.empty()) {
    const int pillH = std::max(20, smallH + 4);
    const int pillY = headerY + std::max(0, (ui12H - pillH) / 2);
    badgeW = drawPillBadge(safe.x + safe.width - kOuterX, pillY, rightBadge.c_str(), true);
  }
  const std::string truncTitle =
      renderer.truncatedText(UI_12_FONT_ID, title, std::max(40, contentW - badgeW), EpdFontFamily::BOLD);
  renderer.drawText(UI_12_FONT_ID, safe.x + kOuterX, headerY, truncTitle.c_str(), true, EpdFontFamily::BOLD);
  const int divY = headerY + ui12H + 10;
  renderer.fillRect(safe.x + kOuterX, divY, contentW, 2, true);
}

void FreeBooksActivity::drawOverflowFooter(int x, int w, int y, int footerH, const ListScrollMetrics& scroll) const {
  if (!scroll.overflows || footerH < 18) return;

  char label[64];
  if (scroll.hiddenBelow > 0 && scroll.hiddenAbove > 0) {
    std::snprintf(label, sizeof(label), "%d above · %d more below · %d/%d", scroll.hiddenAbove, scroll.hiddenBelow,
                  scroll.curPage, scroll.numPages);
  } else if (scroll.hiddenBelow > 0) {
    std::snprintf(label, sizeof(label), "%d more below · Page %d/%d", scroll.hiddenBelow, scroll.curPage,
                  scroll.numPages);
  } else {
    std::snprintf(label, sizeof(label), "%d above · Page %d/%d", scroll.hiddenAbove, scroll.curPage, scroll.numPages);
  }

  const auto style = (scroll.hiddenBelow > 0) ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
  const int textW = renderer.getTextWidth(SMALL_FONT_ID, label, style);
  const int chevronPad = 18;
  const int pillW = std::min(w, textW + chevronPad * 2 + 12);
  const int pillX = x + (w - pillW) / 2;
  const int midY = y + footerH / 2;
  const int r = efficientui::radius(10);
  const int borderW = (scroll.hiddenBelow > 0) ? 2 : 1;

  if (r > 0) {
    renderer.drawRoundedRect(pillX, y, pillW, footerH, borderW, r, true);
  } else {
    renderer.drawRect(pillX, y, pillW, footerH, borderW, true);
  }

  const int textH = renderer.getLineHeight(SMALL_FONT_ID);
  const int textY = y + std::max(1, (footerH - textH) / 2);
  const std::string clipped =
      renderer.truncatedText(SMALL_FONT_ID, label, std::max(40, pillW - chevronPad * 2), style);
  const int clippedW = renderer.getTextWidth(SMALL_FONT_ID, clipped.c_str(), style);
  renderer.drawText(SMALL_FONT_ID, pillX + (pillW - clippedW) / 2, textY, clipped.c_str(), true, style);

  if (scroll.hiddenAbove > 0 && scroll.hiddenBelow > 0) {
    drawChevronTriangle(renderer, pillX + 11, midY, false);
    drawChevronTriangle(renderer, pillX + pillW - 12, midY, true);
  } else if (scroll.hiddenBelow > 0) {
    drawChevronTriangle(renderer, pillX + 11, midY, true);
    drawChevronTriangle(renderer, pillX + pillW - 12, midY, true);
  } else if (scroll.hiddenAbove > 0) {
    drawChevronTriangle(renderer, pillX + 11, midY, false);
    drawChevronTriangle(renderer, pillX + pillW - 12, midY, false);
  }
}

void FreeBooksActivity::drawScrollbar(int trackX, int trackTop, int trackH, int thumbY, int thumbH) const {
  if (thumbH <= 0 || trackH <= 0) return;
  renderer.drawRect(trackX, trackTop, 5, trackH, 1, true);
  renderer.fillRect(trackX + 1, thumbY, 3, thumbH, true);
}

int FreeBooksActivity::drawWrappedText(int fontId, const Rect& safe, int xOffset, int startY, int maxWidth,
                                       const std::string& text, int maxLines, bool centered) const {
  if (text.empty() || maxLines <= 0 || maxWidth <= 0) return startY;
  const int drawX = safe.x + xOffset;
  const int lineH = renderer.getLineHeight(fontId) + 5;
  std::string rem = text;
  int lineY = startY;

  auto emitLine = [&](const std::string& line) {
    if (centered) {
      const int lw = renderer.getTextWidth(fontId, line.c_str());
      renderer.drawText(fontId, drawX + std::max(0, (maxWidth - lw) / 2), lineY, line.c_str(), true);
    } else {
      renderer.drawText(fontId, drawX, lineY, line.c_str(), true);
    }
    lineY += lineH;
  };

  for (int lineIdx = 0; lineIdx < maxLines && !rem.empty(); ++lineIdx) {
    const size_t nl = rem.find('\n');
    std::string seg = (nl == std::string::npos) ? rem : rem.substr(0, nl);
    const bool isLast = (lineIdx == maxLines - 1);

    if (isLast || renderer.getTextWidth(fontId, seg.c_str()) <= maxWidth) {
      const std::string line = renderer.truncatedText(fontId, isLast ? rem.c_str() : seg.c_str(), maxWidth);
      emitLine(line);
      if (isLast || nl == std::string::npos) break;
      rem.erase(0, nl + 1);
      continue;
    }

    size_t bestCut = 0;
    for (size_t pos = 0; pos < seg.size();) {
      const size_t nextSpace = seg.find(' ', pos);
      const size_t end = (nextSpace == std::string::npos) ? seg.size() : nextSpace;
      const std::string cand = seg.substr(0, end);
      if (renderer.getTextWidth(fontId, cand.c_str()) <= maxWidth) {
        bestCut = end;
        if (nextSpace == std::string::npos) break;
        pos = nextSpace + 1;
      } else {
        break;
      }
    }
    if (bestCut == 0) {
      emitLine(renderer.truncatedText(fontId, seg.c_str(), maxWidth));
      break;
    }
    emitLine(seg.substr(0, bestCut));
    rem.erase(0, bestCut);
    while (!rem.empty() && rem.front() == ' ') rem.erase(rem.begin());
  }
  return lineY;
}

void FreeBooksActivity::drawMenuButtonHints(const char* backLabel, const char* confirmLabel, const char* auxLeft,
                                            const char* auxRight) const {
  const bool sideHoriz = mappedInput.usesHorizontalSideButtonsInMenus();
  const auto hints = mappedInput.mapMenuHints(backLabel, confirmLabel, sideHoriz ? "Up" : "^", sideHoriz ? "Down" : "v",
                                              auxLeft, auxRight);
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
}

void FreeBooksActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int ui12H = renderer.getLineHeight(UI_12_FONT_ID);
  const int ui10H = renderer.getLineHeight(UI_10_FONT_ID);
  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  const int contentW = safe.width - kOuterX * 2;
  const int bodyTop = safe.y + 8 + ui12H + 22;
  const int bodyBottom = safe.y + safe.height - 54;
  constexpr int kFooterH = 22;
  constexpr int kFooterReserve = kFooterH + 8;

  if (state == State::HOME) {
    char badge[36];
    std::snprintf(badge, sizeof(badge), "%d on SD · %u saved", completeDownloadCount,
                  static_cast<unsigned>(starredBooks.size()));
    drawHeader(safe, "FreeBooks", badge);

    const std::string subtitle =
        renderer.truncatedText(SMALL_FONT_ID, "Public-domain EPUBs · Gutenberg, Archive & Wikisource", contentW);
    renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX, bodyTop, subtitle.c_str(), true);

    char savedSub[48];
    std::snprintf(savedSub, sizeof(savedSub), "%u bookmarked titles saved on SD",
                  static_cast<unsigned>(starredBooks.size()));
    char savedPill[16];
    std::snprintf(savedPill, sizeof(savedPill), "%u", static_cast<unsigned>(starredBooks.size()));

    char dlSub[96];
    char dlPill[20];
    if (downloadedBooks.empty()) {
      std::snprintf(dlSub, sizeof(dlSub), "Offline EPUB library (/Books/FreeBooks)");
      std::snprintf(dlPill, sizeof(dlPill), "0");
    } else if (partialDownloadCount > 0) {
      std::snprintf(dlSub, sizeof(dlSub), "%d books · %d paused (%s)", completeDownloadCount, partialDownloadCount,
                    freebooks::formatByteSize(totalDownloadedBytes).c_str());
      std::snprintf(dlPill, sizeof(dlPill), "%d+%d", completeDownloadCount, partialDownloadCount);
    } else if (sdSpaceKnown) {
      std::snprintf(dlSub, sizeof(dlSub), "%d books (%s) · %s free", completeDownloadCount,
                    freebooks::formatByteSize(totalDownloadedBytes).c_str(),
                    freebooks::formatByteSize(sdFreeBytes).c_str());
      std::snprintf(dlPill, sizeof(dlPill), "%d", completeDownloadCount);
    } else {
      std::snprintf(dlSub, sizeof(dlSub), "%d books (%s)", completeDownloadCount,
                    freebooks::formatByteSize(totalDownloadedBytes).c_str());
      std::snprintf(dlPill, sizeof(dlPill), "%d", completeDownloadCount);
    }

    std::string sourceSub;
    if (activeSource == freebooks::Source::STANDARD_EBOOKS) {
      sourceSub = sePatronEmail.empty() ? "Confirm to set Patrons Circle email · Left/Right switch"
                                        : ("Patron: " + sePatronEmail + " (Confirm to edit)");
    } else if (activeSource == freebooks::Source::ALL) {
      sourceSub = sePatronEmail.empty() ? "Gutenberg + Archive + Wikisource · Left/Right switch"
                                        : "Std Ebooks + Gutenberg + Archive + Wikisource";
    } else {
      sourceSub = "Left/Right to switch catalog source";
    }

    struct HomeRow {
      FreeBooksGlyph glyph;
      std::string title;
      std::string sub;
      std::string pill;
    };
    const HomeRow rows[kHomeCardCount] = {
        {FreeBooksGlyph::SEARCH, "Search Free Books...",
         searchQuery.empty() ? (std::string("Find classics in ") + freebooks::sourceName(activeSource))
                             : ("Last: " + searchQuery),
         ""},
        {FreeBooksGlyph::CHARTS, "Popular & Charts", "Most Popular, Recently Added, Essential Canon & Short Reads",
         "4"},
        {FreeBooksGlyph::CATEGORIES, "Categories", "Genres & collections · Fiction, Non-Fiction & Curated", "20"},
        {FreeBooksGlyph::STARRED, "Starred Books", savedSub, savedPill},
        {FreeBooksGlyph::DOWNLOADS, "Downloads", dlSub, dlPill},
        {FreeBooksGlyph::SOURCE, std::string("Source: ") + freebooks::sourceName(activeSource), sourceSub,
         freebooks::sourceShortTag(activeSource)},
    };

    const int listTop = bodyTop + smallH + 10;
    const int cardH = 68;
    const int cardGap = 9;
    const int fullAvailH = std::max(cardH, bodyBottom - listTop);
    const int maxVisFull = std::max(1, (fullAvailH + cardGap) / (cardH + cardGap));
    const bool willOverflow = (kHomeCardCount > maxVisFull);
    const int listBottom = willOverflow ? (bodyBottom - kFooterReserve) : bodyBottom;
    const int availH = std::max(cardH, listBottom - listTop);
    const int maxVisible = std::max(1, (availH + cardGap) / (cardH + cardGap));
    const int trackH = std::min(availH, maxVisible * cardH + (maxVisible - 1) * cardGap);
    const auto scroll = computeRollingScrollMetrics(kHomeCardCount, homeSelected, maxVisible, listTop, trackH);
    const int cardW = scroll.overflows ? (contentW - 11) : contentW;

    const int textGap = 4;
    const int blockH = ui12H + textGap + smallH;
    const int iconSize = 32;

    int y = listTop;
    for (int i = scroll.startIdx; i < scroll.startIdx + scroll.visibleCount; ++i) {
      const bool sel = (i == homeSelected);
      const bool fg = efficientui::drawSelectableCard(renderer, safe.x + kOuterX, y, cardW, cardH, 10, sel,
                                                      /*drawUnselectedBorder=*/true, /*unselectedBorderWidth=*/2);
      const int iconX = safe.x + kOuterX + 14;
      const int iconY = y + (cardH - iconSize) / 2;
      drawGlyphIcon(renderer, rows[i].glyph, iconX, iconY, iconSize, fg);

      const int textX = iconX + iconSize + 12;
      const int titleY = y + std::max(6, (cardH - blockH) / 2);
      const int subY = titleY + ui12H + textGap;
      const int pillH = std::max(20, smallH + 4);
      const int pillY = titleY + std::max(0, (ui12H - pillH) / 2);
      const int pillW = rows[i].pill.empty()
                            ? 0
                            : drawPillBadge(safe.x + kOuterX + cardW - 12, pillY, rows[i].pill.c_str(), fg);
      const int titleAvailW = std::max(40, (safe.x + kOuterX + cardW - 12 - pillW) - textX);
      const int subAvailW = std::max(40, (safe.x + kOuterX + cardW - 12) - textX);

      const std::string t = renderer.truncatedText(UI_12_FONT_ID, rows[i].title.c_str(), titleAvailW, EpdFontFamily::BOLD);
      renderer.drawText(UI_12_FONT_ID, textX, titleY, t.c_str(), fg, EpdFontFamily::BOLD);
      const std::string sub = renderer.truncatedText(SMALL_FONT_ID, rows[i].sub.c_str(), subAvailW);
      renderer.drawText(SMALL_FONT_ID, textX, subY, sub.c_str(), fg);
      y += cardH + cardGap;
    }

    if (scroll.overflows) {
      drawScrollbar(safe.x + safe.width - kOuterX - 5, listTop, trackH, scroll.thumbY, scroll.thumbH);
      drawOverflowFooter(safe.x + kOuterX, contentW, bodyBottom - kFooterH, kFooterH, scroll);
    }

    const char* confirmLbl =
        (homeSelected == 5) ? (activeSource == freebooks::Source::STANDARD_EBOOKS ? "Email" : "Switch") : "Open";
    drawMenuButtonHints("Back", confirmLbl, homeSelected == 5 ? "< Src" : "", homeSelected == 5 ? "Src >" : "");
    finishRender(true);
    return;
  }

  if (state == State::POPULAR_CHARTS) {
    const freebooks::Source eff =
        (activeSource == freebooks::Source::ALL) ? freebooks::Source::GUTENBERG : activeSource;
    drawHeader(safe, "Popular & Charts", freebooks::sourceShortTag(eff));

    // Clean framed catalog strip
    const int stripH = smallH + 10;
    efficientui::drawStaticCard(renderer, safe.x + kOuterX, bodyTop, contentW, stripH, 6, 1, false);
    const std::string subBanner = renderer.truncatedText(
        SMALL_FONT_ID, (std::string("Catalog: ") + freebooks::sourceName(eff) + " · Left/Right to switch").c_str(),
        contentW - 20);
    renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX + 10, bodyTop + (stripH - smallH) / 2, subBanner.c_str(), true);

    constexpr int kChartCount = static_cast<int>(freebooks::PopularChart::COUNT);
    constexpr FreeBooksGlyph kChartGlyphs[kChartCount] = {
        FreeBooksGlyph::CHARTS,
        FreeBooksGlyph::RECENT,
        FreeBooksGlyph::CANON,
        FreeBooksGlyph::SHORT_READS,
    };

    const int listTop = bodyTop + stripH + 12;
    const int cardH = 78;
    const int cardGap = 12;
    const int fullAvailH = std::max(cardH, bodyBottom - listTop);
    const int maxVisFull = std::max(1, (fullAvailH + cardGap) / (cardH + cardGap));
    const bool willOverflow = (kChartCount > maxVisFull);
    const int listBottom = willOverflow ? (bodyBottom - kFooterReserve) : bodyBottom;
    const int availH = std::max(cardH, listBottom - listTop);
    const int maxVisible = std::max(1, (availH + cardGap) / (cardH + cardGap));
    const int trackH = std::min(availH, maxVisible * cardH + (maxVisible - 1) * cardGap);
    const auto scroll = computeRollingScrollMetrics(kChartCount, popularChartSelected, maxVisible, listTop, trackH);
    const int cardW = scroll.overflows ? (contentW - 11) : contentW;

    const int textGap = 5;
    const int blockH = ui12H + textGap + smallH;
    const int iconSize = 32;

    int y = listTop;
    for (int i = scroll.startIdx; i < scroll.startIdx + scroll.visibleCount; ++i) {
      const auto chart = static_cast<freebooks::PopularChart>(i);
      const bool sel = (i == popularChartSelected);
      const bool fg = efficientui::drawSelectableCard(renderer, safe.x + kOuterX, y, cardW, cardH, 10, sel,
                                                      /*drawUnselectedBorder=*/true, /*unselectedBorderWidth=*/2);
      const int iconX = safe.x + kOuterX + 14;
      const int iconY = y + (cardH - iconSize) / 2;
      drawGlyphIcon(renderer, kChartGlyphs[i], iconX, iconY, iconSize, fg);

      const int textX = iconX + iconSize + 12;
      const int textW = std::max(40, (safe.x + kOuterX + cardW - 14) - textX);
      const int titleY = y + std::max(8, (cardH - blockH) / 2);
      const int subY = titleY + ui12H + textGap;

      const std::string t =
          renderer.truncatedText(UI_12_FONT_ID, freebooks::popularChartTitle(chart), textW, EpdFontFamily::BOLD);
      renderer.drawText(UI_12_FONT_ID, textX, titleY, t.c_str(), fg, EpdFontFamily::BOLD);
      const std::string s = renderer.truncatedText(SMALL_FONT_ID, freebooks::popularChartSubtitle(chart), textW);
      renderer.drawText(SMALL_FONT_ID, textX, subY, s.c_str(), fg);
      y += cardH + cardGap;
    }

    if (scroll.overflows) {
      drawScrollbar(safe.x + safe.width - kOuterX - 5, listTop, trackH, scroll.thumbY, scroll.thumbH);
      drawOverflowFooter(safe.x + kOuterX, contentW, bodyBottom - kFooterH, kFooterH, scroll);
    }

    drawMenuButtonHints("Back", "Open", "< Src", "Src >");
    finishRender(true);
    return;
  }

  if (state == State::CATEGORIES) {
    size_t topicCount = 0;
    const auto* topics = freebooks::curatedTopics(topicCount);
    const std::vector<int> indices = filteredCategoryIndices();
    const int n = static_cast<int>(indices.size());

    char badge[36];
    const freebooks::Source eff =
        (activeSource == freebooks::Source::ALL) ? freebooks::Source::GUTENBERG : activeSource;
    std::snprintf(badge, sizeof(badge), "%d · %s", n, freebooks::sourceShortTag(eff));
    drawHeader(safe, "Categories", badge);

    // 4-tab category group filter strip (All | Fiction | Non-Fic | Curated)
    constexpr int kTabCount = static_cast<int>(freebooks::CategoryGroup::COUNT);
    const int tabY = bodyTop;
    const int tabH = std::max(30, smallH + 12);
    const int tabGap = 6;
    const int tabW = (contentW - tabGap * (kTabCount - 1)) / kTabCount;
    for (int t = 0; t < kTabCount; ++t) {
      const int tx = safe.x + kOuterX + t * (tabW + tabGap);
      const bool active = (t == categoryTab);
      const bool tabFg = efficientui::drawSelectableTab(renderer, tx, tabY, tabW, tabH, 6, active);
      const char* lbl = freebooks::categoryGroupName(static_cast<freebooks::CategoryGroup>(t));
      const auto style = active ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
      const int lw = renderer.getTextWidth(SMALL_FONT_ID, lbl, style);
      renderer.drawText(SMALL_FONT_ID, tx + std::max(2, (tabW - lw) / 2), tabY + std::max(2, (tabH - smallH) / 2), lbl,
                        tabFg, style);
    }

    const int listTop = tabY + tabH + 10;
    const int rowH = 58;
    const int rowBoxH = rowH - 6;
    const int maxVisFull = std::max(1, (bodyBottom - listTop) / rowH);
    const bool willOverflow = (n > maxVisFull);
    const int listBottom = willOverflow ? (bodyBottom - kFooterReserve) : bodyBottom;
    const int maxVisible = std::max(1, (listBottom - listTop) / rowH);
    const int trackH = maxVisible * rowH;
    const auto scroll = computePagedScrollMetrics(n, categorySelected, maxVisible, listTop, trackH);
    const int rowW = scroll.overflows ? (contentW - 11) : contentW;

    const int textGap = 3;
    const int blockH = ui10H + textGap + smallH;
    const int pillH = std::max(20, smallH + 4);

    int y = listTop;
    for (int i = scroll.startIdx; i < scroll.startIdx + scroll.visibleCount; ++i) {
      const auto& tp = topics[indices[static_cast<size_t>(i)]];
      const bool sel = (i == categorySelected);
      const bool nextSel = (i + 1 < scroll.startIdx + scroll.visibleCount) && (i + 1 == categorySelected);
      const bool fg = efficientui::drawSelectableCard(renderer, safe.x + kOuterX, y, rowW, rowBoxH, 8, sel,
                                                      /*drawUnselectedBorder=*/false);
      if (!sel && !nextSel && (i + 1 < scroll.startIdx + scroll.visibleCount)) {
        renderer.drawLine(safe.x + kOuterX + 8, y + rowH - 3, safe.x + kOuterX + rowW - 8, y + rowH - 3, true);
      }

      const int titleY = y + std::max(4, (rowBoxH - blockH) / 2);
      const int subY = titleY + ui10H + textGap;
      int tagW = 0;
      if (categoryTab == 0) {
        const char* gTag = (tp.group == freebooks::CategoryGroup::FICTION)       ? "FIC"
                           : (tp.group == freebooks::CategoryGroup::NON_FICTION) ? "NF"
                                                                                 : "CUR";
        const int pillY = titleY + std::max(0, (ui10H - pillH) / 2);
        tagW = drawPillBadge(safe.x + kOuterX + rowW - 10, pillY, gTag, fg);
      }

      const std::string tLine =
          renderer.truncatedText(UI_10_FONT_ID, tp.label, std::max(40, rowW - tagW - 24), EpdFontFamily::BOLD);
      renderer.drawText(UI_10_FONT_ID, safe.x + kOuterX + 14, titleY, tLine.c_str(), fg, EpdFontFamily::BOLD);
      const std::string sLine = renderer.truncatedText(SMALL_FONT_ID, tp.subtitle, std::max(40, rowW - 28));
      renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX + 14, subY, sLine.c_str(), fg);
      y += rowH;
    }

    if (scroll.overflows) {
      drawScrollbar(safe.x + safe.width - kOuterX - 5, listTop, trackH, scroll.thumbY, scroll.thumbH);
      drawOverflowFooter(safe.x + kOuterX, contentW, bodyBottom - kFooterH, kFooterH, scroll);
    }
    drawMenuButtonHints("Back", "Browse", "< Tab", "Tab >");
    finishRender(true, scroll.curPage);
    return;
  }

  if (state == State::BOOK_LIST) {
    size_t topicCount = 0;
    const auto* topics = freebooks::curatedTopics(topicCount);
    const auto activeChart = static_cast<freebooks::PopularChart>(
        std::clamp(popularChartSelected, 0, static_cast<int>(freebooks::PopularChart::COUNT) - 1));
    const std::string title =
        (listMode == ListMode::SEARCH)    ? ("Search: " + searchQuery)
        : (listMode == ListMode::POPULAR) ? std::string(freebooks::popularChartTitle(activeChart))
        : (listMode == ListMode::TOPIC)
            ? std::string(
                  topics[std::min<size_t>(static_cast<size_t>(std::max(0, activeTopicIdx)), topicCount - 1)].label)
            : "Starred Books";

    char badge[36];
    if (listMode == ListMode::STARRED) {
      std::snprintf(badge, sizeof(badge), "%u saved", static_cast<unsigned>(bookList.size()));
    } else if (totalEstimate > 0) {
      std::snprintf(badge, sizeof(badge), "P%d · %d", currentPage, totalEstimate);
    } else {
      std::snprintf(badge, sizeof(badge), "P%d · %u", currentPage, static_cast<unsigned>(bookList.size()));
    }
    drawHeader(safe, title.c_str(), badge);

    int listTop = bodyTop;
    if (!listWarning.empty()) {
      const int warnH = smallH + 8;
      efficientui::drawStaticCard(renderer, safe.x + kOuterX, listTop, contentW, warnH, 6, 1, false);
      const std::string w = renderer.truncatedText(SMALL_FONT_ID, listWarning.c_str(), contentW - 18);
      renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX + 9, listTop + (warnH - smallH) / 2, w.c_str(), true);
      listTop += warnH + 8;
    }

    int activePage = -1;
    if (bookList.empty()) {
      const int iconSize = 44;
      const int midY = listTop + std::max(24, (bodyBottom - listTop - 130) / 2);
      drawGlyphIcon(renderer, FreeBooksGlyph::STARRED, safe.x + (safe.width - iconSize) / 2, midY, iconSize, true);
      renderer.drawCenteredText(UI_12_FONT_ID, midY + iconSize + 14, "No Starred Books Yet", true, EpdFontFamily::BOLD);
      drawWrappedText(SMALL_FONT_ID, safe, kOuterX + 16, midY + iconSize + 14 + ui12H + 10, contentW - 32,
                      "Browse Popular Charts, Categories, or Search, then star any title to keep it here.", 3, true);
    } else {
      const int rowH = 62;
      const int rowBoxH = rowH - 6;
      const int total = static_cast<int>(bookList.size());
      const int maxVisFull = std::max(1, (bodyBottom - listTop) / rowH);
      const bool willOverflow = (total > maxVisFull);
      const int listBottom = willOverflow ? (bodyBottom - kFooterReserve) : bodyBottom;
      const int maxVisible = std::max(1, (listBottom - listTop) / rowH);
      const int trackH = maxVisible * rowH;
      const auto scroll = computePagedScrollMetrics(total, bookSelected, maxVisible, listTop, trackH);
      const int rowW = scroll.overflows ? (contentW - 11) : contentW;
      activePage = scroll.curPage;

      const int textGap = 3;
      const int blockH = ui10H + textGap + smallH;
      const int pillH = std::max(20, smallH + 4);

      int y = listTop;
      for (int i = scroll.startIdx; i < scroll.startIdx + scroll.visibleCount; ++i) {
        const auto& b = bookList[static_cast<size_t>(i)];
        const bool sel = (i == bookSelected);
        const bool nextSel = (i + 1 < scroll.startIdx + scroll.visibleCount) && (i + 1 == bookSelected);
        const bool fg = efficientui::drawSelectableCard(renderer, safe.x + kOuterX, y, rowW, rowBoxH, 8, sel,
                                                        /*drawUnselectedBorder=*/false);
        if (!sel && !nextSel && (i + 1 < scroll.startIdx + scroll.visibleCount)) {
          renderer.drawLine(safe.x + kOuterX + 8, y + rowH - 3, safe.x + kOuterX + rowW - 8, y + rowH - 3, true);
        }

        const BookRowStatus rowStatus = (static_cast<size_t>(i) < bookRowStatuses.size())
                                            ? bookRowStatuses[static_cast<size_t>(i)]
                                            : BookRowStatus::NONE;
        const bool starred = isStarred(b);
        const char* pillTxt = (rowStatus == BookRowStatus::ON_SD)     ? "SD"
                              : (rowStatus == BookRowStatus::PARTIAL) ? "PART"
                                                                      : freebooks::sourceShortTag(b.source);

        const int titleY = y + std::max(4, (rowBoxH - blockH) / 2);
        const int subY = titleY + ui10H + textGap;
        const int pillY = titleY + std::max(0, (ui10H - pillH) / 2);
        const int pillW = drawPillBadge(safe.x + kOuterX + rowW - 10, pillY, pillTxt, fg);

        int titleX = safe.x + kOuterX + 14;
        if (starred) {
          // Crisp 1-bit mini bookmark indicator next to starred titles
          const int by = titleY + std::max(0, (ui10H - 10) / 2);
          renderer.fillRect(titleX, by, 7, 10, fg);
          renderer.fillRect(titleX + 2, by + 8, 3, 2, !fg);
          renderer.fillRect(titleX + 3, by + 7, 1, 1, !fg);
          titleX += 11;
        }
        const int titleAvailW = std::max(40, (safe.x + kOuterX + rowW - 10 - pillW) - titleX);
        const std::string tLine = renderer.truncatedText(UI_10_FONT_ID, b.title.c_str(), titleAvailW, EpdFontFamily::BOLD);
        renderer.drawText(UI_10_FONT_ID, titleX, titleY, tLine.c_str(), fg, EpdFontFamily::BOLD);

        const std::string meta =
            renderer.truncatedText(SMALL_FONT_ID, formatBookMetaLine(b).c_str(), std::max(40, rowW - 28));
        renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX + 14, subY, meta.c_str(), fg);
        y += rowH;
      }

      if (scroll.overflows) {
        drawScrollbar(safe.x + safe.width - kOuterX - 5, listTop, trackH, scroll.thumbY, scroll.thumbH);
        drawOverflowFooter(safe.x + kOuterX, contentW, bodyBottom - kFooterH, kFooterH, scroll);
      }
    }

    const char* leftHint = (listMode == ListMode::STARRED) ? "Unstar" : (currentPage > 1 ? "< Prev" : "Star");
    const char* rightHint = (listMode == ListMode::STARRED) ? "Unstar" : (hasNextPage ? "Next >" : "Star");
    drawMenuButtonHints("Back", bookList.empty() ? "" : "Open", leftHint, rightHint);
    finishRender(true, activePage);
    return;
  }

  if (state == State::BOOK_DETAIL) {
    drawHeader(safe, selectedBook.title.c_str(), freebooks::sourceShortTag(selectedBook.source));

    // Framed Book Info Card (border drawn around dynamically measured content height)
    const int cardTop = bodyTop;
    const int innerX = safe.x + kOuterX + 16;
    const int innerW = contentW - 28;
    int cy = cardTop + 10;

    const std::string meta =
        renderer.truncatedText(UI_10_FONT_ID, formatBookMetaLine(selectedBook).c_str(), innerW, EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, innerX, cy, meta.c_str(), true, EpdFontFamily::BOLD);
    cy += ui10H + 6;

    if (!selectedBook.subject.empty()) {
      cy = drawWrappedText(SMALL_FONT_ID, safe, kOuterX + 16, cy, innerW, selectedBook.subject, 2, false);
      cy += 2;
    }

    renderer.drawLine(innerX, cy + 1, safe.x + kOuterX + contentW - 12, cy + 1, true);
    cy += 8;

    const char* statusPill = "EPUB";
    std::string statusLine;
    if (detailPartial.exists) {
      statusPill = "PAUSED";
      statusLine = "Paused: " + freebooks::formatByteSize(detailPartial.downloadedBytes);
      if (detailPartial.totalBytes > 0) {
        statusLine += " / " + freebooks::formatByteSize(detailPartial.totalBytes);
      }
      statusLine += " saved on SD";
    } else if (detailLocalDamaged) {
      statusPill = "DAMAGED";
      statusLine = "Incomplete local EPUB (" + freebooks::formatByteSize(detailLocalSize) + ")";
    } else if (!detailLocalPath.empty()) {
      statusPill = "ON SD";
      statusLine = "Verified on SD (" + freebooks::formatByteSize(detailLocalSize) + ")";
    } else {
      statusLine = "Public Domain · Resumable save to /Books/FreeBooks/";
    }

    const int pillH = std::max(20, smallH + 4);
    const int pillW = drawPillBadge(safe.x + kOuterX + contentW - 12, cy, statusPill, true);
    const std::string sLine =
        renderer.truncatedText(SMALL_FONT_ID, statusLine.c_str(), std::max(40, innerW - pillW));
    renderer.drawText(SMALL_FONT_ID, innerX, cy + std::max(0, (pillH - smallH) / 2), sLine.c_str(), true);
    cy += pillH + 10;

    const int infoCardH = cy - cardTop;
    efficientui::drawStaticCard(renderer, safe.x + kOuterX, cardTop, contentW, infoCardH, 8, 1, false);
    if (infoCardH > 12) {
      renderer.fillRect(safe.x + kOuterX + 3, cardTop + 6, 4, infoCardH - 12, true);
    }

    const int actTop = cy + 12;
    const int n = static_cast<int>(detailActions.size());
    const int cardH = (n >= 4) ? 62 : 70;
    const int cardGap = (n >= 4) ? 8 : 10;
    const int fullAvailH = std::max(cardH, bodyBottom - actTop);
    const int maxVisFull = std::max(1, (fullAvailH + cardGap) / (cardH + cardGap));
    const bool willOverflow = (n > maxVisFull);
    const int listBottom = willOverflow ? (bodyBottom - kFooterReserve) : bodyBottom;
    const int availH = std::max(cardH, listBottom - actTop);
    const int maxVisible = std::max(1, (availH + cardGap) / (cardH + cardGap));
    const int trackH = std::min(availH, maxVisible * cardH + (maxVisible - 1) * cardGap);
    const auto scroll = computeRollingScrollMetrics(n, detailSelected, maxVisible, actTop, trackH);
    const int cardW = scroll.overflows ? (contentW - 11) : contentW;

    const int textGap = 4;
    const int blockH = ui12H + textGap + smallH;

    int ay = actTop;
    for (int i = scroll.startIdx; i < scroll.startIdx + scroll.visibleCount; ++i) {
      const bool sel = (i == detailSelected);
      const bool fg = efficientui::drawSelectableCard(renderer, safe.x + kOuterX, ay, cardW, cardH, 10, sel,
                                                      /*drawUnselectedBorder=*/true, /*unselectedBorderWidth=*/2);
      const int titleY = ay + std::max(6, (cardH - blockH) / 2);
      const int subY = titleY + ui12H + textGap;
      const std::string t =
          renderer.truncatedText(UI_12_FONT_ID, detailActions[static_cast<size_t>(i)].title.c_str(), cardW - 32,
                                 EpdFontFamily::BOLD);
      renderer.drawText(UI_12_FONT_ID, safe.x + kOuterX + 16, titleY, t.c_str(), fg, EpdFontFamily::BOLD);
      const std::string sub =
          renderer.truncatedText(SMALL_FONT_ID, detailActions[static_cast<size_t>(i)].sub.c_str(), cardW - 32);
      renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX + 16, subY, sub.c_str(), fg);
      ay += cardH + cardGap;
    }

    if (scroll.overflows) {
      drawScrollbar(safe.x + safe.width - kOuterX - 5, actTop, trackH, scroll.thumbY, scroll.thumbH);
      drawOverflowFooter(safe.x + kOuterX, contentW, bodyBottom - kFooterH, kFooterH, scroll);
    }

    drawMenuButtonHints("Back", "Select");
    finishRender(true);
    return;
  }

  if (state == State::DOWNLOADS) {
    std::string badge = freebooks::formatByteSize(totalDownloadedBytes);
    if (sdSpaceKnown) {
      badge += " · " + freebooks::formatByteSize(sdFreeBytes) + " free";
    }
    drawHeader(safe, "Downloads", badge);

    int activePage = -1;
    if (downloadedBooks.empty()) {
      const int iconSize = 44;
      const int midY = bodyTop + std::max(24, (bodyBottom - bodyTop - 130) / 2);
      drawGlyphIcon(renderer, FreeBooksGlyph::DOWNLOADS, safe.x + (safe.width - iconSize) / 2, midY, iconSize, true);
      renderer.drawCenteredText(UI_12_FONT_ID, midY + iconSize + 14, "No Offline Books Yet", true, EpdFontFamily::BOLD);
      drawWrappedText(SMALL_FONT_ID, safe, kOuterX + 16, midY + iconSize + 14 + ui12H + 10, contentW - 32,
                      "Download public-domain EPUBs from Popular Charts, Categories, or Search to read offline.", 3,
                      true);
    } else {
      const int rowH = 62;
      const int rowBoxH = rowH - 6;
      const int total = static_cast<int>(downloadedBooks.size());
      const int maxVisFull = std::max(1, (bodyBottom - bodyTop) / rowH);
      const bool willOverflow = (total > maxVisFull);
      const int listBottom = willOverflow ? (bodyBottom - kFooterReserve) : bodyBottom;
      const int maxVisible = std::max(1, (listBottom - bodyTop) / rowH);
      const int trackH = maxVisible * rowH;
      const auto scroll = computePagedScrollMetrics(total, downloadSelected, maxVisible, bodyTop, trackH);
      const int rowW = scroll.overflows ? (contentW - 11) : contentW;
      activePage = scroll.curPage;

      const int textGap = 3;
      const int blockH = ui10H + textGap + smallH;
      const int pillH = std::max(20, smallH + 4);

      int y = bodyTop;
      for (int i = scroll.startIdx; i < scroll.startIdx + scroll.visibleCount; ++i) {
        const auto& db = downloadedBooks[static_cast<size_t>(i)];
        const bool sel = (i == downloadSelected);
        const bool nextSel = (i + 1 < scroll.startIdx + scroll.visibleCount) && (i + 1 == downloadSelected);
        const bool fg = efficientui::drawSelectableCard(renderer, safe.x + kOuterX, y, rowW, rowBoxH, 8, sel,
                                                        /*drawUnselectedBorder=*/false);
        if (!sel && !nextSel && (i + 1 < scroll.startIdx + scroll.visibleCount)) {
          renderer.drawLine(safe.x + kOuterX + 8, y + rowH - 3, safe.x + kOuterX + rowW - 8, y + rowH - 3, true);
        }

        const int titleY = y + std::max(4, (rowBoxH - blockH) / 2);
        const int subY = titleY + ui10H + textGap;
        const int pillY = titleY + std::max(0, (ui10H - pillH) / 2);
        const std::string rightTag = db.isPartial ? ("PARTIAL · " + freebooks::formatByteSize(db.sizeBytes))
                                                  : freebooks::formatByteSize(db.sizeBytes);
        const int pillW = drawPillBadge(safe.x + kOuterX + rowW - 10, pillY, rightTag.c_str(), fg);

        const std::string tLine = renderer.truncatedText(UI_10_FONT_ID, db.displayTitle.c_str(),
                                                         std::max(40, rowW - pillW - 24), EpdFontFamily::BOLD);
        renderer.drawText(UI_10_FONT_ID, safe.x + kOuterX + 14, titleY, tLine.c_str(), fg, EpdFontFamily::BOLD);

        const std::string sub = renderer.truncatedText(
            SMALL_FONT_ID, db.isPartial ? "Paused transfer · reopen book to resume or discard" : db.filename.c_str(),
            std::max(40, rowW - 28));
        renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX + 14, subY, sub.c_str(), fg);
        y += rowH;
      }

      if (scroll.overflows) {
        drawScrollbar(safe.x + safe.width - kOuterX - 5, bodyTop, trackH, scroll.thumbY, scroll.thumbH);
        drawOverflowFooter(safe.x + kOuterX, contentW, bodyBottom - kFooterH, kFooterH, scroll);
      }
    }

    const bool selPartial =
        !downloadedBooks.empty() && downloadedBooks[static_cast<size_t>(downloadSelected)].isPartial;
    drawMenuButtonHints("Back", downloadedBooks.empty() ? "" : (selPartial ? "Manage" : "Read"), "",
                        downloadedBooks.empty() ? "" : "Manage");
    finishRender(true, activePage);
    return;
  }

  if (state == State::DOWNLOAD_ACTION && !downloadedBooks.empty()) {
    const auto& db = downloadedBooks[static_cast<size_t>(downloadSelected)];
    drawHeader(safe, db.displayTitle.c_str(), db.isPartial ? "PARTIAL" : freebooks::formatByteSize(db.sizeBytes));

    const int infoH = smallH + 14;
    efficientui::drawStaticCard(renderer, safe.x + kOuterX, bodyTop, contentW, infoH, 6, 1, false);
    const std::string pathInfo = renderer.truncatedText(
        SMALL_FONT_ID, db.isPartial ? ("Paused file: " + db.filename + ".part").c_str() : db.fullPath.c_str(),
        contentW - 20);
    renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX + 10, bodyTop + (infoH - smallH) / 2, pathInfo.c_str(), true);

    struct ActRow {
      std::string title;
      std::string sub;
    };
    std::vector<ActRow> rows;
    if (db.isPartial) {
      rows.push_back({"Discard This Partial", "Frees " + freebooks::formatByteSize(db.sizeBytes) + " from SD card"});
      if (partialDownloadCount > 1) {
        char t[48];
        std::snprintf(t, sizeof(t), "Clear All %d Partial Downloads", partialDownloadCount);
        rows.push_back({t, "Removes all paused .part files in /Books/FreeBooks/"});
      }
    } else {
      rows.push_back({"Read Book", "Open in CrossDeck EPUB Reader"});
      rows.push_back({"Delete from SD", "Frees " + freebooks::formatByteSize(db.sizeBytes) + " from /Books/FreeBooks/"});
    }

    const int cardH = 76;
    const int cardGap = 12;
    const int textGap = 5;
    const int blockH = ui12H + textGap + smallH;
    int y = bodyTop + infoH + 14;
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
      const bool sel = (i == downloadActionSelected);
      const bool fg = efficientui::drawSelectableCard(renderer, safe.x + kOuterX, y, contentW, cardH, 10, sel,
                                                      /*drawUnselectedBorder=*/true, /*unselectedBorderWidth=*/2);
      const int titleY = y + std::max(8, (cardH - blockH) / 2);
      const int subY = titleY + ui12H + textGap;
      const std::string t =
          renderer.truncatedText(UI_12_FONT_ID, rows[static_cast<size_t>(i)].title.c_str(), contentW - 36,
                                 EpdFontFamily::BOLD);
      renderer.drawText(UI_12_FONT_ID, safe.x + kOuterX + 18, titleY, t.c_str(), fg, EpdFontFamily::BOLD);
      const std::string sub =
          renderer.truncatedText(SMALL_FONT_ID, rows[static_cast<size_t>(i)].sub.c_str(), contentW - 36);
      renderer.drawText(SMALL_FONT_ID, safe.x + kOuterX + 18, subY, sub.c_str(), fg);
      y += cardH + cardGap;
    }

    drawMenuButtonHints("Back", "Select");
    finishRender(true);
    return;
  }

  if (state == State::LOADING || state == State::DOWNLOADING) {
    drawHeader(safe, state == State::DOWNLOADING ? "Downloading EPUB" : "FreeBooks", statusBadge);

    const int cardW = std::min(contentW, 420);
    const int cardX = safe.x + (safe.width - cardW) / 2;
    const int innerXOff = (cardX - safe.x) + 18;
    const int innerW = cardW - 36;
    const int cardH = (state == State::DOWNLOADING) ? 184 : 118;
    const int cardTop = bodyTop + std::max(14, (bodyBottom - bodyTop - cardH) / 2);

    efficientui::drawStaticCard(renderer, cardX, cardTop, cardW, cardH, 10, 2, false);

    int cy = cardTop + 18;
    const std::string tLine = renderer.truncatedText(UI_12_FONT_ID, statusTitle.c_str(), innerW, EpdFontFamily::BOLD);
    const int tw = renderer.getTextWidth(UI_12_FONT_ID, tLine.c_str(), EpdFontFamily::BOLD);
    renderer.drawText(UI_12_FONT_ID, cardX + (cardW - tw) / 2, cy, tLine.c_str(), true, EpdFontFamily::BOLD);
    cy += ui12H + 10;

    cy = drawWrappedText(SMALL_FONT_ID, safe, innerXOff, cy, innerW, statusDetail, 2, true);

    if (state == State::DOWNLOADING) {
      const int barY = cardTop + 98;
      const int barH = 20;
      const int barR = efficientui::radius(6);
      if (progressTotal > 0) {
        const int pct =
            static_cast<int>(std::min<uint64_t>(100ULL, (static_cast<uint64_t>(progressDownloaded) * 100ULL) / progressTotal));
        char pctBuf[8];
        std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", pct);
        const int pctW = renderer.getTextWidth(UI_10_FONT_ID, pctBuf, EpdFontFamily::BOLD) + 10;
        const int barW = std::max(80, innerW - pctW);
        const int barX = cardX + 18;
        if (barR > 0) {
          renderer.drawRoundedRect(barX, barY, barW, barH, 2, barR, true);
        } else {
          renderer.drawRect(barX, barY, barW, barH, 2, true);
        }
        const int fillW = static_cast<int>(
            std::min<uint64_t>(static_cast<uint64_t>(barW - 6),
                               (static_cast<uint64_t>(barW - 6) * progressDownloaded) / progressTotal));
        if (fillW > 0) {
          renderer.fillRect(barX + 3, barY + 3, fillW, barH - 6, true);
        }
        renderer.drawText(UI_10_FONT_ID, barX + barW + 10, barY + std::max(0, (barH - ui10H) / 2), pctBuf, true,
                          EpdFontFamily::BOLD);
      } else {
        // Chunked transfer with unknown Content-Length: crisp sliding progress segment
        const int barW = innerW;
        const int barX = cardX + 18;
        if (barR > 0) {
          renderer.drawRoundedRect(barX, barY, barW, barH, 2, barR, true);
        } else {
          renderer.drawRect(barX, barY, barW, barH, 2, true);
        }
        const int trackInnerW = std::max(12, barW - 6);
        const int segW = std::max(24, trackInnerW / 3);
        const int maxTravel = std::max(1, trackInnerW - segW);
        const int step = static_cast<int>(progressPulseStep % 12);
        const int pos = (step <= 6) ? step : (12 - step);  // Smooth 0..6..0 bounce
        const int segX = barX + 3 + (maxTravel * pos) / 6;
        renderer.fillRect(segX, barY + 3, segW, barH - 6, true);
      }

      const int metricsY = barY + barH + 12;
      if (!statusMetrics.empty()) {
        const std::string mLine = renderer.truncatedText(SMALL_FONT_ID, statusMetrics.c_str(), innerW);
        const int mw = renderer.getTextWidth(SMALL_FONT_ID, mLine.c_str());
        renderer.drawText(SMALL_FONT_ID, cardX + (cardW - mw) / 2, metricsY, mLine.c_str(), true);
      }
      const std::string hint = renderer.truncatedText(SMALL_FONT_ID, "Press Back to pause safely (resumable)", innerW);
      const int hw = renderer.getTextWidth(SMALL_FONT_ID, hint.c_str());
      renderer.drawText(SMALL_FONT_ID, cardX + (cardW - hw) / 2, metricsY + smallH + 8, hint.c_str(), true);
      drawMenuButtonHints("Pause", "");
    } else {
      drawMenuButtonHints("Cancel", "");
    }

    // Clean refresh on initial entry; fast zero-flash updates on stage/progress ticks
    finishRender(state != lastRenderedState);
    return;
  }

  if (state == State::DONE) {
    drawHeader(safe, "Book Ready", "EPUB");

    const int iconSize = 44;
    const int cardW = std::min(contentW, 420);
    const int cardX = safe.x + (safe.width - cardW) / 2;
    const int innerXOff = (cardX - safe.x) + 18;
    const int innerW = cardW - 36;
    const int topY = bodyTop + std::max(16, (bodyBottom - bodyTop - 220) / 3);

    drawGlyphIcon(renderer, FreeBooksGlyph::CHECK, safe.x + (safe.width - iconSize) / 2, topY, iconSize, true);
    renderer.drawCenteredText(UI_12_FONT_ID, topY + iconSize + 12, "Saved for Offline Reading!", true,
                              EpdFontFamily::BOLD);

    const int cardTop = topY + iconSize + 12 + ui12H + 16;
    int cy = cardTop + 14;
    cy = drawWrappedText(UI_10_FONT_ID, safe, innerXOff, cy, innerW, selectedBook.title, 2, true);
    cy += 4;

    std::string detail = selectedBook.author.empty() ? freebooks::sourceName(selectedBook.source) : selectedBook.author;
    if (readyEpubBytes > 0) {
      detail += " · " + freebooks::formatByteSize(readyEpubBytes);
    }
    const std::string dLine = renderer.truncatedText(SMALL_FONT_ID, detail.c_str(), innerW);
    const int dw = renderer.getTextWidth(SMALL_FONT_ID, dLine.c_str());
    renderer.drawText(SMALL_FONT_ID, cardX + (cardW - dw) / 2, cy, dLine.c_str(), true);
    cy += smallH + 10;

    renderer.drawLine(cardX + 16, cy, cardX + cardW - 16, cy, true);
    cy += 8;

    const std::string pLine = renderer.truncatedText(SMALL_FONT_ID, readyEpubPath.c_str(), innerW);
    const int pw = renderer.getTextWidth(SMALL_FONT_ID, pLine.c_str());
    renderer.drawText(SMALL_FONT_ID, cardX + (cardW - pw) / 2, cy, pLine.c_str(), true);
    cy += smallH + 14;

    efficientui::drawStaticCard(renderer, cardX, cardTop, cardW, cy - cardTop, 10, 2, false);

    drawMenuButtonHints("Back", readyEpubPath.empty() ? "" : "Read Now");
    finishRender(true);
    return;
  }

  // State::ERROR
  drawHeader(safe, "FreeBooks", "Notice");
  const int iconSize = 44;
  const int cardW = std::min(contentW, 420);
  const int cardX = safe.x + (safe.width - cardW) / 2;
  const int innerXOff = (cardX - safe.x) + 18;
  const int innerW = cardW - 36;
  const int topY = bodyTop + std::max(16, (bodyBottom - bodyTop - 200) / 3);

  drawGlyphIcon(renderer, FreeBooksGlyph::ALERT, safe.x + (safe.width - iconSize) / 2, topY, iconSize, true);
  renderer.drawCenteredText(UI_12_FONT_ID, topY + iconSize + 12, "Could not complete request", true,
                            EpdFontFamily::BOLD);

  const int cardTop = topY + iconSize + 12 + ui12H + 16;
  const int textEndY = drawWrappedText(SMALL_FONT_ID, safe, innerXOff, cardTop + 14, innerW, errorMsg, 5, true);
  efficientui::drawStaticCard(renderer, cardX, cardTop, cardW, std::max(44, (textEndY - cardTop) + 10), 10, 1, false);

  drawMenuButtonHints("Back", "OK");
  finishRender(true);
}

}  // namespace apps
