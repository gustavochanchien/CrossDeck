#include "BenchmarkActivity.h"

#include <Arduino.h>
#include <BatteryMonitor.h>
#include <BitmapHelpers.h>
#include <BlePageTurner.h>
#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalDisplay.h>
#include <HalFrontlight.h>
#include <HalGPIO.h>
#include <HalMemory.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <HalTiltSensor.h>
#include <Logging.h>
#ifndef SIMULATOR
#include <WiFi.h>
#include <WiFiClient.h>
#endif

#include <Memory.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>

#include "CrossPointSettings.h"
#include "WifiCredentialStore.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "network/HttpDownloader.h"
#include "util/PowerEstimator.h"

namespace apps {
namespace {

constexpr int OUTER_X = 32;
constexpr unsigned long IMU_POLL_MS = 180;
constexpr const char* DIAG_SD_TMP_PATH = "/.crossink/_diag_bench.tmp";
constexpr unsigned long BATT_SAMPLE_MS = 5000;
constexpr unsigned long BATT_WIFI_CONNECT_TIMEOUT_MS = 8000;
constexpr unsigned long BATT_WIFI_RETRY_BACKOFF_MS = 15000;
constexpr unsigned long BATT_WIFI_DL_BURST_MS = 1600;
constexpr unsigned long BATT_BLE_SERVICE_MS = 250;
constexpr uint32_t BATT_BLE_SCAN_MS = 10000;
constexpr uint32_t BATT_CHECKPOINT_SEC = 60;
constexpr uint32_t BATT_FULL_REFRESH_EVERY = 12;
constexpr const char* kStudyDlFallbackUrl =
    "https://raw.githubusercontent.com/gustavochanchien/crossdeck-apps/main/catalog.json";
constexpr uint32_t DIAG_SD_CHUNK_BYTES = 256;
constexpr uint32_t DIAG_SD_LARGE_CHUNK_BYTES = 4096;
constexpr uint32_t DIAG_SD_CHUNKS = 64;  // 256 KB w/ 4 KB heap buf, or 16 KB stack fallback
constexpr uint8_t kFrontlightSteps[5] = {0, 25, 50, 75, 100};

enum StageRunState : uint8_t {
  STAGE_WAITING = 0,
  STAGE_ACTIVE = 1,
  STAGE_DONE = 2,
  STAGE_SKIPPED = 3,
};

// Two realistic book-prose pages in flash so alternating page turns flip real typography pixels.
constexpr const char* kBookPageA[] = {
    "Chapter IV — The Harbor Clock",
    "By the time the morning ferry rounded the breakwater, fog had thinned to a pale ribbon along the stone quay. "
    "Lanterns along the timber pier still burned amber against the salt mist as fishermen coiled damp hemp lines "
    "beside crates of silver mackerel.",
    "Julian adjusted the leather strap of his satchel and checked the pocket chronometer his grandfather had left "
    "him. Three minutes past six. Inside the customhouse, brass pendulums swung behind frosted glass, keeping "
    "steadier measure than any tide chart pinned to the wall.",
    "He opened the narrow notebook to a fresh leaf and copied the barometer reading from the harbor board. Falling "
    "pressure before noon meant squalls beyond the outer shoal, yet the mail packet rarely waited for fair weather "
    "once the sacks were sealed with red wax.",
    "Across the cobbled square, shutters rattled open above the bakery, releasing the warm scent of rye loaves and "
    "roasted chicory. A gull settled on the iron bollard, eyeing the quay with calm indifference while the bell "
    "tower struck the quarter hour.",
};

constexpr const char* kBookPageB[] = {
    "Chapter V — Letters from the Ridge",
    "High above the valley floor, the observatory dome caught the last copper glint of sunset while shadows pooled "
    "deep indigo among the cedar groves. Wind moved steadily through the telegraph wires, humming a low fifth that "
    "shifted whenever gusts swept over the granite saddle.",
    "Clara trimmed the brass lamp wick and spread the folded surveyor maps across the oak drafting table. Every "
    "contour line had been inked by hand during the previous autumn, marking dry creek beds, timber bridges, and "
    "stone cairns built by shepherds a century earlier.",
    "Near the eastern margin, a faint pencil annotation noted an unmarked spring half a mile below the fire tower. "
    "If the cistern at the relay station ran low before October rains arrived, that narrow seam in the basalt cliff "
    "would be worth more than any supply wagon climbing the switchbacks.",
    "She weighed the corners of the parchment with smooth river pebbles, poured a cup of dark tea from the tin "
    "kettle, and listened to the distant click of the anemometer counting each gust into the quiet mountain night.",
};

void formatElapsedHms(const uint32_t totalSec, char* out, const size_t cap) {
  const uint32_t h = totalSec / 3600u;
  const uint32_t m = (totalSec % 3600u) / 60u;
  const uint32_t s = totalSec % 60u;
  std::snprintf(out, cap, "%02u:%02u:%02u", static_cast<unsigned>(h), static_cast<unsigned>(m),
                static_cast<unsigned>(s));
}

const char* batteryProfileDesc(const bench::BatteryProfile p, const bool bleSupported, const bool hasFrontlight) {
  switch (p) {
    case bench::BatteryProfile::FullPowerStudy:
      return "Auto 5-stage study: Idle, Turns, BLE, Wi-Fi Idle & DL";
    case bench::BatteryProfile::PageTurnsRead:
      return "Alternating book pages every 15s (reading cadence)";
    case bench::BatteryProfile::WifiDownload:
      return "Sustained Wi-Fi HTTP download (measures %/hr & %/10MB)";
    case bench::BatteryProfile::BleDrain:
      return bleSupported ? "Keep BLE radio active + scan cycle every 15s" : "BLE radio not compiled in on this build";
    case bench::BatteryProfile::IdleFrontlight:
    default:
      return hasFrontlight ? "Static screen baseline with frontlight held ON"
                           : "Static screen baseline (no frontlight on board)";
  }
}

void drawWrappedProse(const GfxRenderer& renderer, const int fontId, const int x, const int startY, const int maxW,
                      const int maxY, const char* const* paras, const size_t paraCount) {
  const int lineH = renderer.getLineHeight(fontId) + 3;
  int y = startY;
  char lineBuf[96];

  for (size_t pi = 0; pi < paraCount && y + lineH <= maxY; ++pi) {
    const char* p = paras[pi];
    const bool isHeading = (pi == 0);
    const auto style = isHeading ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    size_t lineLen = 0;
    lineBuf[0] = '\0';

    while (*p != '\0' && y + lineH <= maxY) {
      while (*p == ' ') ++p;
      if (*p == '\0') break;
      const char* wStart = p;
      while (*p != '\0' && *p != ' ') ++p;
      const size_t wLen = static_cast<size_t>(p - wStart);

      char candidate[96];
      size_t candLen = 0;
      if (lineLen > 0) {
        if (lineLen + 1 + wLen < sizeof(candidate)) {
          std::memcpy(candidate, lineBuf, lineLen);
          candidate[lineLen] = ' ';
          std::memcpy(candidate + lineLen + 1, wStart, wLen);
          candLen = lineLen + 1 + wLen;
          candidate[candLen] = '\0';
        } else {
          candLen = sizeof(candidate);  // force flush
        }
      } else {
        const size_t copyLen = std::min(wLen, sizeof(candidate) - 1);
        std::memcpy(candidate, wStart, copyLen);
        candLen = copyLen;
        candidate[candLen] = '\0';
      }

      if (lineLen > 0 && (candLen >= sizeof(candidate) || renderer.getTextWidth(fontId, candidate, style) > maxW)) {
        renderer.drawText(fontId, x, y, lineBuf, true, style);
        y += lineH;
        const size_t copyLen = std::min(wLen, sizeof(lineBuf) - 1);
        std::memcpy(lineBuf, wStart, copyLen);
        lineLen = copyLen;
        lineBuf[lineLen] = '\0';
      } else {
        std::memcpy(lineBuf, candidate, candLen + 1);
        lineLen = candLen;
      }
    }
    if (lineLen > 0 && y + lineH <= maxY) {
      renderer.drawText(fontId, x, y, lineBuf, true, style);
      y += lineH;
    }
    y += isHeading ? 8 : 10;
  }
}

const char* controllerFallbackName(const BoardConfig::DisplayController c) {
  switch (c) {
    case BoardConfig::DisplayController::SSD1677:
      return "SSD1677";
    case BoardConfig::DisplayController::UC8253:
      return "UC8253";
    case BoardConfig::DisplayController::ED2208:
      return "ED2208";
    case BoardConfig::DisplayController::LgfxEpd:
      return "LovyanGFX";
    case BoardConfig::DisplayController::IT8951:
      return "IT8951";
    case BoardConfig::DisplayController::UC8279:
      return "UC8279";
    case BoardConfig::DisplayController::UC8179:
      return "UC8179";
    case BoardConfig::DisplayController::UC8279C:
      return "UC8279C";
  }
  return "EPD";
}

const char* liveControllerName() {
  const char* live = display.controllerName();
  return (live && live[0] != '\0') ? live : controllerFallbackName(BoardConfig::ACTIVE.displayController);
}

const char* grayscaleCapLabel(const GfxRenderer& renderer) {
  if (renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Direct).supported()) return "4-Lvl Direct";
  if (renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Absolute).supported()) return "4-Lvl Abs";
  if (renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Overlay).supported()) return "4-Lvl Overlay";
  return "1-Bit BW";
}

void formatGbOrMb(const uint64_t bytes, char* out, const size_t outCap) {
  constexpr uint64_t MIB = 1024ull * 1024ull;
  constexpr uint64_t GIB = 1024ull * MIB;
  if (bytes == 0) {
    std::snprintf(out, outCap, "None");
  } else if (bytes >= GIB) {
    const uint64_t tenths = (bytes * 10ull + GIB / 2ull) / GIB;
    std::snprintf(out, outCap, "%u.%u GB", static_cast<unsigned>(tenths / 10ull),
                  static_cast<unsigned>(tenths % 10ull));
  } else {
    std::snprintf(out, outCap, "%u MB", static_cast<unsigned>((bytes + MIB / 2ull) / MIB));
  }
}

void drawStatusBadge(const GfxRenderer& renderer, const int rightX, const int y, const bench::CheckStatus status) {
  const char* tag = bench::statusTag(status);
  const int tw = renderer.getTextWidth(SMALL_FONT_ID, tag, EpdFontFamily::BOLD);
  const int bw = tw + 12;
  const int bh = 20;
  const int bx = rightX - bw;
  if (status == bench::CheckStatus::Pass) {
    renderer.fillRoundedRect(bx, y, bw, bh, 5, Color::Black);
    renderer.drawText(SMALL_FONT_ID, bx + 6, y + 2, tag, false, EpdFontFamily::BOLD);
  } else {
    renderer.fillRoundedRect(bx, y, bw, bh, 5, Color::White);
    renderer.drawRoundedRect(bx, y, bw, bh, (status == bench::CheckStatus::Fail) ? 2 : 1, 5, true);
    renderer.drawText(SMALL_FONT_ID, bx + 6, y + 2, tag, true, EpdFontFamily::BOLD);
  }
}

const char* inputBtnLabel(const int idx) {
  switch (idx) {
    case 0:
      return "Back";
    case 1:
      return "Select";
    case 2:
      return "Left";
    case 3:
      return "Right";
    case 4:
      return "Up";
    case 5:
      return "Down";
    default:
      return "?";
  }
}

}  // namespace

const char* BenchmarkActivity::tabTitle(const int tab) {
  switch (tab) {
    case 0:
      return "Diag";
    case 1:
      return "Refresh";
    case 2:
      return "Gray";
    case 3:
      return "Pixels";
    case 4:
      return "Inputs";
    case 5:
    default:
      return "Battery";
  }
}

const char* BenchmarkActivity::refreshModeLabel(const RefreshModeChoice mode) {
  switch (mode) {
    case RefreshModeChoice::Turbo:
      return "TURBO";
    case RefreshModeChoice::Fast:
      return "FAST";
    case RefreshModeChoice::Half:
      return "HALF";
    case RefreshModeChoice::Full:
    default:
      return "FULL";
  }
}

BenchmarkActivity::RefreshModeChoice BenchmarkActivity::nextRefreshMode(const RefreshModeChoice cur,
                                                                        const bool turboSupported) {
  const int next = (static_cast<int>(cur) + 1) % 4;
  if (next == static_cast<int>(RefreshModeChoice::Turbo) && !turboSupported) {
    return RefreshModeChoice::Fast;
  }
  return static_cast<RefreshModeChoice>(next);
}

void BenchmarkActivity::ensureImuForInputsTab(const bool wantActive) {
#ifndef SIMULATOR
  if (wantActive && !imuAcquired && halTiltSensor.isAvailable()) {
    imuAcquired = halTiltSensor.acquireAppSensor();
  } else if (!wantActive && imuAcquired) {
    halTiltSensor.releaseAppSensor();
    imuAcquired = false;
  }
#else
  (void)wantActive;
#endif
}

void BenchmarkActivity::sampleBatteryLive(uint16_t& outPct, uint16_t& outMv) const {
  outPct = powerManager.getBatteryPercentage();
#ifndef SIMULATOR
  static const BatteryMonitor battery;
  outMv = battery.readMillivolts();
#else
  outMv = 3950u;
#endif
}

void BenchmarkActivity::loadLastBatteryResult() {
  std::string raw;
  bench::BatteryBenchResult parsed{};
  if (Storage.readFileToString("BENCH", bench::kBatteryBenchPath, 512, raw) && !raw.empty()) {
    bench::parseBatteryResultJson(raw.c_str(), parsed);
  }
  {
    RenderLock lock(*this);
    battLastSaved = parsed;
  }
}

void BenchmarkActivity::saveBatteryCheckpoint(const bench::BatteryBenchResult& res) {
  if (!Storage.ensureDirectoryExists("/.crossink")) {
    LOG_ERR("BENCH", "Failed to ensure /.crossink for battery checkpoint");
    return;
  }
  char jsonBuf[352];
  const size_t n = bench::formatBatteryResultJson(res, jsonBuf, sizeof(jsonBuf));
  if (n == 0) {
    LOG_ERR("BENCH", "Failed to format battery checkpoint JSON");
    return;
  }
  if (!Storage.writeFile(bench::kBatteryBenchPath, String(jsonBuf))) {
    LOG_ERR("BENCH", "Failed to write %s", bench::kBatteryBenchPath);
  }
}

void BenchmarkActivity::loadLastPowerProfile() {
  std::string raw;
  bench::DevicePowerProfile parsed{};
  if (Storage.readFileToString("BENCH", bench::kPowerProfilePath, 640, raw) && !raw.empty()) {
    bench::parsePowerProfileJson(raw.c_str(), parsed);
  }
  {
    RenderLock lock(*this);
    lastPowerProfile = parsed;
  }
}

void BenchmarkActivity::savePowerProfileCheckpoint(const bench::DevicePowerProfile& prof) {
  if (!Storage.ensureDirectoryExists("/.crossink")) {
    LOG_ERR("BENCH", "Failed to ensure /.crossink for power profile");
    return;
  }
  char jsonBuf[512];
  const size_t n = bench::formatPowerProfileJson(prof, jsonBuf, sizeof(jsonBuf));
  if (n == 0) {
    LOG_ERR("BENCH", "Failed to format power profile JSON");
    return;
  }
  if (!Storage.writeFile(bench::kPowerProfilePath, String(jsonBuf))) {
    LOG_ERR("BENCH", "Failed to write %s", bench::kPowerProfilePath);
    return;
  }
  PowerEstimator::invalidateDeviceProfile();
  if (prof.valid && prof.wifiDlPctPerHrTenths > 0u) {
    PowerEstimator::setDeviceProfileRate(static_cast<float>(prof.wifiDlPctPerHrTenths) * 0.1f,
                                         static_cast<float>(prof.wifiDlMvPerHr) / 60.0f);
  }
}

void BenchmarkActivity::releaseBatterySubsystems() {
#ifndef SIMULATOR
  if (battWifiActivated) {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    battWifiActivated = false;
  }
  battWifiConnecting = false;
#endif
  if (battBleActivated) {
    bleturner::scan(0);
    bleturner::switchOff();
    SETTINGS.ble.enabled = battSavedBleEnabled;
    battBleActivated = false;
  }
  if (battFrontlightOverridden && savedFrontlightPresent) {
    Frontlight.setBrightness(savedFrontlightLevel);
    Frontlight.setOn(savedFrontlightOn);
    battFrontlightOverridden = false;
  }
}

bool BenchmarkActivity::beginWifiAttempt(const size_t credIndex) {
#ifndef SIMULATOR
  const size_t total = WIFI_STORE.getCredentialCount();
  if (total == 0 || credIndex >= total) return false;

  std::optional<WifiCredential> picked;
  const std::string lastSsid = WIFI_STORE.getLastConnectedSsid();
  const auto lastCred = !lastSsid.empty() ? WIFI_STORE.findCredential(lastSsid) : std::nullopt;
  if (lastCred.has_value()) {
    if (credIndex == 0) {
      picked = lastCred;
    } else {
      size_t seen = 1;
      for (size_t i = 0; i < total; ++i) {
        auto c = WIFI_STORE.getCredentialAt(i);
        if (!c || c->ssid == lastCred->ssid) continue;
        if (seen == credIndex) {
          picked = std::move(c);
          break;
        }
        ++seen;
      }
    }
  } else {
    picked = WIFI_STORE.getCredentialAt(credIndex);
  }

  if (!picked || picked->ssid.empty()) return false;

  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setScanMethod(WIFI_FAST_SCAN);
  WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SECURITY);
  // Use modem sleep during Wi-Fi Idle to reflect realistic power-managed idle;
  // full active RX (setSleep(false)) is enabled when Wi-Fi Download starts.
  const auto activeProfile = static_cast<bench::BatteryProfile>(battProfileIdx.load(std::memory_order_relaxed));
  WiFi.setSleep(activeProfile == bench::BatteryProfile::FullPowerStudy && studyStage == bench::StudyStage::WifiIdle);
  battWifiActivated = true;
  battWifiConnecting = true;
  battWifiAttemptMs = millis();
  if (picked->password.empty()) {
    WiFi.begin(picked->ssid.c_str());
  } else {
    WiFi.begin(picked->ssid.c_str(), picked->password.c_str());
  }
  {
    RenderLock lock(*this);
    std::snprintf(battRadioNote, sizeof(battRadioNote), "Connecting: %s", picked->ssid.c_str());
  }
  return true;
#else
  (void)credIndex;
  return false;
#endif
}

bool BenchmarkActivity::runWifiKeepaliveProbe() {
#ifndef SIMULATOR
  if (WiFi.status() != WL_CONNECTED) return false;
  WiFiClient client;
  client.setTimeout(2000);
  client.setConnectionTimeout(2000);

  bool ok = false;
  if (client.connect("connectivitycheck.gstatic.com", 80)) {
    static constexpr const char kReq[] =
        "HEAD /generate_204 HTTP/1.1\r\nHost: connectivitycheck.gstatic.com\r\nConnection: close\r\n\r\n";
    client.write(reinterpret_cast<const uint8_t*>(kReq), sizeof(kReq) - 1);
    const unsigned long deadline = millis() + 1200ul;
    while (client.connected() && client.available() == 0 && static_cast<long>(deadline - millis()) > 0) {
      delay(20);
      yield();
    }
    if (client.available() > 0) {
      char resp[64];
      const int n = client.read(reinterpret_cast<uint8_t*>(resp), sizeof(resp) - 1);
      if (n > 0) {
        resp[n] = '\0';
        ok = (std::strncmp(resp, "HTTP/", 5) == 0);
      }
    }
    client.stop();
  }

  if (!ok) {
    const IPAddress gw = WiFi.gatewayIP();
    if (gw != IPAddress(0, 0, 0, 0) && client.connect(gw, 80)) {
      ok = true;
      client.stop();
    }
  }
  return ok;
#else
  return true;
#endif
}

bool BenchmarkActivity::runWifiDownloadBurst(const uint32_t maxDurationMs, uint32_t& outBytes, uint32_t& outElapsedMs) {
  outBytes = 0;
  outElapsedMs = 0;
#ifndef SIMULATOR
  if (WiFi.status() != WL_CONNECTED) return false;

  const unsigned long t0 = millis();
  const unsigned long deadline = t0 + maxDurationMs;

  // Primary: plain HTTP 256 KB stream into a small stack discard buffer (zero TLS heap overhead).
  {
    WiFiClient client;
    client.setTimeout(2000);
    client.setConnectionTimeout(2000);
    if (client.connect("speed.cloudflare.com", 80)) {
      static constexpr const char kReq[] =
          "GET /__down?bytes=262144 HTTP/1.1\r\n"
          "Host: speed.cloudflare.com\r\n"
          "Connection: close\r\n\r\n";
      client.write(reinterpret_cast<const uint8_t*>(kReq), sizeof(kReq) - 1);

      uint8_t discardBuf[512];
      bool headersDone = false;
      bool statusOk = false;
      uint8_t crlfState = 0;
      char statusLine[16];
      size_t statusLen = 0;
      uint32_t bodyBytes = 0;

      while (static_cast<long>(deadline - millis()) > 0 && (client.connected() || client.available() > 0)) {
        const int avail = client.available();
        if (avail <= 0) {
          delay(10);
          yield();
          continue;
        }
        const size_t toRead = std::min<size_t>(static_cast<size_t>(avail), sizeof(discardBuf));
        const int n = client.read(discardBuf, toRead);
        if (n <= 0) break;
        if (headersDone) {
          bodyBytes += static_cast<uint32_t>(n);
        } else {
          for (int i = 0; i < n; ++i) {
            const uint8_t b = discardBuf[i];
            if (statusLen < sizeof(statusLine) - 1 && b != '\r' && b != '\n') {
              statusLine[statusLen++] = static_cast<char>(b);
            }
            if ((crlfState == 0 && b == '\r') || (crlfState == 1 && b == '\n') || (crlfState == 2 && b == '\r') ||
                (crlfState == 3 && b == '\n')) {
              crlfState++;
              if (crlfState == 4) {
                headersDone = true;
                statusLine[statusLen] = '\0';
                statusOk = (std::strstr(statusLine, " 200") != nullptr);
                if (!statusOk) break;
                bodyBytes += static_cast<uint32_t>(n - i - 1);
                break;
              }
            } else {
              crlfState = (b == '\r') ? 1 : 0;
            }
          }
          if (headersDone && !statusOk) break;
        }
        yield();
      }
      client.stop();
      if (statusOk && bodyBytes > 0u) {
        outBytes = bodyBytes;
        outElapsedMs = std::max<uint32_t>(1u, static_cast<uint32_t>(millis() - t0));
        return true;
      }
    }
  }

  // Fallback: HTTPS raw catalog stream (guarded by wolfSSL heap headroom floor).
  if (ESP.getFreeHeap() >= HttpDownloader::MIN_TLS_FREE_HEAP &&
      ESP.getMaxAllocHeap() >= HttpDownloader::MIN_TLS_MAX_ALLOC && static_cast<long>(deadline - millis()) > 300) {
    const unsigned long tTls = millis();
    uint32_t tlsBytes = 0;
    const bool ok = HttpDownloader::fetchUrl(kStudyDlFallbackUrl, [&](const uint8_t*, const size_t len) -> bool {
      tlsBytes += static_cast<uint32_t>(len);
      return static_cast<long>(deadline - millis()) > 0;
    });
    if (ok && tlsBytes > 0u) {
      outBytes = tlsBytes;
      outElapsedMs = std::max<uint32_t>(1u, static_cast<uint32_t>(millis() - tTls));
      return true;
    }
  }
  return false;
#else
  (void)maxDurationMs;
  outBytes = 262144u;
  outElapsedMs = 1000u;
  return true;
#endif
}

