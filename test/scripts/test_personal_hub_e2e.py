#!/usr/bin/env python3
"""
End-to-end integration test against the compiled `simulator-X3` binary:
  1. Boots simulator-X3 into Hotspot/WebServer mode (http://127.0.0.1:8080) and exercises:
     - GET  /api/status (screen size, SD storage, Anki & weather fields)
     - POST /api/time
     - POST /api/weather + GET /api/weather (14-day forecast persistence)
     - POST /api/anki/deck (single-shot + multi-chunk append/finalize)
     - GET  /api/anki/decks
     - POST /api/anki/stats (dailyGoal)
     - DELETE /api/anki/deck
     - Serving Companion App assets (/app/index.html, /app/anki-tools.js, /app/sync-hub.js, /app/vendor/sql-wasm.wasm)
  2. Boots simulator-X3 through full UI navigation:
     - Hub Home -> Anki Deck List -> Study Card Front -> Flip -> Rate Good -> verify reviews.jsonl & stats.json
     - Settings -> Display -> Fast UI Refresh toggle -> verify crossink-settings.json persistence
     - Sleep -> Default Daily Dashboard Sleep Screen (populated + expired-weather fallback)
"""

import base64
import datetime
import gzip
import json
import os
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
SIM_BIN = REPO_ROOT / ".pio" / "build" / "simulator-X3" / "program"
COMPANION_DIR = REPO_ROOT / "companion-app"


def http_json(base: str, path: str, method: str = "GET", payload=None, content_type="application/json"):
    data = None
    headers = {}
    if payload is not None:
        if isinstance(payload, (dict, list)):
            data = json.dumps(payload).encode("utf-8")
        elif isinstance(payload, str):
            data = payload.encode("utf-8")
        else:
            data = payload
        headers["Content-Type"] = content_type
    req = urllib.request.Request(base + path, data=data, method=method, headers=headers)
    with urllib.request.urlopen(req, timeout=8) as resp:
        raw = resp.read()
        return resp.status, resp.headers.get("Content-Type", ""), raw


def wait_for_server(base: str, timeout_s: float = 10.0):
    t0 = time.time()
    while time.time() - t0 < timeout_s:
        try:
            code, _, raw = http_json(base, "/api/status")
            if code == 200:
                return json.loads(raw.decode("utf-8"))
        except Exception:
            time.sleep(0.2)
    raise RuntimeError(f"Simulator web server did not come up on {base} within {timeout_s}s")


