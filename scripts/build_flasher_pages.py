#!/usr/bin/env python3
"""
Stage the CrossDeck Web Flasher static site (flasher/) for GitHub Pages and
mirror the latest GitHub Release .bin assets same-origin so browser WebSerial
flashing has zero CORS restrictions.

Usage:
    python3 scripts/build_flasher_pages.py --out _site --repo gustavochanchien/CrossDeck
"""

import argparse
import datetime as dt
import json
import os
import shutil
import sys
import urllib.error
import urllib.request
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
FLASHER_SRC = REPO_ROOT / "flasher"
MAX_RELEASES = 5


def api_headers():
    headers = {
        "Accept": "application/vnd.github+json",
        "User-Agent": "CrossDeck-Pages-Builder",
    }
    token = os.environ.get("GITHUB_TOKEN") or os.environ.get("GH_TOKEN")
    if token:
        headers["Authorization"] = f"Bearer {token}"
    return headers


def fetch_json(url):
    req = urllib.request.Request(url, headers=api_headers())
    with urllib.request.urlopen(req, timeout=30) as resp:
        return json.loads(resp.read().decode("utf-8"))


def download_file(url, dst: Path):
    dst.parent.mkdir(parents=True, exist_ok=True)
    headers = api_headers()
    headers["Accept"] = "application/octet-stream"
    req = urllib.request.Request(url, headers=headers)
    with urllib.request.urlopen(req, timeout=120) as resp, open(dst, "wb") as out:
        shutil.copyfileobj(resp, out)


def safe_tag_dir(tag: str) -> str:
    return "".join(ch if (ch.isalnum() or ch in "._-") else "-" for ch in tag).strip(".-") or "release"


def build_site(out_dir: Path, repo: str, offline: bool = False):
    if not FLASHER_SRC.is_dir():
        raise FileNotFoundError(f"Missing flasher source directory: {FLASHER_SRC}")

    if out_dir.exists():
        shutil.rmtree(out_dir)
    shutil.copytree(FLASHER_SRC, out_dir)
    # Prevent Jekyll from ignoring files/folders.
    (out_dir / ".nojekyll").write_text("", encoding="utf-8")

    manifest_releases = []
    if not offline:
        api_url = f"https://api.github.com/repos/{repo}/releases?per_page={MAX_RELEASES}"
        try:
            raw_releases = fetch_json(api_url)
        except urllib.error.HTTPError as exc:
            print(f"Note: GitHub releases lookup returned HTTP {exc.code}; publishing empty manifest.", file=sys.stderr)
            raw_releases = []
        except Exception as exc:
            print(f"Note: GitHub releases lookup skipped ({exc}); publishing empty manifest.", file=sys.stderr)
            raw_releases = []

        for rel in raw_releases:
            if rel.get("draft"):
                continue
            tag = rel.get("tag_name") or ""
            if not tag:
                continue
            tag_slug = safe_tag_dir(tag)
            assets_out = []
            for asset in rel.get("assets", []):
                name = asset.get("name", "")
                if not name.endswith(".bin"):
                    continue
                dl_url = asset.get("browser_download_url")
                if not dl_url:
                    continue
                rel_path = f"firmware/{tag_slug}/{name}"
                dst = out_dir / rel_path
                try:
                    download_file(dl_url, dst)
                    assets_out.append({
                        "name": name,
                        "size": dst.stat().st_size,
                        "url": f"./{rel_path}",
                        "download_url": dl_url,
                    })
                    print(f"Mirrored {tag}/{name} ({dst.stat().st_size} bytes)")
                except Exception as exc:
                    print(f"Warning: failed to mirror {tag}/{name}: {exc}", file=sys.stderr)
                    assets_out.append({
                        "name": name,
                        "size": asset.get("size", 0),
                        "url": None,
                        "download_url": dl_url,
                    })

            if assets_out:
                manifest_releases.append({
                    "tag": tag,
                    "name": rel.get("name") or tag,
                    "published_at": rel.get("published_at"),
                    "prerelease": bool(rel.get("prerelease", False)),
                    "notes": rel.get("body") or "",
                    "assets": assets_out,
                })

    manifest = {
        "generated_at": dt.datetime.now(dt.timezone.utc).isoformat().replace("+00:00", "Z"),
        "repo": repo,
        "releases": manifest_releases,
    }
    (out_dir / "releases.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"Staged CrossDeck Web Flasher at {out_dir} ({len(manifest_releases)} mirrored releases).")


def main():
    parser = argparse.ArgumentParser(description="Build CrossDeck Web Flasher GitHub Pages site")
    parser.add_argument("--out", default="_site", help="Output directory")
    parser.add_argument("--repo", default="gustavochanchien/CrossDeck", help="GitHub owner/repo")
    parser.add_argument("--offline", action="store_true", help="Skip GitHub Releases API fetch")
    args = parser.parse_args()
    build_site(Path(args.out).resolve(), args.repo, offline=args.offline)


if __name__ == "__main__":
    main()
