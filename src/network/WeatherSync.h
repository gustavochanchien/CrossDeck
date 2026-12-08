#pragma once

namespace weather {

// Performs a quick home-Wi-Fi Open-Meteo 14-day forecast sync at most once per calendar day
// (unless force == true). Tears down Wi-Fi immediately after fetching so battery is preserved.
// Returns true if weather.json was refreshed.
bool tryDailyHomeWifiSync(bool force = false);

}  // namespace weather
