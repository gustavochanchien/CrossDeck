#!/usr/bin/env python3
"""Regression guard: /api/settings GET and POST must stream descriptors via
forEachBaseSetting() without materializing std::vector<SettingInfo> on the
ESP32-C3 Wi-Fi heap, and must abort cleanly on client disconnect."""

from pathlib import Path
import re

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

    assert "forEachBaseSetting(" in get_fn, "handleGetSettings must stream via forEachBaseSetting()"
    assert "getBaseSettingsList(" not in get_fn, "handleGetSettings must not materialize getBaseSettingsList()"
    assert "connected()" in get_fn, "handleGetSettings must check client connection to stop on mid-stream abort"

    assert "forEachBaseSetting(" in post_fn, "handlePostSettings must stream via forEachBaseSetting()"
    assert "getSettingsList(" not in post_fn, "handlePostSettings must not materialize getSettingsList()"
    assert "filterSettingForDevice(" in post_fn, "handlePostSettings must filter per setting via filterSettingForDevice()"

    settings_h = (REPO / "src" / "SettingsList.h").read_text(encoding="utf-8")
    assert "bool filterSettingForDevice(" in settings_h, "SettingsList.h must expose filterSettingForDevice()"
    # getSettingsList() itself should also avoid a double-vector copy by streaming into v.
    get_list = extract_function(settings_h, "inline std::vector<SettingInfo> getSettingsList(")
    assert "forEachBaseSetting(" in get_list and "filterSettingForDevice(" in get_list
    assert not re.search(r"\bgetBaseSettingsList\s*\(", get_list)

    print("WebSettingsStreamingRegression PASSED")


if __name__ == "__main__":
    main()