void BenchmarkActivity::enterStudyStage(const bench::StudyStage stage) {
  const unsigned long now = millis();
  studyStage = stage;
  studyStageStartMs = now;
  studyStageBaseMs = 0;
  studyStageSettled = false;
  studyStageBaseTurns = 0;
  studyStageBaseDlBytes = 0;
  studyStageBaseDlMs = 0;
  battLastActionMs = now;

  const int sIdx = static_cast<int>(stage);
  {
    RenderLock lock(*this);
    studyStageStates[sIdx] = STAGE_ACTIVE;
    studyStageElapsedSec = 0;
    studyStageInSettle = true;
    battRadioNote[0] = '\0';
  }

  if (stage == bench::StudyStage::Idle) {
    releaseBatterySubsystems();
    if (savedFrontlightPresent) {
      Frontlight.setOn(false);
      battFrontlightOverridden = true;
    }
    {
      RenderLock lock(*this);
      std::snprintf(battRadioNote, sizeof(battRadioNote), "Radios off · 10s settle");
    }
  } else if (stage == bench::StudyStage::Ble) {
    if (!bleturner::status().compiledIn) {
      {
        RenderLock lock(*this);
        studyStageStates[sIdx] = STAGE_SKIPPED;
        std::snprintf(studyStageSummary[sIdx], sizeof(studyStageSummary[sIdx]), "Skipped (No BLE)");
      }
      enterStudyStage(bench::StudyStage::PageTurns);
      return;
    }
    battSavedBleEnabled = SETTINGS.ble.enabled;
    SETTINGS.ble.enabled = 1;
    battBleActivated = true;
    battLastBleServiceMs = now;
    const bool started = bleturner::switchOn();
    if (started) {
      bleturner::scan(BATT_BLE_SCAN_MS);
    }
    {
      RenderLock lock(*this);
      std::snprintf(battRadioNote, sizeof(battRadioNote),
                    started ? "BLE active scanning · 10s settle" : "BLE start pending...");
    }
  } else if (stage == bench::StudyStage::PageTurns) {
    if (battBleActivated) {
      bleturner::scan(0);
      bleturner::switchOff();
      SETTINGS.ble.enabled = battSavedBleEnabled;
      battBleActivated = false;
    }
    {
      RenderLock lock(*this);
      battLive.turns = 0;
      battPendingFullRefresh = true;
      std::snprintf(battRadioNote, sizeof(battRadioNote), "Alternating book pages every 2s");
    }
  } else if (stage == bench::StudyStage::WifiIdle) {
    // Tear down BLE cleanly before measuring pre-Wi-Fi resting voltage!
    if (battBleActivated) {
      bleturner::scan(0);
      bleturner::switchOff();
      SETTINGS.ble.enabled = battSavedBleEnabled;
      battBleActivated = false;
    }
    uint16_t restPct = 0;
    uint16_t restMv = 0;
    sampleBatteryLive(restPct, restMv);
    studyPreWifiRestingMv = restMv;
    studyWifiSagMeasured = false;
    studyWifiConnectedMs = 0;
    studyWifiAvailable = false;

#ifndef SIMULATOR
    if (WiFi.status() == WL_CONNECTED) {
      studyWifiConnectedMs = now;
      studyWifiAvailable = true;
      battWifiConnecting = false;
      RenderLock lock(*this);
      std::snprintf(battRadioNote, sizeof(battRadioNote), "Wi-Fi: %s (%ddBm)", WiFi.SSID().c_str(), WiFi.RSSI());
    } else {
      WIFI_STORE.loadFromFile();
      if (WIFI_STORE.getCredentialCount() == 0) {
        {
          RenderLock lock(*this);
          studyStageStates[static_cast<int>(bench::StudyStage::WifiIdle)] = STAGE_SKIPPED;
          studyStageStates[static_cast<int>(bench::StudyStage::WifiDownload)] = STAGE_SKIPPED;
          std::snprintf(studyStageSummary[static_cast<int>(bench::StudyStage::WifiIdle)], sizeof(studyStageSummary[0]),
                        "Skipped (No Wi-Fi)");
          std::snprintf(studyStageSummary[static_cast<int>(bench::StudyStage::WifiDownload)],
                        sizeof(studyStageSummary[0]), "Skipped (No Wi-Fi)");
        }
        // Finalize study right away without Wi-Fi stages.
        bench::DevicePowerProfile finalProf{};
        {
          RenderLock lock(*this);
          studyLiveProfile.endPct = restPct;
          studyLiveProfile.endMv = restMv;
          bench::mergePowerProfileBaseline(studyLiveProfile, lastPowerProfile, true);
          lastPowerProfile = studyLiveProfile;
          finalProf = studyLiveProfile;
        }
        savePowerProfileCheckpoint(finalProf);
        stopBatteryTest("Study Complete");
        return;
      }
      battWifiCredIdx = 0;
      battWifiRetryAfterMs = 0;
      beginWifiAttempt(0);
    }
#else
    studyWifiConnectedMs = now;
    studyWifiAvailable = true;
#endif
  } else if (stage == bench::StudyStage::WifiDownload) {
    battDlBytes = 0;
    battDlActiveMs = 0;
    battLastActionMs = 0;
#ifndef SIMULATOR
    if (WiFi.status() == WL_CONNECTED) {
      WiFi.setSleep(false);
    }
    if (!studyWifiAvailable && WiFi.status() != WL_CONNECTED) {
      {
        RenderLock lock(*this);
        studyStageStates[sIdx] = STAGE_SKIPPED;
        std::snprintf(studyStageSummary[sIdx], sizeof(studyStageSummary[sIdx]), "Skipped (No Wi-Fi)");
      }
      bench::DevicePowerProfile finalProf{};
      uint16_t pct = 0, mv = 0;
      sampleBatteryLive(pct, mv);
      {
        RenderLock lock(*this);
        studyLiveProfile.endPct = pct;
        studyLiveProfile.endMv = mv;
        bench::mergePowerProfileBaseline(studyLiveProfile, lastPowerProfile, true);
        lastPowerProfile = studyLiveProfile;
        finalProf = studyLiveProfile;
      }
      savePowerProfileCheckpoint(finalProf);
      stopBatteryTest("Study Complete");
      return;
    }
#endif
    {
      RenderLock lock(*this);
      std::snprintf(battRadioNote, sizeof(battRadioNote), "Streaming HTTP payload · 10s settle");
    }
  }
  userDirty.store(true, std::memory_order_release);
}

void BenchmarkActivity::finishCurrentStudyStage(const bool aborted) {
  const unsigned long now = millis();
  uint16_t curPct = 0;
  uint16_t curMv = 0;
  sampleBatteryLive(curPct, curMv);

  const uint16_t basePct = studyStageSettled ? studyStageBasePct : studyLiveProfile.startPct;
  const uint16_t baseMv = studyStageSettled ? studyStageBaseMv : studyLiveProfile.startMv;
  const uint32_t settledSec = studyStageSettled ? static_cast<uint32_t>((now - studyStageBaseMs) / 1000ul)
                                                : static_cast<uint32_t>((now - studyStageStartMs) / 1000ul);

  const uint32_t mvHr = (settledSec >= 10u) ? bench::batteryDrainMvPerHr(baseMv, curMv, settledSec) : 0u;
  const uint32_t pctHrT =
      (settledSec >= 10u) ? bench::batteryStagePctPerHrTenths(basePct, curPct, baseMv, curMv, settledSec) : 0u;

  const int sIdx = static_cast<int>(studyStage);
  bench::DevicePowerProfile snap{};
  {
    RenderLock lock(*this);
    studyLiveProfile.valid = true;
    studyLiveProfile.endPct = curPct;
    studyLiveProfile.endMv = curMv;
    if (!aborted) {
      studyStageStates[sIdx] = STAGE_DONE;
    }

    switch (studyStage) {
      case bench::StudyStage::Idle:
        studyLiveProfile.idleMvPerHr = mvHr;
        studyLiveProfile.idlePctPerHrTenths = pctHrT;
        std::snprintf(studyStageSummary[sIdx], sizeof(studyStageSummary[sIdx]), "%u.%u%%/h · %umV/h",
                      static_cast<unsigned>(pctHrT / 10u), static_cast<unsigned>(pctHrT % 10u),
                      static_cast<unsigned>(mvHr));
        break;
      case bench::StudyStage::PageTurns: {
        const uint32_t settledTurns =
            (battLive.turns > studyStageBaseTurns) ? (battLive.turns - studyStageBaseTurns) : battLive.turns;
        const uint32_t tPctT =
            bench::batteryStageTurnsPerPctTenths(settledTurns, basePct, curPct, baseMv, curMv, settledSec);
        studyLiveProfile.pageTurnMvPerHr = mvHr;
        studyLiveProfile.pageTurnPctPerHrTenths = pctHrT;
        studyLiveProfile.pageTurnsPerPctTenths = tPctT;
        std::snprintf(studyStageSummary[sIdx], sizeof(studyStageSummary[sIdx]), "%u.%u t/1%% · %u.%u%%/h",
                      static_cast<unsigned>(tPctT / 10u), static_cast<unsigned>(tPctT % 10u),
                      static_cast<unsigned>(pctHrT / 10u), static_cast<unsigned>(pctHrT % 10u));
        break;
      }
      case bench::StudyStage::Ble:
        studyLiveProfile.bleMvPerHr = mvHr;
        studyLiveProfile.blePctPerHrTenths = pctHrT;
        std::snprintf(studyStageSummary[sIdx], sizeof(studyStageSummary[sIdx]), "%u.%u%%/h · %umV/h",
                      static_cast<unsigned>(pctHrT / 10u), static_cast<unsigned>(pctHrT % 10u),
                      static_cast<unsigned>(mvHr));
        break;
      case bench::StudyStage::WifiIdle:
        studyLiveProfile.wifiIdleMvPerHr = mvHr;
        studyLiveProfile.wifiIdlePctPerHrTenths = pctHrT;
        std::snprintf(studyStageSummary[sIdx], sizeof(studyStageSummary[sIdx]), "%u.%u%%/h · Sag %umV",
                      static_cast<unsigned>(pctHrT / 10u), static_cast<unsigned>(pctHrT % 10u),
                      static_cast<unsigned>(studyLiveProfile.wifiSagMv));
        break;
      case bench::StudyStage::WifiDownload: {
        const uint64_t bytes =
            (battDlBytes > studyStageBaseDlBytes) ? (battDlBytes - studyStageBaseDlBytes) : battDlBytes;
        const uint32_t actMs =
            (battDlActiveMs > studyStageBaseDlMs) ? (battDlActiveMs - studyStageBaseDlMs) : battDlActiveMs;
        const uint32_t kbps =
            (actMs > 0u) ? static_cast<uint32_t>((bytes * 1000ull) / (1024ull * static_cast<uint64_t>(actMs))) : 0u;
        studyLiveProfile.wifiDlMvPerHr = mvHr;
        studyLiveProfile.wifiDlPctPerHrTenths = pctHrT;
        studyLiveProfile.wifiDlAvgKbps = kbps;
        std::snprintf(studyStageSummary[sIdx], sizeof(studyStageSummary[sIdx]), "%u.%u%%/h · %uKB/s",
                      static_cast<unsigned>(pctHrT / 10u), static_cast<unsigned>(pctHrT % 10u),
                      static_cast<unsigned>(kbps));
        break;
      }
    }

    const bool completedAll = (!aborted && studyStage == bench::StudyStage::WifiDownload);
    bench::mergePowerProfileBaseline(studyLiveProfile, lastPowerProfile, completedAll);
    if (completedAll || !lastPowerProfile.valid) {
      lastPowerProfile = studyLiveProfile;
    }
    snap = studyLiveProfile;
  }

  savePowerProfileCheckpoint(snap);
}

void BenchmarkActivity::tickPowerStudy() {
  const unsigned long now = millis();
  const uint32_t totalElapsedSec = static_cast<uint32_t>((now - battStartMs) / 1000ul);
  const uint32_t stageElapsedMs = static_cast<uint32_t>(now - studyStageStartMs);
  const uint32_t stageElapsedSec = stageElapsedMs / 1000ul;

  // Periodic battery sampling + safety floor & USB plug-in guard (every 5s)
  if (now - battLastSampleMs >= BATT_SAMPLE_MS) {
    battLastSampleMs = now;
    uint16_t pct = 0;
    uint16_t mv = 0;
    sampleBatteryLive(pct, mv);
    const bool usb = gpio.isUsbConnected();

    {
      RenderLock lock(*this);
      battLive.endPct = pct;
      battLive.endMv = mv;
      battLive.elapsedSec = totalElapsedSec;
      studyLiveProfile.endPct = pct;
      studyLiveProfile.endMv = mv;
      studyStageElapsedSec = stageElapsedSec;
    }

    const char* stopReason = nullptr;
    if (bench::batteryShouldStop(bench::BatteryStopTarget::Floor20, studyLiveProfile.startPct, pct, totalElapsedSec,
                                 usb, &stopReason)) {
      finishCurrentStudyStage(true);
      stopBatteryTest(stopReason);
      return;
    }
  }

  // Stage-specific radio/workload driver
  if (studyStage == bench::StudyStage::PageTurns) {
    if (!studyStageSettled && stageElapsedMs >= bench::kStudySettleMs) {
      uint16_t pct = 0, mv = 0;
      sampleBatteryLive(pct, mv);
      studyStageBasePct = pct;
      studyStageBaseMv = mv;
      studyStageBaseMs = now;
      studyStageBaseTurns = battLive.turns;
      studyStageSettled = true;
      RenderLock lock(*this);
      studyStageInSettle = false;
    }
    if (!frameInFlight.load(std::memory_order_acquire) && (now - battLastActionMs) >= 2000ul) {
      battLastActionMs = now;
      {
        RenderLock lock(*this);
        battLive.turns++;
        battLive.elapsedSec = totalElapsedSec;
        studyStageElapsedSec = stageElapsedSec;
        battPendingFullRefresh = (battLive.turns % BATT_FULL_REFRESH_EVERY) == 0u;
      }
      userDirty.store(true, std::memory_order_release);
    }
  } else if (studyStage == bench::StudyStage::Ble) {
    if (!studyStageSettled && stageElapsedMs >= bench::kStudySettleMs) {
      uint16_t pct = 0, mv = 0;
      sampleBatteryLive(pct, mv);
      studyStageBasePct = pct;
      studyStageBaseMv = mv;
      studyStageBaseMs = now;
      studyStageSettled = true;
      RenderLock lock(*this);
      studyStageInSettle = false;
      userDirty.store(true, std::memory_order_release);
    }
    if (now - battLastBleServiceMs >= BATT_BLE_SERVICE_MS) {
      battLastBleServiceMs = now;
      bleturner::service();
    }
    if ((now - battLastActionMs) >= 15000ul) {
      battLastActionMs = now;
      auto st = bleturner::status();
      if (!st.running && !st.starting && !st.stopping) {
        bleturner::switchOn();
        st = bleturner::status();
      }
      if (st.running && !st.scanning && !st.connected) {
        bleturner::scan(BATT_BLE_SCAN_MS);
        st = bleturner::status();
      }
      {
        RenderLock lock(*this);
        studyStageElapsedSec = stageElapsedSec;
        std::snprintf(battRadioNote, sizeof(battRadioNote),
                      st.running ? "BLE: %s (%u found)" : "BLE: Radio paused/low heap",
                      st.scanning ? "Scanning" : "Active", static_cast<unsigned>(bleturner::foundCount()));
      }
      userDirty.store(true, std::memory_order_release);
    }
  } else if (studyStage == bench::StudyStage::WifiIdle) {
#ifndef SIMULATOR
    if (battWifiConnecting) {
      if (WiFi.status() == WL_CONNECTED) {
        battWifiConnecting = false;
        studyWifiConnectedMs = now;
        studyWifiAvailable = true;
        {
          RenderLock lock(*this);
          studyStageElapsedSec = stageElapsedSec;
          std::snprintf(battRadioNote, sizeof(battRadioNote), "Wi-Fi: %s (%ddBm) · measuring sag", WiFi.SSID().c_str(),
                        WiFi.RSSI());
        }
        userDirty.store(true, std::memory_order_release);
      } else if (now - battWifiAttemptMs >= BATT_WIFI_CONNECT_TIMEOUT_MS) {
        WiFi.disconnect(false);
        battWifiCredIdx++;
        if (battWifiCredIdx < WIFI_STORE.getCredentialCount()) {
          beginWifiAttempt(battWifiCredIdx);
        } else {
          // Could not connect to any saved AP: skip Wi-Fi stages cleanly so study finishes.
          battWifiConnecting = false;
          {
            RenderLock lock(*this);
            studyStageStates[static_cast<int>(bench::StudyStage::WifiIdle)] = STAGE_SKIPPED;
            studyStageStates[static_cast<int>(bench::StudyStage::WifiDownload)] = STAGE_SKIPPED;
            std::snprintf(studyStageSummary[static_cast<int>(bench::StudyStage::WifiIdle)],
                          sizeof(studyStageSummary[0]), "Skipped (AP Unreach)");
            std::snprintf(studyStageSummary[static_cast<int>(bench::StudyStage::WifiDownload)],
                          sizeof(studyStageSummary[0]), "Skipped (AP Unreach)");
            bench::mergePowerProfileBaseline(studyLiveProfile, lastPowerProfile, true);
            lastPowerProfile = studyLiveProfile;
          }
          savePowerProfileCheckpoint(studyLiveProfile);
          stopBatteryTest("Study Complete");
          return;
        }
      }
    } else if (WiFi.status() == WL_CONNECTED) {
      if (studyWifiConnectedMs == 0) studyWifiConnectedMs = now;
      studyWifiAvailable = true;
      // Measure immediate Wi-Fi TX internal-resistance voltage sag ~3s after connection.
      if (!studyWifiSagMeasured && (now - studyWifiConnectedMs) >= bench::kStudyWifiSagDelayMs) {
        uint16_t pct = 0, loadedMv = 0;
        sampleBatteryLive(pct, loadedMv);
        const uint16_t sagMv = bench::batteryDropMv(studyPreWifiRestingMv, loadedMv);
        studyWifiSagMeasured = true;
        {
          RenderLock lock(*this);
          studyLiveProfile.wifiSagMv = sagMv;
          studyStageElapsedSec = stageElapsedSec;
          std::snprintf(battRadioNote, sizeof(battRadioNote), "Wi-Fi %ddBm · Sag %u mV", WiFi.RSSI(),
                        static_cast<unsigned>(sagMv));
        }
        userDirty.store(true, std::memory_order_release);
      }
      if (!studyStageSettled && (now - studyWifiConnectedMs) >= bench::kStudySettleMs) {
        uint16_t pct = 0, mv = 0;
        sampleBatteryLive(pct, mv);
        studyStageBasePct = pct;
        studyStageBaseMv = mv;
        studyStageBaseMs = now;
        studyStageSettled = true;
        RenderLock lock(*this);
        studyStageInSettle = false;
        userDirty.store(true, std::memory_order_release);
      }
      if ((now - battLastActionMs) >= 15000ul) {
        battLastActionMs = now;
        runWifiKeepaliveProbe();
        {
          RenderLock lock(*this);
          studyStageElapsedSec = stageElapsedSec;
          std::snprintf(battRadioNote, sizeof(battRadioNote), "Wi-Fi Idle %ddBm · Sag %u mV", WiFi.RSSI(),
                        static_cast<unsigned>(studyLiveProfile.wifiSagMv));
        }
        userDirty.store(true, std::memory_order_release);
      }
    }
#else
    if (!studyStageSettled && stageElapsedMs >= bench::kStudySettleMs) {
      studyStageBasePct = studyLiveProfile.endPct;
      studyStageBaseMv = studyLiveProfile.endMv;
      studyStageBaseMs = now;
      studyStageSettled = true;
      RenderLock lock(*this);
      studyStageInSettle = false;
    }
#endif
  } else if (studyStage == bench::StudyStage::WifiDownload) {
    if (!studyStageSettled && stageElapsedMs >= bench::kStudySettleMs) {
      uint16_t pct = 0, mv = 0;
      sampleBatteryLive(pct, mv);
      studyStageBasePct = pct;
      studyStageBaseMv = mv;
      studyStageBaseMs = now;
      studyStageBaseDlBytes = battDlBytes;
      studyStageBaseDlMs = battDlActiveMs;
      studyStageSettled = true;
      RenderLock lock(*this);
      studyStageInSettle = false;
      userDirty.store(true, std::memory_order_release);
    }
    if (battLastActionMs == 0 || (now - battLastActionMs) >= 2200ul) {
      battLastActionMs = now;
      uint32_t bytes = 0;
      uint32_t ms = 0;
      const bool ok = runWifiDownloadBurst(BATT_WIFI_DL_BURST_MS, bytes, ms);
      if (ok && bytes > 0u) {
        battDlBytes += bytes;
        battDlActiveMs += ms;
      }
      const uint32_t kbps =
          (battDlActiveMs > 0u)
              ? static_cast<uint32_t>((battDlBytes * 1000ull) / (1024ull * static_cast<uint64_t>(battDlActiveMs)))
              : 0u;
      {
        RenderLock lock(*this);
        if (ok) {
          battLive.probesOk++;
        } else {
          battLive.probesFail++;
        }
        battLive.dlAvgKbps = kbps;
        studyLiveProfile.wifiDlAvgKbps = kbps;
        studyStageElapsedSec = stageElapsedSec;
        const uint32_t mbTenths = static_cast<uint32_t>((battDlBytes * 10ull) / (1024ull * 1024ull));
        std::snprintf(battRadioNote, sizeof(battRadioNote), "DL %u KB/s · %u.%u MB (%u OK/%u Fail)",
                      static_cast<unsigned>(kbps), static_cast<unsigned>(mbTenths / 10u),
                      static_cast<unsigned>(mbTenths % 10u), static_cast<unsigned>(battLive.probesOk),
                      static_cast<unsigned>(battLive.probesFail));
      }
      userDirty.store(true, std::memory_order_release);
    }
  } else {
    // Stage 1: Idle Baseline
    if (!studyStageSettled && stageElapsedMs >= bench::kStudySettleMs) {
      uint16_t pct = 0, mv = 0;
      sampleBatteryLive(pct, mv);
      studyStageBasePct = pct;
      studyStageBaseMv = mv;
      studyStageBaseMs = now;
      studyStageSettled = true;
      RenderLock lock(*this);
      studyStageInSettle = false;
      std::snprintf(battRadioNote, sizeof(battRadioNote), "Radios off · Measuring idle slope");
      userDirty.store(true, std::memory_order_release);
    }
    if ((now - battLastActionMs) >= 15000ul) {
      battLastActionMs = now;
      {
        RenderLock lock(*this);
        studyStageElapsedSec = stageElapsedSec;
      }
      userDirty.store(true, std::memory_order_release);
    }
  }

  // Advance stage when stage duration completes
  if (stageElapsedSec >= studyStageTargetSec) {
    finishCurrentStudyStage(false);
    const int nextStageIdx = static_cast<int>(studyStage) + 1;
    if (nextStageIdx < bench::kStudyStageCount) {
      enterStudyStage(static_cast<bench::StudyStage>(nextStageIdx));
    } else {
      stopBatteryTest("Study Complete");
    }
  }
}

