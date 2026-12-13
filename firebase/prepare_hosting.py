#!/usr/bin/env python3
"""
Stage `companion-app/` into `firebase/public/` for Firebase Hosting so that:
  - `/` serves index.html
  - `/sw.js`, `/manifest.json`, `/apple-touch-icon.png` live at origin root
  - `/app/*` serves every Companion App JS/CSS/WASM/vendor asset (matching X3 paths)

Also verifies that every path listed in PRECACHE_URLS inside `companion-app/sw.js`
actually exists in `firebase/public/`.
"""

import hashlib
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


def compute_bundle_hash(public_dir: Path) -> str:
    h = hashlib.sha256()
    files = sorted(p for p in public_dir.rglob("*") if p.is_file())
    for path in files:
        rel = path.relative_to(public_dir).as_posix()
        if rel in ("sw.js", "app/sw.js"):
            continue
        h.update(rel.encode("utf-8"))
        h.update(b"\0")
        h.update(path.read_bytes())
        h.update(b"\0")
    return h.hexdigest()[:12]


def stamp_sw_cache_name(sw_path: Path, cache_version: str) -> None:
    src = sw_path.read_text(encoding="utf-8")
    updated, count = re.subn(
        r"const\s+CACHE_NAME\s*=\s*['\"][^'\"]+['\"]\s*;",
        f"const CACHE_NAME = 'crossdeck-pwa-{cache_version}';",
        src,
        count=1,
    )
    if count != 1:
        raise RuntimeError(f"Could not stamp CACHE_NAME in {sw_path}")
    sw_path.write_text(updated, encoding="utf-8")


def stage_public(app_src: Path = APP_SRC, public_dir: Path = PUBLIC_DIR) -> tuple[list[str], str]:
    if not app_src.is_dir():
        raise FileNotFoundError(f"companion-app not found at {app_src}")

    if public_dir.exists():
        shutil.rmtree(public_dir)
    public_dir.mkdir(parents=True, exist_ok=True)

    app_dst = public_dir / "app"
    # Mirror companion-app/* -> public/app/*
    shutil.copytree(app_src, app_dst, ignore=shutil.ignore_patterns(".*", "__pycache__"))

    # Copy root-level PWA entrypoints
    for name in ROOT_FILES:
        src = app_src / name
        if not src.is_file():
            raise FileNotFoundError(f"Required root PWA asset missing: {src}")
        shutil.copy2(src, public_dir / name)

    # Stamp a deterministic content hash into the staged Service Worker(s) so every
    # deploy gets a unique CACHE_NAME and evicts stale precached modules cleanly.
    bundle_hash = compute_bundle_hash(public_dir)
    stamp_sw_cache_name(public_dir / "sw.js", bundle_hash)
    if (app_dst / "sw.js").is_file():
        stamp_sw_cache_name(app_dst / "sw.js", bundle_hash)

    # Validate every PRECACHE_URLS entry in sw.js exists in public/
    sw_src = (public_dir / "sw.js").read_text(encoding="utf-8")
    m = re.search(r"PRECACHE_URLS\s*=\s*\[([\s\S]*?)\];", sw_src)
    if not m:
        raise RuntimeError("Could not locate PRECACHE_URLS array in companion-app/sw.js")
    urls = re.findall(r"['\"]([^'\"]+)['\"]", m.group(1))
    missing = []
    for raw_url in urls:
        clean_path = raw_url.split("?", 1)[0]
        rel = "index.html" if clean_path == "/" else clean_path.lstrip("/")
        if not (public_dir / rel).is_file():
            missing.append(raw_url)
    if missing:
        raise RuntimeError(f"sw.js PRECACHE_URLS references missing files: {missing}")
    return urls, bundle_hash


def main() -> None:
    urls, bundle_hash = stage_public()
    print(
        f"Staged Firebase Hosting bundle at {PUBLIC_DIR} "
        f"({len(urls)} precached PWA assets verified, cache=crossdeck-pwa-{bundle_hash})."
    )


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        sys.exit(1)
