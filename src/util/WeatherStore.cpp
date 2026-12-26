#include "WeatherStore.h"

#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalStorage.h>
#include <Logging.h>
#include <PersistableStore.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string_view>

#include "CrossPointSettings.h"

namespace weather {
namespace {

bool isLeap(const int y) { return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0); }

int daysInMonth(const int y, const int m) {
  static constexpr int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (m < 1 || m > 12) return 0;
  return (m == 2 && isLeap(y)) ? 29 : kDays[m - 1];
}

void shiftYmd(int& y, int& m, int& d, const int delta) {
  if (delta > 0) {
    if (d < daysInMonth(y, m)) {
      d++;
    } else {
      d = 1;
      if (m < 12) {
        m++;
      } else {
        m = 1;
        y++;
      }
    }
  } else if (delta < 0) {
    if (d > 1) {
      d--;
    } else {
      if (m > 1) {
        m--;
      } else {
        m = 12;
        y--;
      }
      d = daysInMonth(y, m);
    }
  }
}

void copyStr(char* dst, const size_t dstSize, const char* src) {
  if (!dst || dstSize == 0) return;
  if (!src) {
    dst[0] = '\0';
    return;
  }
  strncpy(dst, src, dstSize - 1);
  dst[dstSize - 1] = '\0';
}

bool validYmd(const char* s) {
  if (!s || strlen(s) < 10) return false;
  return s[4] == '-' && s[7] == '-' && s[0] >= '2' && s[0] <= '2';
}

// Howard Hinnant's civil-from-days / days-from-civil algorithm (exact for all dates).
int32_t daysFromCivil(int y, unsigned m, unsigned d) {
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<int32_t>(doe) - 719468;
}

}  // namespace

bool currentLocalDateYmd(char out[11]) {
  out[0] = '\0';
  if (SETTINGS.clockTimezone != 255 && halClock.isAvailable()) {
    struct tm local = {};
    if (halClock.localTime(local) && (local.tm_year + 1900) >= 2024) {
      snprintf(out, 11, "%04d-%02d-%02d", local.tm_year + 1900, local.tm_mon + 1, local.tm_mday);
      return true;
    }
  }
  uint16_t year = 0;
  uint8_t month = 0, day = 0, hour = 0, minute = 0;
  bool ok = false;

  if (halClock.isAvailable() && halClock.getDateTime(year, month, day, hour, minute) && year >= 2024) {
    ok = true;
  } else {
    const time_t now = time(nullptr);
    if (now >= 1704067200) {
      struct tm utc;
      if (gmtime_r(&now, &utc)) {
        year = static_cast<uint16_t>(utc.tm_year + 1900);
        month = static_cast<uint8_t>(utc.tm_mon + 1);
        day = static_cast<uint8_t>(utc.tm_mday);
        hour = static_cast<uint8_t>(utc.tm_hour);
        minute = static_cast<uint8_t>(utc.tm_min);
        ok = true;
      }
    }
  }
  if (!ok) return false;

  uint8_t biased = SETTINGS.clockUtcOffsetQ;
  if (biased > 104) biased = 104;
  const int offsetMin = (static_cast<int>(biased) - 48) * 15;
  const int localMin = static_cast<int>(hour) * 60 + static_cast<int>(minute) + offsetMin;
  int y = year, m = month, d = day;
  if (localMin < 0) shiftYmd(y, m, d, -1);
  else if (localMin >= 1440) shiftYmd(y, m, d, 1);

  snprintf(out, 11, "%04d-%02d-%02d", y, m, d);
  return true;
}

int32_t parseYmdToEpochDay(const char* ymd) {
  if (!validYmd(ymd)) return -1;
  int y = 0, m = 0, d = 0;
  if (sscanf(ymd, "%4d-%2d-%2d", &y, &m, &d) != 3) return -1;
  if (y < 2000 || y > 2099 || m < 1 || m > 12 || d < 1 || d > 31) return -1;
  return daysFromCivil(y, static_cast<unsigned>(m), static_cast<unsigned>(d));
}

