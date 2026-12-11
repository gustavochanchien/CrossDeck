#!/usr/bin/env python3
"""Regression guard: /api/settings GET and POST must stream setting descriptors
via forEachSetting() / forEachBaseSetting() without materializing the full
std::vector<SettingInfo> on the ESP32-C3 Wi-Fi heap."""

from pathlib import Path

REPO = Path(__file__).resolve().parents[2]


def extract_function(src: str, signature: str) -> str:
    idx = src.find(signature)
    assert idx >= 0, f"Missing function signature: {signature}"
    brace = src.find("{", idx)
    depth = 0
    for i in range(brace, len(src)):
        if src[i] == "{":
            depth += 1
        elif src[i] == "}":
            depth -= 1
            if depth == 0:
                return src[idx : i + 1]
    raise AssertionError(f"Unclosed brace for {signature}")


def main() -> None:
    web = (REPO / "src" / "network" / "CrossPointWebServer.cpp").read_text(encoding="utf-8")
    get_fn = extract_function(web, "void CrossPointWebServer::handleGetSettings() const")
    post_fn = extract_function(web, "void CrossPointWebServer::handlePostSettings()")

    assert "forEachSetting(" in get_fn, "handleGetSettings must stream via forEachSetting()"
    assert "getSettingsList(" not in get_fn, "handleGetSettings must not materialize getSettingsList()"

    assert "forEachSetting(" in post_fn or "forEachBaseSetting(" in post_fn, (
        "handlePostSettings must stream via forEachSetting() or forEachBaseSetting()"
    )
    assert "getSettingsList(" not in post_fn, "handlePostSettings must not materialize getSettingsList()"

    settings_h = (REPO / "src" / "SettingsList.h").read_text(encoding="utf-8")
    assert "void forEachBaseSetting(" in settings_h, "SettingsList.h must declare forEachBaseSetting()"
    assert "void forEachSetting(" in settings_h, "SettingsList.h must declare forEachSetting()"

    print("WebSettingsStreamingRegression PASSED")


if __name__ == "__main__":
    raise SystemExit(main())
