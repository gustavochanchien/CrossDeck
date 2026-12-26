#!/usr/bin/env python3
"""Regression checks for opt-in Weather setting across firmware and Companion App."""

from pathlib import Path
import sys

REPO = Path(__file__).resolve().parents[2]


def read(rel: str) -> str:
    return (REPO / rel).read_text(encoding="utf-8")


def main() -> int:
    settings_h = read("src/CrossPointSettings.h")
    settings_cpp = read("src/CrossPointSettings.cpp")
    settings_list_cpp = read("src/SettingsList.cpp")
    settings_act = read("src/activities/settings/SettingsActivity.cpp")
    weather_store_h = read("src/util/WeatherStore.h")
    weather_store_cpp = read("src/util/WeatherStore.cpp")
    weather_sync_cpp = read("src/network/WeatherSync.cpp")
    main_cpp = read("src/main.cpp")
    home_cpp = read("src/activities/home/HomeActivity.cpp")
    hub_h = read("src/components/HubHomeUi.h")
    hub_cpp = read("src/components/HubHomeUi.cpp")
    sleep_cpp = read("src/activities/boot_sleep/SleepActivity.cpp")
    web_cpp = read("src/network/CrossPointWebServer.cpp")
    english_yaml = read("lib/I18n/translations/english.yaml")
    index_html = read("companion-app/index.html")
    sw_js = read("companion-app/sw.js")
    uploader_js = read("companion-app/uploader.js")
    sync_hub_js = read("companion-app/sync-hub.js")
    app_js = read("companion-app/app.js")

    # 1. Opt-in default off + upgrade migration when weather.json already exists
    assert "uint8_t weatherEnabled = 0;" in settings_h, "weatherEnabled must default to 0 (opt-in)"
    assert 'if (doc["weatherEnabled"].isNull())' in settings_cpp, "Must migrate legacy settings missing weatherEnabled"
    assert "weather::hasCachedFileOnDisk() ? 1 : 0;" in settings_cpp, (
        "Legacy migration must delegate to weather::hasCachedFileOnDisk()"
    )
    assert "bool hasCachedFileOnDisk();" in weather_store_h
    assert "bool hasCachedFileOnDisk() { return Storage.exists(WEATHER_FILE); }" in weather_store_cpp

    # 2. Setting registered under Connectivity (STR_SETTINGS_NETWORK)
    assert (
        'SettingInfo::Toggle(StrId::STR_WEATHER, &CrossPointSettings::weatherEnabled, "weatherEnabled",'
        in settings_list_cpp
    ), "SettingsList.cpp must emit weatherEnabled toggle"
    assert "StrId::STR_SETTINGS_NETWORK" in settings_list_cpp, "weatherEnabled must use STR_SETTINGS_NETWORK category"
    assert (
        "if (setting.category == StrId::STR_SETTINGS_NETWORK) return SettingsSection::Network;" in settings_act
    ), "SettingsActivity must map STR_SETTINGS_NETWORK to SettingsSection::Network"
    wifi_pos = settings_act.index("addAction(SettingsSection::Network, StrId::STR_WIFI_NETWORKS")
    loop_pos = settings_act.index("for (auto& setting : all)")
    assert wifi_pos < loop_pos, "Connectivity actions (Wi-Fi, Plugins, ...) must appear before Weather toggle"

    # 3. I18n strings present in english.yaml
    for key in (
        "STR_WEATHER:",
        "STR_HUB_EMPTY_HINT:",
        "STR_HUB_EMPTY_HINT_WEATHER:",
        "STR_HUB_PERSONAL_HUB:",
        "STR_HUB_GLANCE_CARDS_TASKS_FORMAT:",
        "STR_HUB_GLANCE_ANKI_DUE_FORMAT:",
        "STR_HUB_GLANCE_OPEN_TASKS_FORMAT:",
        "STR_HUB_GLANCE_ANKI_STREAK_FORMAT:",
    ):
        assert key in english_yaml, f"Missing i18n key {key} in english.yaml"

    # 4. Background sync & midnight wake gated on SETTINGS.weatherEnabled
    assert "if (!SETTINGS.weatherEnabled) return false;" in weather_store_cpp, (
        "shouldAutoFetchToday must gate on SETTINGS.weatherEnabled"
    )
    assert "if (!SETTINGS.weatherEnabled) return false;" in weather_sync_cpp, (
        "tryDailyHomeWifiSync must gate on SETTINGS.weatherEnabled"
    )
    assert "if (SETTINGS.weatherEnabled) {" in main_cpp and "weather::tryDailyHomeWifiSync(false);" in main_cpp, (
        "Midnight Dashboard refresh must guard weather sync on SETTINGS.weatherEnabled"
    )
    assert "if (SETTINGS.weatherEnabled && weather::tryDailyHomeWifiSync(false))" in home_cpp, (
        "HomeActivity background sync must guard on SETTINGS.weatherEnabled"
    )

    # 5. UI hides weather completely when disabled
    assert "bool weatherEnabled = false;" in hub_h, "HubHomeUi::State must carry weatherEnabled"
    assert "if (!state.weatherEnabled)" in hub_cpp, "HubHomeUi::drawGlanceStrip must handle weatherEnabled == false"
    assert "st.weatherEnabled = SETTINGS.weatherEnabled != 0;" in home_cpp, (
        "HomeActivity must pass SETTINGS.weatherEnabled to HubHomeUi"
    )
    assert "const bool weatherEnabled = SETTINGS.weatherEnabled != 0;" in sleep_cpp, (
        "Daily Dashboard sleep screen must gate Weather card on SETTINGS.weatherEnabled"
    )
    assert "if (weatherEnabled) {" in sleep_cpp, "Daily Dashboard must omit Weather card when disabled"

    # 6. Web & Companion App API gating
    assert 'doc["weatherEnabled"] = weatherOn;' in web_cpp, "/api/status must expose weatherEnabled"
    assert 'doc["enabled"] = enabled;' in web_cpp, "/api/weather GET must expose enabled"
    assert 'server->send(403, "application/json", "{\\"error\\":\\"Weather is disabled in Settings\\"}");' in web_cpp, (
        "/api/weather POST must reject with 403 when weather is disabled"
    )
    assert "weatherEnabled: data.weatherEnabled !== false" in uploader_js, (
        "Companion uploader must forward weatherEnabled from /api/status"
    )
    assert "getDevice: () => state.device" in app_js, "app.js must pass getDevice to initSyncHub"
    assert "if (quiet && dev && dev.weatherEnabled === false) return;" in sync_hub_js, (
        "Companion auto-sync must short-circuit quiet connect sync when status reports weather disabled"
    )
    assert "if (onDevice.enabled === false)" in sync_hub_js, (
        "Companion auto-sync must also guard against stale status via /api/weather enabled"
    )
    assert "if (res.status === 403)" in sync_hub_js, (
        "Companion manual push must handle 403 disabled weather cleanly"
    )
    assert "if (status.weatherEnabled === false)" in app_js, (
        "Companion PWA handoff banner must not claim weather synced when disabled"
    )
    assert "/app/app.js?v=7" in index_html and "/app/app.js?v=7" in sw_js, (
        "Companion App cache version must be bumped in both index.html and sw.js"
    )
    assert "crossdeck-pwa-v3" in sw_js, "Service Worker CACHE_NAME must be bumped"

    print("ALL weather opt-in regression checks PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