const char* shortWeekdayFromYmd(const char* ymd) {
  static constexpr const char* kDays[7] = {"Thu", "Fri", "Sat", "Sun", "Mon", "Tue", "Wed"};
  const int32_t ed = parseYmdToEpochDay(ymd);
  if (ed < 0) return "---";
  const int idx = ((ed % 7) + 7) % 7;
  return kDays[idx];
}

bool parseCanonicalJson(JsonVariantConst root, WeatherData& out) {
  if (root.isNull() || !root.is<JsonObjectConst>()) return false;

  if (root["location"].is<const char*>()) {
    copyStr(out.location, sizeof(out.location), root["location"].as<const char*>());
  }
  if (!root["lat"].isNull() && !root["lon"].isNull()) {
    out.lat = root["lat"].as<double>();
    out.lon = root["lon"].as<double>();
    out.hasCoords = std::isfinite(out.lat) && std::isfinite(out.lon) &&
                    (std::abs(out.lat) > 0.0001 || std::abs(out.lon) > 0.0001);
  }
  if (root["unit"].is<const char*>()) {
    const char* u = root["unit"].as<const char*>();
    out.useCelsius = (u && (u[0] == 'C' || u[0] == 'c'));
  }
  if (root["fetchedDay"].is<const char*>()) {
    copyStr(out.fetchedDay, sizeof(out.fetchedDay), root["fetchedDay"].as<const char*>());
  }
  if (!root["fetchedEpoch"].isNull()) {
    out.fetchedEpoch = root["fetchedEpoch"].as<int64_t>();
  }
  if (!root["currentTemp"].isNull()) {
    out.hasCurrent = true;
    out.currentTemp = static_cast<int16_t>(std::lround(root["currentTemp"].as<double>()));
    out.currentCode = static_cast<uint8_t>(root["currentCode"] | 0);
  } else {
    out.hasCurrent = false;
  }
  if (!root["aqi"].isNull()) {
    out.aqi = static_cast<int16_t>(std::clamp(static_cast<int>(std::lround(root["aqi"].as<double>())), 0, 500));
  }
  if (!root["uvMax"].isNull()) {
    out.uvMax = static_cast<int8_t>(std::clamp(static_cast<int>(std::lround(root["uvMax"].as<double>())), 0, 20));
  }
  if (!root["pollenLevel"].isNull()) {
    out.pollenLevel = static_cast<uint8_t>(std::clamp(root["pollenLevel"].as<int>(), 0, 4));
  }

  if (root["days"].is<JsonArrayConst>()) {
    out.dayCount = 0;
    for (JsonVariantConst item : root["days"].as<JsonArrayConst>()) {
      if (out.dayCount >= MAX_FORECAST_DAYS) break;
      const char* d = item["d"] | item["date"] | "";
      if (!validYmd(d)) continue;
      WeatherDay& day = out.days[out.dayCount++];
      copyStr(day.date, sizeof(day.date), d);
      day.tempHi = static_cast<int16_t>(std::lround((item["hi"] | item["max"] | 0.0)));
      day.tempLo = static_cast<int16_t>(std::lround((item["lo"] | item["min"] | 0.0)));
      day.code = static_cast<uint8_t>(item["c"] | item["code"] | 0);
      const int p = item["p"] | item["precip"] | 0;
      day.precipPct = static_cast<uint8_t>(std::clamp(p, 0, 100));
      if (!item["uv"].isNull()) {
        day.uvMax = static_cast<int8_t>(std::clamp(static_cast<int>(std::lround(item["uv"].as<double>())), 0, 20));
      } else {
        day.uvMax = -1;
      }
    }
    if (out.uvMax < 0 && out.dayCount > 0 && out.days[0].uvMax >= 0) {
      out.uvMax = out.days[0].uvMax;
    }
    if (!validYmd(out.fetchedDay) && out.dayCount > 0) {
      copyStr(out.fetchedDay, sizeof(out.fetchedDay), out.days[0].date);
    }
  }
  return out.dayCount > 0 || out.hasCoords;
}

