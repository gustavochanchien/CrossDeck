#!/usr/bin/env python3
"""
Install/update the offline CrossInk Companion App onto your X3 over Wi-Fi Hotspot
(no need to remove the microSD card!).

Usage:
  1. Tap "Hotspot" on your X3 Home screen.
  2. Connect your Mac to the X3's Wi-Fi network (usually "CrossPoint" / 192.168.4.1).
  3. Run:
       python3 scripts/install_companion_wifi.py
     (or pass --host http://<x3-ip> if on home Wi-Fi)
"""

import argparse
import mimetypes
import os
import sys
import urllib.error
import urllib.parse
import urllib.request
import uuid
from pathlib import Path

APP_DIR = Path(__file__).resolve().parent.parent / "companion-app"


def post_form(base: str, path: str, fields: dict[str, str]):
    data = urllib.parse.urlencode(fields).encode("utf-8")
    req = urllib.request.Request(
        base.rstrip("/") + path,
        data=data,
        method="POST",
        headers={"Content-Type": "application/x-www-form-urlencoded"},
    )
    try:
        with urllib.request.urlopen(req, timeout=15) as resp:
            return resp.status, resp.read().decode("utf-8", errors="replace")
    except urllib.error.HTTPError as e:
        return e.code, e.read().decode("utf-8", errors="replace")


def upload_file(base: str, dest_dir: str, local_file: Path):
    boundary = f"----CrossInk{uuid.uuid4().hex}"
    ctype = mimetypes.guess_type(local_file.name)[0] or "application/octet-stream"
    file_bytes = local_file.read_bytes()

    body = (
        f"--{boundary}\r\n"
        f'Content-Disposition: form-data; name="file"; filename="{local_file.name}"\r\n'
        f"Content-Type: {ctype}\r\n\r\n"
    ).encode("utf-8") + file_bytes + f"\r\n--{boundary}--\r\n".encode("utf-8")

    q = urllib.parse.urlencode({"path": dest_dir})
    req = urllib.request.Request(
        f"{base.rstrip('/')}/upload?{q}",
        data=body,
        method="POST",
        headers={"Content-Type": f"multipart/form-data; boundary={boundary}"},
    )
    with urllib.request.urlopen(req, timeout=60) as resp:
        return resp.status, resp.read().decode("utf-8", errors="replace")


def ensure_dir(base: str, parent: str, name: str):
    code, _ = post_form(base, "/mkdir", {"path": parent, "name": name})
    if code not in (200, 409):
        print(f"  note: mkdir {parent}/{name} returned HTTP {code}")


def main():
    parser = argparse.ArgumentParser(description="Upload CrossInk Companion App to X3 over Wi-Fi")
    parser.add_argument("--host", default="http://192.168.4.1", help="X3 base URL (default: http://192.168.4.1)")
    args = parser.parse_args()

    if not APP_DIR.is_dir():
        print(f"ERROR: companion-app directory not found at {APP_DIR}", file=sys.stderr)
        sys.exit(1)

    print(f"Connecting to X3 at {args.host} ...")
    with urllib.request.urlopen(f"{args.host.rstrip('/')}/api/status", timeout=8) as resp:
        print("Connected:", resp.read().decode("utf-8", errors="replace")[:160])

    print("Ensuring /.crossink/app and /.crossink/app/vendor exist...")
    ensure_dir(args.host, "/", ".crossink")
    ensure_dir(args.host, "/.crossink", "app")
    ensure_dir(args.host, "/.crossink/app", "vendor")

    files = []
    for root, _, names in os.walk(APP_DIR):
        for n in sorted(names):
            if n.startswith("."):
                continue
            p = Path(root) / n
            rel = p.relative_to(APP_DIR)
            sub = str(rel.parent)
            dest = "/.crossink/app" if sub == "." else f"/.crossink/app/{sub}"
            files.append((p, dest, rel))

    for idx, (p, dest, rel) in enumerate(files, start=1):
        size_kb = p.stat().st_size / 1024.0
        print(f"[{idx}/{len(files)}] Uploading {rel} ({size_kb:.1f} KB) -> {dest} ...", end=" ", flush=True)
        code, _ = upload_file(args.host, dest, p)
        print(f"OK ({code})")

    print("\nAll done! Open http://192.168.4.1/ on your iPhone while on the X3 Hotspot,")
    print('then tap Share -> "Add to Home Screen" to save CrossInk as a phone app!')


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        print(f"\nERROR: {exc}", file=sys.stderr)
        sys.exit(1)