void BenchmarkActivity::startBatteryTest() {
  const auto profile = static_cast<bench::BatteryProfile>(battProfileIdx.load(std::memory_order_relaxed));
  const auto target = static_cast<bench::BatteryStopTarget>(battTargetIdx.load(std::memory_order_relaxed));

  // Clear previous notice
  {
    RenderLock lock(*this);
    battNotice[0] = '\0';
    battRadioNote[0] = '\0';
  }

  if (profile == bench::BatteryProfile::BleDrain && !bleturner::status().compiledIn) {
    RenderLock lock(*this);
    std::snprintf(battNotice, sizeof(battNotice), "BLE not supported on this build");
    userDirty.store(true, std::memory_order_release);
    return;
  }

  uint16_t pct = 0;
  uint16_t mv = 0;
  sampleBatteryLive(pct, mv);
  const bool usb = gpio.isUsbConnected();

  const auto checkTarget =
      (profile == bench::BatteryProfile::FullPowerStudy) ? bench::BatteryStopTarget::Floor20 : target;
  const char* earlyReason = nullptr;
  if (bench::batteryShouldStop(checkTarget, pct, pct, 0u, usb, &earlyReason)) {
    RenderLock lock(*this);
    battIdlePct = pct;
    battIdleMv = mv;
    battIdleUsb = usb;
    std::snprintf(battNotice, sizeof(battNotice), "Cannot start: %s", earlyReason ? earlyReason : "Stop condition");
    userDirty.store(true, std::memory_order_release);
    return;
  }

  const unsigned long now = millis();
  battStartMs = now;
  battLastSampleMs = now;
  battLastActionMs = now;
  battLastCheckpointSec = 0;
  battLastCheckpointPct = pct;
  battDlBytes = 0;
  battDlActiveMs = 0;

  if (profile == bench::BatteryProfile::FullPowerStudy) {
    studyActive = true;
    const auto durChoice = static_cast<bench::StudyStageDuration>(studyDurationIdx.load(std::memory_order_relaxed));
    const uint32_t stageSec = bench::studyStageDurationSec(durChoice);

    // Ensure clean baseline (radios off) before Stage 1
#ifndef SIMULATOR
    if (WiFi.getMode() != WIFI_OFF) {
      WiFi.disconnect(true);
      WiFi.mode(WIFI_OFF);
    }
#endif
    bleturner::stopNow(1000);

    uint32_t epochSec = 0;
    time_t utcNow = 0;
    if (halClock.utcNow(utcNow) && utcNow > 0) {
      epochSec = static_cast<uint32_t>(utcNow);
    }

    bench::DevicePowerProfile initProf{};
    initProf.valid = true;
    initProf.epochSec = epochSec;
    initProf.startPct = pct;
    initProf.endPct = pct;
    initProf.startMv = mv;
    initProf.endMv = mv;

    bench::BatteryBenchResult initial{};
    initial.valid = true;
    initial.profile = profile;
    initial.target = bench::BatteryStopTarget::Floor20;
    initial.startPct = pct;
    initial.endPct = pct;
    initial.startMv = mv;
    initial.endMv = mv;
    std::snprintf(initial.stopReason, sizeof(initial.stopReason), "Running");

    {
      RenderLock lock(*this);
      bench::mergePowerProfileBaseline(initProf, lastPowerProfile, false);
      studyLiveProfile = initProf;
      battLive = initial;
      studyStageTargetSec = stageSec;
      studyStageElapsedSec = 0;
      studyStageInSettle = true;
      for (int i = 0; i < bench::kStudyStageCount; ++i) {
        studyStageStates[i] = STAGE_WAITING;
        studyStageSummary[i][0] = '\0';
      }
    }

    battRunning.store(true, std::memory_order_release);
    enterStudyStage(bench::StudyStage::Idle);
    return;
  }

  studyActive = false;

  // Bring up subsystem required by standalone profile
  uint8_t flPct = 0;
  char initNote[64] = "";
  if (profile == bench::BatteryProfile::WifiDownload) {
#ifndef SIMULATOR
    if (WiFi.status() == WL_CONNECTED) {
      battWifiActivated = false;
      battWifiConnecting = false;
      battLastActionMs = 0;
      std::snprintf(initNote, sizeof(initNote), "Wi-Fi: %s (%ddBm)", WiFi.SSID().c_str(), WiFi.RSSI());
    } else {
      bleturner::stopNow(1000);
      WIFI_STORE.loadFromFile();
      if (WIFI_STORE.getCredentialCount() == 0) {
        RenderLock lock(*this);
        std::snprintf(battNotice, sizeof(battNotice), "No saved Wi-Fi networks in store");
        userDirty.store(true, std::memory_order_release);
        return;
      }
      battWifiCredIdx = 0;
      battWifiRetryAfterMs = 0;
      if (!beginWifiAttempt(0)) {
        RenderLock lock(*this);
        std::snprintf(battNotice, sizeof(battNotice), "Failed to start Wi-Fi connection");
        userDirty.store(true, std::memory_order_release);
        return;
      }
      std::snprintf(initNote, sizeof(initNote), "Connecting to saved Wi-Fi...");
    }
#else
    std::snprintf(initNote, sizeof(initNote), "Wi-Fi: Simulator");
#endif
  } else if (profile == bench::BatteryProfile::BleDrain) {
    battSavedBleEnabled = SETTINGS.ble.enabled;
    SETTINGS.ble.enabled = 1;
    battBleActivated = true;
    battLastBleServiceMs = now;
    const bool started = bleturner::switchOn();
    if (started) {
      bleturner::scan(BATT_BLE_SCAN_MS);
      std::snprintf(initNote, sizeof(initNote), "BLE: Active scanning");
    } else {
      std::snprintf(initNote, sizeof(initNote), "BLE: Start pending (retrying)");
    }
  } else if (profile == bench::BatteryProfile::IdleFrontlight) {
    if (savedFrontlightPresent) {
      flPct = (savedFrontlightOn && savedFrontlightLevel > 0) ? savedFrontlightLevel : 50u;
      Frontlight.setBrightness(flPct);
      Frontlight.setOn(true);
      battFrontlightOverridden = true;
      std::snprintf(initNote, sizeof(initNote), "Static screen · Frontlight %u%%", static_cast<unsigned>(flPct));
    } else {
      std::snprintf(initNote, sizeof(initNote), "Static screen baseline (no frontlight)");
    }
  } else {
    std::snprintf(initNote, sizeof(initNote), "Book page turn cadence active");
  }

  bench::BatteryBenchResult initial{};
  initial.valid = true;
  initial.profile = profile;
  initial.target = target;
  initial.startPct = pct;
  initial.endPct = pct;
  initial.startMv = mv;
  initial.endMv = mv;
  initial.frontlightPct = flPct;
  std::snprintf(initial.stopReason, sizeof(initial.stopReason), "Running");

  {
    RenderLock lock(*this);
    battLive = initial;
    battPendingFullRefresh = true;
    if (initNote[0] != '\0') {
      std::snprintf(battRadioNote, sizeof(battRadioNote), "%s", initNote);
    }
  }

  saveBatteryCheckpoint(initial);
  battRunning.store(true, std::memory_order_release);
  userDirty.store(true, std::memory_order_release);
}

void BenchmarkActivity::stopBatteryTest(const char* reason) {
  if (!battRunning.exchange(false, std::memory_order_acq_rel)) {
    studyActive = false;
    releaseBatterySubsystems();
    return;
  }

  const bool wasStudy = studyActive;
  studyActive = false;

  uint16_t pct = 0;
  uint16_t mv = 0;
  sampleBatteryLive(pct, mv);
  const uint32_t elapsedSec = static_cast<uint32_t>((millis() - battStartMs) / 1000ul);

  bench::BatteryBenchResult finalRes{};
  {
    RenderLock lock(*this);
    battLive.endPct = pct;
    battLive.endMv = mv;
    battLive.elapsedSec = elapsedSec;
    std::snprintf(battLive.stopReason, sizeof(battLive.stopReason), "%s", (reason && reason[0]) ? reason : "Stopped");
    if (!wasStudy) {
      battLastSaved = battLive;
    }
    battIdlePct = pct;
    battIdleMv = mv;
    battIdleUsb = gpio.isUsbConnected();
    std::snprintf(battNotice, sizeof(battNotice), "Saved (%s)", battLive.stopReason);
    finalRes = battLive;
  }

  releaseBatterySubsystems();
  if (!wasStudy) {
    saveBatteryCheckpoint(finalRes);
  }
  userDirty.store(true, std::memory_order_release);
}

void BenchmarkActivity::tickBatteryTest() {
  if (studyActive) {
    tickPowerStudy();
    return;
  }

  const unsigned long now = millis();
  const uint32_t elapsedSec = static_cast<uint32_t>((now - battStartMs) / 1000ul);
  const auto profile = static_cast<bench::BatteryProfile>(battProfileIdx.load(std::memory_order_relaxed));
  const auto target = static_cast<bench::BatteryStopTarget>(battTargetIdx.load(std::memory_order_relaxed));

  // Periodic battery & stop-condition sampling (every 5s)
  if (now - battLastSampleMs >= BATT_SAMPLE_MS) {
    battLastSampleMs = now;
    uint16_t pct = 0;
    uint16_t mv = 0;
    sampleBatteryLive(pct, mv);
    const bool usb = gpio.isUsbConnected();

    uint16_t startPct = 0;
    bool needCheckpoint = false;
    bench::BatteryBenchResult checkpointSnap{};
    {
      RenderLock lock(*this);
      startPct = battLive.startPct;
      const bool pctChanged = (pct != battLive.endPct);
      battLive.endPct = pct;
      battLive.endMv = mv;
      battLive.elapsedSec = elapsedSec;
      if (pctChanged) {
        userDirty.store(true, std::memory_order_release);
      }
      if (pct < battLastCheckpointPct || (elapsedSec - battLastCheckpointSec) >= BATT_CHECKPOINT_SEC) {
        battLastCheckpointPct = pct;
        battLastCheckpointSec = elapsedSec;
        checkpointSnap = battLive;
        needCheckpoint = true;
      }
    }

    const char* stopReason = nullptr;
    if (bench::batteryShouldStop(target, startPct, pct, elapsedSec, usb, &stopReason)) {
      stopBatteryTest(stopReason);
      return;
    }
    if (needCheckpoint) {
      saveBatteryCheckpoint(checkpointSnap);
    }
  } else if (target == bench::BatteryStopTarget::Duration15m && elapsedSec >= bench::kBatteryDuration15mSec) {
    stopBatteryTest("15m Complete");
    return;
  }

  // Profile-specific active workload
  const uint32_t intervalMs = bench::batteryProfileIntervalMs(profile);
  if (bench::batteryProfileIsPageTurns(profile)) {
    if (!frameInFlight.load(std::memory_order_acquire) && (now - battLastActionMs) >= intervalMs) {
      battLastActionMs = now;
      {
        RenderLock lock(*this);
        battLive.turns++;
        battLive.elapsedSec = elapsedSec;
        battPendingFullRefresh = (battLive.turns % BATT_FULL_REFRESH_EVERY) == 0u;
      }
      userDirty.store(true, std::memory_order_release);
    }
  } else if (profile == bench::BatteryProfile::WifiDownload) {
#ifndef SIMULATOR
    if (battWifiConnecting) {
      if (WiFi.status() == WL_CONNECTED) {
        battWifiConnecting = false;
        battLastActionMs = 0;  // trigger download burst immediately
        {
          RenderLock lock(*this);
          battLive.elapsedSec = elapsedSec;
          std::snprintf(battRadioNote, sizeof(battRadioNote), "Wi-Fi: %s (%ddBm)", WiFi.SSID().c_str(), WiFi.RSSI());
        }
        userDirty.store(true, std::memory_order_release);
      } else if (now - battWifiAttemptMs >= BATT_WIFI_CONNECT_TIMEOUT_MS) {
        WiFi.disconnect(false);
        battWifiCredIdx++;
        if (battWifiCredIdx < WIFI_STORE.getCredentialCount()) {
          beginWifiAttempt(battWifiCredIdx);
        } else {
          battWifiConnecting = false;
          battWifiRetryAfterMs = now + BATT_WIFI_RETRY_BACKOFF_MS;
          {
            RenderLock lock(*this);
            battLive.probesFail++;
            battLive.elapsedSec = elapsedSec;
            std::snprintf(battRadioNote, sizeof(battRadioNote), "Wi-Fi: Retrying in 15s...");
          }
          userDirty.store(true, std::memory_order_release);
        }
      }
    } else if (WiFi.status() != WL_CONNECTED) {
      if (battWifiRetryAfterMs == 0 || static_cast<long>(now - battWifiRetryAfterMs) >= 0) {
        battWifiCredIdx = 0;
        battWifiRetryAfterMs = 0;
        beginWifiAttempt(0);
      }
    } else if (battLastActionMs == 0 || (now - battLastActionMs) >= intervalMs) {
      battLastActionMs = now;
      uint32_t bytes = 0;
      uint32_t ms = 0;
      const bool ok = runWifiDownloadBurst(BATT_WIFI_DL_BURST_MS, bytes, ms);
      if (ok && bytes > 0u) {
        battDlBytes += bytes;
        battDlActiveMs += ms;
      }
      const uint32_t kbps =
          (battDlActiveMs > 0u)
              ? static_cast<uint32_t>((battDlBytes * 1000ull) / (1024ull * static_cast<uint64_t>(battDlActiveMs)))
              : 0u;
      const int rssi = WiFi.RSSI();
      {
        RenderLock lock(*this);
        if (ok) {
          battLive.probesOk++;
        } else {
          battLive.probesFail++;
        }
        battLive.dlAvgKbps = kbps;
        battLive.elapsedSec = elapsedSec;
        const uint32_t mbTenths = static_cast<uint32_t>((battDlBytes * 10ull) / (1024ull * 1024ull));
        std::snprintf(battRadioNote, sizeof(battRadioNote), "%ddBm · %u KB/s · %u.%u MB", rssi,
                      static_cast<unsigned>(kbps), static_cast<unsigned>(mbTenths / 10u),
                      static_cast<unsigned>(mbTenths % 10u));
      }
      userDirty.store(true, std::memory_order_release);
    }
#else
    if ((now - battLastActionMs) >= intervalMs) {
      battLastActionMs = now;
      RenderLock lock(*this);
      battLive.probesOk++;
      battLive.dlAvgKbps = 256;
      battLive.elapsedSec = elapsedSec;
      userDirty.store(true, std::memory_order_release);
    }
#endif
  } else if (profile == bench::BatteryProfile::BleDrain) {
    if (now - battLastBleServiceMs >= BATT_BLE_SERVICE_MS) {
      battLastBleServiceMs = now;
      bleturner::service();
    }
    if ((now - battLastActionMs) >= intervalMs) {
      battLastActionMs = now;
      auto st = bleturner::status();
      if (!st.running && !st.starting && !st.stopping) {
        bleturner::switchOn();
        st = bleturner::status();
      }
      bool ok = false;
      if (st.running) {
        ok = true;
        if (!st.scanning && !st.connected) {
          bleturner::scan(BATT_BLE_SCAN_MS);
          st = bleturner::status();
        }
      }
      {
        RenderLock lock(*this);
        if (ok) {
          battLive.probesOk++;
        } else {
          battLive.probesFail++;
        }
        battLive.elapsedSec = elapsedSec;
        if (st.connected) {
          std::snprintf(battRadioNote, sizeof(battRadioNote), "BLE: Connected · Cycles %u",
                        static_cast<unsigned>(battLive.probesOk));
        } else if (st.running) {
          std::snprintf(battRadioNote, sizeof(battRadioNote), "BLE: %s (%u found) · #%u",
                        st.scanning ? "Scanning" : "Active", static_cast<unsigned>(bleturner::foundCount()),
                        static_cast<unsigned>(battLive.probesOk));
        } else {
          std::snprintf(battRadioNote, sizeof(battRadioNote), "BLE: Radio paused/low heap (%u fail)",
                        static_cast<unsigned>(battLive.probesFail));
        }
      }
      userDirty.store(true, std::memory_order_release);
    }
  } else {
    // Idle / Frontlight baseline: gentle 60s UI refresh so e-ink flips don't skew baseline
    if ((now - battLastActionMs) >= intervalMs) {
      battLastActionMs = now;
      {
        RenderLock lock(*this);
        battLive.elapsedSec = elapsedSec;
      }
      userDirty.store(true, std::memory_order_release);
    }
  }
}

void BenchmarkActivity::onEnter() {
  Activity::onEnter();
  activeTab.store(0, std::memory_order_relaxed);
  diagRunRequested.store(false, std::memory_order_relaxed);
  diagShowHardware.store(false, std::memory_order_relaxed);

  const bool turboOk = CrossPointSettings::fastUiRefreshSupported();
  const auto initMode = turboOk ? RefreshModeChoice::Turbo : RefreshModeChoice::Fast;
  refreshModeChoice.store(static_cast<uint8_t>(initMode), std::memory_order_relaxed);
  refreshLive.store(false, std::memory_order_relaxed);
  refreshScrubRequested.store(false, std::memory_order_relaxed);

  grayChartIdx.store(0, std::memory_order_relaxed);
  grayInverted.store(false, std::memory_order_relaxed);
  grayFullScrubRequested.store(false, std::memory_order_relaxed);

  pixelPatternIdx.store(0, std::memory_order_relaxed);
  pixelGhostInverted.store(false, std::memory_order_relaxed);
  pixelForceFull.store(false, std::memory_order_relaxed);

  inputLockActive.store(false, std::memory_order_relaxed);
  lastPressedBtn.store(-1, std::memory_order_relaxed);
  for (int i = 0; i < BTN_TEST_COUNT; ++i) {
    btnPressCounts[i].store(0, std::memory_order_relaxed);
  }
  imuHasSample.store(false, std::memory_order_relaxed);
  lastTapX.store(-1, std::memory_order_relaxed);
  lastTapY.store(-1, std::memory_order_relaxed);

  battProfileIdx.store(0, std::memory_order_relaxed);
  battTargetIdx.store(0, std::memory_order_relaxed);
  studyDurationIdx.store(0, std::memory_order_relaxed);
  battRunning.store(false, std::memory_order_relaxed);
  battStartMs = 0;
  battLastSampleMs = 0;
  battLastActionMs = 0;
  battLastBleServiceMs = 0;
  battWifiAttemptMs = 0;
  battWifiRetryAfterMs = 0;
  battLastCheckpointSec = 0;
  battLastCheckpointPct = 100;
  battWifiCredIdx = 0;
  battWifiActivated = false;
  battWifiConnecting = false;
  battBleActivated = false;
  battSavedBleEnabled = 0;
  battFrontlightOverridden = false;
  battDlBytes = 0;
  battDlActiveMs = 0;
  studyActive = false;
  studyStage = bench::StudyStage::Idle;
  studyStageStartMs = 0;
  studyStageBaseMs = 0;
  studyWifiConnectedMs = 0;
  studyStageBasePct = 0;
  studyStageBaseMv = 0;
  studyPreWifiRestingMv = 0;
  studyStageBaseTurns = 0;
  studyStageBaseDlBytes = 0;
  studyStageBaseDlMs = 0;
  studyStageSettled = false;
  studyWifiSagMeasured = false;
  studyWifiAvailable = false;
  battLive = bench::BatteryBenchResult{};
  battLastSaved = bench::BatteryBenchResult{};
  studyLiveProfile = bench::DevicePowerProfile{};
  lastPowerProfile = bench::DevicePowerProfile{};
  for (int i = 0; i < bench::kStudyStageCount; ++i) {
    studyStageStates[i] = STAGE_WAITING;
    studyStageSummary[i][0] = '\0';
  }
  studyStageElapsedSec = 0;
  studyStageTargetSec = bench::studyStageDurationSec(bench::StudyStageDuration::Min3);
  studyStageInSettle = true;
  battRadioNote[0] = '\0';
  battNotice[0] = '\0';
  battPendingFullRefresh = false;
  sampleBatteryLive(battIdlePct, battIdleMv);
  battIdleUsb = gpio.isUsbConnected();
  loadLastBatteryResult();
  loadLastPowerProfile();

  report = bench::DiagReport{};
  refreshStats.reset();
  statsMode = initMode;
  refreshFrameCount = 0;
  lastRefreshDrawUs = 0;
  lastGrayPassMs = 0;
  lastImuPollMs = 0;

  savedFrontlightPresent = Frontlight.present();
  if (savedFrontlightPresent) {
    savedFrontlightOn = Frontlight.isOn();
    savedFrontlightLevel = Frontlight.brightness();
    frontlightStepIdx = savedFrontlightOn ? 2 : 0;
  }

  renderer.setFastUiMode(false);
  userDirty.store(false, std::memory_order_relaxed);
  frameInFlight.store(true, std::memory_order_release);
  requestUpdate();
}

void BenchmarkActivity::onExit() {
  if (battRunning.load(std::memory_order_relaxed)) {
    if (studyActive) {
      finishCurrentStudyStage(true);
    }
    stopBatteryTest("Exited");
  } else {
    releaseBatterySubsystems();
  }
  ensureImuForInputsTab(false);
  display.setOverlayFullTone(false);
  renderer.setRenderMode(GfxRenderer::BW);
  renderer.setFastUiMode(SETTINGS.fastUiRefresh != 0 && CrossPointSettings::fastUiRefreshSupported());
  if (savedFrontlightPresent) {
    Frontlight.setBrightness(savedFrontlightLevel);
    Frontlight.setOn(savedFrontlightOn);
  }
  if (Storage.exists(DIAG_SD_TMP_PATH)) {
    Storage.remove(DIAG_SD_TMP_PATH);
  }
  Activity::onExit();
}