bool parseOpenMeteoJson(const char* json, const size_t len, const char* todayYmd, const int64_t nowEpoch,
                        WeatherData& inOut, int32_t* outUtcOffsetSec) {
  if (!json || len == 0) return false;
  JsonDocument doc;
  if (!PersistableStoreBase::parseJson(doc, json, len)) {
    LOG_ERR("WTH", "Open-Meteo JSON parse failed");
    return false;
  }

  if (outUtcOffsetSec && !doc["utc_offset_seconds"].isNull()) {
    const int32_t off = doc["utc_offset_seconds"].as<int32_t>();
    if (off >= -43200 && off <= 50400) {
      *outUtcOffsetSec = off;
    }
  }

  JsonObjectConst cur = doc["current"].as<JsonObjectConst>();
  if (!cur.isNull() && !cur["temperature_2m"].isNull()) {
    inOut.hasCurrent = true;
    inOut.currentTemp = static_cast<int16_t>(std::lround(cur["temperature_2m"].as<double>()));
    inOut.currentCode = static_cast<uint8_t>(cur["weather_code"] | 0);
  }

  JsonObjectConst daily = doc["daily"].as<JsonObjectConst>();
  if (daily.isNull()) return false;
  JsonArrayConst times = daily["time"].as<JsonArrayConst>();
  JsonArrayConst codes = daily["weather_code"].as<JsonArrayConst>();
  JsonArrayConst highs = daily["temperature_2m_max"].as<JsonArrayConst>();
  JsonArrayConst lows = daily["temperature_2m_min"].as<JsonArrayConst>();
  JsonArrayConst precips = daily["precipitation_probability_max"].as<JsonArrayConst>();
  JsonArrayConst uvs = daily["uv_index_max"].as<JsonArrayConst>();
  if (times.isNull() || highs.isNull() || lows.isNull()) return false;

  inOut.dayCount = 0;
  const size_t n = std::min(static_cast<size_t>(times.size()), MAX_FORECAST_DAYS);
  for (size_t i = 0; i < n; ++i) {
    const char* d = times[i] | "";
    if (!validYmd(d)) continue;
    WeatherDay& day = inOut.days[inOut.dayCount++];
    copyStr(day.date, sizeof(day.date), d);
    day.code = static_cast<uint8_t>(codes[i] | 0);
    day.tempHi = static_cast<int16_t>(std::lround(highs[i].as<double>()));
    day.tempLo = static_cast<int16_t>(std::lround(lows[i].as<double>()));
    const int p = precips.isNull() ? 0 : (precips[i] | 0);
    day.precipPct = static_cast<uint8_t>(std::clamp(p, 0, 100));
    if (!uvs.isNull() && !uvs[i].isNull()) {
      day.uvMax = static_cast<int8_t>(std::clamp(static_cast<int>(std::lround(uvs[i].as<double>())), 0, 20));
    } else {
      day.uvMax = -1;
    }
  }
  if (inOut.dayCount == 0) return false;
  if (inOut.days[0].uvMax >= 0) {
    inOut.uvMax = inOut.days[0].uvMax;
  }

  if (todayYmd && validYmd(todayYmd)) {
    copyStr(inOut.fetchedDay, sizeof(inOut.fetchedDay), todayYmd);
  } else {
    copyStr(inOut.fetchedDay, sizeof(inOut.fetchedDay), inOut.days[0].date);
  }
  inOut.fetchedEpoch = nowEpoch;
  return true;
}

uint8_t classifyPollenGrains(const double maxGrainsPerM3) {
  if (!std::isfinite(maxGrainsPerM3) || maxGrainsPerM3 < 0.0) return 0;
  if (maxGrainsPerM3 < 10.0) return 1;   // Low
  if (maxGrainsPerM3 < 50.0) return 2;   // Moderate
  if (maxGrainsPerM3 < 200.0) return 3;  // High
  return 4;                              // Very High
}

