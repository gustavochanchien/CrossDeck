#pragma once

#include <ArduinoJson.h>

#include <cstddef>
#include <cstdint>
#include <string>

class GfxRenderer;

namespace weather {

constexpr const char* WEATHER_DIR = "/.crossink";
constexpr const char* WEATHER_FILE = "/.crossink/weather.json";
constexpr size_t MAX_FORECAST_DAYS = 14;

struct WeatherDay {
  char date[11] = {0};  // "YYYY-MM-DD"
  int16_t tempHi = 0;
  int16_t tempLo = 0;
  uint8_t code = 0;       // WMO weather interpretation code
  uint8_t precipPct = 0;  // 0..100
  int8_t uvMax = -1;      // Daily UV index max (-1 = unavailable)
};

struct WeatherData {
  char location[40] = {0};
  double lat = 0.0;
  double lon = 0.0;
  bool hasCoords = false;
  bool useCelsius = false;
  char fetchedDay[11] = {0};  // "YYYY-MM-DD"
  int64_t fetchedEpoch = 0;
  bool hasCurrent = false;
  int16_t currentTemp = 0;
  uint8_t currentCode = 0;
  int16_t aqi = -1;          // US AQI (0..500, -1 = unavailable)
  int8_t uvMax = -1;         // Today's UV max (-1 = unavailable)
  uint8_t pollenLevel = 0;   // 0=none/unknown, 1=Low, 2=Mod, 3=High, 4=V.High
  uint8_t dayCount = 0;
  WeatherDay days[MAX_FORECAST_DAYS];
};

enum class Freshness : uint8_t {
  Missing = 0,    // Never synced or invalid
  LiveToday = 1,  // Synced today (currentTemp valid)
  CachedDay = 2,  // Multi-day offline forecast hit (days 2..14)
  Expired = 3,    // All cached days are in the past (>14d stale)
};

struct ResolvedWeather {
  Freshness freshness = Freshness::Missing;
  char location[40] = {0};
  char todayDate[11] = {0};
  bool useCelsius = false;
  int16_t displayTemp = 0;
  int16_t tempHi = 0;
  int16_t tempLo = 0;
  uint8_t code = 0;
  uint8_t precipPct = 0;
  int16_t aqi = -1;
  int8_t uvMax = -1;
  uint8_t pollenLevel = 0;
  uint8_t cacheAgeDays = 0;
  uint8_t outlookCount = 0;
  WeatherDay outlook[3];
};

// Format current local date ("YYYY-MM-DD") using HalClock + SETTINGS.clockUtcOffsetQ,
// falling back to system time when available. Returns false if clock is unset.
bool currentLocalDateYmd(char out[11]);

// Compute epoch day number (days since 1970-01-01) from "YYYY-MM-DD". Returns -1 on error.
int32_t parseYmdToEpochDay(const char* ymd);

// Short weekday name ("Mon", "Tue", ...) from "YYYY-MM-DD".
const char* shortWeekdayFromYmd(const char* ymd);

// Load/save /.crossink/weather.json
bool hasCachedFileOnDisk();
bool load(WeatherData& out);
bool save(const WeatherData& data);

// Parse our canonical Companion/cache JSON into WeatherData (preserving existing coords/location if omitted).
bool parseCanonicalJson(JsonVariantConst root, WeatherData& out);

// Parse Open-Meteo daily+current response into WeatherData (preserving location/lat/lon/unit).
// Optionally captures Open-Meteo's `utc_offset_seconds` when outUtcOffsetSec is non-null.
bool parseOpenMeteoJson(const char* json, size_t len, const char* todayYmd, int64_t nowEpoch, WeatherData& inOut,
                        int32_t* outUtcOffsetSec = nullptr);

// Parse Open-Meteo Air Quality JSON (us_aqi, uv_index, pollen grains/m^3) into WeatherData.
bool parseOpenMeteoAirQualityJson(const char* json, size_t len, WeatherData& inOut);

// Parse an IP geolocation response (ip-api.com, geojs.io, or ipwho.is) into WeatherData's
// location/lat/lon fields. Optionally captures UTC offset in seconds when available.
bool parseIpGeoJson(const char* json, size_t len, WeatherData& inOut, int32_t* outUtcOffsetSec = nullptr);

// Serialize canonical WeatherData to JSON document for GET /api/weather or disk persistence.
void toJson(const WeatherData& data, JsonDocument& doc);

// Resolve what to display right now (today's live reading, cached future day, or expired/missing).
ResolvedWeather resolveNow();
ResolvedWeather resolveForData(const WeatherData& data);

// True if weather is enabled in Settings and weather hasn't been fetched today yet (max 1x/day guard).
bool shouldAutoFetchToday(const WeatherData& data);

// Human-readable short condition name for WMO code.
const char* codeLabel(uint8_t wmoCode);
// Compact 1-word label for narrow 3-day outlook cells.
const char* shortCodeLabel(uint8_t wmoCode);
// Compact environmental labels for AQI, UV, and Pollen badges.
const char* aqiCategoryLabel(int16_t usAqi);
const char* uvCategoryLabel(int8_t uvIndex);
const char* pollenLevelLabel(uint8_t pollenLevel);
uint8_t classifyPollenGrains(double maxGrainsPerM3);

// Draw a crisp scalable 1-bit weather icon centered in [x, y, size, size].
void drawIcon(GfxRenderer& renderer, int x, int y, int size, uint8_t wmoCode, bool inverted = false);

}  // namespace weather
