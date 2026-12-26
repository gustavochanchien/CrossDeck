#pragma once

#include <ArduinoJson.h>

#include <cstdint>
#include <string_view>

#include "util/AnkiStore.h"
#include "util/WeatherStore.h"

namespace statusjson {

// Populate Anki summary fields on a /api/status JSON document.
inline void appendAnki(JsonDocument& doc, const anki::Summary& summary) {
  doc["ankiDecks"] = summary.deckCount;
  doc["ankiDue"] = summary.totalDue;
  doc["ankiNew"] = summary.totalNew;
  doc["ankiDoneToday"] = summary.doneToday;
  doc["ankiDailyGoal"] = summary.dailyGoal;
  doc["ankiStreak"] = summary.streakDays;
}

// Populate weather summary fields on a /api/status JSON document.
// Copies `rw.location` explicitly via std::string_view: ArduinoJson 7 stores
// `const char[N]` by pointer (zero-copy), which would dangle once a scoped or
// temporary `const ResolvedWeather` is destroyed before `serializeJson`.
inline void appendWeather(JsonDocument& doc, const weather::ResolvedWeather& rw) {
  doc["weatherLocation"] = std::string_view(rw.location);
  doc["weatherFreshness"] = static_cast<uint8_t>(rw.freshness);
}

}  // namespace statusjson