bool parseOpenMeteoAirQualityJson(const char* json, const size_t len, WeatherData& inOut) {
  if (!json || len == 0) return false;
  JsonDocument doc;
  if (!PersistableStoreBase::parseJson(doc, json, len)) return false;

  JsonObjectConst cur = doc["current"].as<JsonObjectConst>();
  if (cur.isNull()) return false;

  bool gotAny = false;
  if (!cur["us_aqi"].isNull()) {
    inOut.aqi = static_cast<int16_t>(std::clamp(static_cast<int>(std::lround(cur["us_aqi"].as<double>())), 0, 500));
    gotAny = true;
  }
  if (inOut.uvMax < 0 && !cur["uv_index"].isNull()) {
    inOut.uvMax = static_cast<int8_t>(std::clamp(static_cast<int>(std::lround(cur["uv_index"].as<double>())), 0, 20));
    gotAny = true;
  }

  static constexpr const char* kPollenKeys[] = {
      "alder_pollen", "birch_pollen", "grass_pollen", "mugwort_pollen", "olive_pollen", "ragweed_pollen",
  };
  bool sawPollen = false;
  double maxPollen = 0.0;
  for (const char* key : kPollenKeys) {
    if (!cur[key].isNull()) {
      const double val = cur[key].as<double>();
      if (std::isfinite(val) && val >= 0.0) {
        if (!sawPollen || val > maxPollen) maxPollen = val;
        sawPollen = true;
      }
    }
  }
  if (sawPollen) {
    inOut.pollenLevel = classifyPollenGrains(maxPollen);
    gotAny = true;
  }
  return gotAny;
}

bool parseIpGeoJson(const char* json, const size_t len, WeatherData& inOut, int32_t* outUtcOffsetSec) {
  if (!json || len == 0) return false;
  JsonDocument doc;
  if (!PersistableStoreBase::parseJson(doc, json, len)) return false;

  // Reject explicit API errors (ip-api.com uses status="fail", ipwho.is uses success=false).
  if (!doc["status"].isNull()) {
    const char* status = doc["status"] | "";
    if (strcmp(status, "success") != 0) return false;
  }
  if (!doc["success"].isNull() && !doc["success"].as<bool>()) {
    return false;
  }

  auto parseCoord = [](JsonVariantConst v, double& out) -> bool {
    if (v.isNull()) return false;
    if (v.is<double>() || v.is<float>() || v.is<int>() || v.is<long>()) {
      out = v.as<double>();
      return true;
    }
    if (v.is<const char*>()) {
      const char* s = v.as<const char*>();
      if (!s || !*s) return false;
      char* endPtr = nullptr;
      out = strtod(s, &endPtr);
      return endPtr != s;
    }
    return false;
  };

  double lat = 0.0;
  double lon = 0.0;
  const bool gotLat = parseCoord(doc["lat"], lat) || parseCoord(doc["latitude"], lat);
  const bool gotLon = parseCoord(doc["lon"], lon) || parseCoord(doc["longitude"], lon);
  if (!gotLat || !gotLon) return false;
  if (lat < -90.0 || lat > 90.0 || lon < -180.0 || lon > 180.0) return false;
  if (lat == 0.0 && lon == 0.0) return false;

  inOut.lat = lat;
  inOut.lon = lon;
  inOut.hasCoords = true;

  const char* city = doc["city"] | "";
  if (!city[0]) city = doc["regionName"] | "";
  if (!city[0]) city = doc["region"] | "";
  if (!city[0]) city = "Local";
  copyStr(inOut.location, sizeof(inOut.location), city);

  if (outUtcOffsetSec) {
    if (!doc["offset"].isNull()) {
      const int32_t off = doc["offset"].as<int32_t>();
      if (off >= -43200 && off <= 50400) *outUtcOffsetSec = off;
    } else if (doc["timezone"].is<JsonObjectConst>() && !doc["timezone"]["offset"].isNull()) {
      const int32_t off = doc["timezone"]["offset"].as<int32_t>();
      if (off >= -43200 && off <= 50400) *outUtcOffsetSec = off;
    }
  }
  return true;
}