void BenchmarkActivity::loop() {
  const int curTab = activeTab.load(std::memory_order_relaxed);

  // Active battery drain benchmark / Power Study captures Back/Select to stop cleanly and save results.
  if (curTab == 5 && battRunning.load(std::memory_order_relaxed)) {
    bool stopRequested = mappedInput.wasLongPressed(MappedInputManager::Button::Back, 600) ||
                         mappedInput.wasReleased(MappedInputManager::Button::Back) ||
                         mappedInput.wasReleased(MappedInputManager::Button::Confirm);
    if (!stopRequested && mappedInput.hasTouch()) {
      int tx = 0, ty = 0;
      if (mappedInput.wasScreenTapped(tx, ty)) {
        stopRequested = true;
      }
    }
    if (stopRequested) {
      if (studyActive) {
        finishCurrentStudyStage(true);
      }
      stopBatteryTest("Stopped");
    } else {
      tickBatteryTest();
    }
  } else if (curTab == 4 && inputLockActive.load(std::memory_order_relaxed)) {
    // Inputs tab lock-in mode captures every key safely; hold Back (800 ms) unlocks.
    if (mappedInput.wasLongPressed(MappedInputManager::Button::Back, 800)) {
      inputLockActive.store(false, std::memory_order_relaxed);
      userDirty.store(true, std::memory_order_release);
    } else {
      const MappedInputManager::Button buttons[BTN_TEST_COUNT] = {
          MappedInputManager::Button::Back,
          MappedInputManager::Button::Confirm,
          mappedInput.menuButton(MappedInputManager::Button::Left),
          mappedInput.menuButton(MappedInputManager::Button::Right),
          mappedInput.menuButton(MappedInputManager::Button::Up),
          mappedInput.menuButton(MappedInputManager::Button::Down),
      };
      for (int i = 0; i < BTN_TEST_COUNT; ++i) {
        if (mappedInput.wasPressed(buttons[i])) {
          btnPressCounts[i].fetch_add(1, std::memory_order_relaxed);
          lastPressedBtn.store(i, std::memory_order_relaxed);
          userDirty.store(true, std::memory_order_release);
          break;
        }
      }
    }
  } else {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      refreshLive.store(false, std::memory_order_relaxed);
      finish();
      return;
    }

    const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
    const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
    const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
    const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);

    bool changed = false;

    if (mappedInput.wasPressed(navRight)) {
      const int nextTab = (curTab + 1) % TAB_COUNT;
      activeTab.store(nextTab, std::memory_order_relaxed);
      refreshLive.store(false, std::memory_order_relaxed);
      ensureImuForInputsTab(nextTab == 4);
      changed = true;
    } else if (mappedInput.wasPressed(navLeft)) {
      const int nextTab = (curTab + TAB_COUNT - 1) % TAB_COUNT;
      activeTab.store(nextTab, std::memory_order_relaxed);
      refreshLive.store(false, std::memory_order_relaxed);
      ensureImuForInputsTab(nextTab == 4);
      changed = true;
    } else if (curTab == 0) {
      // Diag tab: Select runs full auto-diagnostic, Up/Down toggles Hardware Spec vs Scorecard
      if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        diagRunRequested.store(true, std::memory_order_release);
        changed = true;
      } else if (mappedInput.wasPressed(navUp) || mappedInput.wasPressed(navDown)) {
        diagShowHardware.store(!diagShowHardware.load(std::memory_order_relaxed), std::memory_order_relaxed);
        changed = true;
      }
    } else if (curTab == 1) {
      // Refresh tab: Select toggles live loop, Up cycles waveform, Down runs clean full scrub
      if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        refreshLive.store(!refreshLive.load(std::memory_order_relaxed), std::memory_order_relaxed);
        changed = true;
      } else if (mappedInput.wasPressed(navUp)) {
        const auto curM = static_cast<RefreshModeChoice>(refreshModeChoice.load(std::memory_order_relaxed));
        const auto nextM = nextRefreshMode(curM, CrossPointSettings::fastUiRefreshSupported());
        refreshModeChoice.store(static_cast<uint8_t>(nextM), std::memory_order_relaxed);
        changed = true;
      } else if (mappedInput.wasPressed(navDown)) {
        refreshScrubRequested.store(true, std::memory_order_release);
        changed = true;
      }
    } else if (curTab == 2) {
      // Gray tab: Select cycles chart, Up toggles polarity invert, Down forces Full refresh base
      if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        const int next = (grayChartIdx.load(std::memory_order_relaxed) + 1) % GRAY_CHART_COUNT;
        grayChartIdx.store(next, std::memory_order_relaxed);
        changed = true;
      } else if (mappedInput.wasPressed(navUp)) {
        grayInverted.store(!grayInverted.load(std::memory_order_relaxed), std::memory_order_relaxed);
        changed = true;
      } else if (mappedInput.wasPressed(navDown)) {
        grayFullScrubRequested.store(true, std::memory_order_release);
        changed = true;
      }
    } else if (curTab == 3) {
      // Pixels tab: Select advances pattern, Up flips ghosting or previous pattern, Down forces Full scrub
      const int pat = pixelPatternIdx.load(std::memory_order_relaxed);
      if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        pixelPatternIdx.store((pat + 1) % PIXEL_PATTERN_COUNT, std::memory_order_relaxed);
        pixelGhostInverted.store(false, std::memory_order_relaxed);
        changed = true;
      } else if (mappedInput.wasPressed(navUp)) {
        if (pat == 4) {
          pixelGhostInverted.store(!pixelGhostInverted.load(std::memory_order_relaxed), std::memory_order_relaxed);
        } else {
          pixelPatternIdx.store((pat + PIXEL_PATTERN_COUNT - 1) % PIXEL_PATTERN_COUNT, std::memory_order_relaxed);
        }
        changed = true;
      } else if (mappedInput.wasPressed(navDown)) {
        pixelForceFull.store(true, std::memory_order_release);
        changed = true;
      }
    } else if (curTab == 4) {
      // Inputs tab: Select enters lock-in key test, Up/Down steps frontlight if present or resets counts
      if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        inputLockActive.store(true, std::memory_order_relaxed);
        changed = true;
      } else if (mappedInput.wasPressed(navUp)) {
        if (savedFrontlightPresent) {
          frontlightStepIdx = static_cast<uint8_t>((frontlightStepIdx + 1u) % 5u);
          const uint8_t pct = kFrontlightSteps[frontlightStepIdx];
          Frontlight.setOn(pct > 0);
          if (pct > 0) Frontlight.setBrightness(pct);
        } else {
          for (int i = 0; i < BTN_TEST_COUNT; ++i) btnPressCounts[i].store(0, std::memory_order_relaxed);
          lastPressedBtn.store(-1, std::memory_order_relaxed);
        }
        changed = true;
      } else if (mappedInput.wasPressed(navDown)) {
        for (int i = 0; i < BTN_TEST_COUNT; ++i) btnPressCounts[i].store(0, std::memory_order_relaxed);
        lastPressedBtn.store(-1, std::memory_order_relaxed);
        changed = true;
      }
    } else if (curTab == 5) {
      // Battery tab (Idle): Up cycles Profile, Down cycles Stage Duration (Full Study) or Stop Target, Select starts
      if (mappedInput.wasPressed(navUp)) {
        const uint8_t next = static_cast<uint8_t>((battProfileIdx.load(std::memory_order_relaxed) + 1u) %
                                                  static_cast<uint8_t>(bench::kBatteryProfileCount));
        battProfileIdx.store(next, std::memory_order_relaxed);
        {
          RenderLock lock(*this);
          battNotice[0] = '\0';
        }
        changed = true;
      } else if (mappedInput.wasPressed(navDown)) {
        const auto prof = static_cast<bench::BatteryProfile>(battProfileIdx.load(std::memory_order_relaxed));
        if (prof == bench::BatteryProfile::FullPowerStudy) {
          const uint8_t next = static_cast<uint8_t>((studyDurationIdx.load(std::memory_order_relaxed) + 1u) %
                                                    static_cast<uint8_t>(bench::kStudyDurationCount));
          studyDurationIdx.store(next, std::memory_order_relaxed);
        } else {
          const uint8_t next = static_cast<uint8_t>((battTargetIdx.load(std::memory_order_relaxed) + 1u) %
                                                    static_cast<uint8_t>(bench::kBatteryStopTargetCount));
          battTargetIdx.store(next, std::memory_order_relaxed);
        }
        {
          RenderLock lock(*this);
          battNotice[0] = '\0';
        }
        changed = true;
      } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        startBatteryTest();
      }
    }

    // Touch hit-testing for the 6-tab bar + Battery idle controls + Inputs tap probe.
    if (mappedInput.hasTouch()) {
      int tx = 0;
      int ty = 0;
      if (mappedInput.wasScreenTapped(tx, ty)) {
        int tabLeft = 0, tabY = 0, tabW = 0, tabH = 0, tabGap = 0;
        getTabBarGeometry(tabLeft, tabY, tabW, tabH, tabGap);
        bool handledTab = false;
        if (ty >= tabY - 4 && ty <= tabY + tabH + 4 && tx >= tabLeft) {
          const int step = tabW + tabGap;
          const int hitIdx = (step > 0) ? ((tx - tabLeft) / step) : -1;
          const int offsetInCell = (step > 0) ? ((tx - tabLeft) % step) : 0;
          if (hitIdx >= 0 && hitIdx < TAB_COUNT && offsetInCell <= tabW) {
            if (hitIdx != curTab) {
              activeTab.store(hitIdx, std::memory_order_relaxed);
              refreshLive.store(false, std::memory_order_relaxed);
              ensureImuForInputsTab(hitIdx == 4);
              changed = true;
            }
            handledTab = true;
          }
        }
        if (!handledTab && curTab == 4) {
          lastTapX.store(tx, std::memory_order_relaxed);
          lastTapY.store(ty, std::memory_order_relaxed);
          changed = true;
        } else if (!handledTab && curTab == 5 && !battRunning.load(std::memory_order_relaxed)) {
          int profY = 0, targY = 0, startY = 0, startH = 0;
          {
            RenderLock lock(*this);
            profY = battProfileRowY;
            targY = battTargetRowY;
            startY = battStartBtnY;
            startH = battStartBtnH;
          }
          if (startH > 0 && ty >= startY && ty <= startY + startH) {
            startBatteryTest();
          } else if (profY > 0 && ty >= profY && ty < profY + 46) {
            const uint8_t next = static_cast<uint8_t>((battProfileIdx.load(std::memory_order_relaxed) + 1u) %
                                                      static_cast<uint8_t>(bench::kBatteryProfileCount));
            battProfileIdx.store(next, std::memory_order_relaxed);
            {
              RenderLock lock(*this);
              battNotice[0] = '\0';
            }
            changed = true;
          } else if (targY > 0 && ty >= targY && ty < targY + 34) {
            const auto prof = static_cast<bench::BatteryProfile>(battProfileIdx.load(std::memory_order_relaxed));
            if (prof == bench::BatteryProfile::FullPowerStudy) {
              const uint8_t next = static_cast<uint8_t>((studyDurationIdx.load(std::memory_order_relaxed) + 1u) %
                                                        static_cast<uint8_t>(bench::kStudyDurationCount));
              studyDurationIdx.store(next, std::memory_order_relaxed);
            } else {
              const uint8_t next = static_cast<uint8_t>((battTargetIdx.load(std::memory_order_relaxed) + 1u) %
                                                        static_cast<uint8_t>(bench::kBatteryStopTargetCount));
              battTargetIdx.store(next, std::memory_order_relaxed);
            }
            {
              RenderLock lock(*this);
              battNotice[0] = '\0';
            }
            changed = true;
          }
        }
      }
    }

    // Gentle 5s live battery refresh while idle on Battery tab.
    if (activeTab.load(std::memory_order_relaxed) == 5 && !battRunning.load(std::memory_order_relaxed)) {
      const unsigned long now = millis();
      if (battLastSampleMs == 0 || now - battLastSampleMs >= BATT_SAMPLE_MS) {
        battLastSampleMs = now;
        uint16_t pct = 0, mv = 0;
        sampleBatteryLive(pct, mv);
        const bool usb = gpio.isUsbConnected();
        RenderLock lock(*this);
        if (pct != battIdlePct || usb != battIdleUsb ||
            std::abs(static_cast<int>(mv) - static_cast<int>(battIdleMv)) >= 15) {
          battIdlePct = pct;
          battIdleMv = mv;
          battIdleUsb = usb;
          changed = true;
        }
      }
    }

    if (changed) {
      userDirty.store(true, std::memory_order_release);
    }
  }

  // Gentle IMU polling while on Inputs tab.
  if (activeTab.load(std::memory_order_relaxed) == 4) {
#ifndef SIMULATOR
    if (imuAcquired) {
      const unsigned long now = millis();
      if (lastImuPollMs == 0 || now - lastImuPollMs >= IMU_POLL_MS) {
        lastImuPollMs = now;
        float ax = 0.0f, ay = 0.0f, az = -1.0f;
        if (halTiltSensor.readAccel(ax, ay, az)) {
          const int32_t mx = static_cast<int32_t>(ax * 1000.0f);
          const int32_t my = static_cast<int32_t>(ay * 1000.0f);
          const int32_t mz = static_cast<int32_t>(az * 1000.0f);
          const int32_t prevX = imuAxMilliG.exchange(mx, std::memory_order_relaxed);
          const int32_t prevY = imuAyMilliG.exchange(my, std::memory_order_relaxed);
          imuAzMilliG.store(mz, std::memory_order_relaxed);
          const bool wasSample = imuHasSample.exchange(true, std::memory_order_relaxed);
          if (!wasSample || std::abs(mx - prevX) >= 85 || std::abs(my - prevY) >= 85) {
            userDirty.store(true, std::memory_order_release);
          }
        }
      }
    }
#endif
  }

  // Strict 1:1 refresh pacing: schedule next render only once previous displayBuffer() completes.
  const bool isLiveRefresh =
      (activeTab.load(std::memory_order_relaxed) == 1) && refreshLive.load(std::memory_order_relaxed);
  const bool wantsFrame = isLiveRefresh || userDirty.load(std::memory_order_acquire);
  if (wantsFrame && !frameInFlight.exchange(true, std::memory_order_acq_rel)) {
    userDirty.store(false, std::memory_order_relaxed);
    requestUpdate();
  }
}

void BenchmarkActivity::getTabBarGeometry(int& outLeftX, int& outTabY, int& outTabW, int& outTabH, int& outGap) const {
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int contentW = safe.width - OUTER_X * 2;
  const int headerY = safe.y + 8;
  outLeftX = safe.x + OUTER_X;
  outTabY = headerY + renderer.getLineHeight(UI_12_FONT_ID) + 10;
  outTabH = 28;
  outGap = 4;
  outTabW = (contentW - outGap * (TAB_COUNT - 1)) / TAB_COUNT;
}

void BenchmarkActivity::drawHeaderAndTabs(const int tab, const char* badgeText, int& outBodyTop,
                                          int& outBodyBottom) const {
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int headerY = safe.y + 8;

  renderer.drawText(UI_12_FONT_ID, safe.x + OUTER_X, headerY, "Display Bench", true, EpdFontFamily::BOLD);
  if (badgeText && badgeText[0] != '\0') {
    const int bw = renderer.getTextWidth(SMALL_FONT_ID, badgeText, EpdFontFamily::BOLD);
    renderer.fillRoundedRect(safe.x + safe.width - OUTER_X - bw - 12, headerY + 2, bw + 12, 22, 6, Color::LightGray);
    renderer.drawRoundedRect(safe.x + safe.width - OUTER_X - bw - 12, headerY + 2, bw + 12, 22, 1, 6, true);
    renderer.drawText(SMALL_FONT_ID, safe.x + safe.width - OUTER_X - bw - 6, headerY + 5, badgeText, true,
                      EpdFontFamily::BOLD);
  }

  int leftX = 0, tabY = 0, tabW = 0, tabH = 0, tabGap = 0;
  getTabBarGeometry(leftX, tabY, tabW, tabH, tabGap);
  for (int t = 0; t < TAB_COUNT; ++t) {
    const int tx = leftX + t * (tabW + tabGap);
    const bool active = (t == tab);
    if (active) {
      renderer.fillRoundedRect(tx, tabY, tabW, tabH, 6, Color::LightGray);
      renderer.drawRoundedRect(tx, tabY, tabW, tabH, 2, 6, true);
    } else {
      renderer.drawRoundedRect(tx, tabY, tabW, tabH, 1, 6, true);
    }
    const char* lbl = tabTitle(t);
    const auto st = active ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    const int lw = renderer.getTextWidth(SMALL_FONT_ID, lbl, st);
    if (lw > tabW - 4) {
      const std::string clipped = renderer.truncatedText(SMALL_FONT_ID, lbl, tabW - 4, st);
      const int cw = renderer.getTextWidth(SMALL_FONT_ID, clipped.c_str(), st);
      renderer.drawText(SMALL_FONT_ID, tx + std::max(2, (tabW - cw) / 2), tabY + 5, clipped.c_str(), true, st);
    } else {
      renderer.drawText(SMALL_FONT_ID, tx + std::max(2, (tabW - lw) / 2), tabY + 5, lbl, true, st);
    }
  }

  outBodyTop = tabY + tabH + 10;
  outBodyBottom = safe.y + safe.height - 8;
}

void BenchmarkActivity::runFullDiagnostic() {
  report = bench::DiagReport{};
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int contentW = safe.width - OUTER_X * 2;
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();

  auto showProgress = [&](const char* stepTitle, const char* detail, const int pct, const bool altBars) {
    renderer.clearScreen(0xFF);
    int bodyTop = 0, bodyBottom = 0;
    drawHeaderAndTabs(0, "RUNNING", bodyTop, bodyBottom);
    const int cardY = bodyTop + 14;
    const int cardH = 128;
    renderer.drawRoundedRect(safe.x + OUTER_X, cardY, contentW, cardH, 2, 10, true);
    renderer.drawText(UI_10_FONT_ID, safe.x + OUTER_X + 14, cardY + 14, stepTitle, true, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, safe.x + OUTER_X + 14, cardY + 44, detail, true);

    const int barX = safe.x + OUTER_X + 14;
    const int barY = cardY + 78;
    const int barW = contentW - 28;
    const int barH = 22;
    renderer.drawRoundedRect(barX, barY, barW, barH, 2, 6, true);
    const int fillW = std::clamp((barW * pct) / 100, 0, barW);
    if (fillW > 2) renderer.fillRoundedRect(barX + 2, barY + 2, fillW - 4, barH - 4, 4, Color::Black);

    // High-contrast alternating bars below progress card so waveform sweeps flip real pixels
    const int testY = cardY + cardH + 20;
    const int testH = std::max(80, bodyBottom - testY - 12);
    constexpr int STRIPES = 8;
    const int stripeW = contentW / STRIPES;
    for (int s = 0; s < STRIPES; ++s) {
      const bool black = ((s & 1) == 0) ^ altBars;
      renderer.fillRect(safe.x + OUTER_X + s * stripeW, testY, stripeW, testH, black);
    }
    renderer.drawRect(safe.x + OUTER_X, testY, stripeW * STRIPES, testH, 2, true);
  };

  // Step 1/5: Pure CPU/RAM framebuffer draw throughput (clear + fill + dither + text)
  {
    const unsigned long tFill0 = micros();
    for (int i = 0; i < 4; ++i) {
      renderer.clearScreen(0xFF);
      renderer.fillRect(0, 0, screenW, screenH, true);
    }
    report.fillUs = static_cast<uint32_t>(std::max<unsigned long>(1, (micros() - tFill0) / 4ul));
    report.fillMpixTenths =
        bench::drawMpixTenths(static_cast<uint32_t>(screenW) * static_cast<uint32_t>(screenH), report.fillUs);

    const unsigned long tDith0 = micros();
    renderer.clearScreen(0xFF);
    renderer.fillRectDither(0, 0, screenW, screenH, Color::DarkGray);
    report.ditherUs = static_cast<uint32_t>(std::max<unsigned long>(1, micros() - tDith0));

    const unsigned long tText0 = micros();
    renderer.clearScreen(0xFF);
    for (int row = 0; row < 10; ++row) {
      renderer.drawText(UI_10_FONT_ID, 24, 40 + row * 28, "CrossDeck 0123456789 Benchmark", true);
    }
    report.textUs = static_cast<uint32_t>(std::max<unsigned long>(1, micros() - tText0));
  }
  yield();

  // Step 2/5: Refresh waveform timing sweep (Turbo, Fast, Half, Full)
  report.turboSupported = CrossPointSettings::fastUiRefreshSupported();
  if (report.turboSupported) {
    bench::TimingStats turboStats;
    renderer.setFastUiMode(true);
    for (int i = 0; i < 4; ++i) {
      showProgress("Step 1/5 · Turbo UI LUT", "Measuring shortened single-phase refresh...", 15 + i * 4, (i & 1) != 0);
      const unsigned long t0 = millis();
      renderer.displayBuffer(HalDisplay::FAST_REFRESH);
      turboStats.record(static_cast<uint32_t>(std::max<unsigned long>(1, millis() - t0)));
    }
    renderer.setFastUiMode(false);
    report.turboAvgMs = turboStats.avgMs();
    report.turboHzTenths = turboStats.hzTenths();
  }
  yield();

  {
    bench::TimingStats fastStats;
    renderer.setFastUiMode(false);
    for (int i = 0; i < 3; ++i) {
      showProgress("Step 2/5 · Fast Waveform", "Measuring standard FAST_REFRESH latency...", 35 + i * 5, (i & 1) != 0);
      const unsigned long t0 = millis();
      renderer.displayBuffer(HalDisplay::FAST_REFRESH);
      fastStats.record(static_cast<uint32_t>(std::max<unsigned long>(1, millis() - t0)));
    }
    report.fastAvgMs = fastStats.avgMs();
    report.fastHzTenths = fastStats.hzTenths();
  }
  yield();

  {
    showProgress("Step 2/5 · Half Refresh", "Measuring balanced HALF_REFRESH settle...", 55, false);
    const unsigned long t0 = millis();
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
    report.halfMs = static_cast<uint32_t>(std::max<unsigned long>(1, millis() - t0));
  }
  yield();

  {
    showProgress("Step 2/5 · Full Refresh", "Measuring complete FULL_REFRESH waveform...", 68, true);
    const unsigned long t0 = millis();
    renderer.displayBuffer(HalDisplay::FULL_REFRESH);
    report.fullMs = static_cast<uint32_t>(std::max<unsigned long>(1, millis() - t0));
  }
  yield();

  // Step 3/5: True 4-Level Hardware Grayscale test
  const bool directGray = renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Direct).supported();
  const bool absGray = directGray || renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Absolute).supported();
  const bool overlayGray = renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Overlay).supported();
  report.graySupported = directGray || absGray || overlayGray;
  if (report.graySupported) {
    int bodyTop = 0, bodyBottom = 0;
    const auto drawDiagGray = [&](const GfxRenderer::RenderMode mode) {
      renderer.setRenderMode(mode);
      if (mode == GfxRenderer::BW) {
        renderer.clearScreen(0xFF);
        drawHeaderAndTabs(0, "GRAY TEST", bodyTop, bodyBottom);
      } else {
        renderer.clearScreen(absGray ? 0xFF : 0x00);
        if (absGray) drawHeaderAndTabs(0, "GRAY TEST", bodyTop, bodyBottom);
      }
      const int y0 = bodyTop + 14;
      const int bandH = std::max(40, (bodyBottom - y0 - 16) / 4);
      for (int lvl = 0; lvl < 4; ++lvl) {
        drawGrayLevelRect(safe.x + OUTER_X, y0 + lvl * bandH, contentW, bandH - 4, static_cast<uint8_t>(lvl), absGray);
      }
    };

    display.setOverlayFullTone(true);
    const unsigned long tGray0 = millis();
    drawDiagGray(GfxRenderer::BW);
    bool baseOk = true;
    if (directGray) {
      baseOk = renderer.displayGrayscaleBase(HalDisplay::GrayscaleMode::Direct, HalDisplay::HALF_REFRESH);
    } else if (absGray) {
      baseOk = renderer.displayGrayscaleBase(HalDisplay::GrayscaleMode::Absolute, HalDisplay::HALF_REFRESH);
    } else {
      if (renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Overlay).base ==
          HalDisplay::GrayscaleBase::Combined) {
        renderer.displayGrayscaleBase(HalDisplay::HALF_REFRESH);
      } else {
        renderer.displayBuffer(HalDisplay::HALF_REFRESH);
        renderer.preconditionGrayscale();
      }
    }
    if (baseOk) {
      drawDiagGray(GfxRenderer::GRAYSCALE_LSB);
      renderer.copyGrayscaleLsbBuffers();
      drawDiagGray(GfxRenderer::GRAYSCALE_MSB);
      renderer.copyGrayscaleMsbBuffers();
      renderer.displayGrayBuffer();
    }
    report.grayMs = static_cast<uint32_t>(std::max<unsigned long>(1, millis() - tGray0));
    display.setOverlayFullTone(false);

    renderer.setRenderMode(GfxRenderer::BW);
    drawDiagGray(GfxRenderer::BW);
    renderer.cleanupGrayscaleWithFrameBuffer();
    lastGrayPassMs = report.grayMs;
  }
  report.displayStatus =
      (report.fastAvgMs > 0 && report.fullMs > 0) ? bench::CheckStatus::Pass : bench::CheckStatus::Fail;
  yield();

  // Step 4/5: SD Card 256 KB integrity, throughput & worst-stall latency test (always cleaned up)
  {
    auto heapBuf = makeUniqueNoThrow<uint8_t[]>(DIAG_SD_LARGE_CHUNK_BYTES);
    uint8_t stackBuf[DIAG_SD_CHUNK_BYTES];
    uint8_t* const buf = heapBuf ? heapBuf.get() : stackBuf;
    const uint32_t chunkBytes = heapBuf ? DIAG_SD_LARGE_CHUNK_BYTES : DIAG_SD_CHUNK_BYTES;
    const uint32_t totalBytes = chunkBytes * DIAG_SD_CHUNKS;
    report.sdTestKb = totalBytes / 1024u;
    report.sdMaxStallMs = 0;

    showProgress("Step 4/5 · SD Card Health", "Testing write/read speed, stalls & CRC...", 85, false);
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);

    bool sdOk = Storage.ensureDirectoryExists("/.crossink");
    if (sdOk) {
      HalFile wf;
      if (Storage.openFileForWrite("BENCH", DIAG_SD_TMP_PATH, wf)) {
        const unsigned long tw0 = micros();
        uint32_t maxChunkUs = 0;
        for (uint32_t c = 0; c < DIAG_SD_CHUNKS && sdOk; ++c) {
          for (uint32_t i = 0; i < chunkBytes; ++i) {
            buf[i] = bench::diagPatternByte(c * chunkBytes + i);
          }
          const unsigned long cw0 = micros();
          if (wf.write(buf, chunkBytes) != chunkBytes) sdOk = false;
          const uint32_t cwUs = static_cast<uint32_t>(micros() - cw0);
          if (cwUs > maxChunkUs) maxChunkUs = cwUs;
        }
        wf.flush();
        wf.close();
        const uint32_t wUs = static_cast<uint32_t>(std::max<unsigned long>(1, micros() - tw0));
        if (sdOk) {
          report.sdWriteKbps = bench::throughputKbps(totalBytes, wUs);
          report.sdMaxStallMs = (maxChunkUs + 500u) / 1000u;
        }
      } else {
        sdOk = false;
      }
    }

    if (sdOk) {
      HalFile rf;
      if (Storage.openFileForRead("BENCH", DIAG_SD_TMP_PATH, rf)) {
        const unsigned long tr0 = micros();
        for (uint32_t c = 0; c < DIAG_SD_CHUNKS && sdOk; ++c) {
          if (rf.read(buf, chunkBytes) != static_cast<int>(chunkBytes)) {
            sdOk = false;
            break;
          }
          for (uint32_t i = 0; i < chunkBytes; ++i) {
            if (buf[i] != bench::diagPatternByte(c * chunkBytes + i)) {
              sdOk = false;
              break;
            }
          }
        }
        rf.close();
        const uint32_t rUs = static_cast<uint32_t>(std::max<unsigned long>(1, micros() - tr0));
        if (sdOk) report.sdReadKbps = bench::throughputKbps(totalBytes, rUs);
      } else {
        sdOk = false;
      }
    }

    Storage.remove(DIAG_SD_TMP_PATH);
    report.sdStatus = bench::DiagReport::evaluateSdCard(sdOk, report.sdWriteKbps, report.sdMaxStallMs);
  }
  yield();

  // Step 5/5: Heap, Power, RTC, and IMU sanity checks
  {
    const auto internalHeap = HalMemory::getInternalHeap();
    report.freeHeapKb = static_cast<uint32_t>(internalHeap.freeBytes / 1024u);
    report.maxBlockKb = static_cast<uint32_t>(internalHeap.largestBlockBytes / 1024u);
    report.heapFragPct = bench::fragmentationPct(internalHeap.freeBytes, internalHeap.largestBlockBytes);
    report.heapStatus = bench::DiagReport::evaluateHeap(internalHeap.freeBytes, internalHeap.largestBlockBytes);

    report.batteryPct = powerManager.getBatteryPercentage();
    report.powerStatus = bench::DiagReport::evaluatePower(report.batteryPct, gpio.isUsbConnected());
    report.rtcStatus = halClock.isAvailable() ? bench::CheckStatus::Pass : bench::CheckStatus::Skipped;

#ifndef SIMULATOR
    if (halTiltSensor.isAvailable()) {
      const bool tempAcquire = !imuAcquired && halTiltSensor.acquireAppSensor();
      float ax = 0.0f, ay = 0.0f, az = 0.0f;
      if (halTiltSensor.readAccel(ax, ay, az)) {
        const float mag = std::sqrt(ax * ax + ay * ay + az * az);
        report.imuMagMilliG = static_cast<int32_t>(mag * 1000.0f);
        report.imuStatus = bench::DiagReport::evaluateImuMagnitudeMilliG(report.imuMagMilliG);
      } else {
        report.imuStatus = bench::CheckStatus::Warn;
      }
      if (tempAcquire) halTiltSensor.releaseAppSensor();
    } else {
      report.imuStatus = bench::CheckStatus::Skipped;
    }
#else
    report.imuStatus = bench::CheckStatus::Skipped;
#endif
  }

  report.hasRun = true;
  diagShowHardware.store(false, std::memory_order_relaxed);
}

