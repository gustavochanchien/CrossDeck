#!/usr/bin/env python3
"""CI regression guard: enforce CrossDeck's SD-card-only persistent storage policy.

1. Rejects internal flash storage APIs (Preferences/NVS, LittleFS, SPIFFS, EEPROM)
   anywhere in src/ or lib/ outside the narrow, documented system-only allowlist.
2. Verifies crash-safe atomic SD writes (Storage.replaceFile + .bak recovery) in
   WasmAppActivity, AppStore, AnkiStore, and ZMachine.
3. Verifies app-authoring docs cover SD-card persistence rules.
"""

from pathlib import Path
import re
import sys

REPO = Path(__file__).resolve().parents[2]

# System-only internal-flash files (hardware calibration/probe caches, chip-bound
# DRM security primitives, and regenerable SD font mmap cache). Never user/app data.
ALLOWED_INTERNAL_FLASH_FILES = {
    "lib/hal/HalGPIO.cpp",
    "lib/DeviceSecret/DeviceSecret.cpp",
    "lib/TrustedTime/TrustedTime.cpp",
    "lib/EpdFont/FlashBlobCache.cpp",
}

# System-only RTC memory users (boot diagnostics, radio sleep state, panic buffer,
# midnight sleep wake token). Never store user/app data in RTC RAM.
ALLOWED_RTC_FILES = {
    "src/main.cpp",
    "lib/BlePageTurner/src/SdkRadio.cpp",
    "lib/Logging/Logging.cpp",
    "lib/hal/HalSystem.cpp",
}

FORBIDDEN_FLASH_PATTERNS = [
    (re.compile(r"#\s*include\s*[<\"](Preferences|LittleFS|SPIFFS|EEPROM|nvs|nvs_flash)\.h[>\"]"), "flash/NVS header include"),
    (re.compile(r"\bPreferences\s+\w+"), "Arduino Preferences (NVS) instance"),
    (re.compile(r"\bnvs_(open|set_\w+|commit)\s*\("), "ESP-IDF NVS API call"),
    (re.compile(r"\b(LittleFS|SPIFFS|EEPROM)\s*\."), "internal flash filesystem/EEPROM call"),
    (re.compile(r"\bESP_PARTITION_SUBTYPE_DATA_(SPIFFS|NVS|FAT)\b"), "raw data partition access"),
]

RTC_ATTR_RE = re.compile(r"\bRTC_(?:DATA|NOINIT)_ATTR\b")

SOURCE_SUFFIXES = {".h", ".hpp", ".c", ".cc", ".cpp"}


def strip_cpp_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.DOTALL)
    text = re.sub(r"//[^\n]*", "", text)
    return text


def check_no_unauthorized_flash_storage() -> None:
    violations: list[str] = []
    for root_name in ("src", "lib"):
        root = REPO / root_name
        for path in sorted(root.rglob("*")):
            if not path.is_file() or path.suffix not in SOURCE_SUFFIXES:
                continue
            rel = path.relative_to(REPO).as_posix()
            # Skip third-party vendored interpreter sources.
            if rel.startswith("lib/wasm3/") or rel.startswith("lib/miniz/"):
                continue
            code = strip_cpp_comments(path.read_text(encoding="utf-8", errors="ignore"))
            if rel not in ALLOWED_INTERNAL_FLASH_FILES:
                for pattern, label in FORBIDDEN_FLASH_PATTERNS:
                    if pattern.search(code):
                        violations.append(f"{rel}: forbidden {label}")
            if rel not in ALLOWED_RTC_FILES and RTC_ATTR_RE.search(code):
                violations.append(f"{rel}: unauthorized RTC_DATA_ATTR/RTC_NOINIT_ATTR persistence")
    if violations:
        msg = (
            "Unauthorized internal-flash/NVS storage detected! Persistent user & app data "
            "MUST live on the SD card so it survives firmware updates (see docs/app-development.md):\n  - "
            + "\n  - ".join(violations)
        )
        raise AssertionError(msg)


