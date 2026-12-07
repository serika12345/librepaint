#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Report Android stylus hover and ink input-to-display latency.

A run directory written by latency.sh contains ``latency.csv`` (the
KisLatencyProbe record) and ``meta.txt``. The probe marks used here are:

- android_hover_input: written when the Activity receives a stylus hover
  generic motion event. The mark's own time is app delivery; extra is the
  kernel event time in nanoseconds (MotionEvent.getEventTimeNanos,
  CLOCK_MONOTONIC).
- android_ink_input: written when QTabletEvent reaches the input manager. The
  mark's own time is app delivery; extra is the kernel event time in
  nanoseconds (MotionEvent.getEventTime(), converted to nanoseconds).
- qt_tablet_move, outline_request, stroke_dab, projection_update,
  paintgl_begin, paintgl_end, frame_swapped: the partly existing canvas path.
- android_frame_id: x = the EGL frame id of the frame just swapped.
- android_present: x = frame id, y = EGL display present time in nanoseconds,
  extra = composition latch time; android_compose_start: x = frame id,
  y = first composition start time.
- android_present_missing: x = a frame id whose timestamps did not arrive.

The input is matched to the first frame whose paint started after the change
(outline for hover, stroke dab for ink) and whose swap followed that paint.

Usage: analyze_latency.py RUN_DIR [RUN_DIR ...] [--json OUT] [--include-warmup]
"""

import argparse
import bisect
import collections
import json
import os
import statistics
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PEN_LATENCY = os.path.normpath(os.path.join(HERE, "..", "pen-latency"))
sys.path.insert(0, PEN_LATENCY)
import analyze  # noqa: E402

LINK_LIMIT_NS = 200_000_000  # 200 ms
MATCH_LIMIT_NS = 50_000_000  # 50 ms for adjacent app-path marks
FRAME_ID_DELAY_NS = 2_000_000  # android_frame_id follows frame_swapped

HOVER_LINKS = (
    "input_to_delivery",
    "delivery_to_outline",
    "outline_to_paint",
    "paint_to_swap",
    "swap_to_present",
)
INK_LINKS = (
    "input_to_delivery",
    "delivery_to_dab",
    "dab_to_projection",
    "projection_to_paint",
    "paint_to_swap",
    "swap_to_present",
)


def read_meta(directory):
    meta = {}
    path = os.path.join(directory, "meta.txt")
    if not os.path.exists(path):
        return meta
    with open(path, encoding="utf-8") as handle:
        for line in handle:
            key, separator, value = line.strip().partition("=")
            if separator:
                meta[key] = value
    return meta


def first_at_or_after(entries, time, limit=MATCH_LIMIT_NS):
    index = bisect.bisect_left([entry[0] for entry in entries], time)
    if index < len(entries) and entries[index][0] - time <= limit:
        return entries[index]
    return None


def load_run(directory):
    frequency, events = analyze.load_probe(os.path.join(directory, "latency.csv"))
    ticks_per_ms = frequency / 1000.0

    presents = {}
    for entry in events.get("android_present", []):
        frame_id = int(entry[1])
        presents[frame_id] = {
            "time": entry[0],
            "present_ns": int(entry[2]),
            "latch_ns": entry[3],
        }

    frame_ids = events.get("android_frame_id", [])
    frame_swaps = events.get("frame_swapped", [])
    missing = len(events.get("android_present_missing", []))

    return {
        "directory": directory,
        "name": os.path.basename(os.path.normpath(directory)),
        "meta": read_meta(directory),
        "events": events,
        "ticks_per_ms": ticks_per_ms,
        "presents": presents,
        "frame_swaps": frame_swaps,
        "frame_ids": frame_ids,
        "missing": missing,
    }


def frame_for_swap(run, swap_time):
    """Return the present record of the frame whose swap is at swap_time."""
    id_entry = first_at_or_after(run["frame_ids"], swap_time, FRAME_ID_DELAY_NS)
    if id_entry is None:
        return None
    frame_id = int(id_entry[1])
    return run["presents"].get(frame_id)


def match_hover(run):
    events = run["events"]
    moves = events.get("qt_tablet_move", [])
    outlines = events.get("outline_request", [])
    paints = events.get("paintgl_begin", [])
    swaps = run["frame_swaps"]

    samples = collections.defaultdict(list)
    unmatched = 0
    for entry in events.get("android_hover_input", []):
        delivery, kernel_ns = entry[0], entry[3]
        move = first_at_or_after(moves, delivery)
        if move is None:
            continue
        outline = first_at_or_after(outlines, move[0])
        if outline is None:
            continue
        paint = first_at_or_after(paints, outline[0])
        if paint is None:
            continue
        swap = first_at_or_after(swaps, paint[0])
        if swap is None:
            continue
        present = frame_for_swap(run, swap[0])
        if present is None:
            unmatched += 1
            continue
        present_ns = present["present_ns"]
        if not 0 <= present_ns - kernel_ns <= LINK_LIMIT_NS:
            unmatched += 1
            continue
        samples["input_to_delivery"].append((delivery - kernel_ns) / 1e6)
        samples["delivery_to_outline"].append((outline[0] - delivery) / 1e6)
        samples["outline_to_paint"].append((paint[0] - outline[0]) / 1e6)
        samples["paint_to_swap"].append((swap[0] - paint[0]) / 1e6)
        samples["swap_to_present"].append((present_ns - swap[0]) / 1e6)
        samples["input_to_present"].append((present_ns - kernel_ns) / 1e6)
    return samples, unmatched


def match_ink(run):
    events = run["events"]
    dabs = events.get("stroke_dab", [])
    projections = events.get("projection_update", [])
    paints = events.get("paintgl_begin", [])
    swaps = run["frame_swaps"]

    samples = collections.defaultdict(list)
    unmatched = 0
    for entry in events.get("android_ink_input", []):
        delivery, kernel_ns = entry[0], entry[3]
        dab = first_at_or_after(dabs, delivery)
        if dab is None:
            continue
        projection = first_at_or_after(projections, dab[0], LINK_LIMIT_NS)
        if projection is None:
            continue
        paint = first_at_or_after(paints, projection[0])
        if paint is None:
            continue
        swap = first_at_or_after(swaps, paint[0])
        if swap is None:
            continue
        present = frame_for_swap(run, swap[0])
        if present is None:
            unmatched += 1
            continue
        present_ns = present["present_ns"]
        if not 0 <= present_ns - kernel_ns <= LINK_LIMIT_NS:
            unmatched += 1
            continue
        samples["input_to_delivery"].append((delivery - kernel_ns) / 1e6)
        samples["delivery_to_dab"].append((dab[0] - delivery) / 1e6)
        samples["dab_to_projection"].append((projection[0] - dab[0]) / 1e6)
        samples["projection_to_paint"].append((paint[0] - projection[0]) / 1e6)
        samples["paint_to_swap"].append((swap[0] - paint[0]) / 1e6)
        samples["swap_to_present"].append((present_ns - swap[0]) / 1e6)
        samples["input_to_present"].append((present_ns - kernel_ns) / 1e6)
    return samples, unmatched


def summarize_frames(run):
    presents = sorted(record["present_ns"] for record in run["presents"].values())
    intervals = [(b - a) / 1e6 for a, b in zip(presents, presents[1:])]
    return {
        "swaps": len(run["frame_swaps"]),
        "frame_ids": len(run["frame_ids"]),
        "presented": len(run["presents"]),
        "missing": run["missing"],
        "present_interval_ms": analyze.describe(intervals),
        "present_times_ns": presents,
    }


def collect(run):
    hover, hover_unmatched = match_hover(run)
    ink, ink_unmatched = match_ink(run)
    return {
        "name": run["name"],
        "meta": run["meta"],
        "hover": hover,
        "ink": ink,
        "hover_unmatched": hover_unmatched,
        "ink_unmatched": ink_unmatched,
        "frames": summarize_frames(run),
    }


def link_stats(samples, links):
    return {link: analyze.describe(samples.get(link, [])) for link in links}


def print_run(result):
    condition = result["meta"].get("condition", "?")
    warmup = result["meta"].get("warmup", "0")
    frames = result["frames"]
    print("== %s condition=%s warmup=%s" % (result["name"], condition, warmup))
    print("   frames: swaps=%d ids=%d presented=%d missing=%d interval=%s" % (
        frames["swaps"], frames["frame_ids"], frames["presented"], frames["missing"],
        analyze.format_stat(frames["present_interval_ms"])))
    for mode, links in (("hover", HOVER_LINKS), ("ink", INK_LINKS)):
        stats = link_stats(result[mode], links + ("input_to_present",))
        print("   %-5s input_to_present %s unmatched=%d" % (
            mode, analyze.format_stat(stats["input_to_present"]),
            result[mode + "_unmatched"]))
        for link in links:
            print("         %-22s %s" % (link, analyze.format_stat(stats[link])))


def pooled(results, mode, links):
    combined = collections.defaultdict(list)
    for result in results:
        for link, values in result[mode].items():
            combined[link].extend(values)
    return {link: analyze.describe(combined.get(link, [])) for link in links}


def print_pooled(results, conditions):
    for condition in conditions:
        selected = [result for result in results
                    if result["meta"].get("condition") == condition
                    and result["meta"].get("warmup") != "1"]
        print("## condition=%s runs=%d" % (condition, len(selected)))
        if not selected:
            continue
        for mode, links in (("hover", HOVER_LINKS), ("ink", INK_LINKS)):
            stats = pooled(selected, mode, links + ("input_to_present",))
            print("   %-5s input_to_present %s" % (
                mode, analyze.format_stat(stats["input_to_present"])))
            for link in links:
                print("         %-22s %s" % (link, analyze.format_stat(stats[link])))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runs", nargs="+")
    parser.add_argument("--json")
    parser.add_argument("--include-warmup", action="store_true")
    parser.add_argument("--include-excluded", action="store_true")
    parser.add_argument("--conditions", default="on,off")
    args = parser.parse_args()

    results = []
    for directory in args.runs:
        run = load_run(directory)
        if run["meta"].get("excluded") == "1" and not args.include_excluded:
            print("-- %s excluded: %s" % (run["name"], run["meta"].get("exclude_reason", "")))
            continue
        if not args.include_warmup and run["meta"].get("warmup") == "1":
            continue
        result = collect(run)
        results.append(result)
        print_run(result)

    conditions = [value for value in args.conditions.split(",") if value]
    print_pooled(results, conditions)

    if args.json:
        payload = {
            "runs": [
                {
                    "name": result["name"],
                    "meta": result["meta"],
                    "hover": link_stats(result["hover"], HOVER_LINKS + ("input_to_present",)),
                    "ink": link_stats(result["ink"], INK_LINKS + ("input_to_present",)),
                    "hover_unmatched": result["hover_unmatched"],
                    "ink_unmatched": result["ink_unmatched"],
                    "frames": {
                        key: value for key, value in result["frames"].items()
                        if key != "present_times_ns"
                    },
                }
                for result in results
            ],
            "pooled": {
                condition: {
                    mode: link_stats(
                        collections.defaultdict(list, {
                            link: [value for result in results
                                   if result["meta"].get("condition") == condition
                                   and result["meta"].get("warmup") != "1"
                                   for value in result[mode].get(link, [])]
                            for link in (HOVER_LINKS if mode == "hover" else INK_LINKS) + ("input_to_present",)
                        }),
                        (HOVER_LINKS if mode == "hover" else INK_LINKS) + ("input_to_present",))
                    for mode in ("hover", "ink")
                }
                for condition in conditions
            },
        }
        with open(args.json, "w", encoding="utf-8") as handle:
            json.dump(payload, handle, indent=2, sort_keys=True)
            handle.write("\n")


if __name__ == "__main__":
    main()