def test_live_http_api(tmp_sd: Path):
    print("[E2E 1/2] Testing live simulator-X3 WebServer APIs & Companion App routes...")
    # Copy companion-app onto simulated SD at /.crossink/app
    dest_app = tmp_sd / ".crossink" / "app"
    shutil.copytree(COMPANION_DIR, dest_app)

    # Boot simulator-X3 and tap Hotspot tile (Library=1 -> DOWN(Right)->Anki=2 -> DOWN(Right)->Hotspot=3 -> CONFIRM)
    env = os.environ.copy()
    env["CROSSPOINT_SIM_SD"] = str(tmp_sd)
    env["CROSSPOINT_SIM_INPUT_SCRIPT"] = "800:DOWN:80;1150:DOWN:80;1500:CONFIRM:80"
    proc = subprocess.Popen([str(SIM_BIN)], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)

    base = "http://127.0.0.1:8080"
    try:
        st = wait_for_server(base, timeout_s=12.0)
        assert st["screenWidth"] == 528 and st["screenHeight"] == 792, f"Unexpected dims: {st}"
        assert st["companionApp"] is True, f"Companion app not detected: {st}"
        assert st["sdTotalBytes"] > 0, f"Expected sdTotalBytes > 0: {st}"

        # Companion assets & WASM MIME type + offline localStorage banner + Apps/Tools tabs
        code, ctype, raw = http_json(base, "/")
        assert (
            code == 200
            and b"tabApps" in raw
            and b"tabTools" in raw
            and b"tabAnki" in raw
            and b"tabSync" in raw
            and b"offlineBanner" in raw
        ), "Companion index missing Apps/Tools/Anki/Weather tabs or offlineBanner"
        code, _, legacy_raw = http_json(base, "/legacy")
        legacy_html = gzip.decompress(legacy_raw) if legacy_raw[:2] == b"\x1f\x8b" else legacy_raw
        assert code == 200 and b"crossink.offlineNotice" in legacy_html and b"offlineBanner" in legacy_html, (
            "Built-in portal missing localStorage offline hotspot notice"
        )
        code, ctype, raw = http_json(base, "/app/vendor/sql-wasm.wasm")
        assert code == 200 and "wasm" in ctype and raw[:4] == b"\x00asm", f"Bad WASM response: {code} {ctype}"

        # POST /api/time
        code, _, raw = http_json(base, "/api/time", "POST", {"epoch": int(time.time()), "utcOffsetMin": -300})
        assert code == 200 and json.loads(raw)["ok"] is True

        # POST /api/weather + GET /api/weather (14-day forecast)
        today = datetime.datetime.now(datetime.timezone.utc).date()
        days = [
            {"d": (today + datetime.timedelta(days=i)).isoformat(), "c": 2 if i == 0 else 0, "hi": 55 - i, "lo": 38 - i, "p": 10, "uv": 5}
            for i in range(14)
        ]
        w_payload = {
            "location": "Test City",
            "lat": 40.71,
            "lon": -74.01,
            "unit": "F",
            "fetchedDay": today.isoformat(),
            "fetchedEpoch": int(time.time()),
            "currentTemp": 51,
            "currentCode": 2,
            "aqi": 34,
            "uvMax": 5,
            "pollenLevel": 2,
            "days": days,
        }
        code, _, raw = http_json(base, "/api/weather", "POST", w_payload)
        assert code == 200 and json.loads(raw)["days"] == 14
        code, _, raw = http_json(base, "/api/weather", "GET")
        w_got = json.loads(raw)
        assert w_got["location"] == "Test City" and len(w_got["days"]) == 14
        assert w_got["aqi"] == 34 and w_got["uvMax"] == 5 and w_got["pollenLevel"] == 2

        # POST /api/anki/deck (chunked append=0 then append=1&finalize=1)
        c1 = json.dumps({"id": 1, "cid": 7001, "f": "2 + 2 = {{c1::4}}", "b": "4", "due": 0, "ivl": 0, "ease": 250, "reps": 0, "lapses": 0}) + "\n"
        c2 = json.dumps({"id": 2, "cid": 7002, "f": "Color of sky?", "b": "Blue", "due": 0, "ivl": 0, "ease": 250, "reps": 0, "lapses": 0}) + "\n"
        code, _, raw = http_json(base, "/api/anki/deck?id=math&name=Math%20Deck&append=0&finalize=0", "POST", c1, "application/x-ndjson")
        assert code == 200 and json.loads(raw)["ok"] is True
        code, _, raw = http_json(base, "/api/anki/deck?id=math&name=Math%20Deck&append=1&finalize=1", "POST", c2, "application/x-ndjson")
        resp = json.loads(raw)
        assert code == 200 and resp["total"] == 2 and resp["newCount"] == 2, f"Unexpected deck upload resp: {resp}"

        # POST /api/anki/stats (dailyGoal)
        code, _, raw = http_json(base, "/api/anki/stats", "POST", {"dailyGoal": 25})
        assert code == 200 and json.loads(raw)["ok"] is True

        # GET /api/anki/decks auto-seeds /flashcards/Beginner Chinese.tsv and returns both decks
        code, _, raw = http_json(base, "/api/anki/decks")
        decks_doc = json.loads(raw)
        assert decks_doc["stats"]["dailyGoal"] == 25
        deck_ids = [d["id"] for d in decks_doc["decks"]]
        assert deck_ids[0] == "math" and "beginner_chinese" in deck_ids, f"Unexpected decks: {decks_doc['decks']}"
        zh_deck = next(d for d in decks_doc["decks"] if d["id"] == "beginner_chinese")
        assert zh_deck["total"] == 35 and zh_deck["name"] == "Beginner Chinese"
        assert (tmp_sd / "flashcards" / "Beginner Chinese.tsv").exists(), "Expected /flashcards/Beginner Chinese.tsv seeded"

        # Dropping a custom .csv deck in /flashcards/ is automatically imported on next /api/anki/decks
        (tmp_sd / "flashcards" / "Quick Spanish.csv").write_text(
            'Front,Back\n"Buenos dias","Good morning"\nGracias,Thank you\n', encoding="utf-8"
        )
        code, _, raw = http_json(base, "/api/anki/decks")
        decks_doc2 = json.loads(raw)
        sp_deck = next((d for d in decks_doc2["decks"] if d["id"] == "quick_spanish"), None)
        assert sp_deck is not None and sp_deck["total"] == 2, f"Custom /flashcards CSV not auto-imported: {decks_doc2}"

        # GET /api/status reflects new weather & Anki counts (math=2 + beginner_chinese=35 + quick_spanish=2)
        code, _, raw = http_json(base, "/api/status")
        st2 = json.loads(raw)
        assert st2["ankiDecks"] == 3 and st2["ankiNew"] == 39 and st2["weatherLocation"] == "Test City"

        # Upload & delete a second throwaway deck
        code, _, _ = http_json(base, "/api/anki/deck?id=temp&name=Temp", "POST", c1, "application/x-ndjson")
        assert code == 200
        code, _, raw = http_json(base, "/api/anki/deck?id=temp", "DELETE")
        assert code == 200 and json.loads(raw)["ok"] is True

        # App Platform & WASM App Management API (/api/apps, /api/apps/install, /api/apps/config)
        code, _, raw = http_json(base, "/api/apps")
        apps_doc = json.loads(raw)
        assert code == 200 and apps_doc["wasmEnabled"] is True, f"Expected wasmEnabled=True: {apps_doc}"
        assert any(a["id"] == "anki" and a["source"] == "native" for a in apps_doc["apps"])

        sample_wasm = (REPO_ROOT / "examples" / "wasm-hello-counter" / "app.wasm").read_bytes()
        install_body = {
            "id": "hello_counter",
            "name": "Hello Counter",
            "subtitle": "Starter WASM counter",
            "author": "CrossInk",
            "version": "1.0",
            "category": "tools",
            "wasmBase64": base64.b64encode(sample_wasm).decode("ascii"),
        }
        code, _, raw = http_json(base, "/api/apps/install", "POST", install_body)
        inst_resp = json.loads(raw)
        assert code == 200 and inst_resp["ok"] is True and inst_resp["id"] == "hello_counter"
        assert inst_resp["wasmBytes"] == len(sample_wasm)

        # Pin then unpin hello_counter via /api/apps/config (leaving Anki slot 0, Hello Counter slot 1)
        code, _, raw = http_json(base, "/api/apps/config", "POST", {"id": "hello_counter", "pinned": True})
        assert code == 200 and json.loads(raw)["ok"] is True
        code, _, raw = http_json(base, "/api/apps")
        apps_doc2 = json.loads(raw)
        assert apps_doc2["apps"][0]["id"] == "hello_counter" and apps_doc2["apps"][0]["pinned"] is True
        code, _, _ = http_json(base, "/api/apps/config", "POST", {"id": "hello_counter", "pinned": False})
        assert code == 200

        # Install & remove a throwaway WASM app, and verify built-in apps refuse deletion
        throwaway = dict(install_body, id="temp_wasm", name="Temp WASM")
        code, _, _ = http_json(base, "/api/apps/install", "POST", throwaway)
        assert code == 200
        code, _, raw = http_json(base, "/api/apps?id=temp_wasm", "DELETE")
        assert code == 200 and json.loads(raw)["ok"] is True
        try:
            http_json(base, "/api/apps?id=anki", "DELETE")
            raise AssertionError("Expected DELETE /api/apps?id=anki to fail with HTTP 400")
        except urllib.error.HTTPError as err:
            assert err.code == 400

        code, _, raw = http_json(base, "/api/status")
        st3 = json.loads(raw)
        assert st3["wasmEnabled"] is True and st3["wasmApps"] == 1 and st3["installedApps"] >= 5

        # Phase 2 APIs: Daily Quotes (/quotes SD folder), QR Wallet, To-Do List (sync on update)
        code, _, raw = http_json(base, "/api/quotes")
        q_doc = json.loads(raw)
        assert code == 200 and q_doc["current"]["valid"] is True and len(q_doc["files"]) == 3
        assert (tmp_sd / "quotes" / "Medical Terms.tsv").exists()
        code, _, raw = http_json(
            base,
            "/api/quotes/config",
            "POST",
            {"cadence": "Every Sleep", "showOnSleep": True, "enabledFiles": ["Medical Terms.tsv"]},
        )
        q_doc2 = json.loads(raw)
        assert code == 200 and q_doc2["cadence"] == "Every Sleep" and q_doc2["current"]["sourceFile"] == "Medical Terms.tsv"
        code, _, raw = http_json(base, "/api/quotes/next", "POST", {})
        assert code == 200 and json.loads(raw)["current"]["sourceFile"] == "Medical Terms.tsv"

        # QR Wallet CRUD (Wi-Fi + Link)
        code, _, raw = http_json(base, "/api/qr", "POST", {"label": "Home Wi-Fi", "ssid": "CrossNet", "password": "secret"})
        assert code == 200 and "WIFI:T:WPA;S:CrossNet;P:secret;;" in json.loads(raw)["payload"]
        code, _, _ = http_json(base, "/api/qr", "POST", {"label": "Temp QR", "payload": "https://example.com"})
        assert code == 200
        code, _, raw = http_json(base, "/api/qr?id=temp_qr", "DELETE")
        assert code == 200 and json.loads(raw)["ok"] is True
        code, _, raw = http_json(base, "/api/qr")
        assert len(json.loads(raw)["items"]) == 1

        # To-Do List Sync on Update
        code, _, raw = http_json(base, "/api/todos", "POST", {"add": "Pack X3 charger", "priority": 1})
        t_doc = json.loads(raw)
        assert code == 200 and len(t_doc["items"]) == 1 and t_doc["items"][0]["priority"] == 1
        code, _, raw = http_json(base, "/api/todos", "POST", {"add": "Buy tea", "priority": 0})
        assert code == 200 and len(json.loads(raw)["items"]) == 2

        # GET /api/settings + POST /api/settings (streamed without vector<SettingInfo>)
        code, _, raw = http_json(base, "/api/settings")
        settings_list = json.loads(raw.decode("utf-8"))
        assert code == 200 and isinstance(settings_list, list) and len(settings_list) > 50
        keys = {entry["key"]: entry for entry in settings_list}
        assert "fastUiRefresh" in keys and "sideHoldSelectEnabled" in keys, (
            f"Expected fastUiRefresh & sideHoldSelectEnabled in /api/settings: {sorted(keys.keys())[:20]}"
        )
        code, _, raw = http_json(base, "/api/settings", "POST", {"fastUiRefresh": 1})
        assert code == 200 and b"Applied 1" in raw, f"Unexpected POST /api/settings response: {code} {raw!r}"
        code, _, raw = http_json(base, "/api/settings")
        keys2 = {entry["key"]: entry for entry in json.loads(raw.decode("utf-8"))}
        assert keys2["fastUiRefresh"]["value"] == 1
        # Restore fastUiRefresh=0 so the UI toggle test below verifies 0 -> 1 cleanly.
        code, _, _ = http_json(base, "/api/settings", "POST", {"fastUiRefresh": 0})
        assert code == 200

        # Rapid website menu click stress test (including mid-stream client aborts!)
        for _ in range(4):
            sock = socket.create_connection(("127.0.0.1", 8080), timeout=3)
            sock.sendall(b"GET /api/settings HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n")
            sock.recv(256)
            sock.close()  # abruptly abort mid-stream just like rapid tab clicks
        rapid_routes = [
            "/legacy",
            "/files",
            "/settings",
            "/api/status",
            "/api/settings",
            "/api/status-bars",
            "/api/files?path=/",
            "/api/fonts",
            "/api/opds",
            "/api/wifi",
            "/api/weather",
            "/api/apps",
            "/api/quotes",
            "/api/qr",
            "/api/todos",
            "/api/anki/decks",
            "/api/anki/reviews",
        ]
        for _ in range(3):
            for route in rapid_routes:
                code, _, raw = http_json(base, route)
                assert code == 200, f"Route {route} returned HTTP {code}"
                if route.startswith("/api/") and route != "/api/anki/reviews":
                    json.loads(raw.decode("utf-8"))

        print("    HTTP API, streamed /api/settings, rapid-click stress, and Companion App checks PASSED.")
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=3)
        except subprocess.TimeoutExpired:
            proc.kill()


