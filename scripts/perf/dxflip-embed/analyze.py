#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Summarize the dxflip_embed probe logs.

The application writes one CSV with the initialization facts and one line per
frame. PresentMon writes one row per Present with QPC timestamps. This script
prints the facts and numbers the probe report uses.
"""

import csv
import statistics
import sys
from pathlib import Path

REFRESH_MS = 1000.0 / 60.0


def percentile(values, fraction):
    if not values:
        return None
    ordered = sorted(values)
    index = min(len(ordered) - 1, max(0, round(fraction * (len(ordered) - 1))))
    return ordered[index]


def fmt(value, digits=2):
    if value is None:
        return "NA"
    return f"{value:.{digits}f}"


def read_app(path):
    init = {}
    frames = []
    bursts = []
    measure = None
    end = None
    with open(path, newline="", encoding="utf-8") as handle:
        for row in csv.reader(handle):
            if not row:
                continue
            if row[0] == "init":
                init[row[1]] = row[2] if len(row) > 2 else ""
            elif row[0] == "frame":
                frames.append({
                    "index": int(row[1]),
                    "burst": int(row[2]),
                    "qpc": int(row[4]),
                    "wait": int(row[5]),
                    "lock": int(row[6]),
                    "draw": int(row[7]),
                    "unlock": int(row[8]),
                    "copy": int(row[9]),
                    "present": int(row[10]),
                })
            elif row[0] == "measure" and row[1] == "start":
                measure = int(row[3])
            elif row[0] == "measure" and row[1] == "end":
                end = int(row[2])
            elif row[0] == "burst" and row[1] == "start":
                bursts.append(int(row[3]))
            elif row[0] == "layout":
                init.setdefault("layout", []).append(",".join(row[1:]))
    return init, frames, measure, end, bursts


def read_presentmon(path):
    rows = []
    with open(path, newline="", encoding="utf-8-sig") as handle:
        for row in csv.DictReader(handle):
            value = row.get("CPUStartQPC")
            if value in (None, "", "NA"):
                continue
            try:
                qpc = int(value)
            except (KeyError, ValueError):
                continue
            rows.append({
                "qpc": qpc,
                "mode": row.get("PresentMode", ""),
                "sync": row.get("SyncInterval", ""),
                "flags": row.get("PresentFlags", ""),
                "between": float(row["MsBetweenPresents"])
                if row.get("MsBetweenPresents") not in (None, "", "NA") else None,
                "display": float(row["MsBetweenDisplayChange"])
                if row.get("MsBetweenDisplayChange") not in (None, "", "NA") else None,
                "until": float(row["MsUntilDisplayed"])
                if row.get("MsUntilDisplayed") not in (None, "", "NA") else None,
            })
    rows.sort(key=lambda row: row["qpc"])
    return rows


def phase_summary(frames, key):
    values = [frame[key] / 1000.0 for frame in frames]
    return {
        "p50": percentile(values, 0.50),
        "p90": percentile(values, 0.90),
        "p99": percentile(values, 0.99),
        "max": max(values) if values else None,
        "over5": sum(1 for value in values if value > 5.0),
        "over15": sum(1 for value in values if value > 15.0),
        "n": len(values),
    }


def measure_window(rows, start, end, frequency):
    lower = start - frequency // 100
    upper = end + frequency // 100
    return [row for row in rows if lower <= row["qpc"] <= upper]


def gap_rows(rows, threshold_ms):
    gaps = []
    for previous, current in zip(rows, rows[1:]):
        delta = (current["qpc"] - previous["qpc"]) / 10000.0
        if delta >= threshold_ms:
            gaps.append((delta, current))
    return gaps


def main(directory):
    directory = Path(directory)
    frequency = 10000000
    results = {}
    for name in ("flip1", "flip0", "wgl", "idle-flip1", "idle-wgl"):
        init, frames, start, end, bursts = read_app(directory / f"{name}-app.csv")
        if start is None or end is None or not frames:
            print(f"{name}: incomplete")
            continue
        frequency = int(init.get("qpc_frequency", frequency))
        duration = (end - start) / frequency
        rows = measure_window(read_presentmon(directory / f"{name}-presentmon.csv"), start, end, frequency)
        modes = {}
        for row in rows:
            modes[row["mode"]] = modes.get(row["mode"], 0) + 1
        pm_span = (rows[-1]["qpc"] - rows[0]["qpc"]) / frequency if len(rows) > 1 else 0.0
        refresh_cycles = pm_span * 1000.0 / REFRESH_MS
        displayed = [row for row in rows if row["display"] is not None]
        until = [row["until"] for row in rows if row["until"] is not None]
        summary = {
            "duration_s": duration,
            "pm_span_s": pm_span,
            "frames": len(frames),
            "fps": len(frames) / duration,
            "presents": len(rows),
            "presents_per_s": len(rows) / pm_span if pm_span else None,
            "presents_per_refresh": len(rows) / refresh_cycles if refresh_cycles else None,
            "display_changes": len(displayed),
            "dropped_share": (len(rows) - len(displayed)) / len(rows) if rows else None,
            "missed_refresh_share": max(0.0, 1.0 - len(displayed) / refresh_cycles) if refresh_cycles else None,
            "modes": modes,
            "until_p50": percentile(until, 0.50),
            "until_p95": percentile(until, 0.95),
            "between_p50": percentile([r["between"] for r in rows if r["between"] is not None], 0.50),
            "phases": {key: phase_summary(frames, key)
                       for key in ("wait", "lock", "draw", "unlock", "copy", "present")},
        }
        results[name] = summary

    print("== measurement summary")
    for name, summary in results.items():
        print(f"\n[{name}] duration {summary['duration_s']:.2f} s, "
              f"PresentMon span {summary['pm_span_s']:.2f} s, frames {summary['frames']}")
        print(f"  presents {summary['presents']}, {summary['presents_per_s']:.1f}/s, "
              f"{summary['presents_per_refresh']:.2f} per refresh")
        print(f"  display changes {summary['display_changes']}, dropped share "
              f"{fmt(summary['dropped_share'] * 100, 2)} %, missed refresh share "
              f"{fmt(summary['missed_refresh_share'] * 100, 2)} %")
        print(f"  modes {summary['modes']}")
        print(f"  MsUntilDisplayed P50 {fmt(summary['until_p50'])} P95 {fmt(summary['until_p95'])} ms, "
              f"MsBetweenPresents P50 {fmt(summary['between_p50'])} ms")
        for phase, values in summary["phases"].items():
            print(f"  {phase:8s} P50 {fmt(values['p50'], 3)} P90 {fmt(values['p90'], 3)} "
                  f"P99 {fmt(values['p99'], 3)} max {fmt(values['max'], 3)} ms "
                  f">5ms {values['over5']} >15ms {values['over15']} (n={values['n']})")

    print("\n== idle gaps")
    for name in ("idle-flip1", "idle-wgl"):
        init, frames, start, end, burst_starts = read_app(directory / f"{name}-app.csv")
        rows = measure_window(read_presentmon(directory / f"{name}-presentmon.csv"), start, end, frequency)
        gaps = gap_rows(rows, 500.0)
        print(f"\n[{name}] presents {len(rows)}, {len(gaps)} gaps over 500 ms")
        first_misses = []
        display_times = []
        for index, (gap_ms, first) in enumerate(gaps, 1):
            position = rows.index(first)
            window = rows[position:position + 5]
            misses = sum(1 for row in window if row["display"] is None)
            visible = [row for row in window if row["display"] is not None]
            first_until = window[0]["until"]
            first_misses.append(misses)
            if visible:
                display_times.append(visible[0]["until"])
            print(f"  gap {index:2d}: {gap_ms:7.1f} ms idle, first 5 presents miss {misses}, "
                  f"first MsUntilDisplayed {fmt(first_until)}")
        print(f"  first-five misses total {sum(first_misses)}, max {max(first_misses) if first_misses else 0}")
        print(f"  first displayed MsUntilDisplayed P50 {fmt(percentile(display_times, 0.5))} "
              f"P95 {fmt(percentile(display_times, 0.95))}")

    print("\n== layout")
    for name in ("flip1", "flip0", "wgl"):
        init, frames, start, end, bursts = read_app(directory / f"{name}-layout-app.csv")
        for line in init.get("layout", []):
            print(f"[{name}] {line}")


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else ".")
