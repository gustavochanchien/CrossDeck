#!/usr/bin/env python3
"""
Stage `companion-app/` into `firebase/public/` for Firebase Hosting so that:
  - `/` serves index.html
  - `/sw.js`, `/manifest.json`, `/apple-touch-icon.png` live at origin root
  - `/app/*` serves every Companion App JS/CSS/WASM/vendor asset (matching X3 paths)

Also verifies that every path listed in PRECACHE_URLS inside `companion-app/sw.js`
actually exists in `firebase/public/`.
"""

import re
import shutil
import sys
from pathlib import Path

FIREBASE_DIR = Path(__file__).resolve().parent
REPO_ROOT = FIREBASE_DIR.parent
APP_SRC = REPO_ROOT / "companion-app"
PUBLIC_DIR = FIREBASE_DIR / "public"
APP_DST = PUBLIC_DIR / "app"

ROOT_FILES = ("index.html", "manifest.json", "apple-touch-icon.png", "sw.js")


def stage_public() -> list[str]:
    if not APP_SRC.is_dir():
        raise FileNotFoundError(f"companion-app not found at {APP_SRC}")

    if PUBLIC_DIR.exists():
        shutil.rmtree(PUBLIC_DIR)
    PUBLIC_DIR.mkdir(parents=True, exist_ok=True)

    # Mirror companion-app/* -> public/app/*
    shutil.copytree(APP_SRC, APP_DST, ignore=shutil.ignore_patterns(".*", "__pycache__"))

    # Copy root-level PWA entrypoints
    for name in ROOT_FILES:
        src = APP_SRC / name
        if not src.is_file():
            raise FileNotFoundError(f"Required root PWA asset missing: {src}")
        shutil.copy2(src, PUBLIC_DIR / name)

    # Validate every PRECACHE_URLS entry in sw.js exists in public/
    sw_src = (APP_SRC / "sw.js").read_text(encoding="utf-8")
    m = re.search(r"PRECACHE_URLS\s*=\s*\[([\s\S]*?)\];", sw_src)
    if not m:
        raise RuntimeError("Could not locate PRECACHE_URLS array in companion-app/sw.js")
    urls = re.findall(r"['\"]([^'\"]+)['\"]", m.group(1))
    missing = []
    for raw_url in urls:
        clean_path = raw_url.split("?", 1)[0]
        rel = "index.html" if clean_path == "/" else clean_path.lstrip("/")
        if not (PUBLIC_DIR / rel).is_file():
            missing.append(raw_url)
    if missing:
        raise RuntimeError(f"sw.js PRECACHE_URLS references missing files: {missing}")
    return urls


def main() -> None:
    urls = stage_public()
    print(f"Staged Firebase Hosting bundle at {PUBLIC_DIR} ({len(urls)} precached PWA assets verified).")


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        sys.exit(1)