void toJson(const WeatherData& data, JsonDocument& doc) {
  // Use std::string_view so ArduinoJson 7 copies char arrays out of `const WeatherData&`
  // instead of storing zero-copy pointers that dangle if `data` leaves scope first.
  doc["location"] = std::string_view(data.location);
  if (data.hasCoords) {
    doc["lat"] = data.lat;
    doc["lon"] = data.lon;
  }
  doc["unit"] = data.useCelsius ? "C" : "F";
  doc["fetchedDay"] = std::string_view(data.fetchedDay);
  doc["fetchedEpoch"] = data.fetchedEpoch;
  if (data.hasCurrent) {
    doc["currentTemp"] = data.currentTemp;
    doc["currentCode"] = data.currentCode;
  }
  if (data.aqi >= 0) doc["aqi"] = data.aqi;
  if (data.uvMax >= 0) doc["uvMax"] = data.uvMax;
  if (data.pollenLevel > 0) doc["pollenLevel"] = data.pollenLevel;
  JsonArray arr = doc["days"].to<JsonArray>();
  for (uint8_t i = 0; i < data.dayCount && i < MAX_FORECAST_DAYS; ++i) {
    JsonObject o = arr.add<JsonObject>();
    o["d"] = std::string_view(data.days[i].date);
    o["c"] = data.days[i].code;
    o["hi"] = data.days[i].tempHi;
    o["lo"] = data.days[i].tempLo;
    o["p"] = data.days[i].precipPct;
    if (data.days[i].uvMax >= 0) o["uv"] = data.days[i].uvMax;
  }
}

bool hasCachedFileOnDisk() { return Storage.exists(WEATHER_FILE); }

bool load(WeatherData& out) {
  out = WeatherData{};
  std::string raw;
  if (!Storage.readFileToString("WTH", WEATHER_FILE, 8192, raw) || raw.empty()) {
    return false;
  }
  JsonDocument doc;
  if (!PersistableStoreBase::parseJson(doc, raw.c_str(), raw.size())) {
    return false;
  }
  return parseCanonicalJson(doc.as<JsonVariantConst>(), out);
}

bool save(const WeatherData& data) {
  Storage.ensureDirectoryExists(WEATHER_DIR);
  JsonDocument doc;
  toJson(data, doc);
  String encoded;
  PersistableStoreBase::stringifyJson(doc, encoded);
  return Storage.writeFile(WEATHER_FILE, encoded);
}

ResolvedWeather resolveForData(const WeatherData& data) {
  ResolvedWeather r;
  copyStr(r.location, sizeof(r.location), data.location);
  r.useCelsius = data.useCelsius;
  if (data.dayCount == 0) {
    r.freshness = Freshness::Missing;
    return r;
  }

  char today[11] = {0};
  const bool haveClock = currentLocalDateYmd(today);
  if (haveClock) {
    copyStr(r.todayDate, sizeof(r.todayDate), today);
  } else {
    copyStr(r.todayDate, sizeof(r.todayDate), data.days[0].date);
  }

  int matchIdx = -1;
  if (haveClock) {
    const int32_t todayEd = parseYmdToEpochDay(today);
    for (uint8_t i = 0; i < data.dayCount; ++i) {
      if (strcmp(data.days[i].date, today) == 0) {
        matchIdx = i;
        break;
      }
    }
    if (matchIdx < 0 && todayEd > 0) {
      const int32_t firstEd = parseYmdToEpochDay(data.days[0].date);
      const int32_t lastEd = parseYmdToEpochDay(data.days[data.dayCount - 1].date);
      if (lastEd > 0 && todayEd > lastEd) {
        r.freshness = Freshness::Expired;
        return r;
      }
      // Clock slightly behind forecast start (e.g. timezone skew before midnight): use day 0.
      if (firstEd > 0 && firstEd - todayEd <= 1) {
        matchIdx = 0;
      } else {
        r.freshness = Freshness::Expired;
        return r;
      }
    }
  } else {
    matchIdx = 0;
  }

  if (matchIdx < 0) {
    r.freshness = Freshness::Expired;
    return r;
  }

  const WeatherDay& d0 = data.days[matchIdx];
  const bool fetchedToday = validYmd(data.fetchedDay) && strcmp(data.fetchedDay, r.todayDate) == 0;
  r.freshness = (fetchedToday && data.hasCurrent) ? Freshness::LiveToday : Freshness::CachedDay;
  r.displayTemp = (r.freshness == Freshness::LiveToday) ? data.currentTemp : d0.tempHi;
  r.code = (r.freshness == Freshness::LiveToday) ? data.currentCode : d0.code;
  r.tempHi = d0.tempHi;
  r.tempLo = d0.tempLo;
  r.precipPct = d0.precipPct;
  r.uvMax = (d0.uvMax >= 0) ? d0.uvMax : (r.freshness == Freshness::LiveToday ? data.uvMax : -1);
  r.aqi = (r.freshness == Freshness::LiveToday) ? data.aqi : -1;
  r.pollenLevel = (r.freshness == Freshness::LiveToday) ? data.pollenLevel : 0;

  const int32_t fetchedEd = parseYmdToEpochDay(data.fetchedDay);
  const int32_t matchEd = parseYmdToEpochDay(d0.date);
  if (fetchedEd > 0 && matchEd >= fetchedEd) {
    r.cacheAgeDays = static_cast<uint8_t>(std::min<int32_t>(99, matchEd - fetchedEd));
  } else {
    r.cacheAgeDays = static_cast<uint8_t>(matchIdx);
  }

  r.outlookCount = 0;
  for (uint8_t i = static_cast<uint8_t>(matchIdx + 1); i < data.dayCount && r.outlookCount < 3; ++i) {
    r.outlook[r.outlookCount++] = data.days[i];
  }
  return r;
}