def check_atomic_sd_writers() -> None:
    wasm_cpp = strip_cpp_comments((REPO / "src/apps/WasmAppActivity.cpp").read_text(encoding="utf-8"))
    assert "Storage.replaceFile(" in wasm_cpp, "WasmAppActivity host_kv_write must atomically swap via Storage.replaceFile()"
    assert '.bak"' in wasm_cpp, "WasmAppActivity host_kv_read must recover .bak if a write was interrupted"

    app_store_cpp = strip_cpp_comments((REPO / "src/apps/AppStore.cpp").read_text(encoding="utf-8"))
    assert "Storage.replaceFile(" in app_store_cpp, "AppStore::installWasmApp must atomically swap .wasm via Storage.replaceFile()"
    assert '.bak"' in app_store_cpp, "AppStore::scanInstalledWasmApps must recover .bak if an update was interrupted"

    anki_cpp = strip_cpp_comments((REPO / "src/util/AnkiStore.cpp").read_text(encoding="utf-8"))
    assert "Storage.replaceFile(" in anki_cpp, "AnkiStore must atomically swap deck files via Storage.replaceFile()"
    assert "Storage.remove(dstPath.c_str());\n  if (!Storage.rename(" not in anki_cpp, (
        "AnkiStore must not delete an existing deck before renaming .tmp"
    )
    assert "Storage.remove(path.c_str());\n  if (!Storage.rename(" not in anki_cpp, (
        "AnkiStore must not delete an existing deck before renaming .tmp"
    )

    zvm_cpp = strip_cpp_comments((REPO / "src/util/ZMachine.cpp").read_text(encoding="utf-8"))
    assert "Storage.replaceFile(" in zvm_cpp, "ZMachine::saveSnapshot must atomically swap saves via Storage.replaceFile()"
    assert '.bak"' in zvm_cpp, "ZMachine::restoreSnapshot must recover .bak if a save was interrupted"

    neko_cpp = strip_cpp_comments((REPO / "src/apps/NekoLiteActivity.cpp").read_text(encoding="utf-8"))
    assert "Storage.replaceFile(" in neko_cpp, "NekoLiteActivity must atomically swap library.json via Storage.replaceFile()"
    assert '.bak"' in neko_cpp, "NekoLiteActivity must recover library.json.bak if a write was interrupted"

    neko_read_cpp = strip_cpp_comments((REPO / "src/util/NekoReadStore.cpp").read_text(encoding="utf-8"))
    assert "Storage.replaceFile(" in neko_read_cpp, "NekoReadStore must atomically swap read_state.txt via Storage.replaceFile()"
    neko_read_h = strip_cpp_comments((REPO / "src/util/NekoReadStore.h").read_text(encoding="utf-8"))
    assert '.bak"' in neko_read_h, "NekoReadStore must recover read_state.txt.bak if a write was interrupted"

    xtc_builder_cpp = strip_cpp_comments((REPO / "src/util/MangaXtcBuilder.cpp").read_text(encoding="utf-8"))
    assert "Storage.replaceFile(" in xtc_builder_cpp, "MangaXtcBuilder must atomically swap .xtc chapters via Storage.replaceFile()"

    app_controls_cpp = strip_cpp_comments((REPO / "src/util/AppControls.cpp").read_text(encoding="utf-8"))
    assert "Storage.replaceFile(" in app_controls_cpp, "AppControlsStore must atomically swap app_controls.json via Storage.replaceFile()"
    assert '.bak"' in app_controls_cpp, "AppControlsStore must recover app_controls.json.bak if a write was interrupted"

    freebooks_cpp = strip_cpp_comments((REPO / "src/apps/FreeBooksActivity.cpp").read_text(encoding="utf-8"))
    assert "Storage.replaceFile(" in freebooks_cpp, "FreeBooksActivity must atomically swap SD JSON stores via Storage.replaceFile()"
    assert '.bak"' in freebooks_cpp, "FreeBooksActivity must recover .bak if a write was interrupted"

    freebooks_client_cpp = strip_cpp_comments((REPO / "src/util/FreeBooksClient.cpp").read_text(encoding="utf-8"))
    assert "Storage.replaceFile(" in freebooks_client_cpp, "FreeBooksClient must atomically commit verified EPUBs via Storage.replaceFile()"


def check_docs() -> None:
    app_dev = (REPO / "docs/app-development.md").read_text(encoding="utf-8")
    wasm_doc = (REPO / "docs/WASM_APP_SDK.md").read_text(encoding="utf-8")
    agents_doc = (REPO / "AGENTS.md").read_text(encoding="utf-8")
    assert "Storage.replaceFile" in app_dev and "SD Card" in app_dev
    assert "Persistent Storage (SD Card Only" in wasm_doc
    assert "test_sd_persistence_policy.py" in agents_doc


def main() -> int:
    check_no_unauthorized_flash_storage()
    check_atomic_sd_writers()
    check_docs()
    print("SdPersistencePolicyTest PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
