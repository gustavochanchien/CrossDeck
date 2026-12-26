#!/usr/bin/env python3
"""
One-click 2-way Anki sync bridge between your Xteink X3 (CrossInk) and
Anki Desktop (via standard AnkiConnect add-on #2055492159) -> AnkiWeb -> AnkiMobile (iPhone).

Workflow:
  1. Open Anki Desktop on your Mac (with AnkiConnect installed & signed into AnkiWeb).
  2. Connect your Mac to the X3 Hotspot (or home Wi-Fi IP, or pass --sd /Volumes/XTEINK).
  3. Run:
       python3 scripts/sync_anki_x3.py
     or target a specific deck:
       python3 scripts/sync_anki_x3.py --deck "Spanish"

What it does:
  - Pushes any study reviews recorded on the X3 (/.crossink/anki/reviews.jsonl) back into Anki Desktop.
  - Triggers AnkiWeb sync so your iPhone AnkiMobile app gets every review immediately.
  - Pulls due & new cards from Anki Desktop into compact JSONL decks on the X3.
  - Also syncs your Mac's current UTC clock to the X3!
"""

import argparse
import html
import json
import os
import re
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

ANKI_CONNECT_URL = "http://127.0.0.1:8765"


def anki_invoke(action: str, params=None):
    payload = json.dumps({"action": action, "version": 6, "params": params or {}}).encode("utf-8")
    req = urllib.request.Request(ANKI_CONNECT_URL, data=payload, headers={"Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=15) as resp:
            data = json.loads(resp.read().decode("utf-8"))
    except urllib.error.URLError as exc:
        raise RuntimeError(
            "Could not reach AnkiConnect at http://127.0.0.1:8765.\n"
            "Make sure Anki Desktop is open with the AnkiConnect add-on (code 2055492159) installed."
        ) from exc
    if data.get("error"):
        raise RuntimeError(f"AnkiConnect error ({action}): {data['error']}")
    return data.get("result")


def clean_html(raw: str) -> str:
    if not raw:
        return ""
    s = re.sub(r"<style[\s\S]*?</style>", "", raw, flags=re.I)
    s = re.sub(r"<script[\s\S]*?</script>", "", s, flags=re.I)
    s = re.sub(r"<br\s*/?>", "\n", s, flags=re.I)
    s = re.sub(r"</(div|p|li|tr|h[1-6])>", "\n", s, flags=re.I)
    s = re.sub(r"\[sound:[^\]]+\]", "", s, flags=re.I)
    s = re.sub(r"<[^>]+>", "", s)
    s = html.unescape(s)
    lines = [re.sub(r"\s+", " ", ln).strip() for ln in s.splitlines()]
    return "\n".join(ln for ln in lines if ln).strip()[:600]


def sanitize_deck_id(name: str) -> str:
    s = re.sub(r"[^a-z0-9_-]+", "_", name.lower()).strip("_")[:32]
    return s or "deck"


def http_req(base: str, path: str, method: str = "GET", body: bytes = None, content_type: str = "application/json"):
    url = base.rstrip("/") + path
    headers = {"Content-Type": content_type} if body is not None else {}
    req = urllib.request.Request(url, data=body, method=method, headers=headers)
    with urllib.request.urlopen(req, timeout=20) as resp:
        return resp.read().decode("utf-8", errors="replace")


def pull_reviews_from_x3(host: str | None, sd_dir: Path | None) -> list[dict]:
    if sd_dir:
        rev_path = sd_dir / ".crossink" / "anki" / "reviews.jsonl"
        raw = rev_path.read_text("utf-8") if rev_path.exists() else ""
    else:
        raw = http_req(host, "/api/anki/reviews", "GET")
    out = []
    for ln in raw.splitlines():
        ln = ln.strip()
        if not ln:
            continue
        try:
            out.append(json.loads(ln))
        except json.JSONDecodeError:
            pass
    return out


def clear_reviews_on_x3(host: str | None, sd_dir: Path | None):
    if sd_dir:
        rev_path = sd_dir / ".crossink" / "anki" / "reviews.jsonl"
        if rev_path.exists():
            rev_path.unlink()
    else:
        http_req(host, "/api/anki/reviews", "DELETE")


def _atomic_write_text(path: Path, text: str) -> None:
    tmp = path.with_name(path.name + ".tmp")
    tmp.write_text(text, encoding="utf-8")
    tmp.replace(path)


def upload_deck_to_x3(host: str | None, sd_dir: Path | None, deck_id: str, deck_name: str, cards: list[dict]):
    lines = [json.dumps(c, ensure_ascii=False) + "\n" for c in cards]
    if sd_dir:
        anki_dir = sd_dir / ".crossink" / "anki"
        anki_dir.mkdir(parents=True, exist_ok=True)
        _atomic_write_text(anki_dir / f"deck_{deck_id}.jsonl", "".join(lines))
        decks_path = anki_dir / "decks.json"
        decks = json.loads(decks_path.read_text("utf-8")) if decks_path.exists() else []
        today = int(time.time() // 86400)
        due = sum(1 for c in cards if c["due"] > 0 and c["due"] <= today)
        new_cnt = sum(1 for c in cards if c["due"] == 0)
        entry = {"id": deck_id, "name": deck_name, "total": len(cards), "due": due, "newCount": new_cnt}
        decks = [d for d in decks if d.get("id") != deck_id] + [entry]
        _atomic_write_text(decks_path, json.dumps(decks))
        return

    # Chunk into <=14KB segments so ESP32-C3 RAM stays comfortable
    chunks = []
    cur = ""
    for ln in lines:
        if cur and len(cur.encode("utf-8")) + len(ln.encode("utf-8")) > 14000:
            chunks.append(cur)
            cur = ""
        cur += ln
    if cur:
        chunks.append(cur)

    for idx, chunk in enumerate(chunks):
        q = urllib.parse.urlencode(
            {
                "id": deck_id,
                "name": deck_name,
                "append": "0" if idx == 0 else "1",
                "finalize": "1" if idx == len(chunks) - 1 else "0",
            }
        )
        http_req(host, f"/api/anki/deck?{q}", "POST", chunk.encode("utf-8"), "application/x-ndjson")


def sync_clock_to_x3(host: str):
    # tm_gmtoff reflects the active DST/standard local offset accurately year-round.
    offset_min = int(time.localtime().tm_gmtoff) // 60
    payload = json.dumps({"epoch": int(time.time()), "utcOffsetMin": offset_min}).encode("utf-8")
    try:
        http_req(host, "/api/time", "POST", payload)
    except Exception:
        pass


def main():
    parser = argparse.ArgumentParser(description="2-way AnkiConnect <-> CrossInk X3 sync")
    parser.add_argument("--host", default="http://192.168.4.1", help="X3 Web URL (default: http://192.168.4.1)")
    parser.add_argument("--sd", type=Path, default=None, help="Sync directly to mounted SD card path instead of Wi-Fi")
    parser.add_argument("--deck", default=None, help="Sync only this deck name (default: all non-empty decks)")
    parser.add_argument("--max-cards", type=int, default=400, help="Max due+new cards per deck to push to X3")
    parser.add_argument("--no-ankiweb", action="store_true", help="Skip triggering AnkiWeb cloud sync")
    args = parser.parse_args()

    host = None if args.sd else args.host
    print("1/4 Connecting to Anki Desktop (AnkiConnect)...")
    ver = anki_invoke("version")
    print(f"    AnkiConnect v{ver} ready.")

    if not args.no_ankiweb:
        print("    Pulling latest AnkiWeb changes (from iPhone AnkiMobile)...")
        try:
            anki_invoke("sync")
        except Exception as exc:
            print(f"    Note: AnkiWeb pre-sync skipped ({exc})")

    print("2/4 Pushing X3 offline reviews back to Anki Desktop...")
    reviews = pull_reviews_from_x3(host, args.sd)
    answered = []
    for r in reviews:
        cid = int(r.get("cid") or 0)
        rating = int(r.get("rating") or 0)
        if cid > 0 and 1 <= rating <= 4:
            answered.append({"cardId": cid, "ease": rating})

    if answered:
        results = anki_invoke("answerCards", {"answers": answered})
        all_ok = isinstance(results, list) and len(results) == len(answered) and all(bool(x) for x in results)
        if all_ok:
            clear_reviews_on_x3(host, args.sd)
            print(f"    Applied {len(answered)} X3 reviews to Anki Desktop and cleared X3 review log.")
        else:
            ok_cnt = sum(1 for x in (results or []) if x) if isinstance(results, list) else 0
            print(
                f"    WARNING: Only {ok_cnt}/{len(answered)} reviews accepted by AnkiConnect; "
                "keeping X3 review log intact."
            )
    else:
        print("    No pending Anki-linked reviews on X3.")

    if not args.no_ankiweb and answered:
        print("    Syncing updated reviews to AnkiWeb (for iPhone AnkiMobile)...")
        try:
            anki_invoke("sync")
        except Exception as exc:
            print(f"    Note: AnkiWeb post-sync skipped ({exc})")

    print("3/4 Exporting decks from Anki Desktop -> X3...")
    all_decks = [args.deck] if args.deck else anki_invoke("deckNames")
    today_epoch_day = int(time.time() // 86400)
    synced_decks = 0

    for dname in all_decks:
        card_ids = anki_invoke("findCards", {"query": f'deck:"{dname}" (is:due OR is:new) -is:suspended'})
        if not card_ids:
            continue
        card_ids = card_ids[: args.max_cards]
        infos = anki_invoke("cardsInfo", {"cards": card_ids})
        cards = []
        for idx, info in enumerate(infos, start=1):
            fields = info.get("fields") or {}
            field_vals = [v.get("value", "") for v in fields.values()]
            front = clean_html(field_vals[0] if len(field_vals) > 0 else info.get("question", ""))
            back = clean_html(field_vals[1] if len(field_vals) > 1 else info.get("answer", ""))
            if not front:
                continue
            ivl = max(0, int(info.get("interval") or 0))
            reps = max(0, int(info.get("reps") or 0))
            lapses = max(0, int(info.get("lapses") or 0))
            factor = int(info.get("factor") or 2500)
            ease = min(350, max(130, round(factor / 10))) if factor >= 1300 else 250
            due = 0 if reps == 0 and ivl == 0 else today_epoch_day
            cards.append(
                {
                    "id": idx,
                    "cid": int(info.get("cardId") or 0),
                    "f": front,
                    "b": back,
                    "due": due,
                    "ivl": min(3650, ivl),
                    "ease": ease,
                    "reps": reps,
                    "lapses": lapses,
                }
            )
        if not cards:
            continue
        did = sanitize_deck_id(dname)
        upload_deck_to_x3(host, args.sd, did, dname, cards)
        print(f"    Synced '{dname}': {len(cards)} due/new cards -> deck_{did}.jsonl")
        synced_decks += 1

    if host:
        print("4/4 Syncing Mac clock to X3...")
        sync_clock_to_x3(host)
    print(f"Done! Synced {synced_decks} deck(s).")


if __name__ == "__main__":
    try:
        main()
    except Exception as e:
        print(f"ERROR: {e}", file=sys.stderr)
        sys.exit(1)