ResolvedWeather resolveNow() {
  WeatherData data;
  if (!load(data)) {
    return ResolvedWeather{};
  }
  return resolveForData(data);
}

bool shouldAutoFetchToday(const WeatherData& data) {
  if (!SETTINGS.weatherEnabled) return false;
  if (!data.hasCoords || data.dayCount == 0) return true;
  char today[11] = {0};
  if (!currentLocalDateYmd(today)) {
    return data.dayCount == 0;
  }
  return strcmp(today, data.fetchedDay) != 0;
}

const char* codeLabel(const uint8_t code) {
  if (code == 0) return "Clear";
  if (code == 1) return "Mostly Clear";
  if (code == 2) return "Partly Cloudy";
  if (code == 3) return "Cloudy";
  if (code == 45 || code == 48) return "Foggy";
  if (code >= 51 && code <= 57) return "Drizzle";
  if ((code >= 61 && code <= 67) || (code >= 80 && code <= 82)) return "Rain";
  if ((code >= 71 && code <= 77) || code == 85 || code == 86) return "Snow";
  if (code >= 95) return "Storm";
  return "Weather";
}

const char* shortCodeLabel(const uint8_t code) {
  if (code <= 1) return "Clear";
  if (code == 2) return "P.Cld";
  if (code == 3) return "Cloud";
  if (code == 45 || code == 48) return "Fog";
  if (code >= 51 && code <= 57) return "Driz";
  if ((code >= 61 && code <= 67) || (code >= 80 && code <= 82)) return "Rain";
  if ((code >= 71 && code <= 77) || code == 85 || code == 86) return "Snow";
  if (code >= 95) return "Storm";
  return "";
}

const char* aqiCategoryLabel(const int16_t usAqi) {
  if (usAqi < 0) return "";
  if (usAqi <= 50) return "Good";
  if (usAqi <= 100) return "Mod";
  if (usAqi <= 150) return "Sens";
  if (usAqi <= 200) return "Unhealthy";
  if (usAqi <= 300) return "V.Bad";
  return "Hazard";
}

const char* uvCategoryLabel(const int8_t uvIndex) {
  if (uvIndex < 0) return "";
  if (uvIndex <= 2) return "Low";
  if (uvIndex <= 5) return "Mod";
  if (uvIndex <= 7) return "High";
  if (uvIndex <= 10) return "V.High";
  return "Ext";
}

const char* pollenLevelLabel(const uint8_t pollenLevel) {
  switch (pollenLevel) {
    case 1:
      return "Low";
    case 2:
      return "Mod";
    case 3:
      return "High";
    case 4:
      return "V.High";
    default:
      return "";
  }
}

