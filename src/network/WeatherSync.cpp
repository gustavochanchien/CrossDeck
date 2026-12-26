#include "WeatherSync.h"

#include <Arduino.h>
#include <HalClock.h>
#include <HalPowerManager.h>
#include <Logging.h>
#include <SecureHttpClient.h>
#include <TlsTrust.h>
#include <WiFi.h>

#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>

#include "CrossPointSettings.h"
#include "WifiCredentialStore.h"
#include "network/WifiPowerSaveGuard.h"
#include "util/TaskWatchdog.h"
#include "util/Timezones.h"
#include "util/WeatherStore.h"

namespace weather {

namespace {
constexpr unsigned long RETRY_COOLDOWN_MS = 6UL * 60UL * 60UL * 1000UL;  // 6h cooldown if Wi-Fi unreachable
constexpr uint16_t MIN_BATTERY_PCT_FOR_AUTO = 12;
constexpr unsigned long WIFI_CONNECT_TIMEOUT_MS = 7000;
constexpr uint32_t HTTP_TIMEOUT_MS = 8000;
constexpr size_t MAX_OPEN_METEO_BYTES = 6144;
constexpr size_t MAX_IP_GEO_BYTES = 2048;
constexpr int32_t UTC_OFFSET_UNSET = INT32_MIN;

bool httpGetBody(const char* url, const size_t maxBytes, std::string& body) {
  body.clear();
  WifiPowerSaveGuard psGuard;
  freeink::SecureHttpClient http;
  http.setUserAgent("CrossDeck");
  tlstrust::configureClient(http);
  http.setTimeout(HTTP_TIMEOUT_MS);

  const uint32_t started = millis();
  const auto abort = [&] {
    resetTaskWatchdogIfSubscribed();
    return static_cast<uint32_t>(millis() - started) >= 12000;
  };

  if (!http.begin(url) || !http.connect(abort)) {
    return false;
  }

  bool overflow = false;
  const int status = http.sendRequest(
      "GET", nullptr, 0,
      [&](const uint8_t* chunk, const size_t len) {
        if (body.size() + len > maxBytes) {
          overflow = true;
          return false;
        }
        body.append(reinterpret_cast<const char*>(chunk), len);
        return true;
      },
      abort);
  const bool complete = http.responseComplete();
  http.end();

  if (overflow || status != 200 || !complete) {
    LOG_ERR("WTH", "HTTP GET failed (%s): status=%d overflow=%d complete=%d", url, status, overflow, complete);
    return false;
  }
  return true;
}

bool fetchIpGeolocation(WeatherData& data, int32_t& utcOffsetSec) {
  // Primary: plain HTTP (~90 bytes, zero TLS heap overhead on ESP32-C3).
  static constexpr const char* kGeoUrls[] = {
      "http://ip-api.com/json/?fields=status,city,regionName,lat,lon,offset",
      "https://get.geojs.io/v1/ip/geo.json",
  };
  std::string body;
  body.reserve(512);
  for (const char* url : kGeoUrls) {
    if (!httpGetBody(url, MAX_IP_GEO_BYTES, body)) continue;
    int32_t offset = UTC_OFFSET_UNSET;
    if (parseIpGeoJson(body.c_str(), body.size(), data, &offset)) {
      if (offset != UTC_OFFSET_UNSET) utcOffsetSec = offset;
      LOG_INF("WTH", "IP geolocation resolved: %s (%.4f, %.4f, tzOff=%ds)", data.location, data.lat, data.lon,
              utcOffsetSec == UTC_OFFSET_UNSET ? 0 : utcOffsetSec);
      return true;
    }
  }
  LOG_ERR("WTH", "IP geolocation fallback failed");
  return false;
}

void applyAutoTimezoneIfDefault(const int32_t utcOffsetSec) {
  if (utcOffsetSec == UTC_OFFSET_UNSET) return;
  if (SETTINGS.clockTimezone != 255 || SETTINGS.clockUtcOffsetQ != 48) return;  // Preserve explicit user timezone
  const int q = std::clamp(48 + static_cast<int>(utcOffsetSec / 900), 0, 104);
  if (q != 48) {
    SETTINGS.clockUtcOffsetQ = static_cast<uint8_t>(q);
    timezones::applyToClock();
    SETTINGS.saveToFile();
    LOG_INF("WTH", "Auto-configured timezone offsetQ=%u (offset=%ds)", static_cast<unsigned>(q), utcOffsetSec);
  }
}

bool fetchOpenMeteo(WeatherData& data, int32_t& utcOffsetSec) {
  static constexpr const char* kSchemes[] = {"https", "http"};
  std::string body;
  body.reserve(2048);

  bool fetched = false;
  for (const char* scheme : kSchemes) {
    char url[360];
    snprintf(url, sizeof(url),
             "%s://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
             "&current=temperature_2m,weather_code"
             "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max,uv_index_max"
             "&forecast_days=14&timezone=auto&temperature_unit=%s",
             scheme, data.lat, data.lon, data.useCelsius ? "celsius" : "fahrenheit");
    if (httpGetBody(url, MAX_OPEN_METEO_BYTES, body)) {
      fetched = true;
      break;
    }
    LOG_INF("WTH", "Open-Meteo %s failed, trying fallback", scheme);
  }
  if (!fetched) {
    LOG_ERR("WTH", "Open-Meteo fetch failed");
    return false;
  }

  int32_t meteoOffset = UTC_OFFSET_UNSET;
  char today[11] = {0};
  currentLocalDateYmd(today);
  const int64_t nowEpoch = static_cast<int64_t>(time(nullptr));
  if (!parseOpenMeteoJson(body.c_str(), body.size(), today[0] ? today : nullptr, nowEpoch > 0 ? nowEpoch : 0, data,
                          &meteoOffset)) {
    return false;
  }
  if (utcOffsetSec == UTC_OFFSET_UNSET && meteoOffset != UTC_OFFSET_UNSET) {
    utcOffsetSec = meteoOffset;
  }
  applyAutoTimezoneIfDefault(utcOffsetSec);
  // Re-stamp fetchedDay using the newly updated local timezone if applicable.
  if (currentLocalDateYmd(today)) {
    strncpy(data.fetchedDay, today, sizeof(data.fetchedDay) - 1);
    data.fetchedDay[sizeof(data.fetchedDay) - 1] = '\0';
  }

  // Best-effort secondary call for US AQI & Pollen grains/m^3 (non-fatal if unavailable).
  std::string aqBody;
  aqBody.reserve(768);
  for (const char* scheme : kSchemes) {
    char aqUrl[340];
    snprintf(aqUrl, sizeof(aqUrl),
             "%s://air-quality-api.open-meteo.com/v1/air-quality?latitude=%.4f&longitude=%.4f"
             "&current=us_aqi,uv_index,alder_pollen,birch_pollen,grass_pollen,mugwort_pollen,olive_pollen,ragweed_pollen"
             "&timezone=auto",
             scheme, data.lat, data.lon);
    if (httpGetBody(aqUrl, 2048, aqBody)) {
      if (parseOpenMeteoAirQualityJson(aqBody.c_str(), aqBody.size(), data)) {
        LOG_INF("WTH", "Air quality synced: AQI=%d UV=%d pollen=%u", static_cast<int>(data.aqi),
                static_cast<int>(data.uvMax), static_cast<unsigned>(data.pollenLevel));
      }
      break;
    }
  }
  return save(data);
}
}  // namespace

bool tryDailyHomeWifiSync(const bool force) {
#ifdef SIMULATOR
  (void)force;
  return false;
#else
  if (!SETTINGS.weatherEnabled) return false;

  static unsigned long lastAttemptMs = 0;
  static char lastAttemptDay[11] = {0};

  // Never interfere if AP/Hotspot is active.
  const wifi_mode_t mode = WiFi.getMode();
  if (mode == WIFI_MODE_AP || mode == WIFI_MODE_APSTA) return false;
  const bool alreadyConnected = (mode == WIFI_MODE_STA && WiFi.status() == WL_CONNECTED);

  WeatherData data;
  load(data);

  // Need either an active Wi-Fi link or at least one saved Wi-Fi network.
  if (!alreadyConnected && WIFI_STORE.getCredentialCount() == 0) return false;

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

  bool weConnected = false;

  if (!alreadyConnected) {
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
  bool rtcSynced = false;
  if (halClock.isAvailable()) {
    rtcSynced = halClock.syncFromNTP();
  } else {
    rtcSynced = halClock.syncSystemTimeFromNTP();
  }
  if (rtcSynced && !SETTINGS.clockHasBeenSynced) {
    SETTINGS.clockHasBeenSynced = 1;
    SETTINGS.saveToFile();
  }

  int32_t utcOffsetSec = UTC_OFFSET_UNSET;
  bool ok = false;
  if (!data.hasCoords) {
    if (fetchIpGeolocation(data, utcOffsetSec)) {
      applyAutoTimezoneIfDefault(utcOffsetSec);
    }
  }
  if (data.hasCoords) {
    ok = fetchOpenMeteo(data, utcOffsetSec);
  }
  LOG_INF("WTH", "Daily weather fetch %s (%s, %u days cached)", ok ? "succeeded" : "failed",
          data.location[0] ? data.location : "unset", data.dayCount);

  if (weConnected) {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
  }
  return ok;
#endif
}

}  // namespace weather