void BenchmarkActivity::renderDiagTab(const int tab) {
  if (diagRunRequested.exchange(false, std::memory_order_acq_rel)) {
    runFullDiagnostic();
  }

  renderer.clearScreen(0xFF);
  char badge[32];
  std::snprintf(badge, sizeof(badge), "%s", liveControllerName());
  int bodyTop = 0, bodyBottom = 0;
  drawHeaderAndTabs(tab, badge, bodyTop, bodyBottom);

  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int leftX = safe.x + OUTER_X;
  const int contentW = safe.width - OUTER_X * 2;
  const bool showSpecs = !report.hasRun || diagShowHardware.load(std::memory_order_relaxed);

  int y = bodyTop + 2;
  char line[96];

  auto drawKvRow = [&](const char* key, const char* val) {
    renderer.drawText(SMALL_FONT_ID, leftX + 12, y, key, true, EpdFontFamily::BOLD);
    const int vw = renderer.getTextWidth(SMALL_FONT_ID, val);
    const int maxValW = contentW - 140;
    const std::string clipped = (vw > maxValW) ? renderer.truncatedText(SMALL_FONT_ID, val, maxValW) : std::string(val);
    const int cw = renderer.getTextWidth(SMALL_FONT_ID, clipped.c_str());
    renderer.drawText(SMALL_FONT_ID, leftX + contentW - 12 - cw, y, clipped.c_str(), true);
    y += 24;
  };

  if (showSpecs) {
    // Hardware & Display Profile card
    const int cardTop = y;
    y += 10;
    renderer.drawText(UI_10_FONT_ID, leftX + 12, y, "Device & Display Hardware", true, EpdFontFamily::BOLD);
    y += 28;

    std::snprintf(line, sizeof(line), "%s (%s r%u)", BoardConfig::ACTIVE.name, ESP.getChipModel(),
                  static_cast<unsigned>(ESP.getChipRevision()));
    drawKvRow("Device", line);

#ifndef SIMULATOR
    std::snprintf(line, sizeof(line), "%u MHz · %u MB Flash", static_cast<unsigned>(getCpuFrequencyMhz()),
                  static_cast<unsigned>(ESP.getFlashChipSize() / (1024u * 1024u)));
#else
    std::snprintf(line, sizeof(line), "Simulator · %u MB Flash",
                  static_cast<unsigned>(ESP.getFlashChipSize() / (1024u * 1024u)));
#endif
    drawKvRow("MCU / Flash", line);

    const char* panel = display.panelName();
    if (panel && panel[0] != '\0') {
      std::snprintf(line, sizeof(line), "%s (%s)", liveControllerName(), panel);
    } else {
      std::snprintf(line, sizeof(line), "%s", liveControllerName());
    }
    drawKvRow("Controller", line);

    std::snprintf(line, sizeof(line), "%dx%d (%u KB FB)", renderer.getScreenWidth(), renderer.getScreenHeight(),
                  static_cast<unsigned>((renderer.getBufferSize() + 512u) / 1024u));
    drawKvRow("Resolution", line);

    std::snprintf(line, sizeof(line), "%s · Turbo: %s", grayscaleCapLabel(renderer),
                  CrossPointSettings::fastUiRefreshSupported() ? "Yes" : "No");
    drawKvRow("Modes", line);

    const auto iHeap = HalMemory::getInternalHeap();
    const uint32_t frag = bench::fragmentationPct(iHeap.freeBytes, iHeap.largestBlockBytes);
    std::snprintf(line, sizeof(line), "%u/%u KB · Max %u KB (%u%% frag)",
                  static_cast<unsigned>(iHeap.freeBytes / 1024u), static_cast<unsigned>(iHeap.totalBytes / 1024u),
                  static_cast<unsigned>(iHeap.largestBlockBytes / 1024u), static_cast<unsigned>(frag));
    drawKvRow("Internal RAM", line);

    const auto psram = HalMemory::getPsramHeap();
    if (psram.totalBytes > 0) {
      std::snprintf(line, sizeof(line), "%u / %u KB free", static_cast<unsigned>(psram.freeBytes / 1024u),
                    static_cast<unsigned>(psram.totalBytes / 1024u));
      drawKvRow("PSRAM", line);
    }

    char sdCap[24];
    formatGbOrMb(Storage.sdTotalBytes(), sdCap, sizeof(sdCap));
    std::snprintf(line, sizeof(line), "%u%% (%s) · SD %s", static_cast<unsigned>(powerManager.getBatteryPercentage()),
                  gpio.isUsbConnected() ? "USB" : "Bat", sdCap);
    drawKvRow("Power & SD", line);

    std::snprintf(line, sizeof(line), "RTC:%s  IMU:%s  Light:%s  Touch:%s", halClock.isAvailable() ? "Y" : "N",
                  halTiltSensor.isAvailable() ? "Y" : "N", Frontlight.present() ? "Y" : "N",
                  mappedInput.hasTouch() ? "Y" : "N");
    drawKvRow("Sensors", line);

    y += 4;
    renderer.drawRoundedRect(leftX, cardTop, contentW, y - cardTop, 2, 10, true);

    // Run Diagnostic CTA card
    const int ctaY = y + 12;
    const int ctaH = std::min(126, std::max(84, bodyBottom - ctaY - 4));
    if (ctaY + 70 <= bodyBottom) {
      renderer.fillRoundedRect(leftX, ctaY, contentW, ctaH, 10, Color::LightGray);
      renderer.drawRoundedRect(leftX, ctaY, contentW, ctaH, 2, 10, true);
      renderer.drawCenteredText(UI_10_FONT_ID, ctaY + 14, "Press Select to Run Full Diagnostic", true,
                                EpdFontFamily::BOLD);
      renderer.drawCenteredText(SMALL_FONT_ID, ctaY + 44, "Measures Turbo / Fast / Half / Full / Grayscale ms,", true);
      renderer.drawCenteredText(SMALL_FONT_ID, ctaY + 64, "framebuffer fill speed, 16 KB SD I/O & sensors.", true);
      if (report.hasRun && ctaH >= 104) {
        renderer.drawCenteredText(SMALL_FONT_ID, ctaY + 88, "Press Up / Down to view last scorecard", true,
                                  EpdFontFamily::BOLD);
      }
    }
  } else {
    // Diagnostic Scorecard view
    const bool allGood =
        (report.countByStatus(bench::CheckStatus::Fail) == 0 && report.countByStatus(bench::CheckStatus::Warn) == 0);
    const int bannerH = 38;
    if (allGood) {
      renderer.fillRoundedRect(leftX, y, contentW, bannerH, 8, Color::Black);
      renderer.drawCenteredText(UI_10_FONT_ID, y + 9, report.overallVerdict(), false, EpdFontFamily::BOLD);
    } else {
      renderer.drawRoundedRect(leftX, y, contentW, bannerH, 2, 8, true);
      renderer.drawCenteredText(UI_10_FONT_ID, y + 9, report.overallVerdict(), true, EpdFontFamily::BOLD);
    }
    y += bannerH + 10;

    // Display Timing Card
    const int timingTop = y;
    y += 8;
    renderer.drawText(UI_10_FONT_ID, leftX + 12, y, "Display & Draw Benchmarks", true, EpdFontFamily::BOLD);
    y += 26;

    if (report.turboSupported) {
      std::snprintf(line, sizeof(line), "%u ms  (%u.%u Hz)", static_cast<unsigned>(report.turboAvgMs),
                    static_cast<unsigned>(report.turboHzTenths / 10u),
                    static_cast<unsigned>(report.turboHzTenths % 10u));
    } else {
      std::snprintf(line, sizeof(line), "Not supported on board");
    }
    drawKvRow("Turbo UI LUT", line);

    std::snprintf(line, sizeof(line), "%u ms  (%u.%u Hz)", static_cast<unsigned>(report.fastAvgMs),
                  static_cast<unsigned>(report.fastHzTenths / 10u), static_cast<unsigned>(report.fastHzTenths % 10u));
    drawKvRow("Fast Refresh", line);

    std::snprintf(line, sizeof(line), "%u ms  ·  Full: %u ms", static_cast<unsigned>(report.halfMs),
                  static_cast<unsigned>(report.fullMs));
    drawKvRow("Half / Full", line);

    if (report.graySupported) {
      std::snprintf(line, sizeof(line), "%u ms  (%s)", static_cast<unsigned>(report.grayMs),
                    grayscaleCapLabel(renderer));
    } else {
      std::snprintf(line, sizeof(line), "BW Panel only");
    }
    drawKvRow("4-Level Gray", line);

    std::snprintf(line, sizeof(line), "Fill %uus (%u.%u MP/s) · Txt %uus", static_cast<unsigned>(report.fillUs),
                  static_cast<unsigned>(report.fillMpixTenths / 10u),
                  static_cast<unsigned>(report.fillMpixTenths % 10u), static_cast<unsigned>(report.textUs));
    drawKvRow("CPU Render", line);
    y += 4;
    renderer.drawRoundedRect(leftX, timingTop, contentW, y - timingTop, 2, 10, true);
    y += 10;

    // Subsystem Checks Card
    const int subTop = y;
    y += 8;
    renderer.drawText(UI_10_FONT_ID, leftX + 12, y, "Hardware Diagnostics", true, EpdFontFamily::BOLD);
    y += 26;

    auto drawCheckRow = [&](const char* label, const char* detail, const bench::CheckStatus st) {
      renderer.drawText(SMALL_FONT_ID, leftX + 12, y + 2, label, true, EpdFontFamily::BOLD);
      const std::string clipped = renderer.truncatedText(SMALL_FONT_ID, detail, contentW - 155);
      renderer.drawText(SMALL_FONT_ID, leftX + 94, y + 2, clipped.c_str(), true);
      drawStatusBadge(renderer, leftX + contentW - 10, y, st);
      y += 26;
    };

    std::snprintf(line, sizeof(line), "%s %dx%d", liveControllerName(), renderer.getScreenWidth(),
                  renderer.getScreenHeight());
    drawCheckRow("Display", line, report.displayStatus);

    std::snprintf(line, sizeof(line), "Free %u KB · Max %u KB (%u%% frag)", static_cast<unsigned>(report.freeHeapKb),
                  static_cast<unsigned>(report.maxBlockKb), static_cast<unsigned>(report.heapFragPct));
    drawCheckRow("Heap", line, report.heapStatus);

    if (report.sdStatus == bench::CheckStatus::Pass || report.sdStatus == bench::CheckStatus::Warn) {
      std::snprintf(line, sizeof(line), "W %u · R %u KB/s · %ums (%s)", static_cast<unsigned>(report.sdWriteKbps),
                    static_cast<unsigned>(report.sdReadKbps), static_cast<unsigned>(report.sdMaxStallMs),
                    report.sdStatus == bench::CheckStatus::Pass ? "Healthy" : "Slow");
    } else {
      std::snprintf(line, sizeof(line), "SD write/verify error (%u KB)", static_cast<unsigned>(report.sdTestKb));
    }
    drawCheckRow("SD Card", line, report.sdStatus);

    std::snprintf(line, sizeof(line), "%u%% · %s", static_cast<unsigned>(report.batteryPct),
                  gpio.isUsbConnected() ? "USB Connected" : "On Battery");
    drawCheckRow("Power", line, report.powerStatus);

    std::snprintf(line, sizeof(line), "%s", halClock.isAvailable() ? "Hardware RTC responding" : "No RTC hardware");
    drawCheckRow("RTC", line, report.rtcStatus);

    if (report.imuStatus == bench::CheckStatus::Skipped) {
      std::snprintf(line, sizeof(line), "No IMU present");
    } else {
      std::snprintf(line, sizeof(line), "|g| = %d.%02dg (expect ~1.00g)", static_cast<int>(report.imuMagMilliG / 1000),
                    static_cast<int>(std::abs(report.imuMagMilliG % 1000) / 10));
    }
    drawCheckRow("IMU", line, report.imuStatus);

    y += 4;
    renderer.drawRoundedRect(leftX, subTop, contentW, y - subTop, 2, 10, true);
  }

  const char* toggleViewLbl = report.hasRun ? (showSpecs ? "Score" : "Specs") : "";
  const auto hints = mappedInput.mapMenuHints("Back", report.hasRun ? "Re-Run" : "Run", toggleViewLbl, "", "<", ">");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  renderer.setFastUiMode(false);
  renderer.displayBuffer(HalDisplay::HALF_REFRESH);
}

void BenchmarkActivity::renderRefreshTab(const int tab) {
  const auto modeChoice = static_cast<RefreshModeChoice>(refreshModeChoice.load(std::memory_order_relaxed));
  const bool live = refreshLive.load(std::memory_order_relaxed);
  const bool scrub = refreshScrubRequested.exchange(false, std::memory_order_acq_rel);

  if (modeChoice != statsMode || scrub) {
    statsMode = modeChoice;
    refreshStats.reset();
    refreshFrameCount = 0;
  }

  const unsigned long drawStart = micros();
  renderer.clearScreen(0xFF);

  char badge[32];
  std::snprintf(badge, sizeof(badge), "%s · %s", refreshModeLabel(modeChoice), live ? "LIVE" : "PAUSED");
  int bodyTop = 0, bodyBottom = 0;
  drawHeaderAndTabs(tab, badge, bodyTop, bodyBottom);

  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int leftX = safe.x + OUTER_X;
  const int contentW = safe.width - OUTER_X * 2;
  int y = bodyTop + 2;

  // Live telemetry card
  const int statsH = 74;
  renderer.drawRoundedRect(leftX, y, contentW, statsH, 2, 8, true);
  char row1[80];
  char row2[80];
  const uint32_t avgHz = refreshStats.hzTenths();
  const uint32_t lastHz = refreshStats.lastHzTenths();
  if (refreshStats.count > 0) {
    std::snprintf(row1, sizeof(row1), "Last: %u ms (%u.%u Hz)  ·  Avg: %u ms (%u.%u Hz)",
                  static_cast<unsigned>(refreshStats.lastMs), static_cast<unsigned>(lastHz / 10u),
                  static_cast<unsigned>(lastHz % 10u), static_cast<unsigned>(refreshStats.avgMs()),
                  static_cast<unsigned>(avgHz / 10u), static_cast<unsigned>(avgHz % 10u));
    std::snprintf(row2, sizeof(row2), "Min: %u ms  ·  Max: %u ms  ·  Draw: %u us  ·  #%u",
                  static_cast<unsigned>(refreshStats.minMs), static_cast<unsigned>(refreshStats.maxMs),
                  static_cast<unsigned>(lastRefreshDrawUs), static_cast<unsigned>(refreshStats.count));
  } else {
    std::snprintf(row1, sizeof(row1), "Waveform: %s  ·  Press Select to Start Live Sweep",
                  refreshModeLabel(modeChoice));
    std::snprintf(row2, sizeof(row2), "Up: Change Waveform   ·   Down: Full Scrub & Reset");
  }
  const std::string c1 = renderer.truncatedText(SMALL_FONT_ID, row1, contentW - 20, EpdFontFamily::BOLD);
  const std::string c2 = renderer.truncatedText(SMALL_FONT_ID, row2, contentW - 20);
  renderer.drawText(SMALL_FONT_ID, leftX + 10, y + 12, c1.c_str(), true, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, leftX + 10, y + 40, c2.c_str(), true);
  y += statsH + 12;

  // Motion Sweep Track (sweeping bar + bouncing block against a ruler scale)
  const int trackH = 112;
  renderer.drawRoundedRect(leftX, y, contentW, trackH, 2, 8, true);
  renderer.drawText(SMALL_FONT_ID, leftX + 10, y + 6, "Motion & Frame Pacing Track", true, EpdFontFamily::BOLD);
  // Ruler ticks
  const int innerX = leftX + 12;
  const int innerW = contentW - 24;
  for (int t = 0; t <= 10; ++t) {
    const int tx = innerX + (innerW * t) / 10;
    renderer.drawLine(tx, y + 28, tx, y + ((t % 5 == 0) ? 38 : 34), true);
  }
  // Triangle-wave ping-pong motion across 20 steps so motion never teleports
  const int phase = static_cast<int>(refreshFrameCount % 32u);
  const int step = (phase <= 16) ? phase : (32 - phase);
  const int barW = 36;
  const int sweepX = innerX + ((innerW - barW) * step) / 16;
  renderer.fillRoundedRect(sweepX, y + 44, barW, 54, 4, Color::Black);
  char frameLbl[16];
  std::snprintf(frameLbl, sizeof(frameLbl), "%u", static_cast<unsigned>(refreshFrameCount % 1000u));
  const int fw = renderer.getTextWidth(SMALL_FONT_ID, frameLbl, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, sweepX + std::max(2, (barW - fw) / 2), y + 62, frameLbl, false, EpdFontFamily::BOLD);
  y += trackH + 12;

  // Ghosting & Contrast Stress Zone
  const int zoneH = std::max(140, bodyBottom - y - 4);
  renderer.drawRoundedRect(leftX, y, contentW, zoneH, 2, 8, true);
  renderer.drawText(SMALL_FONT_ID, leftX + 10, y + 8, "Contrast Flip & Ghosting Inspector", true, EpdFontFamily::BOLD);

  const int splitY = y + 32;
  const int splitH = std::max(80, zoneH - 44);
  const int halfW = (contentW - 30) / 2;
  const bool flip = (refreshFrameCount & 1u) != 0u;

  // Left half: alternating high-contrast checkerboard bars
  constexpr int BANDS = 6;
  const int bh = splitH / BANDS;
  for (int b = 0; b < BANDS; ++b) {
    const bool blk = ((b & 1) == 0) ^ flip;
    renderer.fillRect(leftX + 10, splitY + b * bh, halfW, bh, blk);
  }
  renderer.drawRect(leftX + 10, splitY, halfW, bh * BANDS, 2, true);

  // Right half: crisp text + alternating dark badge to reveal text ghosting
  const int rightX = leftX + 20 + halfW;
  renderer.drawRect(rightX, splitY, halfW, bh * BANDS, 1, true);
  const int blockH = (bh * BANDS) / 2;
  if (flip) {
    renderer.fillRect(rightX + 4, splitY + 4, halfW - 8, blockH - 6, true);
    renderer.drawText(UI_10_FONT_ID, rightX + 10, splitY + 14, "BLACK", false, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, rightX + 10, splitY + blockH + 10, "Check white", true);
    renderer.drawText(SMALL_FONT_ID, rightX + 10, splitY + blockH + 30, "for ghosting", true);
  } else {
    renderer.drawText(SMALL_FONT_ID, rightX + 10, splitY + 14, "Check white", true);
    renderer.drawText(SMALL_FONT_ID, rightX + 10, splitY + 34, "for ghosting", true);
    renderer.fillRect(rightX + 4, splitY + blockH + 2, halfW - 8, blockH - 6, true);
    renderer.drawText(UI_10_FONT_ID, rightX + 10, splitY + blockH + 14, "BLACK", false, EpdFontFamily::BOLD);
  }

  const auto hints = mappedInput.mapMenuHints("Back", live ? "Pause" : "Start", "Mode", "Scrub", "<", ">");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  lastRefreshDrawUs = static_cast<uint32_t>(micros() - drawStart);

  // Present with exact selected hardware waveform
  HalDisplay::RefreshMode hwMode;
  bool useTurbo = false;
  if (scrub) {
    hwMode = HalDisplay::FULL_REFRESH;
  } else if (modeChoice == RefreshModeChoice::Turbo && CrossPointSettings::fastUiRefreshSupported()) {
    hwMode = HalDisplay::FAST_REFRESH;
    useTurbo = true;
  } else if (modeChoice == RefreshModeChoice::Fast) {
    hwMode = HalDisplay::FAST_REFRESH;
  } else if (modeChoice == RefreshModeChoice::Half) {
    hwMode = HalDisplay::HALF_REFRESH;
  } else {
    hwMode = HalDisplay::FULL_REFRESH;
  }

  renderer.setFastUiMode(useTurbo);
  const unsigned long t0 = millis();
  renderer.displayBuffer(hwMode);
  const uint32_t einkMs = static_cast<uint32_t>(std::max<unsigned long>(1, millis() - t0));

  if (live && !scrub) {
    refreshStats.record(einkMs);
    refreshFrameCount++;
  }
}

