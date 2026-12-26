#!/usr/bin/env python3
"""Analyze CrossDeck on-device [UIBENCH] serial frame timing logs.

Usage:
  # Capture serial logs while navigating the UI with Efficient Mode OFF, then ON:
  pio device monitor | tee uibench.log

  # Compare Standard (eff=0) vs Efficient (eff=1) per screen:
  python3 scripts/analyze_uibench.py uibench.log
"""

import argparse
import re
import statistics
import sys
from collections import defaultdict

UIBENCH_RE = re.compile(
    r"UIBENCH.*?"
    r"screen=(?P<screen>\S+)\s+"
    r"eff=(?P<eff>[01])\s+"
    r"mode=(?P<mode>\S+)\s+"
    r"(?:tiles=(?P<tiles>\d+)\s+)?"
    r"draw_us=(?P<draw_us>\d+)\s+"
    r"epd_ms=(?P<epd_ms>\d+)\s+"
    r"total_ms=(?P<total_ms>\d+)"
)


def parse_lines(lines):
    records = []
    for line in lines:
        m = UIBENCH_RE.search(line)
        if not m:
            continue
        records.append(
            {
                "screen": m.group("screen"),
                "eff": int(m.group("eff")),
                "mode": m.group("mode"),
                "draw_us": int(m.group("draw_us")),
                "epd_ms": int(m.group("epd_ms")),
                "total_ms": int(m.group("total_ms")),
            }
        )
    return records


def summarize_group(recs):
    draws = [r["draw_us"] for r in recs]
    epds = [r["epd_ms"] for r in recs]
    totals = [r["total_ms"] for r in recs]
    modes = defaultdict(int)
    for r in recs:
        modes[r["mode"]] += 1
    return {
        "n": len(recs),
        "draw_med_us": statistics.median(draws),
        "draw_mean_us": statistics.mean(draws),
        "epd_med_ms": statistics.median(epds),
        "total_med_ms": statistics.median(totals),
        "total_mean_ms": statistics.mean(totals),
        "modes": dict(modes),
    }


def format_modes(modes):
    order = ("ULTRA", "FAST", "HALF", "FULL")
    parts = [f"{k}:{modes[k]}" for k in order if modes.get(k, 0) > 0]
    for k, v in sorted(modes.items()):
        if k not in order and v > 0:
            parts.append(f"{k}:{v}")
    return ",".join(parts) or "-"


def format_report(records):
    if not records:
        return "No [UIBENCH] log lines found.\n"

    by_screen = defaultdict(lambda: {0: [], 1: []})
    all_by_eff = {0: [], 1: []}
    for r in records:
        by_screen[r["screen"]][r["eff"]].append(r)
        all_by_eff[r["eff"]].append(r)

    lines = []
    lines.append("=== CrossDeck On-Device [UIBENCH] Summary (Standard eff=0 vs Efficient eff=1) ===")
    lines.append(
        f"{'Screen':<18} | {'Mode':<4} | {'N':>4} | {'Draw med':>10} | {'EPD med':>9} | {'Total med':>10} | {'Refreshes':<18}"
    )
    lines.append("-" * 92)

    for screen in sorted(by_screen.keys()):
        for eff in (0, 1):
            grp = by_screen[screen][eff]
            if not grp:
                continue
            s = summarize_group(grp)
            label = "EFF" if eff else "STD"
            lines.append(
                f"{screen:<18} | {label:<4} | {s['n']:>4d} | "
                f"{s['draw_med_us']/1000.0:>7.2f} ms | {s['epd_med_ms']:>6.1f} ms | "
                f"{s['total_med_ms']:>7.1f} ms | {format_modes(s['modes']):<18}"
            )
        if by_screen[screen][0] and by_screen[screen][1]:
            s0 = summarize_group(by_screen[screen][0])
            s1 = summarize_group(by_screen[screen][1])
            draw_delta = (1.0 - s1["draw_med_us"] / s0["draw_med_us"]) * 100.0 if s0["draw_med_us"] > 0 else 0.0
            tot_delta = (1.0 - s1["total_med_ms"] / s0["total_med_ms"]) * 100.0 if s0["total_med_ms"] > 0 else 0.0
            lines.append(
                f"{'  -> delta':<18} | {'':<4} | {'':>4} | {draw_delta:>+8.1f}%  | {'':>9} | {tot_delta:>+8.1f}%  |"
            )
        lines.append("-" * 92)

    if all_by_eff[0] and all_by_eff[1]:
        s0 = summarize_group(all_by_eff[0])
        s1 = summarize_group(all_by_eff[1])
        draw_delta = (1.0 - s1["draw_med_us"] / s0["draw_med_us"]) * 100.0 if s0["draw_med_us"] > 0 else 0.0
        tot_delta = (1.0 - s1["total_med_ms"] / s0["total_med_ms"]) * 100.0 if s0["total_med_ms"] > 0 else 0.0
        lines.append(
            f"OVERALL STD (n={s0['n']}): draw_med={s0['draw_med_us']/1000.0:.2f}ms  "
            f"epd_med={s0['epd_med_ms']:.1f}ms  total_med={s0['total_med_ms']:.1f}ms  ({format_modes(s0['modes'])})"
        )
        lines.append(
            f"OVERALL EFF (n={s1['n']}): draw_med={s1['draw_med_us']/1000.0:.2f}ms  "
            f"epd_med={s1['epd_med_ms']:.1f}ms  total_med={s1['total_med_ms']:.1f}ms  ({format_modes(s1['modes'])})"
        )
        lines.append(f"OVERALL DELTA: draw {draw_delta:+.1f}%, total frame latency {tot_delta:+.1f}%")

    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description="Analyze CrossDeck [UIBENCH] serial frame logs.")
    parser.add_argument("logfile", nargs="?", default="-", help="Serial log file path (default: stdin)")
    args = parser.parse_args()

    if args.logfile == "-":
        lines = sys.stdin.readlines()
    else:
        with open(args.logfile, "r", encoding="utf-8", errors="replace") as f:
            lines = f.readlines()

    records = parse_lines(lines)
    sys.stdout.write(format_report(records))
    return 0 if records else 1


if __name__ == "__main__":
    raise SystemExit(main())