void drawIcon(GfxRenderer& renderer, const int x, const int y, const int size, const uint8_t code,
              const bool inverted) {
  const bool fg = !inverted;
  const Color fgCol = fg ? Color::Black : Color::White;
  const int cx = x + size / 2;
  const int cy = y + size / 2;
  const int s = std::max(14, size);

  auto fillDisc = [&](const int dx, const int dy, const int r) {
    const int d = std::max(1, r * 2 + 1);
    renderer.fillRoundedRect(dx - r, dy - r, d, d, r, fgCol);
  };

  auto drawCloud = [&](const int ox, const int oy, const int cw, const int ch) {
    const int baseY = oy + ch / 2;
    const int baseH = std::max(6, ch / 2);
    const int r = std::max(3, baseH / 2);
    renderer.fillRoundedRect(ox, baseY, cw, baseH, r, fgCol);
    fillDisc(ox + cw / 3, baseY + 1, std::max(3, ch * 3 / 8));
    fillDisc(ox + (cw * 2) / 3, baseY + 2, std::max(3, ch * 3 / 10));
  };

  if (code <= 1) {
    // Sun
    const int r = std::max(4, s / 4);
    fillDisc(cx, cy, r);
    const int inner = r + std::max(2, s / 10);
    const int outer = r + std::max(4, s / 5);
    const int diagIn = (inner * 7) / 10;
    const int diagOut = (outer * 7) / 10;
    renderer.drawLine(cx, cy - inner, cx, cy - outer, fg);
    renderer.drawLine(cx, cy + inner, cx, cy + outer, fg);
    renderer.drawLine(cx - inner, cy, cx - outer, cy, fg);
    renderer.drawLine(cx + inner, cy, cx + outer, cy, fg);
    renderer.drawLine(cx - diagIn, cy - diagIn, cx - diagOut, cy - diagOut, fg);
    renderer.drawLine(cx + diagIn, cy - diagIn, cx + diagOut, cy - diagOut, fg);
    renderer.drawLine(cx - diagIn, cy + diagIn, cx - diagOut, cy + diagOut, fg);
    renderer.drawLine(cx + diagIn, cy + diagIn, cx + diagOut, cy + diagOut, fg);
    return;
  }

  if (code == 2) {
    // Partly cloudy: small sun top-left + cloud lower-right
    const int sr = std::max(3, s / 5);
    fillDisc(x + s / 3, y + s / 3, sr);
    drawCloud(x + s / 6, y + s / 4, (s * 4) / 5, (s * 3) / 5);
    return;
  }

  if (code == 45 || code == 48) {
    // Fog: three crisp horizontal bars
    const int barH = std::max(2, s / 10);
    for (int i = 0; i < 3; ++i) {
      const int ly = y + (s * (i + 1)) / 4;
      const int inset = (i == 1) ? s / 10 : 0;
      renderer.fillRect(x + inset, ly, s - inset * 2, barH, fg);
    }
    return;
  }

  // Cloud-based weather (cloudy, rain, snow, storm)
  const bool hasPrecip = (code >= 51);
  const int cloudH = hasPrecip ? (s * 3) / 5 : (s * 2) / 3;
  const int cloudY = hasPrecip ? y + s / 12 : y + s / 6;
  drawCloud(x + s / 12, cloudY, (s * 5) / 6, cloudH);

  if (code >= 95) {
    // Lightning bolt
    const int topY = cloudY + cloudH - 1;
    const int midY = topY + s / 6;
    const int botY = y + s - 2;
    renderer.drawLine(cx + 1, topY, cx - 3, midY, fg);
    renderer.drawLine(cx + 2, topY, cx - 2, midY, fg);
    renderer.drawLine(cx - 3, midY, cx + 2, midY, fg);
    renderer.drawLine(cx + 2, midY, cx - 2, botY, fg);
    renderer.drawLine(cx + 1, midY, cx - 3, botY, fg);
  } else if ((code >= 71 && code <= 77) || code == 85 || code == 86) {
    // Snowflakes (3 crisp dots)
    const int sy = cloudY + cloudH + std::max(3, s / 8);
    const int dr = std::max(1, s / 16);
    fillDisc(cx - s / 4, sy, dr);
    fillDisc(cx, sy + std::max(2, s / 10), dr);
    fillDisc(cx + s / 4, sy, dr);
  } else if (code >= 51) {
    // Rain streaks
    const int ry1 = cloudY + cloudH + 2;
    const int ry2 = y + s - 2;
    for (int i = -1; i <= 1; ++i) {
      const int rx = cx + i * (s / 4);
      renderer.drawLine(rx, ry1, rx - 2, ry2, fg);
      renderer.drawLine(rx + 1, ry1, rx - 1, ry2, fg);
    }
  }
}

}  // namespace weather