void BenchmarkActivity::drawGrayLevelRect(const int x, const int y, const int w, const int h, const uint8_t level,
                                          const bool absolute) const {
  if (w <= 0 || h <= 0) return;
  const auto mode = renderer.getRenderMode();
  if (mode == GfxRenderer::BW) {
    renderer.fillRect(x, y, w, h, level < 3u);
    return;
  }
  const auto px = grayPlanePixel(level, mode == GfxRenderer::GRAYSCALE_MSB, absolute);
  if (px.write) {
    renderer.fillRect(x, y, w, h, px.black);
  }
}

void BenchmarkActivity::drawBayerRect(const int x, const int y, const int w, const int h, const int darkness0to16,
                                      const bool inverted) const {
  if (w <= 0 || h <= 0) return;
  const int d = inverted ? (16 - darkness0to16) : darkness0to16;
  if (d <= 0) return;
  if (d >= 16) {
    renderer.fillRect(x, y, w, h, true);
    return;
  }
  for (int py = y; py < y + h; ++py) {
    for (int px = x; px < x + w; ++px) {
      if (bench::bayer4x4Black(px, py, d)) {
        renderer.drawPixel(px, py, true);
      }
    }
  }
}

void BenchmarkActivity::drawContinuousBayerBar(const int x, const int y, const int w, const int h,
                                               const bool inverted) const {
  if (w <= 1 || h <= 0) return;
  for (int dx = 0; dx < w; ++dx) {
    int d = bench::gradientToBayer16(dx, w);
    if (inverted) d = 16 - d;
    if (d <= 0) continue;
    if (d >= 16) {
      renderer.drawLine(x + dx, y, x + dx, y + h - 1, true);
      continue;
    }
    for (int py = y; py < y + h; ++py) {
      if (bench::bayer4x4Black(x + dx, py, d)) {
        renderer.drawPixel(x + dx, py, true);
      }
    }
  }
}

void BenchmarkActivity::drawGrayChartPass(const int chartIdx, const bool inverted, const bool absolute,
                                          const int bodyTop, const int bodyBottom) const {
  const auto mode = renderer.getRenderMode();
  const bool drawMonoChrome = (mode == GfxRenderer::BW || absolute);
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int leftX = safe.x + OUTER_X;
  const int contentW = safe.width - OUTER_X * 2;
  const bool hasHwGray = renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Direct).supported() ||
                         renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Absolute).supported() ||
                         renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Overlay).supported();

  auto drawLabelOnGray = [&](const int lx, const int ly, const char* text, const bool blackInk,
                             const EpdFontFamily::Style style = EpdFontFamily::BOLD) {
    const bool planeInk = (mode == GfxRenderer::BW || absolute) ? blackInk : true;
    renderer.drawText(SMALL_FONT_ID, lx, ly, text, planeInk, style);
  };

  auto drawPatch = [&](const int x, const int y, const int w, const int h, uint8_t level) {
    if (inverted) level = static_cast<uint8_t>(3u - level);
    if (hasHwGray) {
      drawGrayLevelRect(x, y, w, h, level, absolute);
    } else if (drawMonoChrome) {
      static constexpr int kFallbackBayer[4] = {16, 11, 5, 0};
      drawBayerRect(x, y, w, h, kFallbackBayer[level & 3u], false);
    }
  };

  int y = bodyTop;
  if (chartIdx == 0) {
    // Chart 0: Combined Scale (4-Level HW Gray + Contrast Nest + 16-Step Bayer + Smooth Gradient)
    if (drawMonoChrome) {
      char info[72];
      if (lastGrayPassMs > 0) {
        std::snprintf(info, sizeof(info), "Hardware: %s  ·  %s  ·  Pass: %u ms", grayscaleCapLabel(renderer),
                      inverted ? "Inverted" : "Normal", static_cast<unsigned>(lastGrayPassMs));
      } else {
        std::snprintf(info, sizeof(info), "Hardware: %s  ·  %s", grayscaleCapLabel(renderer),
                      inverted ? "Inverted" : "Normal");
      }
      renderer.drawText(SMALL_FONT_ID, leftX, y, info, true, EpdFontFamily::BOLD);
    }
    y += 22;

    // 4-Level Hardware Grayscale Swatches
    static constexpr const char* kLevelNames[4] = {"0 Black", "1 Dark", "2 Light", "3 White"};
    const int swGap = 6;
    const int swW = (contentW - swGap * 3) / 4;
    const int swH = 104;
    for (int i = 0; i < 4; ++i) {
      const int sx = leftX + i * (swW + swGap);
      drawPatch(sx, y, swW, swH, static_cast<uint8_t>(i));
      if (drawMonoChrome) {
        renderer.drawRect(sx, y, swW, swH, 1, true);
      }
      const uint8_t eff = inverted ? static_cast<uint8_t>(3 - i) : static_cast<uint8_t>(i);
      const bool textBlack = (eff >= 2);
      const int lw = renderer.getTextWidth(SMALL_FONT_ID, kLevelNames[i], EpdFontFamily::BOLD);
      drawLabelOnGray(sx + std::max(2, (swW - lw) / 2), y + swH - 22, kLevelNames[i], textBlack);
    }
    y += swH + 14;

    // Nested Contrast Squares (edge halo & bleed inspection between every gray level pair)
    if (drawMonoChrome) {
      renderer.drawText(SMALL_FONT_ID, leftX, y, "Nested Tone Contrast (Halo / Bleed Check)", true,
                        EpdFontFamily::BOLD);
    }
    y += 20;
    const int nestH = 74;
    for (int i = 0; i < 4; ++i) {
      const int sx = leftX + i * (swW + swGap);
      const uint8_t outerLvl = static_cast<uint8_t>(i);
      const uint8_t innerLvl = static_cast<uint8_t>(3 - i);
      drawPatch(sx, y, swW, nestH, outerLvl);
      const int padX = swW / 4;
      const int padY = nestH / 4;
      drawPatch(sx + padX, y + padY, swW - padX * 2, nestH - padY * 2, innerLvl);
      if (drawMonoChrome) {
        renderer.drawRect(sx, y, swW, nestH, 1, true);
      }
    }
    y += nestH + 14;

    // 16-Step Ordered Bayer Dither Ramp (0/16 .. 16/16)
    if (drawMonoChrome) {
      renderer.drawText(SMALL_FONT_ID, leftX, y, "17-Step Bayer 4x4 Halftone Scale (0% -> 100%)", true,
                        EpdFontFamily::BOLD);
    }
    y += 20;
    const int stepH = 74;
    if (drawMonoChrome) {
      constexpr int STEPS = 17;
      for (int s = 0; s < STEPS; ++s) {
        const int x0 = leftX + (contentW * s) / STEPS;
        const int x1 = leftX + (contentW * (s + 1)) / STEPS;
        drawBayerRect(x0, y, x1 - x0, stepH, s, inverted);
      }
      renderer.drawRect(leftX, y, contentW, stepH, 2, true);
    }
    y += stepH + 12;

    // Continuous Gradient Bar
    const int gradH = std::min(76, std::max(36, bodyBottom - y - 24));
    if (drawMonoChrome && y + 36 <= bodyBottom) {
      renderer.drawText(SMALL_FONT_ID, leftX, y, "Continuous Smooth Halftone Gradient", true, EpdFontFamily::BOLD);
      y += 20;
      drawContinuousBayerBar(leftX, y, contentW, gradH, inverted);
      renderer.drawRect(leftX, y, contentW, gradH, 2, true);
    }
  } else if (chartIdx == 1) {
    // Chart 1: Full-Width 4-Level Uniformity Bands
    if (drawMonoChrome) {
      renderer.drawText(SMALL_FONT_ID, leftX, y, "Full-Width 4-Level Hardware Grayscale Uniformity", true,
                        EpdFontFamily::BOLD);
    }
    y += 22;
    const int availH = std::max(120, bodyBottom - y - 4);
    const int bandH = availH / 4;
    static constexpr const char* kBandLabels[4] = {
        "Level 0 · Pure Black (00)",
        "Level 1 · Dark Gray",
        "Level 2 · Light Gray",
        "Level 3 · Pure White (11)",
    };
    for (int i = 0; i < 4; ++i) {
      const int by = y + i * bandH;
      drawPatch(leftX, by, contentW, bandH - 4, static_cast<uint8_t>(i));
      if (drawMonoChrome) {
        renderer.drawRect(leftX, by, contentW, bandH - 4, 1, true);
      }
      const uint8_t eff = inverted ? static_cast<uint8_t>(3 - i) : static_cast<uint8_t>(i);
      drawLabelOnGray(leftX + 12, by + (bandH - 22) / 2, kBandLabels[i], eff >= 2);
    }
  } else {
    // Chart 2: 4x4 Halftone Swatch Matrix + Pixel Acuity Checkerboards
    if (drawMonoChrome) {
      renderer.drawText(SMALL_FONT_ID, leftX, y, "4x4 Bayer Matrix (1..16) & Micro-Pattern Acuity", true,
                        EpdFontFamily::BOLD);
      y += 22;
      constexpr int COLS = 4;
      constexpr int ROWS = 4;
      const int gap = 6;
      const int cellW = (contentW - gap * (COLS - 1)) / COLS;
      const int availH = std::max(220, bodyBottom - y - 96);
      const int cellH = std::max(40, (availH - gap * (ROWS - 1)) / ROWS);

      for (int r = 0; r < ROWS; ++r) {
        for (int c = 0; c < COLS; ++c) {
          const int step = r * COLS + c + 1;  // 1..16
          const int cx = leftX + c * (cellW + gap);
          const int cy = y + r * (cellH + gap);
          drawBayerRect(cx, cy, cellW, cellH, step, inverted);
          renderer.drawRect(cx, cy, cellW, cellH, 1, true);
          char pctBuf[12];
          std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", (step * 100) / 16);
          const int tw = renderer.getTextWidth(SMALL_FONT_ID, pctBuf, EpdFontFamily::BOLD);
          const int pillW = tw + 8;
          renderer.fillRect(cx + 3, cy + 3, pillW, 18, false);
          renderer.drawText(SMALL_FONT_ID, cx + 7, cy + 4, pctBuf, true, EpdFontFamily::BOLD);
        }
      }

      y += ROWS * (cellH + gap) + 6;
      const int patH = std::max(44, bodyBottom - y - 4);
      static constexpr int kSizes[4] = {1, 2, 4, 8};
      static constexpr const char* kNames[4] = {"1x1", "2x2", "4x4", "8x8"};
      for (int p = 0; p < 4; ++p) {
        const int cx = leftX + p * (cellW + gap);
        const int sz = kSizes[p];
        for (int py = 0; py < patH; ++py) {
          for (int px = 0; px < cellW; ++px) {
            const bool blk = (((px / sz) + (py / sz)) & 1) == 0;
            if (blk ^ inverted) renderer.drawPixel(cx + px, y + py, true);
          }
        }
        renderer.drawRect(cx, y, cellW, patH, 1, true);
        renderer.fillRect(cx + 3, y + 3, 34, 18, false);
        renderer.drawText(SMALL_FONT_ID, cx + 6, y + 4, kNames[p], true, EpdFontFamily::BOLD);
      }
    }
  }
}

void BenchmarkActivity::renderGrayTab(const int tab) {
  const int chartIdx = grayChartIdx.load(std::memory_order_relaxed);
  const bool inverted = grayInverted.load(std::memory_order_relaxed);
  const bool forceFull = grayFullScrubRequested.exchange(false, std::memory_order_acq_rel);

  static constexpr const char* kChartTags[GRAY_CHART_COUNT] = {"1/3 SCALES", "2/3 BANDS", "3/3 MATRIX"};
  const bool directGray = renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Direct).supported();
  const bool absGray = directGray || renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Absolute).supported();
  const bool overlayGray = renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Overlay).supported();
  const bool runHwGray = (chartIdx < 2) && (directGray || absGray || overlayGray);

  const auto hints = mappedInput.mapMenuHints("Back", "Chart", "Invert", "Scrub", "<", ">");
  const auto drawPass = [&](const GfxRenderer::RenderMode mode) {
    renderer.setRenderMode(mode);
    int bodyTop = 0, bodyBottom = 0;
    if (mode == GfxRenderer::BW) {
      renderer.clearScreen(0xFF);
      drawHeaderAndTabs(tab, kChartTags[chartIdx], bodyTop, bodyBottom);
    } else {
      renderer.clearScreen(absGray ? 0xFF : 0x00);
      if (absGray) {
        drawHeaderAndTabs(tab, kChartTags[chartIdx], bodyTop, bodyBottom);
      } else {
        const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
        bodyTop = safe.y + 8 + renderer.getLineHeight(UI_12_FONT_ID) + 10 + 28 + 10;
        bodyBottom = safe.y + safe.height - 8;
      }
    }
    drawGrayChartPass(chartIdx, inverted, absGray, bodyTop, bodyBottom);
    GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
    if (mode == GfxRenderer::BW || absGray) {
      GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
    }
  };

  renderer.setFastUiMode(false);
  if (!runHwGray) {
    drawPass(GfxRenderer::BW);
    renderer.displayBuffer(forceFull ? HalDisplay::FULL_REFRESH : HalDisplay::HALF_REFRESH);
    return;
  }

  display.setOverlayFullTone(true);
  const unsigned long t0 = millis();
  drawPass(GfxRenderer::BW);
  const HalDisplay::RefreshMode baseMode = forceFull ? HalDisplay::FULL_REFRESH : HalDisplay::HALF_REFRESH;
  bool baseOk = true;
  if (directGray) {
    baseOk = renderer.displayGrayscaleBase(HalDisplay::GrayscaleMode::Direct, baseMode);
  } else if (absGray) {
    baseOk = renderer.displayGrayscaleBase(HalDisplay::GrayscaleMode::Absolute, baseMode);
  } else {
    if (renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Overlay).base ==
        HalDisplay::GrayscaleBase::Combined) {
      renderer.displayGrayscaleBase(baseMode);
    } else {
      renderer.displayBuffer(baseMode);
      renderer.preconditionGrayscale();
    }
  }

  if (baseOk) {
    drawPass(GfxRenderer::GRAYSCALE_LSB);
    renderer.copyGrayscaleLsbBuffers();
    drawPass(GfxRenderer::GRAYSCALE_MSB);
    renderer.copyGrayscaleMsbBuffers();
    renderer.displayGrayBuffer();
  }
  lastGrayPassMs = static_cast<uint32_t>(std::max<unsigned long>(1, millis() - t0));
  display.setOverlayFullTone(false);

  // Restore clean BW baseline with zero extra RAM allocation
  drawPass(GfxRenderer::BW);
  renderer.cleanupGrayscaleWithFrameBuffer();
}

void BenchmarkActivity::renderPixelsTab(const int tab) {
  const int pat = pixelPatternIdx.load(std::memory_order_relaxed);
  const bool ghostInv = pixelGhostInverted.load(std::memory_order_relaxed);
  const bool forceFull = pixelForceFull.exchange(false, std::memory_order_acq_rel);
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();

  renderer.setFastUiMode(false);

  // Patterns 1 & 2 are full-screen dead/stuck pixel inspection screens (edge-to-edge white / black)
  if (pat == 1 || pat == 2) {
    const bool allBlack = (pat == 2);
    renderer.clearScreen(allBlack ? 0x00 : 0xFF);
    const char* msg = allBlack ? "ALL BLACK (Check stuck white) · Select: Next · Back: Exit"
                               : "ALL WHITE (Check stuck black) · Select: Next · Back: Exit";
    renderer.drawCenteredText(SMALL_FONT_ID, screenH - 28, msg, !allBlack);
    renderer.displayBuffer(HalDisplay::FULL_REFRESH);
    return;
  }

  renderer.clearScreen(0xFF);
  static constexpr const char* kPatBadges[PIXEL_PATTERN_COUNT] = {"1/5 SHARP", "2/5 WHITE", "3/5 BLACK", "4/5 CHECK",
                                                                  "5/5 GHOST"};
  int bodyTop = 0, bodyBottom = 0;
  drawHeaderAndTabs(tab, kPatBadges[pat], bodyTop, bodyBottom);

  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int leftX = safe.x + OUTER_X;
  const int contentW = safe.width - OUTER_X * 2;
  const int bodyH = std::max(160, bodyBottom - bodyTop - 4);

  if (pat == 0) {
    // Pattern 0: Edge-to-Edge Geometry, Line Gratings & Typography Sharpness
    renderer.drawRect(0, 0, screenW, screenH, 1, true);
    // Corner crosshairs (verify bezel alignment)
    renderer.drawLine(0, 12, 24, 12, true);
    renderer.drawLine(12, 0, 12, 24, true);
    renderer.drawLine(screenW - 25, 12, screenW - 1, 12, true);
    renderer.drawLine(screenW - 13, 0, screenW - 13, 24, true);

    int y = bodyTop + 2;
    char dimBuf[64];
    std::snprintf(dimBuf, sizeof(dimBuf), "Full Panel: %dx%d · Safe: %dx%d (1px Edge Frame)", screenW, screenH,
                  safe.width, safe.height);
    renderer.drawText(SMALL_FONT_ID, leftX, y, dimBuf, true, EpdFontFamily::BOLD);
    y += 22;

    // 1px, 2px, 3px vertical & horizontal line gratings
    const int boxW = (contentW - 16) / 3;
    const int boxH = 100;
    for (int g = 0; g < 3; ++g) {
      const int pitch = g + 1;
      const int bx = leftX + g * (boxW + 8);
      renderer.drawRect(bx, y, boxW, boxH, 1, true);
      // Top half vertical lines
      for (int px = bx + 2; px < bx + boxW - 2; px += pitch * 2) {
        renderer.fillRect(px, y + 2, pitch, boxH / 2 - 4, true);
      }
      // Bottom half horizontal lines
      for (int py = y + boxH / 2 + 2; py < y + boxH - 2; py += pitch * 2) {
        renderer.fillRect(bx + 2, py, boxW - 4, pitch, true);
      }
      char glbl[12];
      std::snprintf(glbl, sizeof(glbl), "%dpx", pitch);
      renderer.fillRect(bx + 4, y + 4, 30, 18, false);
      renderer.drawText(SMALL_FONT_ID, bx + 7, y + 5, glbl, true, EpdFontFamily::BOLD);
    }
    y += boxH + 14;

    // Concentric circles + diagonal focus target on left, typography sharpness ladder on right
    const int targetSize = std::min(150, std::max(100, (contentW - 16) / 3));
    const int cx = leftX + targetSize / 2;
    const int cy = y + targetSize / 2;
    renderer.drawRect(leftX, y, targetSize, targetSize, 1, true);
    renderer.drawLine(leftX, y, leftX + targetSize - 1, y + targetSize - 1, true);
    renderer.drawLine(leftX + targetSize - 1, y, leftX, y + targetSize - 1, true);
    for (int r = 14; r <= targetSize / 2 - 4; r += 16) {
      renderer.drawRoundedRect(cx - r, cy - r, r * 2, r * 2, 1, r, true);
    }

    const int tx = leftX + targetSize + 14;
    const int tw = contentW - targetSize - 14;
    int ty = y;
    renderer.drawText(UI_12_FONT_ID, tx, ty, "UI12 Bold AaBb09", true, EpdFontFamily::BOLD);
    ty += 28;
    renderer.drawText(UI_10_FONT_ID, tx, ty, "UI10 Regular AaBb09", true);
    ty += 24;
    renderer.drawText(SMALL_FONT_ID, tx, ty, "SMALL Regular 0123456789", true);
    ty += 20;
    renderer.fillRoundedRect(tx, ty, tw, 30, 6, Color::Black);
    renderer.drawText(UI_10_FONT_ID, tx + 8, ty + 5, "Inverted Crispness", false, EpdFontFamily::BOLD);
    ty += 36;
    renderer.fillRoundedRect(tx, ty, tw, 24, 6, Color::Black);
    renderer.drawText(SMALL_FONT_ID, tx + 8, ty + 4, "Small White-on-Black 0123", false);

    // Lower pixel alignment & aspect-ratio grid (32px square cells)
    const int gridY = y + targetSize + 14;
    const int gridH = bodyBottom - gridY - 6;
    if (gridH >= 64) {
      renderer.drawRect(leftX, gridY, contentW, gridH, 2, true);
      for (int gx = leftX + 32; gx < leftX + contentW; gx += 32) {
        renderer.drawLine(gx, gridY, gx, gridY + gridH - 1, true);
      }
      for (int gy = gridY + 32; gy < gridY + gridH; gy += 32) {
        renderer.drawLine(leftX, gy, leftX + contentW - 1, gy, true);
      }
      // Corner solid blocks to check edge bleed and alignment
      renderer.fillRect(leftX + 4, gridY + 4, 24, 24, true);
      renderer.fillRect(leftX + contentW - 28, gridY + gridH - 28, 24, 24, true);
    }
  } else if (pat == 3) {
    // Pattern 3: Split 1x1 fine checkerboard + 16x16 coarse checkerboard
    const int halfH = (bodyH - 12) / 2;
    for (int py = bodyTop; py < bodyTop + halfH; ++py) {
      for (int px = leftX; px < leftX + contentW; ++px) {
        if (((px + py) & 1) == 0) renderer.drawPixel(px, py, true);
      }
    }
    renderer.drawRect(leftX, bodyTop, contentW, halfH, 2, true);
    renderer.fillRect(leftX + 8, bodyTop + 8, 178, 22, false);
    renderer.drawText(SMALL_FONT_ID, leftX + 12, bodyTop + 10, "1x1 Fine Uniformity Check", true, EpdFontFamily::BOLD);

    const int botY = bodyTop + halfH + 12;
    for (int py = 0; py < halfH; ++py) {
      for (int px = 0; px < contentW; ++px) {
        if ((((px / 16) + (py / 16)) & 1) == 0) renderer.drawPixel(leftX + px, botY + py, true);
      }
    }
    renderer.drawRect(leftX, botY, contentW, halfH, 2, true);
    renderer.fillRect(leftX + 8, botY + 8, 186, 22, false);
    renderer.drawText(SMALL_FONT_ID, leftX + 12, botY + 10, "16x16 Contrast Checkerboard", true, EpdFontFamily::BOLD);
  } else {
    // Pattern 4: Interactive Ghosting Burn-In & Recovery Test
    int y = bodyTop + 2;
    renderer.drawText(SMALL_FONT_ID, leftX, y, "Up: Flip Polarity (FAST) · Down: Full Scrub", true,
                      EpdFontFamily::BOLD);
    y += 24;
    const int areaH = std::max(140, bodyBottom - y - 4);
    const int halfH = areaH / 2;

    if (!ghostInv) {
      renderer.fillRect(leftX, y, contentW, halfH - 4, true);
      renderer.drawCenteredText(UI_12_FONT_ID, y + halfH / 2 - 22, "HIGH CONTRAST", false, EpdFontFamily::BOLD);
      renderer.drawCenteredText(UI_10_FONT_ID, y + halfH / 2 + 8, "Press Up to flip to white", false);

      renderer.drawRect(leftX, y + halfH + 4, contentW, halfH - 8, 2, true);
      renderer.drawCenteredText(UI_10_FONT_ID, y + halfH + halfH / 2 - 10, "Clean white zone", true);
    } else {
      renderer.drawRect(leftX, y, contentW, halfH - 4, 2, true);
      renderer.drawCenteredText(UI_10_FONT_ID, y + halfH / 2 - 10, "Inspect here for ghosting!", true,
                                EpdFontFamily::BOLD);

      renderer.fillRect(leftX, y + halfH + 4, contentW, halfH - 8, true);
      renderer.drawCenteredText(UI_12_FONT_ID, y + halfH + halfH / 2 - 22, "HIGH CONTRAST", false, EpdFontFamily::BOLD);
      renderer.drawCenteredText(UI_10_FONT_ID, y + halfH + halfH / 2 + 8, "Down = Full Scrub", false);
    }
  }

  const char* upLbl = (pat == 4) ? "Flip" : "Prev";
  const auto hints = mappedInput.mapMenuHints("Back", "Next", upLbl, "Scrub", "<", ">");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);

  HalDisplay::RefreshMode refresh = HalDisplay::HALF_REFRESH;
  if (forceFull) {
    refresh = HalDisplay::FULL_REFRESH;
  } else if (pat == 4) {
    refresh = HalDisplay::FAST_REFRESH;
  }
  renderer.displayBuffer(refresh);
}