def test_ui_anki_settings_and_sleep(tmp_sd: Path):
    print("[E2E 2/2] Testing simulator-X3 Hub -> Apps Drawer -> Anki + QR Export + WASM App -> Settings -> Sleep...")
    shots = tmp_sd / "_shots"
    shots.mkdir(exist_ok=True)

    # 1) Hub -> Apps Drawer -> Anki (QR Export + Study Card 1 -> Good) -> Hello Counter WASM (+2 -1 + QR) -> Sleep
    # Note: Simulator X3 default button tokens:
    #   BACK=Up, CONFIRM=Select, LEFT=Back, RIGHT=Down, UP=<(Left), DOWN=>(Right)
    env = os.environ.copy()
    env["CROSSPOINT_SIM_SD"] = str(tmp_sd)
    env["CROSSPOINT_SIM_INPUT_SCRIPT"] = (
        "900:DOWN:80;"       # Hub Home: Library -> Apps tile
        "1300:CONFIRM:80;"   # Open App Drawer (slot 0 = Anki, slot 1 = Hello Counter)
        "1800:CONFIRM:80;"   # Launch Anki -> Deck List
        "2300:DOWN:80;"      # Side > (QR>) -> Zero-Wi-Fi QR Export
        "2800:LEFT:80;"      # Back -> Anki Deck List
        "3300:CONFIRM:80;"   # Open Deck -> Card 1 Front
        "3800:CONFIRM:80;"   # Flip -> Card 1 Answer
        "4300:LEFT:80;"      # Rate Good (Back button = Good -> advances to Card 2 Front)
        "4800:LEFT:80;"      # Back -> Return to Anki Deck List
        "5200:RIGHT:80;"     # Down -> Select slot 1 (Beginner Chinese deck!)
        "5600:CONFIRM:80;"   # Open Beginner Chinese -> Card 1 Front (large Hanzi bitmap!)
        "6100:CONFIRM:80;"   # Flip -> Card 1 Answer (Pinyin + English)
        "6600:UP:80;"        # Side < -> Return to Anki Deck List
        "7100:LEFT:80;"      # Back -> Return to App Drawer (All tab: 0=Anki, 1=To-Do, 2=QR Wallet, 3=Daily Quotes, 4=Hello Counter)
        "7600:RIGHT:80;"     # Down -> Select slot 1 (To-Do List!)
        "8100:CONFIRM:80;"   # Open To-Do List
        "8600:CONFIRM:80;"   # Toggle top task done -> saves /.crossink/todos.json!
        "9100:LEFT:80;"      # Back -> App Drawer
        "9500:UP:80;"        # Side < -> Switch App Drawer tab (All -> WASM tab, slot 0 = Hello Counter!)
        "10000:CONFIRM:80;"  # Launch Hello Counter WASM app!
        "10600:CONFIRM:80;"  # WASM on_input(Confirm) -> Count = 1
        "11000:CONFIRM:80;"  # WASM on_input(Confirm) -> Count = 2
        "11400:RIGHT:80;"    # WASM on_input(Down) -> Count = 1
        "11800:DOWN:80;"     # WASM on_input(Right) -> Zero-Wi-Fi QR Export ("Count: 1")
        "12300:LEFT:80;"     # Close QR Export -> back to Hello Counter
        "12800:LEFT:80;"     # Back -> exit Hello Counter to App Drawer
        "13300:LEFT:80;"     # Back -> Hub Home
        "13900:SLEEP;"       # Enter Daily Dashboard Sleep Screen (AQI/UV/Pollen + Medical Terms!)
        "14900:QUIT"
    )
    env["CROSSPOINT_SIM_SCREENSHOTS"] = (
        f"5850:{shots}/chinese_front.bmp;6350:{shots}/chinese_back.bmp;"
        f"8350:{shots}/todo_app.bmp;10300:{shots}/wasm_app.bmp;12050:{shots}/wasm_qr.bmp;14600:{shots}/sleep_ok.bmp"
    )
    res = subprocess.run([str(SIM_BIN)], env=env, capture_output=True, text=True, timeout=24)
    assert res.returncode == 0, f"Simulator UI run failed:\n{res.stdout}\n{res.stderr}"

    # Verify Anki review persisted to reviews.jsonl & stats.json
    rev_file = tmp_sd / ".crossink" / "anki" / "reviews.jsonl"
    assert rev_file.exists(), "Expected reviews.jsonl to be created after rating card"
    rev = json.loads(rev_file.read_text("utf-8").splitlines()[0])
    assert rev["cid"] == 7001 and rev["rating"] == 3 and rev["ivl"] == 1, f"Unexpected review log: {rev}"

    stats = json.loads((tmp_sd / ".crossink" / "anki" / "stats.json").read_text("utf-8"))
    assert stats["doneToday"] == 1 and stats["streakDays"] >= 1, f"Unexpected stats: {stats}"

    # Verify WASM Hello Counter persisted its binary KV file (/.crossink/apps/hello_counter/data/count == le32(1))
    wasm_kv = tmp_sd / ".crossink" / "apps" / "hello_counter" / "data" / "count"
    assert wasm_kv.exists(), "Expected WASM app KV file /.crossink/apps/hello_counter/data/count to exist!"
    kv_bytes = wasm_kv.read_bytes()
    assert len(kv_bytes) == 4 and struct.unpack("<i", kv_bytes)[0] == 1, f"Expected count==1, got {kv_bytes!r}"

    # Verify To-Do List toggle persisted on SD card (Pack X3 charger marked done!)
    todos_json = json.loads((tmp_sd / ".crossink" / "todos.json").read_text("utf-8"))
    assert any(t["text"] == "Pack X3 charger" and t["done"] is True for t in todos_json["items"]), (
        f"Expected Pack X3 charger to be marked done: {todos_json}"
    )

    for shot_name in ("chinese_front.bmp", "chinese_back.bmp", "todo_app.bmp", "wasm_app.bmp", "wasm_qr.bmp", "sleep_ok.bmp"):
        p = shots / shot_name
        assert p.exists() and p.stat().st_size > 100000, f"Missing or tiny screenshot {shot_name}"

    # 2) Settings -> Display -> Fast UI Refresh toggle persists
    # Bottom-4 order: BACK(pos0)=Up, CONFIRM(pos1)=Select, LEFT(pos2)=Back, RIGHT(pos3)=Down
    env["CROSSPOINT_SIM_INPUT_SCRIPT"] = "900:RIGHT:80;1300:UP:80;1700:CONFIRM:80;2300:BACK:80;2900:CONFIRM:80;3600:QUIT"
    env.pop("CROSSPOINT_SIM_SCREENSHOTS", None)
    res2 = subprocess.run([str(SIM_BIN)], env=env, capture_output=True, text=True, timeout=15)
    assert res2.returncode == 0
    settings_json = json.loads((tmp_sd / ".crosspoint" / "crossink-settings.json").read_text("utf-8"))
    assert settings_json.get("fastUiRefresh") == 1, f"Expected fastUiRefresh=1: {settings_json}"

    # 3) Expired weather cache -> Sleep Dashboard renders cleanly without crash
    w_path = tmp_sd / ".crossink" / "weather.json"
    w_obj = json.loads(w_path.read_text("utf-8"))
    old = datetime.date(2025, 1, 1)
    w_obj["fetchedDay"] = old.isoformat()
    w_obj["days"] = [{"d": (old + datetime.timedelta(days=i)).isoformat(), "c": 0, "hi": 50, "lo": 40, "p": 0} for i in range(14)]
    w_path.write_text(json.dumps(w_obj), encoding="utf-8")

    env["CROSSPOINT_SIM_INPUT_SCRIPT"] = "900:SLEEP;1900:QUIT"
    env["CROSSPOINT_SIM_SCREENSHOTS"] = f"1600:{shots}/sleep_expired.bmp"
    res3 = subprocess.run([str(SIM_BIN)], env=env, capture_output=True, text=True, timeout=15)
    assert res3.returncode == 0
    assert (shots / "sleep_expired.bmp").exists() and (shots / "sleep_expired.bmp").stat().st_size > 100000

    # 4) Keyboard Entry E2E: Settings -> System -> Device Name -> navigate rows/cols & type 'w1'
    env["CROSSPOINT_SIM_INPUT_SCRIPT"] = (
        "600:RIGHT:80;900:UP:80;1200:CONFIRM:80;"
        "1700:DOWN:80;2000:DOWN:80;2300:DOWN:80;2600:RIGHT:80;2900:CONFIRM:80;"
        "3900:CONFIRM:80;"
        "4600:RIGHT:80;5000:DOWN:80;5400:CONFIRM:80;5800:UP:80;6200:BACK:80;6600:CONFIRM:80;"
        "7300:QUIT"
    )
    env["CROSSPOINT_SIM_SCREENSHOTS"] = f"7000:{shots}/keyboard_typed.bmp"
    res4 = subprocess.run([str(SIM_BIN)], env=env, capture_output=True, text=True, timeout=20)
    assert res4.returncode == 0
    assert (shots / "keyboard_typed.bmp").exists() and (shots / "keyboard_typed.bmp").stat().st_size > 100000

    print("    UI Anki Study, Fast UI Refresh setting, Keyboard, and Sleep Dashboard E2E checks PASSED.")


def main():
    if not SIM_BIN.exists():
        print(f"ERROR: simulator-X3 binary not found at {SIM_BIN}. Run `pio run -e simulator-X3` first.", file=sys.stderr)
        sys.exit(1)
    with tempfile.TemporaryDirectory(prefix="crossink_e2e_") as td:
        tmp_sd = Path(td)
        test_live_http_api(tmp_sd)
        test_ui_anki_settings_and_sleep(tmp_sd)
    print("ALL simulator-X3 Personal Hub E2E integration tests PASSED!")


if __name__ == "__main__":
    main()
