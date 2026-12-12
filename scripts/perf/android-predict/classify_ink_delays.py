#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Classify the slow ink samples of latency.sh runs by the section that waits.

The ink sample of analyze_latency.py runs from the kernel input time to the
display present time, for the frames that pick up a new projection update.
Frames that repeated an earlier projection update are excluded from the
sample set; this script keeps only the classified ones and reports the
excluded count. Each sample is split into the sections used by the Android
latency result:

- input: input_to_delivery
- stroke: delivery_to_stroke
- projection: stroke_to_projection + projection_to_paint
- draw: paint_to_swap
- swap: swap_to_latch
- display: latch_to_present

The six sections add up to input_to_present. For every sample above the 90th
percentile of its run, the script reports the section whose excess over the
run's median section is largest. It also reports the sample's position in the
stroke (start, first brush draw, middle) and whether the swap queued behind an
earlier swap in the same display period.

Usage: classify_ink_delays.py RUN_DIR [RUN_DIR ...] [--json OUT]
       [--include-warmup] [--include-excluded] [--percentile 90]
"""

import argparse
import collections
import json
import os
import statistics
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PEN_LATENCY = os.path.normpath(os.path.join(HERE, "..", "pen-latency"))
sys.path.insert(0, HERE)
sys.path.insert(0, PEN_LATENCY)

import analyze  # noqa: E402
import analyze_latency  # noqa: E402

SECTIONS = ("input", "stroke", "projection", "draw", "swap", "display")
SECTION_LINKS = {
    "input": ("input_to_delivery",),
    "stroke": ("delivery_to_stroke",),
    "projection": ("stroke_to_projection", "projection_to_paint"),
    "draw": ("paint_to_swap",),
    "swap": ("swap_to_latch",),
    "display": ("latch_to_present",),
}
POSITIONS = ("stroke_start", "brush_first", "middle")


def section_values(values):
    """Return the six sections of one sample, or None when a link is absent."""
    sections = {}
    for name in SECTIONS:
        parts = [values.get(link) for link in SECTION_LINKS[name]]
        if any(part is None for part in parts):
            return None
        sections[name] = sum(parts)
    total = values.get("input_to_present")
    if total is None or abs(sum(sections.values()) - total) > 0.01:
        return None
    return sections


def section_medians(samples):
    totals = collections.defaultdict(list)
    for sample in samples:
        sections = section_values(sample["values"])
        if sections is None:
            continue
        for name in SECTIONS:
            totals[name].append(sections[name])
    return {name: statistics.median(values) if values else 0.0
            for name, values in totals.items()}


def position_labels(run, samples):
    """Return one position label per sample, in sample order.

    The first presented frame of a stroke is stroke_start. The first frame
    whose paint begins after the stroke's first stroke_dab is brush_first.
    Every other frame is middle.
    """
    spans = analyze_latency.contact_spans(run["events"])
    dab_times = run["times"].get("stroke_dab", [])
    first_dab = {}
    for index, (start, end) in enumerate(spans):
        dabs = [time for time in dab_times if start <= time < end]
        first_dab[index] = dabs[0] if dabs else None

    labels = ["middle"] * len(samples)
    groups = collections.defaultdict(list)
    for index, sample in enumerate(samples):
        groups[sample["stroke_index"]].append(index)

    for stroke, indexes in groups.items():
        labels[indexes[0]] = "stroke_start"
        dab = first_dab.get(stroke)
        if dab is None:
            continue
        for sample_index in indexes:
            if samples[sample_index]["paint_begin"] >= dab:
                if labels[sample_index] == "middle":
                    labels[sample_index] = "brush_first"
                break
    return labels


def queue_flags(run):
    """Return ({swap_time: flags}, display_period_ms).

    A swap is queued when another app swap falls inside 0.75 display periods.
    A swap later than the platform's requested present time is reported as
    late; it is a separate flag because every slow ink frame in the current
    measurements misses its requested target.
    """
    presents = sorted(record["present_ns"] for record in run["presents"].values())
    intervals = [(b - a) / 1e6 for a, b in zip(presents, presents[1:])]
    period = statistics.median(intervals) if intervals else 0.0
    swaps = sorted(entry[0] for entry in run["frame_swaps"])
    swap_to_frame = {time: frame_id
                     for frame_id, time in run["swaps_by_frame"].items()}
    requested = run["frame_times"]["android_requested_present"]

    flags = {}
    for index, swap in enumerate(swaps):
        close = False
        if period:
            if index > 0 and swap - swaps[index - 1] < 0.75 * period:
                close = True
            if index + 1 < len(swaps) and swaps[index + 1] - swap < 0.75 * period:
                close = True
        target = requested.get(swap_to_frame.get(swap), 0)
        late = bool(target and swap > target)
        flags[swap] = {"queued": close, "close": close, "late": late,
                       "requested": target}
    return flags, period


def classify_run(run, fraction=0.90):
    samples, unmatched, excluded = analyze_latency.ink_frame_samples(run)
    samples = [sample for sample in samples if sample["new_projection"]]
    complete = [sample for sample in samples
                if section_values(sample["values"]) is not None]
    totals = [sample["values"]["input_to_present"] for sample in complete]
    threshold = analyze.percentile(totals, fraction) if totals else 0.0
    medians = section_medians(complete)
    labels = position_labels(run, samples)
    flags, period = queue_flags(run)
    spans = analyze_latency.contact_spans(run["events"])
    ink_entries = run["events"].get("android_ink_input", [])
    ink_times = run["times"].get("android_ink_input", [])

    outliers = []
    for index, sample in enumerate(samples):
        if section_values(sample["values"]) is None:
            continue
        value = sample["values"]["input_to_present"]
        if value <= threshold:
            continue
        sections = section_values(sample["values"])
        excess = {name: sections[name] - medians[name] for name in SECTIONS}
        dominant = max(SECTIONS, key=lambda name: (excess[name], sections[name]))
        queue = flags.get(sample["swap"], {"queued": False, "close": False,
                                           "late": False, "requested": 0})
        paint_input = analyze_latency.entry_before(
            ink_entries, ink_times, sample["paint_begin"])
        paint_input_to_present = None
        paint_input_to_paint = None
        if paint_input is not None:
            paint_input_to_present = (sample["present"]["present_ns"]
                                      - paint_input[3]) / 1e6
            paint_input_to_paint = (sample["paint_begin"] - paint_input[3]) / 1e6
        stroke_begin = spans[sample["stroke_index"]][0]
        outliers.append({
            "run": run["name"],
            "frame_id": sample["frame_id"],
            "stroke_index": sample["stroke_index"],
            "position": labels[index],
            "input_to_present": value,
            "threshold": threshold,
            "sections": sections,
            "excess": excess,
            "dominant": dominant,
            "queued": queue["queued"],
            "close_swap": queue["close"],
            "late_swap": queue["late"],
            "paint_begin": sample["paint_begin"],
            "update": sample["update"],
            "job": sample["job"],
            "delivery": sample["delivery"],
            "kernel_ns": sample["kernel_ns"],
            "stroke_relative_ms": (sample["paint_begin"] - stroke_begin) / 1e6,
            "paint_input_to_present": paint_input_to_present,
            "paint_input_to_paint": paint_input_to_paint,
            "swap": sample["swap"],
            "present_ns": sample["present"]["present_ns"],
            "values": sample["values"],
        })

    return {
        "name": run["name"],
        "samples": len(complete),
        "unmatched": unmatched,
        "excluded": excluded,
        "threshold": threshold,
        "p50": analyze.percentile(totals, 0.50) if totals else 0.0,
        "p95": analyze.percentile(totals, 0.95) if totals else 0.0,
        "display_period_ms": period,
        "medians": medians,
        "strokes": stroke_activity(run, spans, outliers),
        "outliers": outliers,
    }


def stroke_activity(run, spans, outliers):
    """Return the projection and paint activity of each contact stroke."""
    projections = run["times"].get("projection_update", [])
    paints = run["times"].get("stroke_paint", [])
    dirty = run["times"].get("stroke_dirty_issued", [])
    strokes = []
    for index, (start, end) in enumerate(spans):
        stroke_projections = [time for time in projections if start <= time < end]
        stroke_paints = [time for time in paints if start <= time < end]
        stroke_dirty = [time for time in dirty if start <= time < end]
        slow = [entry for entry in outliers if entry["stroke_index"] == index]
        strokes.append({
            "index": index,
            "duration_ms": (end - start) / 1e6,
            "projections": len(stroke_projections),
            "last_projection_ms": ((stroke_projections[-1] - start) / 1e6
                                   if stroke_projections else None),
            "last_paint_ms": ((stroke_paints[-1] - start) / 1e6
                              if stroke_paints else None),
            "last_dirty_ms": ((stroke_dirty[-1] - start) / 1e6
                              if stroke_dirty else None),
            "slow": len(slow),
            "slow_first_ms": (min(entry["stroke_relative_ms"] for entry in slow)
                              if slow else None),
            "slow_last_ms": (max(entry["stroke_relative_ms"] for entry in slow)
                             if slow else None),
        })
    return strokes


def count_field(entries, key):
    counts = collections.Counter(entry[key] for entry in entries)
    return {name: counts.get(name, 0) for name in sorted(counts)}


def cross_table(entries, row_key, column_key, rows, columns):
    table = {row: {column: 0 for column in columns} for row in rows}
    for entry in entries:
        table[entry[row_key]][entry[column_key]] += 1
    return table


def print_report(results, fraction):
    percent = int(round(fraction * 100))
    print("## per-run ink samples")
    print("   %-8s %5s %8s %8s %8s %8s %5s" % (
        "run", "n", "p50", "p%d" % percent, "p95", "slow", "excl"))
    for result in results:
        print("   %-8s %5d %8.2f %8.2f %8.2f %8d %5d" % (
            result["name"], result["samples"], result["p50"],
            result["threshold"], result["p95"], len(result["outliers"]),
            result["excluded"]))

    entries = [entry for result in results for entry in result["outliers"]]
    print("## pooled samples above P%d: %d" % (percent, len(entries)))
    if not entries:
        return
    for name in SECTIONS:
        described = analyze.describe([entry["sections"][name] for entry in entries])
        print("   section %-10s %s" % (name, analyze.format_stat(described)))
    split = analyze.describe([entry["values"]["stroke_to_projection"] for entry in entries])
    print("   stroke_to_projection    %s" % analyze.format_stat(split))
    split = analyze.describe([entry["values"]["projection_to_paint"] for entry in entries])
    print("   projection_to_paint     %s" % analyze.format_stat(split))
    alt = [entry["paint_input_to_present"] for entry in entries
           if entry["paint_input_to_present"] is not None]
    print("   latest input->present   %s" % analyze.format_stat(analyze.describe(alt)))
    relative = [entry["stroke_relative_ms"] for entry in entries]
    print("   stroke-relative ms      %s" % analyze.format_stat(analyze.describe(relative)))
    print("   dominant  %s" % count_field(entries, "dominant"))
    print("   position  %s" % count_field(entries, "position"))
    print("   queue     queued=%d isolated=%d close=%d late=%d" % (
        sum(1 for entry in entries if entry["queued"]),
        sum(1 for entry in entries if not entry["queued"]),
        sum(1 for entry in entries if entry["close_swap"]),
        sum(1 for entry in entries if entry["late_swap"])))

    table = cross_table(entries, "position", "dominant", POSITIONS, SECTIONS)
    print("## position x dominant")
    print("   %-12s %s" % ("position", " ".join("%9s" % name for name in SECTIONS)))
    for position in POSITIONS:
        print("   %-12s %s" % (
            position, " ".join("%9d" % table[position][name] for name in SECTIONS)))

    table = cross_table(entries, "dominant", "queued", SECTIONS, (True, False))
    print("## dominant x queued")
    print("   %-12s %8s %8s" % ("dominant", "queued", "isolated"))
    for name in SECTIONS:
        print("   %-12s %8d %8d" % (name, table[name][True], table[name][False]))


def print_strokes(results):
    print("## projection activity per stroke")
    print("   %-8s %6s %8s %4s %8s %8s %8s %5s %s" % (
        "run", "stroke", "dur_ms", "proj", "last_prj", "last_pnt", "last_drt",
        "slow", "slow_range_ms"))
    for result in results:
        for stroke in result["strokes"]:
            def cell(value):
                return "-" if value is None else "%.1f" % value
            slow_range = "-"
            if stroke["slow"]:
                slow_range = "%.0f-%.0f" % (stroke["slow_first_ms"],
                                            stroke["slow_last_ms"])
            print("   %-8s %6d %8.0f %4d %8s %8s %8s %5d %s" % (
                result["name"], stroke["index"], stroke["duration_ms"],
                stroke["projections"], cell(stroke["last_projection_ms"]),
                cell(stroke["last_paint_ms"]), cell(stroke["last_dirty_ms"]),
                stroke["slow"], slow_range))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runs", nargs="+", help="latency.sh run directories")
    parser.add_argument("--json", help="write the full classification here")
    parser.add_argument("--include-warmup", action="store_true")
    parser.add_argument("--include-excluded", action="store_true")
    parser.add_argument("--percentile", type=float, default=90.0,
                        help="slow-sample percentile, default 90")
    args = parser.parse_args()

    if not 0 < args.percentile < 100:
        parser.error("--percentile must be between 0 and 100")
    fraction = args.percentile / 100.0

    selected = analyze_latency.select_runs(
        args.runs, include_warmup=args.include_warmup,
        include_excluded=args.include_excluded)
    results = [classify_run(run, fraction) for run in selected]
    print_report(results, fraction)
    print_strokes(results)

    if args.json:
        entries = [entry for result in results for entry in result["outliers"]]
        with open(args.json, "w", encoding="utf-8") as handle:
            json.dump({
                "percentile": args.percentile,
                "runs": results,
                "pooled": {
                    "samples": len(entries),
                    "dominant": count_field(entries, "dominant"),
                    "position": count_field(entries, "position"),
                    "queued": sum(1 for entry in entries if entry["queued"]),
                    "close_swap": sum(1 for entry in entries if entry["close_swap"]),
                    "late_swap": sum(1 for entry in entries if entry["late_swap"]),
                },
            }, handle, indent=2)
            handle.write("\n")


if __name__ == "__main__":
    main()
