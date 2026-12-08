#include "WeatherSync.h"

#include <Arduino.h>
#include <HalClock.h>
#include <HalPowerManager.h>
#include <Logging.h>
#include <SecureHttpClient.h>
#include <WiFi.h>

#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>

#include "WifiCredentialStore.h"
#include "network/WifiPowerSaveGuard.h"
#include "util/TaskWatchdog.h"
#include "util/WeatherStore.h"

namespace weather {

namespace {
constexpr unsigned long RETRY_COOLDOWN_MS = 6UL * 60UL * 60UL * 1000UL;  // 6h cooldown if Wi-Fi unreachable
constexpr uint16_t MIN_BATTERY_PCT_FOR_AUTO = 12;
constexpr unsigned long WIFI_CONNECT_TIMEOUT_MS = 7000;
constexpr uint32_t HTTP_TIMEOUT_MS = 8000;
constexpr size_t MAX_OPEN_METEO_BYTES = 6144;

bool fetchOpenMeteo(WeatherData& data) {
  char url[320];
  snprintf(url, sizeof(url),
           "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
           "&current=temperature_2m,weather_code"
           "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max"
           "&forecast_days=14&timezone=auto&temperature_unit=%s",
           data.lat, data.lon, data.useCelsius ? "celsius" : "fahrenheit");

  WifiPowerSaveGuard psGuard;
  freeink::SecureHttpClient http;
  http.setUserAgent("CrossInk");
  http.setInsecure();
  http.setTimeout(HTTP_TIMEOUT_MS);

  const uint32_t started = millis();
  const auto abort = [&] {
    resetTaskWatchdogIfSubscribed();
    return static_cast<uint32_t>(millis() - started) >= 12000;
  };

  if (!http.begin(url) || !http.connect(abort)) {
    LOG_ERR("WTH", "Open-Meteo connect failed");
    return false;
  }

  std::string body;
  body.reserve(2048);
  bool overflow = false;
  const int status = http.sendRequest(
      "GET", nullptr, 0,
      [&](const uint8_t* chunk, const size_t len) {
        if (body.size() + len > MAX_OPEN_METEO_BYTES) {
          overflow = true;
          return false;
        }
        body.append(reinterpret_cast<const char*>(chunk), len);
        return true;
      },
      abort);

  if (overflow || status != 200 || !http.responseComplete()) {
    LOG_ERR("WTH", "Open-Meteo request failed: status=%d overflow=%d complete=%d", status, overflow,
            http.responseComplete());
    return false;
  }

  char today[11] = {0};
  currentLocalDateYmd(today);
  const int64_t nowEpoch = static_cast<int64_t>(time(nullptr));
  if (!parseOpenMeteoJson(body.c_str(), body.size(), today[0] ? today : nullptr, nowEpoch > 0 ? nowEpoch : 0, data)) {
    return false;
  }
  return save(data);
}
}  // namespace

bool tryDailyHomeWifiSync(const bool force) {
#ifdef SIMULATOR
  (void)force;
  return false;
#else
  static unsigned long lastAttemptMs = 0;
  static char lastAttemptDay[11] = {0};

  WeatherData data;
  if (!load(data) || !data.hasCoords) return false;

  if (!force) {
    if (!shouldAutoFetchToday(data)) return false;
    if (powerManager.getBatteryPercentage() < MIN_BATTERY_PCT_FOR_AUTO) return false;
    char today[11] = {0};
    const bool haveDay = currentLocalDateYmd(today);
    if (lastAttemptMs != 0 && millis() - lastAttemptMs < RETRY_COOLDOWN_MS &&
        (!haveDay || strcmp(today, lastAttemptDay) == 0)) {
      return false;
    }
    if (haveDay) {
      strncpy(lastAttemptDay, today, sizeof(lastAttemptDay) - 1);
      lastAttemptDay[sizeof(lastAttemptDay) - 1] = '\0';
    }
  }
  lastAttemptMs = millis();

  // Never interfere if AP/Hotspot is active.
  const wifi_mode_t mode = WiFi.getMode();
  if (mode == WIFI_MODE_AP || mode == WIFI_MODE_APSTA) return false;

  const bool alreadyConnected = (mode == WIFI_MODE_STA && WiFi.status() == WL_CONNECTED);
  bool weConnected = false;

  if (!alreadyConnected) {
    if (WIFI_STORE.getCredentialCount() == 0) return false;
    std::optional<WifiCredential> cred;
    const std::string lastSsid = WIFI_STORE.getLastConnectedSsid();
    if (!lastSsid.empty()) cred = WIFI_STORE.findCredential(lastSsid);
    if (!cred) cred = WIFI_STORE.getCredentialAt(0);
    if (!cred || cred->ssid.empty()) return false;

    LOG_INF("WTH", "Daily weather sync: joining '%s'", cred->ssid.c_str());
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);
    WiFi.begin(cred->ssid.c_str(), cred->password.c_str());

    const unsigned long t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < WIFI_CONNECT_TIMEOUT_MS) {
      resetTaskWatchdogIfSubscribed();
      delay(50);
    }
    if (WiFi.status() != WL_CONNECTED) {
      LOG_INF("WTH", "Home Wi-Fi unreachable for weather sync; powering Wi-Fi off");
      WiFi.disconnect(true);
      WiFi.mode(WIFI_OFF);
      return false;
    }
    weConnected = true;
  }

  // Keep hardware RTC fresh while Wi-Fi is briefly up.
  if (halClock.isAvailable()) {
    halClock.syncFromNTP();
  } else {
    halClock.syncSystemTimeFromNTP();
  }

  const bool ok = fetchOpenMeteo(data);
  LOG_INF("WTH", "Daily weather fetch %s (%u days cached)", ok ? "succeeded" : "failed", data.dayCount);

  if (weConnected) {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
  }
  return ok;
#endif
}

}  // namespace weather
