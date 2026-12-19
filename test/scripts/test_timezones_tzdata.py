#!/usr/bin/env python3
"""Verify src/util/Timezones.cpp POSIX TZ rules against system IANA tzdata.

Checks every named city entry in Timezones.cpp by comparing the TZif POSIX
footer (or winter/summer UTC offsets in the next calendar year) against the
firmware table's `posixTz` and `stdOffsetQ`.
"""

import datetime
import os
import re
import sys
import time
from pathlib import Path
from zoneinfo import ZoneInfo

REPO_ROOT = Path(__file__).resolve().parents[2]
TIMEZONES_CPP = REPO_ROOT / "src" / "util" / "Timezones.cpp"

# Mapping from each named entry in Timezones.cpp to representative IANA zones
# for every city listed in the label.
LABEL_TO_IANA = {
    "Midway": ["Pacific/Midway"],
    "Honolulu": ["Pacific/Honolulu"],
    "Anchorage": ["America/Anchorage"],
    "Los Angeles": ["America/Los_Angeles"],
    "Denver": ["America/Denver"],
    "Phoenix": ["America/Phoenix"],
    "Chicago": ["America/Chicago"],
    "Mexico City": ["America/Mexico_City"],
    "New York / Toronto": ["America/New_York", "America/Toronto"],
    "Bogota / Lima": ["America/Bogota", "America/Lima"],
    "Halifax": ["America/Halifax"],
    "Caracas / La Paz": ["America/Caracas", "America/La_Paz"],
    "Santiago": ["America/Santiago"],
    "St. John's": ["America/St_Johns"],
    "Buenos Aires / Montevideo": ["America/Argentina/Buenos_Aires", "America/Montevideo"],
    "Sao Paulo": ["America/Sao_Paulo"],
    "Azores": ["Atlantic/Azores"],
    "UTC": ["UTC"],
    "London / Dublin / Lisbon": ["Europe/London", "Europe/Dublin", "Europe/Lisbon"],
    "Berlin / Paris / Madrid / Rome": ["Europe/Berlin", "Europe/Paris", "Europe/Madrid", "Europe/Rome"],
    "Lagos / Algiers": ["Africa/Lagos", "Africa/Algiers"],
    "Athens / Helsinki / Kyiv": ["Europe/Athens", "Europe/Helsinki", "Europe/Kyiv"],
    "Cairo": ["Africa/Cairo"],
    "Jerusalem": ["Asia/Jerusalem"],
    "Johannesburg": ["Africa/Johannesburg"],
    "Moscow / Istanbul / Riyadh": ["Europe/Moscow", "Europe/Istanbul", "Asia/Riyadh"],
    "Nairobi": ["Africa/Nairobi"],
    "Tehran": ["Asia/Tehran"],
    "Dubai / Tbilisi": ["Asia/Dubai", "Asia/Tbilisi"],
    "Kabul": ["Asia/Kabul"],
    "Karachi / Tashkent / Almaty": ["Asia/Karachi", "Asia/Tashkent", "Asia/Almaty"],
    "India / Colombo": ["Asia/Kolkata", "Asia/Colombo"],
    "Kathmandu": ["Asia/Kathmandu"],
    "Dhaka": ["Asia/Dhaka"],
    "Yangon": ["Asia/Yangon"],
    "Bangkok / Jakarta / Hanoi": ["Asia/Bangkok", "Asia/Jakarta", "Asia/Ho_Chi_Minh"],
    "China / Hong Kong / Taipei": ["Asia/Shanghai", "Asia/Hong_Kong", "Asia/Taipei"],
    "Singapore / Manila / Kuala Lumpur": ["Asia/Singapore", "Asia/Manila", "Asia/Kuala_Lumpur"],
    "Perth": ["Australia/Perth"],
    "Tokyo / Seoul": ["Asia/Tokyo", "Asia/Seoul"],
    "Darwin": ["Australia/Darwin"],
    "Adelaide": ["Australia/Adelaide"],
    "Brisbane / Guam": ["Australia/Brisbane", "Pacific/Guam"],
    "Sydney / Melbourne": ["Australia/Sydney", "Australia/Melbourne"],
    "Honiara / Noumea": ["Pacific/Guadalcanal", "Pacific/Noumea"],
    "Auckland": ["Pacific/Auckland"],
    "Fiji": ["Pacific/Fiji"],
    "Nuku'alofa": ["Pacific/Tongatapu"],
    "Kiritimati": ["Pacific/Kiritimati"],
    "Vancouver": ["America/Vancouver"],
    "Edmonton": ["America/Edmonton"],
    "Winnipeg": ["America/Winnipeg"],
}

ENTRY_RE = re.compile(r'\{\s*"([^"]+)"\s*,\s*"([^"]+)"\s*,\s*(-?\d+)\s*\}')


def posix_utc_offset_minutes(posix_tz: str, epoch: int) -> int:
    prev = os.environ.get("TZ")
    try:
        os.environ["TZ"] = posix_tz
        time.tzset()
        lt = time.localtime(epoch)
        return lt.tm_gmtoff // 60
    finally:
        if prev is None:
            os.environ.pop("TZ", None)
        else:
            os.environ["TZ"] = prev
        time.tzset()


def main() -> int:
    src = TIMEZONES_CPP.read_text(encoding="utf-8")
    entries = [(m.group(1), m.group(2), int(m.group(3))) for m in ENTRY_RE.finditer(src)]
    if not entries:
        print("FAIL: could not parse TABLE entries from Timezones.cpp", file=sys.stderr)
        return 1

    # Use 2027 samples so late-2026 permanent-DST transitions (BC/AB/MB) are active.
    jan_utc = datetime.datetime(2027, 1, 15, 12, 0, tzinfo=datetime.timezone.utc)
    jul_utc = datetime.datetime(2027, 7, 15, 12, 0, tzinfo=datetime.timezone.utc)
    jan_epoch = int(jan_utc.timestamp())
    jul_epoch = int(jul_utc.timestamp())

    errors = []
    named_count = 0
    for name, posix_tz, std_offset_q in entries:
        if name.startswith("UTC+") or name.startswith("UTC-"):
            continue
        named_count += 1
        iana_list = LABEL_TO_IANA.get(name)
        if not iana_list:
            errors.append(f"Unmapped named zone {name!r} in test_timezones_tzdata.py")
            continue

        fw_jan = posix_utc_offset_minutes(posix_tz, jan_epoch)
        fw_jul = posix_utc_offset_minutes(posix_tz, jul_epoch)
        expected_std_min = std_offset_q * 15
        if min(fw_jan, fw_jul) != expected_std_min:
            errors.append(
                f"{name!r}: stdOffsetQ={std_offset_q} ({expected_std_min}m) != min(jan={fw_jan}m, jul={fw_jul}m)"
            )

        for iana in iana_list:
            zi = ZoneInfo(iana)
            tz_jan = int(jan_utc.astimezone(zi).utcoffset().total_seconds()) // 60
            tz_jul = int(jul_utc.astimezone(zi).utcoffset().total_seconds()) // 60
            if (fw_jan, fw_jul) != (tz_jan, tz_jul):
                errors.append(
                    f"{name!r} ({posix_tz}) vs {iana}: firmware (jan={fw_jan}m, jul={fw_jul}m) "
                    f"!= tzdata (jan={tz_jan}m, jul={tz_jul}m)"
                )

    if errors:
        for e in errors:
            print(f"FAIL: {e}", file=sys.stderr)
        return 1

    print(f"PASS: verified {named_count} named timezone entries against system tzdata")
    return 0


if __name__ == "__main__":
    sys.exit(main())