void BenchmarkActivity::renderInputsTab(const int tab) {
  const bool locked = inputLockActive.load(std::memory_order_relaxed);
  const int lastBtn = lastPressedBtn.load(std::memory_order_relaxed);

  renderer.clearScreen(0xFF);
  int bodyTop = 0, bodyBottom = 0;
  drawHeaderAndTabs(tab, locked ? "KEY LOCK" : "SENSORS", bodyTop, bodyBottom);

  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int leftX = safe.x + OUTER_X;
  const int contentW = safe.width - OUTER_X * 2;
  int y = bodyTop + 2;

  // Lock-in status banner
  const int banH = 34;
  if (locked) {
    renderer.fillRoundedRect(leftX, y, contentW, banH, 8, Color::Black);
    renderer.drawCenteredText(SMALL_FONT_ID, y + 8, "LOCKED: Press any key · Hold Back 1s to exit", false,
                              EpdFontFamily::BOLD);
  } else {
    renderer.drawRoundedRect(leftX, y, contentW, banH, 1, 8, true);
    renderer.drawCenteredText(SMALL_FONT_ID, y + 8, "Press Select to lock & test all 6 physical keys", true,
                              EpdFontFamily::BOLD);
  }
  y += banH + 12;

  // 3x2 physical button counter grid
  constexpr int COLS = 3;
  constexpr int GAP = 8;
  const int keyW = (contentW - GAP * (COLS - 1)) / COLS;
  const int keyH = 68;
  for (int i = 0; i < BTN_TEST_COUNT; ++i) {
    const int col = i % COLS;
    const int row = i / COLS;
    const int kx = leftX + col * (keyW + GAP);
    const int ky = y + row * (keyH + GAP);
    const bool active = (i == lastBtn);
    if (active) {
      renderer.fillRoundedRect(kx, ky, keyW, keyH, 8, Color::LightGray);
      renderer.drawRoundedRect(kx, ky, keyW, keyH, 2, 8, true);
    } else {
      renderer.drawRoundedRect(kx, ky, keyW, keyH, 2, 8, true);
    }
    const char* name = inputBtnLabel(i);
    const int nw = renderer.getTextWidth(UI_10_FONT_ID, name, EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, kx + (keyW - nw) / 2, ky + 10, name, true, EpdFontFamily::BOLD);
    char cntBuf[24];
    std::snprintf(cntBuf, sizeof(cntBuf), "Hits: %u",
                  static_cast<unsigned>(btnPressCounts[i].load(std::memory_order_relaxed)));
    const int cw = renderer.getTextWidth(SMALL_FONT_ID, cntBuf);
    renderer.drawText(SMALL_FONT_ID, kx + (keyW - cw) / 2, ky + 40, cntBuf, true);
  }
  y += 2 * (keyH + GAP) + 6;

  // Live Sensors Card (IMU Tilt Level, Battery/USB, Frontlight, Touch)
  const int cardH = std::max(120, bodyBottom - y - 4);
  renderer.drawRoundedRect(leftX, y, contentW, cardH, 2, 10, true);
  int sy = y + 10;
  renderer.drawText(UI_10_FONT_ID, leftX + 12, sy, "Live Hardware Probes", true, EpdFontFamily::BOLD);
  sy += 28;

  char buf[80];
  std::snprintf(buf, sizeof(buf), "Battery: %u%%  ·  USB: %s  ·  RTC: %s",
                static_cast<unsigned>(powerManager.getBatteryPercentage()), gpio.isUsbConnected() ? "Connected" : "No",
                halClock.isAvailable() ? "OK" : "None");
  renderer.drawText(SMALL_FONT_ID, leftX + 12, sy, buf, true);
  sy += 24;

  if (savedFrontlightPresent) {
    std::snprintf(buf, sizeof(buf), "Frontlight: %s (%u%%) · Press Up to step", Frontlight.isOn() ? "ON" : "OFF",
                  static_cast<unsigned>(Frontlight.brightness()));
    renderer.drawText(SMALL_FONT_ID, leftX + 12, sy, buf, true);
    sy += 24;
  }

  if (mappedInput.hasTouch()) {
    const int tx = lastTapX.load(std::memory_order_relaxed);
    const int ty = lastTapY.load(std::memory_order_relaxed);
    if (tx >= 0) {
      std::snprintf(buf, sizeof(buf), "Touch: Last tap (%d, %d)", tx, ty);
    } else {
      std::snprintf(buf, sizeof(buf), "Touch: Tap anywhere to verify coordinates");
    }
    renderer.drawText(SMALL_FONT_ID, leftX + 12, sy, buf, true);
    sy += 24;
  }

  if (halTiltSensor.isAvailable()) {
    const int32_t ax = imuAxMilliG.load(std::memory_order_relaxed);
    const int32_t ay = imuAyMilliG.load(std::memory_order_relaxed);
    const int32_t az = imuAzMilliG.load(std::memory_order_relaxed);
    const int32_t mag = static_cast<int32_t>(std::sqrt(static_cast<float>(ax * ax + ay * ay + az * az)));
    if (imuHasSample.load(std::memory_order_relaxed)) {
      std::snprintf(buf, sizeof(buf), "IMU: X %+d  Y %+d  Z %+d mG (|g|=%d)", static_cast<int>(ax),
                    static_cast<int>(ay), static_cast<int>(az), static_cast<int>(mag));
    } else {
      std::snprintf(buf, sizeof(buf), "IMU: Reading accelerometer...");
    }
    renderer.drawText(SMALL_FONT_ID, leftX + 12, sy, buf, true);
    sy += 24;

    // Compact spirit-level bullseye target when vertical room allows
    const int avail = (y + cardH) - sy - 10;
    if (avail >= 76) {
      const int rad = std::min(46, avail / 2 - 4);
      const int cx = leftX + contentW / 2;
      const int cy = sy + avail / 2;
      renderer.drawRoundedRect(cx - rad, cy - rad, rad * 2, rad * 2, 2, rad, true);
      renderer.drawRoundedRect(cx - rad / 2, cy - rad / 2, rad, rad, 1, rad / 2, true);
      renderer.drawLine(cx - rad, cy, cx + rad, cy, true);
      renderer.drawLine(cx, cy - rad, cx, cy + rad, true);
      int dx = 0;
      int dy = 0;
      bench::mapImuBullseye(ax, ay, rad - 8, dx, dy);
      const int bx = cx + dx;
      const int by = cy + dy;
      renderer.fillRoundedRect(bx - 6, by - 6, 12, 12, 6, Color::Black);
    }
  } else {
    renderer.drawText(SMALL_FONT_ID, leftX + 12, sy, "IMU: Not present on this hardware", true);
  }

  const char* upLbl = savedFrontlightPresent ? "Light" : "Reset";
  const auto hints =
      mappedInput.mapMenuHints(locked ? "Hold" : "Back", locked ? "Test" : "Lock", upLbl, "Reset", "<", ">");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  renderer.setFastUiMode(false);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void BenchmarkActivity::renderBatteryBookPage(const bench::BatteryBenchResult& snap, const bool fullRefresh,
                                              const char* headerOverride) {
  renderer.clearScreen(0xFF);
  const Rect area = UITheme::getInstance().getScreenSafeArea(renderer, false, false);
  const int leftX = area.x + 22;
  const int contentW = area.width - 44;

  // Compact top status header strip
  const int hdrY = area.y + 6;
  const int hdrH = 26;
  renderer.fillRoundedRect(leftX, hdrY, contentW, hdrH, 6, Color::Black);
  char leftHdr[40];
  if (headerOverride && headerOverride[0] != '\0') {
    std::snprintf(leftHdr, sizeof(leftHdr), "%s", headerOverride);
  } else {
    std::snprintf(leftHdr, sizeof(leftHdr), "BATT · %s", bench::batteryProfileShort(snap.profile));
  }
  renderer.drawText(SMALL_FONT_ID, leftX + 10, hdrY + 4, leftHdr, false, EpdFontFamily::BOLD);

  char hms[16];
  char rightHdr[40];
  if (headerOverride && headerOverride[0] != '\0') {
    const uint32_t elMin = studyStageElapsedSec / 60u;
    const uint32_t elSec = studyStageElapsedSec % 60u;
    const uint32_t tgMin = studyStageTargetSec / 60u;
    const uint32_t tgSec = studyStageTargetSec % 60u;
    std::snprintf(rightHdr, sizeof(rightHdr), "#%u  %02u:%02u/%02u:%02u", static_cast<unsigned>(snap.turns),
                  static_cast<unsigned>(elMin), static_cast<unsigned>(elSec), static_cast<unsigned>(tgMin),
                  static_cast<unsigned>(tgSec));
  } else {
    formatElapsedHms(snap.elapsedSec, hms, sizeof(hms));
    std::snprintf(rightHdr, sizeof(rightHdr), "#%u  %s", static_cast<unsigned>(snap.turns), hms);
  }
  const int rw = renderer.getTextWidth(SMALL_FONT_ID, rightHdr, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, leftX + contentW - 10 - rw, hdrY + 4, rightHdr, false, EpdFontFamily::BOLD);

  // Compact bottom telemetry footer bar
  const int footerH = 54;
  const int footerY = area.y + area.height - footerH - 6;

  // Realistic alternating full-page book prose
  const int proseTop = hdrY + hdrH + 14;
  const int proseBottom = footerY - 10;
  if ((snap.turns & 1u) == 0u) {
    drawWrappedProse(renderer, UI_10_FONT_ID, leftX, proseTop, contentW, proseBottom, kBookPageA,
                     sizeof(kBookPageA) / sizeof(kBookPageA[0]));
  } else {
    drawWrappedProse(renderer, UI_10_FONT_ID, leftX, proseTop, contentW, proseBottom, kBookPageB,
                     sizeof(kBookPageB) / sizeof(kBookPageB[0]));
  }

  renderer.drawRoundedRect(leftX, footerY, contentW, footerH, 2, 6, true);
  const uint16_t drop = bench::batteryDropPct(snap.startPct, snap.endPct);
  const uint32_t pctHrT = bench::batteryDrainPctPerHrTenths(snap.startPct, snap.endPct, snap.elapsedSec);
  const uint32_t turnsPctT = bench::batteryTurnsPerPctTenths(snap.turns, snap.startPct, snap.endPct);
  const uint32_t estTurns = bench::batteryEstTurns100to20(snap.turns, snap.startPct, snap.endPct);
  const uint32_t estHrsT = bench::batteryEstHours100to20Tenths(snap.startPct, snap.endPct, snap.elapsedSec);

  char f1[96];
  char f2[96];
  if (headerOverride && headerOverride[0] != '\0') {
    std::snprintf(f1, sizeof(f1), "Study %u%%->%u%% (%umV) · %u turns · %s", static_cast<unsigned>(snap.startPct),
                  static_cast<unsigned>(snap.endPct), static_cast<unsigned>(snap.endMv),
                  static_cast<unsigned>(snap.turns), studyStageInSettle ? "10s settle" : "measuring");
    std::snprintf(f2, sizeof(f2), "Auto-advances to Stage 3/5 (BLE) · Back: Stop & Save");
  } else if (drop > 0u) {
    std::snprintf(f1, sizeof(f1), "%u%%->%u%% (%umV) · %u.%u t/1%% · %u.%u%%/h", static_cast<unsigned>(snap.startPct),
                  static_cast<unsigned>(snap.endPct), static_cast<unsigned>(snap.endMv),
                  static_cast<unsigned>(turnsPctT / 10u), static_cast<unsigned>(turnsPctT % 10u),
                  static_cast<unsigned>(pctHrT / 10u), static_cast<unsigned>(pctHrT % 10u));
    std::snprintf(f2, sizeof(f2), "Est 100->20%%: %u turns (~%u.%uh) · Back: Stop", static_cast<unsigned>(estTurns),
                  static_cast<unsigned>(estHrsT / 10u), static_cast<unsigned>(estHrsT % 10u));
  } else {
    std::snprintf(f1, sizeof(f1), "Start %u%% -> %u%% (%umV) · Measuring first 1%% drop...",
                  static_cast<unsigned>(snap.startPct), static_cast<unsigned>(snap.endPct),
                  static_cast<unsigned>(snap.endMv));
    std::snprintf(f2, sizeof(f2), "Stop: %s · Auto-saves to SD · Back: Stop",
                  bench::batteryStopTargetName(snap.target));
  }
  const std::string cf1 = renderer.truncatedText(SMALL_FONT_ID, f1, contentW - 16, EpdFontFamily::BOLD);
  const std::string cf2 = renderer.truncatedText(SMALL_FONT_ID, f2, contentW - 16);
  renderer.drawText(SMALL_FONT_ID, leftX + 8, footerY + 7, cf1.c_str(), true, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, leftX + 8, footerY + 29, cf2.c_str(), true);

  renderer.setFastUiMode(false);
  renderer.displayBuffer(fullRefresh ? HalDisplay::FULL_REFRESH : HalDisplay::FAST_REFRESH);
}

void BenchmarkActivity::renderPowerStudyDashboard(const int tab) {
  renderer.clearScreen(0xFF);
  const int curStageIdx = static_cast<int>(studyStage);
  char badge[20];
  std::snprintf(badge, sizeof(badge), "STAGE %d/5", curStageIdx + 1);
  int bodyTop = 0, bodyBottom = 0;
  drawHeaderAndTabs(tab, badge, bodyTop, bodyBottom);

  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int leftX = safe.x + OUTER_X;
  const int contentW = safe.width - OUTER_X * 2;
  int y = bodyTop + 2;

  // Active stage banner
  const int banH = 38;
  renderer.fillRoundedRect(leftX, y, contentW, banH, 8, Color::Black);
  char titleBuf[44];
  std::snprintf(titleBuf, sizeof(titleBuf), "Stage %d/5 · %s", curStageIdx + 1, bench::studyStageName(studyStage));
  renderer.drawText(UI_10_FONT_ID, leftX + 12, y + 9, titleBuf, false, EpdFontFamily::BOLD);

  const uint32_t remSec =
      (studyStageTargetSec > studyStageElapsedSec) ? (studyStageTargetSec - studyStageElapsedSec) : 0u;
  char remBuf[20];
  std::snprintf(remBuf, sizeof(remBuf), "%02u:%02u left", static_cast<unsigned>(remSec / 60u),
                static_cast<unsigned>(remSec % 60u));
  const int rw = renderer.getTextWidth(SMALL_FONT_ID, remBuf, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, leftX + contentW - 12 - rw, y + 11, remBuf, false, EpdFontFamily::BOLD);
  y += banH + 10;

  // Stage progress & live power card
  const int liveTop = y;
  y += 10;
  char line[96];
  std::snprintf(line, sizeof(line), "Battery: %u%% -> %u%%  ·  %u mV", static_cast<unsigned>(studyLiveProfile.startPct),
                static_cast<unsigned>(studyLiveProfile.endPct), static_cast<unsigned>(studyLiveProfile.endMv));
  renderer.drawText(UI_10_FONT_ID, leftX + 12, y, line, true, EpdFontFamily::BOLD);
  y += 26;

  // Progress bar
  const int barX = leftX + 12;
  const int barW = contentW - 24;
  const int barH = 16;
  renderer.drawRoundedRect(barX, y, barW, barH, 1, 5, true);
  const int pctDone =
      (studyStageTargetSec > 0u)
          ? std::clamp<int>(static_cast<int>((studyStageElapsedSec * 100u) / studyStageTargetSec), 0, 100)
          : 0;
  const int fillW = (barW * pctDone) / 100;
  if (fillW > 4) {
    renderer.fillRoundedRect(barX + 2, y + 2, fillW - 4, barH - 4, 3, Color::Black);
  }
  y += barH + 10;

  if (studyLiveProfile.wifiSagMv > 0u) {
    std::snprintf(line, sizeof(line), "%s · Wi-Fi Sag: %u mV", studyStageInSettle ? "Settling 10s..." : "Measuring",
                  static_cast<unsigned>(studyLiveProfile.wifiSagMv));
  } else {
    std::snprintf(line, sizeof(line), "%s · %s", studyStageInSettle ? "Settling 10s (IR sag)" : "Measuring slope",
                  battRadioNote[0] ? battRadioNote : "Active");
  }
  const std::string cNote = renderer.truncatedText(SMALL_FONT_ID, line, contentW - 24);
  renderer.drawText(SMALL_FONT_ID, leftX + 12, y, cNote.c_str(), true);
  y += 22;

  if (studyLiveProfile.wifiSagMv > 0u && battRadioNote[0] != '\0') {
    const std::string cSub = renderer.truncatedText(SMALL_FONT_ID, battRadioNote, contentW - 24);
    renderer.drawText(SMALL_FONT_ID, leftX + 12, y, cSub.c_str(), true);
    y += 22;
  }
  renderer.drawRoundedRect(leftX, liveTop, contentW, y - liveTop + 4, 2, 10, true);
  y += 14;

  // 5-Stage Progress Scorecard
  const int scTop = y;
  y += 10;
  renderer.drawText(UI_10_FONT_ID, leftX + 12, y, "Study Stages", true, EpdFontFamily::BOLD);
  y += 26;

  for (int i = 0; i < bench::kStudyStageCount; ++i) {
    const uint8_t st = studyStageStates[i];
    const char* tag = (st == STAGE_DONE)      ? "DONE"
                      : (st == STAGE_ACTIVE)  ? "RUN"
                      : (st == STAGE_SKIPPED) ? "SKIP"
                                              : "WAIT";
    char label[32];
    std::snprintf(label, sizeof(label), "%d. %s", i + 1, bench::studyStageName(static_cast<bench::StudyStage>(i)));
    renderer.drawText(SMALL_FONT_ID, leftX + 12, y + 2, label, true,
                      (st == STAGE_ACTIVE) ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR);

    const int tagW = renderer.getTextWidth(SMALL_FONT_ID, tag, EpdFontFamily::BOLD) + 10;
    const int tagX = leftX + contentW - 10 - tagW;
    if (st == STAGE_DONE || st == STAGE_ACTIVE) {
      renderer.fillRoundedRect(tagX, y, tagW, 20, 4, Color::Black);
      renderer.drawText(SMALL_FONT_ID, tagX + 5, y + 2, tag, false, EpdFontFamily::BOLD);
    } else {
      renderer.drawRoundedRect(tagX, y, tagW, 20, 1, 4, true);
      renderer.drawText(SMALL_FONT_ID, tagX + 5, y + 2, tag, true, EpdFontFamily::BOLD);
    }

    if (studyStageSummary[i][0] != '\0') {
      const int maxSumW = tagX - (leftX + 158) - 6;
      if (maxSumW > 40) {
        const std::string cl = renderer.truncatedText(SMALL_FONT_ID, studyStageSummary[i], maxSumW);
        const int cw = renderer.getTextWidth(SMALL_FONT_ID, cl.c_str());
        renderer.drawText(SMALL_FONT_ID, tagX - 6 - cw, y + 2, cl.c_str(), true);
      }
    }
    y += 28;
  }
  renderer.drawRoundedRect(leftX, scTop, contentW, y - scTop + 4, 2, 10, true);
  y += 14;

  if (y + 38 <= bodyBottom) {
    renderer.drawRoundedRect(leftX, y, contentW, 34, 2, 8, true);
    renderer.drawCenteredText(SMALL_FONT_ID, y + 8, "Press Back or Select to Stop & Save Progress", true,
                              EpdFontFamily::BOLD);
  }

  const auto hints = mappedInput.mapMenuHints("Stop", "Stop", "", "", "", "");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  renderer.setFastUiMode(false);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void BenchmarkActivity::renderBatteryTelemetry(const int tab, const bench::BatteryBenchResult& snap,
                                               const char* radioNote) {
  renderer.clearScreen(0xFF);
  int bodyTop = 0, bodyBottom = 0;
  drawHeaderAndTabs(tab, "RUNNING", bodyTop, bodyBottom);

  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int leftX = safe.x + OUTER_X;
  const int contentW = safe.width - OUTER_X * 2;
  int y = bodyTop + 2;

  // Profile + Elapsed banner
  const int banH = 38;
  renderer.fillRoundedRect(leftX, y, contentW, banH, 8, Color::Black);
  renderer.drawText(UI_10_FONT_ID, leftX + 12, y + 9, bench::batteryProfileName(snap.profile), false,
                    EpdFontFamily::BOLD);
  char hms[16];
  formatElapsedHms(snap.elapsedSec, hms, sizeof(hms));
  const int tw = renderer.getTextWidth(UI_10_FONT_ID, hms, EpdFontFamily::BOLD);
  renderer.drawText(UI_10_FONT_ID, leftX + contentW - 12 - tw, y + 9, hms, false, EpdFontFamily::BOLD);
  y += banH + 12;

  // Live telemetry card
  const int cardTop = y;
  y += 10;
  renderer.drawText(UI_10_FONT_ID, leftX + 12, y, "Live Subsystem Drain Telemetry", true, EpdFontFamily::BOLD);
  y += 28;

  char line[96];
  auto drawKv = [&](const char* key, const char* val) {
    renderer.drawText(SMALL_FONT_ID, leftX + 12, y, key, true, EpdFontFamily::BOLD);
    const int maxValW = contentW - 134;
    const std::string clipped = renderer.truncatedText(SMALL_FONT_ID, val, maxValW);
    const int cw = renderer.getTextWidth(SMALL_FONT_ID, clipped.c_str());
    renderer.drawText(SMALL_FONT_ID, leftX + contentW - 12 - cw, y, clipped.c_str(), true);
    y += 26;
  };

  const uint16_t dropPct = bench::batteryDropPct(snap.startPct, snap.endPct);
  const uint16_t dropMv = bench::batteryDropMv(snap.startMv, snap.endMv);
  const uint32_t pctHrT =
      bench::batteryStagePctPerHrTenths(snap.startPct, snap.endPct, snap.startMv, snap.endMv, snap.elapsedSec);
  const uint32_t mvHr = bench::batteryDrainMvPerHr(snap.startMv, snap.endMv, snap.elapsedSec);
  const uint32_t estHrsT = bench::batteryEstHours100to20Tenths(snap.startPct, snap.endPct, snap.elapsedSec);

  std::snprintf(line, sizeof(line), "%u%% -> %u%%  (-%u%%)", static_cast<unsigned>(snap.startPct),
                static_cast<unsigned>(snap.endPct), static_cast<unsigned>(dropPct));
  drawKv("Battery", line);

  std::snprintf(line, sizeof(line), "%u mV -> %u mV  (-%u mV)", static_cast<unsigned>(snap.startMv),
                static_cast<unsigned>(snap.endMv), static_cast<unsigned>(dropMv));
  drawKv("Voltage", line);

  if (pctHrT > 0u) {
    std::snprintf(line, sizeof(line), "%u.%u %%/hr  ·  %u mV/hr", static_cast<unsigned>(pctHrT / 10u),
                  static_cast<unsigned>(pctHrT % 10u), static_cast<unsigned>(mvHr));
  } else if (mvHr > 0u) {
    std::snprintf(line, sizeof(line), "<1%% drop  ·  %u mV/hr", static_cast<unsigned>(mvHr));
  } else {
    std::snprintf(line, sizeof(line), "Measuring drain rate...");
  }
  drawKv("Drain Rate", line);

  if (snap.profile == bench::BatteryProfile::WifiDownload && snap.dlAvgKbps > 0u) {
    const uint32_t per10MbT = bench::batteryPctPer10MbTenths(pctHrT, snap.dlAvgKbps);
    std::snprintf(line, sizeof(line), "%u.%u%%/10MB · %u KB/s", static_cast<unsigned>(per10MbT / 10u),
                  static_cast<unsigned>(per10MbT % 10u), static_cast<unsigned>(snap.dlAvgKbps));
    drawKv("DL Cost", line);
  } else if (estHrsT > 0u) {
    std::snprintf(line, sizeof(line), "~%u.%u hrs (100%% -> 20%%)", static_cast<unsigned>(estHrsT / 10u),
                  static_cast<unsigned>(estHrsT % 10u));
    drawKv("Projected", line);
  } else {
    drawKv("Projected", "Pending >=1% drop");
  }

  drawKv("Stop Target", bench::batteryStopTargetName(snap.target));
  drawKv("Subsystem", (radioNote && radioNote[0]) ? radioNote : "Active");
  drawKv("Checkpoint", bench::kBatteryBenchPath);

  y += 6;
  renderer.drawRoundedRect(leftX, cardTop, contentW, y - cardTop, 2, 10, true);
  y += 14;

  if (y + 42 <= bodyBottom) {
    renderer.drawRoundedRect(leftX, y, contentW, 38, 2, 8, true);
    renderer.drawCenteredText(SMALL_FONT_ID, y + 10, "Press Back or Select to Stop & Save Results", true,
                              EpdFontFamily::BOLD);
  }

  const auto hints = mappedInput.mapMenuHints("Stop", "Stop", "", "", "", "");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  renderer.setFastUiMode(false);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void BenchmarkActivity::renderBatteryTab(const int tab) {
  const bool running = battRunning.load(std::memory_order_acquire);
  if (running) {
    const bench::BatteryBenchResult snap = battLive;
    const bool full = battPendingFullRefresh;
    battPendingFullRefresh = false;
    if (studyActive) {
      if (studyStage == bench::StudyStage::PageTurns) {
        renderBatteryBookPage(snap, full, "STUDY 2/5 · PAGE TURNS");
      } else {
        renderPowerStudyDashboard(tab);
      }
    } else if (bench::batteryProfileIsPageTurns(snap.profile)) {
      renderBatteryBookPage(snap, full, nullptr);
    } else {
      renderBatteryTelemetry(tab, snap, battRadioNote);
    }
    return;
  }

  const auto profile = static_cast<bench::BatteryProfile>(battProfileIdx.load(std::memory_order_relaxed));
  const auto target = static_cast<bench::BatteryStopTarget>(battTargetIdx.load(std::memory_order_relaxed));
  const auto studyDur = static_cast<bench::StudyStageDuration>(studyDurationIdx.load(std::memory_order_relaxed));
  const bool isFullStudy = (profile == bench::BatteryProfile::FullPowerStudy);
  const bool bleSupported = bleturner::status().compiledIn;

  renderer.clearScreen(0xFF);
  int bodyTop = 0, bodyBottom = 0;
  drawHeaderAndTabs(tab, battIdleUsb ? "USB" : "BATTERY", bodyTop, bodyBottom);

  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int leftX = safe.x + OUTER_X;
  const int contentW = safe.width - OUTER_X * 2;
  int y = bodyTop + 2;
  char line[96];

  // Card 1: Live Power & USB Warning
  const int pwrTop = y;
  y += 10;
  renderer.drawText(UI_10_FONT_ID, leftX + 12, y, "Power Status", true, EpdFontFamily::BOLD);
  std::snprintf(line, sizeof(line), "%u%%  ·  %u mV", static_cast<unsigned>(battIdlePct),
                static_cast<unsigned>(battIdleMv));
  const int pw = renderer.getTextWidth(UI_10_FONT_ID, line, EpdFontFamily::BOLD);
  renderer.drawText(UI_10_FONT_ID, leftX + contentW - 12 - pw, y, line, true, EpdFontFamily::BOLD);
  y += 28;

  if (battIdleUsb) {
    renderer.fillRoundedRect(leftX + 10, y, contentW - 20, 24, 5, Color::Black);
    renderer.drawCenteredText(SMALL_FONT_ID, y + 4, "Unplug USB for accurate battery test", false, EpdFontFamily::BOLD);
    y += 30;
  } else {
    renderer.drawText(SMALL_FONT_ID, leftX + 12, y, "On Battery · Unplugged & ready for power study", true);
    y += 24;
  }
  renderer.drawRoundedRect(leftX, pwrTop, contentW, y - pwrTop, 2, 10, true);
  y += 10;

  // Card 2: Test Profile & Stage Duration / Stop Target Config
  const int cfgTop = y;
  y += 10;
  renderer.drawText(UI_10_FONT_ID, leftX + 12, y, "Power Study & Drain Setup", true, EpdFontFamily::BOLD);
  y += 26;

  battProfileRowY = y;
  renderer.drawText(SMALL_FONT_ID, leftX + 12, y, "Mode [Up]:", true, EpdFontFamily::BOLD);
  const char* pName = bench::batteryProfileName(profile);
  const int pnw = renderer.getTextWidth(SMALL_FONT_ID, pName, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, leftX + contentW - 12 - pnw, y, pName, true, EpdFontFamily::BOLD);
  y += 20;

  const char* pDesc = batteryProfileDesc(profile, bleSupported, savedFrontlightPresent);
  const std::string cDesc = renderer.truncatedText(SMALL_FONT_ID, pDesc, contentW - 24);
  renderer.drawText(SMALL_FONT_ID, leftX + 12, y, cDesc.c_str(), true);
  y += 24;

  battTargetRowY = y;
  if (isFullStudy) {
    renderer.drawText(SMALL_FONT_ID, leftX + 12, y, "Duration [Down]:", true, EpdFontFamily::BOLD);
    const char* dName = bench::studyStageDurationName(studyDur);
    const int dnw = renderer.getTextWidth(SMALL_FONT_ID, dName, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, leftX + contentW - 12 - dnw, y, dName, true, EpdFontFamily::BOLD);
  } else {
    renderer.drawText(SMALL_FONT_ID, leftX + 12, y, "Stop At [Down]:", true, EpdFontFamily::BOLD);
    const char* tName = bench::batteryStopTargetName(target);
    const int tnw = renderer.getTextWidth(SMALL_FONT_ID, tName, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, leftX + contentW - 12 - tnw, y, tName, true, EpdFontFamily::BOLD);
  }
  y += 24;

  if (battNotice[0] != '\0') {
    const std::string cNotice = renderer.truncatedText(SMALL_FONT_ID, battNotice, contentW - 24, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, leftX + 12, y, cNotice.c_str(), true, EpdFontFamily::BOLD);
    y += 22;
  }
  renderer.drawRoundedRect(leftX, cfgTop, contentW, y - cfgTop, 2, 10, true);
  y += 10;

  // Start CTA Button
  battStartBtnY = y;
  battStartBtnH = 42;
  renderer.fillRoundedRect(leftX, y, contentW, battStartBtnH, 8, Color::LightGray);
  renderer.drawRoundedRect(leftX, y, contentW, battStartBtnH, 2, 8, true);
  renderer.drawCenteredText(UI_10_FONT_ID, y + 11,
                            isFullStudy ? "Press Select to Start Power Study" : "Press Select to Start Battery Test",
                            true, EpdFontFamily::BOLD);
  y += battStartBtnH + 10;

  // Card 3: Learned Device Power Profile (/.crossink/power_profile.json) or Last Single-Stage Run
  if (y + 70 <= bodyBottom) {
    const int sumTop = y;
    y += 10;

    auto drawSumKv = [&](const char* key, const char* val) {
      if (y + 20 > bodyBottom - 4) return;
      renderer.drawText(SMALL_FONT_ID, leftX + 12, y, key, true, EpdFontFamily::BOLD);
      const std::string cl = renderer.truncatedText(SMALL_FONT_ID, val, contentW - 124);
      const int cw = renderer.getTextWidth(SMALL_FONT_ID, cl.c_str());
      renderer.drawText(SMALL_FONT_ID, leftX + contentW - 12 - cw, y, cl.c_str(), true);
      y += 22;
    };

    if (lastPowerProfile.valid) {
      const uint16_t healthPct = bench::computeBatteryHealthPct(lastPowerProfile);
      renderer.drawText(UI_10_FONT_ID, leftX + 12, y, "Device Power Profile", true, EpdFontFamily::BOLD);
      char hBadge[28];
      if (lastPowerProfile.runCount <= 1u) {
        std::snprintf(hBadge, sizeof(hBadge), "Baseline · #%u", static_cast<unsigned>(lastPowerProfile.runCount));
      } else {
        std::snprintf(hBadge, sizeof(hBadge), "Health %u%% · #%u", static_cast<unsigned>(healthPct),
                      static_cast<unsigned>(lastPowerProfile.runCount));
      }
      const int hbw = renderer.getTextWidth(SMALL_FONT_ID, hBadge, EpdFontFamily::BOLD);
      renderer.drawText(SMALL_FONT_ID, leftX + contentW - 12 - hbw, y + 2, hBadge, true, EpdFontFamily::BOLD);
      y += 26;

      if (lastPowerProfile.wifiSagMv > 0u) {
        if (lastPowerProfile.runCount <= 1u) {
          std::snprintf(line, sizeof(line), "Baseline · Wi-Fi Sag %u mV",
                        static_cast<unsigned>(lastPowerProfile.wifiSagMv));
        } else {
          std::snprintf(line, sizeof(line), "Health %u%% · Sag %u mV (Base %u)", static_cast<unsigned>(healthPct),
                        static_cast<unsigned>(lastPowerProfile.wifiSagMv),
                        static_cast<unsigned>(lastPowerProfile.baselineSagMv));
        }
      } else {
        std::snprintf(line, sizeof(line), "Health %u%% · Run #%u (No Wi-Fi sag)", static_cast<unsigned>(healthPct),
                      static_cast<unsigned>(lastPowerProfile.runCount));
      }
      drawSumKv("Health", line);

      if (lastPowerProfile.pageTurnsPerPctTenths > 0u) {
        const uint32_t estTurns = bench::batteryProfileEstTurns100to20(lastPowerProfile.pageTurnsPerPctTenths);
        std::snprintf(line, sizeof(line), "Est %u (100->20%%) · %u.%u t/1%%", static_cast<unsigned>(estTurns),
                      static_cast<unsigned>(lastPowerProfile.pageTurnsPerPctTenths / 10u),
                      static_cast<unsigned>(lastPowerProfile.pageTurnsPerPctTenths % 10u));
      } else if (lastPowerProfile.pageTurnPctPerHrTenths > 0u) {
        std::snprintf(line, sizeof(line), "%u.%u%%/h · %u mV/h",
                      static_cast<unsigned>(lastPowerProfile.pageTurnPctPerHrTenths / 10u),
                      static_cast<unsigned>(lastPowerProfile.pageTurnPctPerHrTenths % 10u),
                      static_cast<unsigned>(lastPowerProfile.pageTurnMvPerHr));
      } else {
        std::snprintf(line, sizeof(line), "Not measured");
      }
      drawSumKv("Page Turns", line);

      if (lastPowerProfile.wifiDlPctPerHrTenths > 0u) {
        const uint32_t per10MbT =
            bench::batteryPctPer10MbTenths(lastPowerProfile.wifiDlPctPerHrTenths, lastPowerProfile.wifiDlAvgKbps);
        std::snprintf(line, sizeof(line), "%u.%u%%/h · %u.%u%%/10MB · %uKB/s",
                      static_cast<unsigned>(lastPowerProfile.wifiDlPctPerHrTenths / 10u),
                      static_cast<unsigned>(lastPowerProfile.wifiDlPctPerHrTenths % 10u),
                      static_cast<unsigned>(per10MbT / 10u), static_cast<unsigned>(per10MbT % 10u),
                      static_cast<unsigned>(lastPowerProfile.wifiDlAvgKbps));
      } else {
        std::snprintf(line, sizeof(line), "N/A");
      }
      drawSumKv("Wi-Fi DL", line);

      if (lastPowerProfile.wifiIdlePctPerHrTenths > 0u || lastPowerProfile.wifiIdleMvPerHr > 0u) {
        std::snprintf(line, sizeof(line), "%u.%u%%/h · %u mV/h",
                      static_cast<unsigned>(lastPowerProfile.wifiIdlePctPerHrTenths / 10u),
                      static_cast<unsigned>(lastPowerProfile.wifiIdlePctPerHrTenths % 10u),
                      static_cast<unsigned>(lastPowerProfile.wifiIdleMvPerHr));
      } else {
        std::snprintf(line, sizeof(line), "N/A");
      }
      drawSumKv("Wi-Fi Idle", line);

      if (lastPowerProfile.blePctPerHrTenths > 0u || lastPowerProfile.bleMvPerHr > 0u) {
        std::snprintf(line, sizeof(line), "BLE %u.%u%%/h · Idle %u.%u%%/h",
                      static_cast<unsigned>(lastPowerProfile.blePctPerHrTenths / 10u),
                      static_cast<unsigned>(lastPowerProfile.blePctPerHrTenths % 10u),
                      static_cast<unsigned>(lastPowerProfile.idlePctPerHrTenths / 10u),
                      static_cast<unsigned>(lastPowerProfile.idlePctPerHrTenths % 10u));
      } else {
        std::snprintf(line, sizeof(line), "BLE N/A · Idle %u.%u%%/h (%umV/h)",
                      static_cast<unsigned>(lastPowerProfile.idlePctPerHrTenths / 10u),
                      static_cast<unsigned>(lastPowerProfile.idlePctPerHrTenths % 10u),
                      static_cast<unsigned>(lastPowerProfile.idleMvPerHr));
      }
      drawSumKv("BLE / Idle", line);
    } else if (battLastSaved.valid) {
      renderer.drawText(UI_10_FONT_ID, leftX + 12, y, "Last Saved Run", true, EpdFontFamily::BOLD);
      if (battLastSaved.stopReason[0] != '\0') {
        const int srw = renderer.getTextWidth(SMALL_FONT_ID, battLastSaved.stopReason, EpdFontFamily::BOLD);
        renderer.drawText(SMALL_FONT_ID, leftX + contentW - 12 - srw, y + 2, battLastSaved.stopReason, true,
                          EpdFontFamily::BOLD);
      }
      y += 26;

      char hms[16];
      formatElapsedHms(battLastSaved.elapsedSec, hms, sizeof(hms));
      std::snprintf(line, sizeof(line), "%s · %s", bench::batteryProfileName(battLastSaved.profile), hms);
      drawSumKv("Mode", line);

      const uint16_t drop = bench::batteryDropPct(battLastSaved.startPct, battLastSaved.endPct);
      std::snprintf(line, sizeof(line), "%u%%->%u%% (-%u%%) · %u->%umV", static_cast<unsigned>(battLastSaved.startPct),
                    static_cast<unsigned>(battLastSaved.endPct), static_cast<unsigned>(drop),
                    static_cast<unsigned>(battLastSaved.startMv), static_cast<unsigned>(battLastSaved.endMv));
      drawSumKv("Battery", line);

      const uint32_t pctHrT =
          bench::batteryStagePctPerHrTenths(battLastSaved.startPct, battLastSaved.endPct, battLastSaved.startMv,
                                            battLastSaved.endMv, battLastSaved.elapsedSec);
      const uint32_t mvHr =
          bench::batteryDrainMvPerHr(battLastSaved.startMv, battLastSaved.endMv, battLastSaved.elapsedSec);
      std::snprintf(line, sizeof(line), "%u.%u%%/h · %u mV/h", static_cast<unsigned>(pctHrT / 10u),
                    static_cast<unsigned>(pctHrT % 10u), static_cast<unsigned>(mvHr));
      drawSumKv("Drain", line);

      if (battLastSaved.turns > 0u) {
        const uint32_t tPctT =
            bench::batteryStageTurnsPerPctTenths(battLastSaved.turns, battLastSaved.startPct, battLastSaved.endPct,
                                                 battLastSaved.startMv, battLastSaved.endMv, battLastSaved.elapsedSec);
        std::snprintf(line, sizeof(line), "%u turns · %u.%u t/1%%", static_cast<unsigned>(battLastSaved.turns),
                      static_cast<unsigned>(tPctT / 10u), static_cast<unsigned>(tPctT % 10u));
        drawSumKv("Turns", line);
      } else if (battLastSaved.dlAvgKbps > 0u) {
        const uint32_t per10MbT = bench::batteryPctPer10MbTenths(pctHrT, battLastSaved.dlAvgKbps);
        std::snprintf(line, sizeof(line), "%u.%u%%/10MB · %u KB/s", static_cast<unsigned>(per10MbT / 10u),
                      static_cast<unsigned>(per10MbT % 10u), static_cast<unsigned>(battLastSaved.dlAvgKbps));
        drawSumKv("Download", line);
      }
    } else {
      renderer.drawText(UI_10_FONT_ID, leftX + 12, y, "Device Power Profile", true, EpdFontFamily::BOLD);
      y += 26;
      renderer.drawText(SMALL_FONT_ID, leftX + 12, y, "No power study saved yet on this device.", true);
      y += 22;
      renderer.drawText(SMALL_FONT_ID, leftX + 12, y, "Run Full Power Study to calibrate battery health &", true);
      y += 20;
      renderer.drawText(SMALL_FONT_ID, leftX + 12, y, "download estimator (/.crossink/power_profile.json).", true);
      y += 22;
    }
    const int sumH = std::min(bodyBottom - sumTop, y - sumTop + 6);
    renderer.drawRoundedRect(leftX, sumTop, contentW, sumH, 2, 10, true);
  }

  const auto hints = mappedInput.mapMenuHints("Back", "Start", "Mode", isFullStudy ? "Time" : "Target", "<", ">");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  renderer.setFastUiMode(false);
  renderer.displayBuffer(HalDisplay::HALF_REFRESH);
}

void BenchmarkActivity::render(RenderLock&&) {
  const int tab = activeTab.load(std::memory_order_relaxed);
  switch (tab) {
    case 0:
      renderDiagTab(tab);
      break;
    case 1:
      renderRefreshTab(tab);
      break;
    case 2:
      renderGrayTab(tab);
      break;
    case 3:
      renderPixelsTab(tab);
      break;
    case 4:
      renderInputsTab(tab);
      break;
    case 5:
    default:
      renderBatteryTab(tab);
      break;
  }

  // Release handoff AFTER displayBuffer() completes so live loops pace strictly 1:1 with the glass.
  frameInFlight.store(false, std::memory_order_release);
}

}  // namespace apps
