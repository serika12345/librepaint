#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Per-input stages from injection to the captured display change.

A run directory holds probe.csv, capture.csv, inject.csv and, when the build
records presents, presentmon.csv. For every moving ink injection point the
script finds the first captured frame whose displayed line end reached the
point and reports, where the records have them, the app arrival
(native_pointer), the deadline pull (pacer_pull), the frame draw start
(paintgl_begin), the present call (PresentMon TimeInQPC, otherwise
frame_swapped), and the captured display change (DXGI LastPresentTime).

The display change comes from the captured frame's LastPresentTime. In the
"Composed: Copy with GPU GDI" mode PresentMon's MsUntilDisplayed lands one
capture behind the captured change, so it is reported as an offset and not
used as the display time.

Usage: input_stages.py [--json OUT] RUN_DIR [RUN_DIR ...]
"""

import argparse
import bisect
import collections
import csv
import json
import os
import statistics
import sys

import analyze
import capture_analyze
import ink_chain

PRESENT_LIMIT_TICKS = 20_000          # 2 ms at the 10 MHz probe clock
POINTER_LIMIT_NS = 20_000_000         # 20 ms
POINTER_DUPLICATE_TICKS = 2_000       # 0.2 ms
POINTER_TOLERANCE_PX = 1.6
FRAME_LIMIT_REFRESHES = 2.0
PULL_LIMIT_REFRESHES = 2.0


def percentile(values, fraction):
    return analyze.percentile(values, fraction)


def stats_of(values):
    if not values:
        return {"n": 0}
    return {
        "n": len(values),
        "p05": percentile(values, 0.05),
        "p25": percentile(values, 0.25),
        "p50": statistics.median(values),
        "p75": percentile(values, 0.75),
        "p95": percentile(values, 0.95),
    }


def dedupe_pointer(events):
    """Drop the second mark of a window and child window pair."""
    result = []
    for row in events:
        if (result and row[0] - result[-1][0] < POINTER_DUPLICATE_TICKS
                and abs(row[1] - result[-1][1]) < 1
                and abs(row[2] - result[-1][2]) < 1):
            continue
        result.append(row)
    return result


def to_ns(ticks, frequency):
    return ticks * 1_000_000_000 // frequency


def arrival_ns(pointer, pointer_times, time_ns, x, y, frequency):
    """Time of the first pointer mark that reports the injected position."""
    index = bisect.bisect_left(pointer_times, time_ns)
    limit = time_ns + POINTER_LIMIT_NS
    for row in pointer[index:]:
        if to_ns(row[0], frequency) > limit:
            break
        if (abs(row[1] - x) <= POINTER_TOLERANCE_PX
                and abs(row[2] - y) <= POINTER_TOLERANCE_PX):
            return to_ns(row[0], frequency)
    return None


def crossing_frames(directory, kind="ink"):
    """Every moving point of one kind and the frame that first reached it.

    The value follows capture_analyze.all_input_samples: the displayed
    position is calibrated with the median dwell offset of the kind, and the
    frame is the first captured frame, at or after the injection, whose
    position passed the point along the pass direction.
    """
    injected = capture_analyze.read_inject(os.path.join(directory, "inject.csv"))
    frames = capture_analyze.read_capture(os.path.join(directory, "capture.csv"))
    frame_times = list(frames)
    all_passes = capture_analyze.passes(injected)
    offsets = collections.defaultdict(list)
    for pass_ in all_passes:
        values, _skipped = capture_analyze.dwell_offsets(pass_, frames, frame_times)
        offsets[pass_.kind].extend(values)
    offset = statistics.median(offsets[kind]) if offsets[kind] else None
    points = []
    unmatched = 0
    if offset is None:
        return points, sum(len(pass_.move) for pass_ in all_passes
                           if pass_.kind == kind), unmatched
    for pass_ in all_passes:
        if pass_.kind != kind:
            continue
        shown = []
        begin = bisect.bisect_left(frame_times, pass_.times[0])
        end = bisect.bisect_right(
            frame_times, pass_.times[-1] + capture_analyze.MAX_LATENCY_NS)
        for t in frame_times[begin:end]:
            detection = frames[t].get(pass_.band)
            if detection is None:
                continue
            position = capture_analyze.position(kind, detection)
            if position is None:
                continue
            shown.append((t, position - offset))
        shown_times = [entry[0] for entry in shown]
        for sample in pass_.move:
            injected_ns, x = sample[0], sample[3]
            index = bisect.bisect_left(shown_times, injected_ns)
            crossed = None
            for t, position in shown[index:]:
                if pass_.direction * (position - x) >= 0:
                    crossed = t
                    break
            if crossed is None:
                unmatched += 1
                continue
            points.append({"inject_ns": injected_ns, "crossed_ns": crossed,
                           "x": x, "y": sample[4]})
    return points, None, unmatched


def read_presentmon(path, frequency):
    """(present ticks, display estimate ticks or None) inside the injection window."""
    if not os.path.exists(path):
        return []
    rows = []
    with open(path, encoding="utf-8-sig") as handle:
        for row in csv.DictReader(handle):
            try:
                present = int(row["TimeInQPC"])
            except (KeyError, TypeError, ValueError):
                continue
            try:
                display = present + int(round(float(row["MsUntilDisplayed"])
                                              * frequency / 1000.0))
            except (KeyError, TypeError, ValueError):
                display = None
            rows.append((present, display))
    rows.sort()
    return rows


def present_modes(path):
    if not os.path.exists(path):
        return {}
    modes = collections.Counter()
    with open(path, encoding="utf-8-sig") as handle:
        for row in csv.DictReader(handle):
            modes[row.get("PresentMode", "")] += 1
    return dict(modes)


def ticks_of_events(events, frequency):
    return [row[0] * 1_000_000_000 // frequency for row in events]


def frame_marks(directory, frequency):
    """Draw start, draw end and swap times in nanoseconds."""
    _, events = ink_chain.load_probe(os.path.join(directory, "probe.csv"))
    begins = ticks_of_events(events.get("paintgl_begin", []), frequency)
    ends = ticks_of_events(events.get("paintgl_end", []), frequency)
    swaps = ticks_of_events(events.get("frame_swapped", []), frequency)
    return begins, ends, swaps


def frame_for(crossed_ns, begins, ends, swaps, period_ns):
    """Draw start and swap of the frame that produced the captured change."""
    index = bisect.bisect_right(ends, crossed_ns) - 1
    if index < 0:
        return None
    end = ends[index]
    if crossed_ns - end > FRAME_LIMIT_REFRESHES * period_ns:
        return None
    begin_index = bisect.bisect_right(begins, end) - 1
    if begin_index < 0:
        return None
    swap_index = bisect.bisect_left(swaps, end)
    if swap_index >= len(swaps):
        return None
    return begins[begin_index], swaps[swap_index]


def run_stages(directory):
    frequency, events = ink_chain.load_probe(
        os.path.join(directory, "probe.csv"))
    period_ns = 1_000_000_000.0 / 59.0
    pointer = dedupe_pointer(events.get("native_pointer", []))
    pointer_times = [to_ns(row[0], frequency) for row in pointer]
    begins, ends, swaps = frame_marks(directory, frequency)
    presents = read_presentmon(
        os.path.join(directory, "presentmon.csv"), frequency)
    present_times = [to_ns(row[0], frequency) for row in presents]
    pull_times = [to_ns(row[0], frequency)
                  for row in events.get("pacer_pull", [])]
    pulls = events.get("pacer_pull", [])

    points, expected, unmatched = crossing_frames(directory)
    stages = collections.defaultdict(list)
    no_arrival = 0
    no_frame = 0
    no_pull = 0
    no_present = 0
    present_gap = []
    present_call = []
    for point in points:
        inj = point["inject_ns"]
        crossed = point["crossed_ns"]
        stages["total"].append((crossed - inj) / 1e6)
        arrival = arrival_ns(pointer, pointer_times, inj, point["x"],
                             point["y"], frequency)
        if arrival is None:
            no_arrival += 1
            continue
        stages["inj_arrival"].append((arrival - inj) / 1e6)
        frame = frame_for(crossed, begins, ends, swaps, period_ns) if ends else None
        if frame is None:
            stages["arrival_display"].append((crossed - arrival) / 1e6)
            no_frame += 1
            continue
        begin, swap = frame
        stages["arrival_begin"].append((begin - arrival) / 1e6)
        stages["begin_swap"].append((swap - begin) / 1e6)
        stages["swap_display"].append((crossed - swap) / 1e6)
        stages["arrival_display"].append((crossed - arrival) / 1e6)
        if pull_times:
            index = bisect.bisect_left(pull_times, arrival)
            if (index < len(pull_times)
                    and pull_times[index] - arrival
                    <= PULL_LIMIT_REFRESHES * period_ns):
                pull = pulls[index]
                stages["arrival_pull"].append((pull_times[index] - arrival) / 1e6)
                stages["pull_target"].append(pull[1] / 1000.0)
            else:
                no_pull += 1
        present = None
        if present_times:
            index = bisect.bisect_left(present_times, swap)
            best = None
            for candidate in (index - 1, index):
                if 0 <= candidate < len(present_times):
                    distance = abs(present_times[candidate] - swap)
                    if distance <= to_ns(PRESENT_LIMIT_TICKS, frequency) and (
                            best is None or distance < best[0]):
                        best = (distance, candidate)
            if best is not None:
                present = present_times[best[1]]
                present_call.append((present - swap) / 1e6)
                stages["begin_present"].append((present - begin) / 1e6)
                stages["present_display"].append((crossed - present) / 1e6)
                estimate = presents[best[1]][1]
                if estimate is not None:
                    present_gap.append((to_ns(estimate, frequency) - crossed) / 1e6)
        if present is None:
            no_present += 1

    result = {
        "directory": directory,
        "expected": expected,
        "points": len(points),
        "unmatched": unmatched,
        "no_arrival": no_arrival,
        "no_frame": no_frame,
        "no_pull": no_pull,
        "no_present": no_present,
        "present_mon": bool(presents),
        "present_modes": present_modes(os.path.join(directory, "presentmon.csv")),
        "stages": {name: stats_of(values) for name, values in stages.items()},
        "present_gap": stats_of(present_gap),
        "present_call": stats_of(present_call),
    }
    return result


def format_stats(stat):
    if not stat.get("n"):
        return "-"
    return "%6.2f / %6.2f" % (stat["p50"], stat["p95"])


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--json")
    parser.add_argument("directories", nargs="+")
    args = parser.parse_args(argv[1:])
    results = [run_stages(directory) for directory in args.directories]
    names = ("inj_arrival", "arrival_begin", "begin_swap", "swap_display",
             "present_display", "arrival_display", "total", "arrival_pull",
             "pull_target")
    print("| run | " + " | ".join(names) + " |")
    print("| --- | " + " | ".join("---" for _ in names) + " |")
    for result in results:
        cells = [format_stats(result["stages"].get(name, {})) for name in names]
        print("| %s | %s |" % (os.path.basename(result["directory"]),
                               " | ".join(cells)))
    print()
    for name in names:
        values = [result["stages"][name]["p50"] for result in results
                  if result["stages"].get(name, {}).get("n")]
        if values:
            print("%s median of run medians %.2f ms"
                  % (name, statistics.median(values)))
    if args.json:
        with open(args.json, "w") as handle:
            json.dump(results, handle, indent=1)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
