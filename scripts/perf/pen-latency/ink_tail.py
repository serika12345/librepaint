#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Where the ink latency tail of the Windows canvas runs comes from.

For one or more capture runs this script reads capture.csv, inject.csv and
probe.csv. capture_analyze.py gives every captured ink or hover sample an
input time (``crossed``) and the capture frame time. This script links the
sample to the probe marks of the canvas update that painted the shown point
and reports the interval between each mark.

Ink: stroke_dirty_issued carries the newest painted point and its event time
in ``extra`` (milliseconds from the newest stroke_begin). The dirty mark whose
painted point is nearest the sample's input time identifies the update. The
stroke_paint, stroke_dab, projection_update, paintgl_begin, paintgl_end and
frame_swapped marks are taken from that update.

Hover: the nearest qt_tablet_move to the input time identifies the outline
update; outline_request, paintgl_begin, paintgl_end and frame_swapped follow
from it.

A captured sample that matches the same update as the previous captured
sample of the same band is a repeat: the desktop presented the unchanged
canvas again and the owned input did not change. Repeats are reported
separately, because their input_to_capture grows with the age of the same
frame rather than with a new frame.

On QOpenGLWidget the frame_swapped mark is the completion of a swap that can
block; it can be later than the captured present. The final stage is
therefore paintgl_end to capture for every sample, and the split at
frame_swapped is reported only for samples whose swap completed before the
capture.

Usage: ink_tail.py RUN_DIR [RUN_DIR ...]
"""

import argparse
import bisect
import collections
import os
import statistics
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import analyze  # noqa: E402
import capture_analyze  # noqa: E402

TAIL_MS = 16.7
# A dirty mark names the newest painted point; its event time is within one
# synthetic sample interval of the input that painted it. Two sample
# intervals allow a coalesced update without reaching the previous update.
MATCH_NS = 8_000_000
CHAIN_NS = 50_000_000

INK_STAGES = ("inject_qt", "qt_paint", "paint_dab", "dab_dirty", "dirty_proj",
              "proj_begin", "begin_end", "end_display", "end_swap",
              "swap_display", "total")
HOVER_STAGES = ("inject_qt", "qt_outline", "outline_begin", "begin_end",
                "end_display", "end_swap", "swap_display", "total")


def percentile(values, fraction):
    ordered = sorted(values)
    return ordered[min(len(ordered) - 1, int(len(ordered) * fraction))]


def nearest(sequence, target, limit):
    index = bisect.bisect_left(sequence, target)
    candidates = [sequence[i] for i in (index - 1, index) if 0 <= i < len(sequence)]
    if not candidates:
        return None, None
    choice = min(candidates, key=lambda value: abs(value - target))
    if abs(choice - target) > limit:
        return None, None
    return choice, bisect.bisect_left(sequence, choice)


def first_at_or_after(sequence, target, limit=CHAIN_NS):
    index = bisect.bisect_left(sequence, target)
    if index >= len(sequence) or sequence[index] - target > limit:
        return None
    return sequence[index]


def last_at_or_before(sequence, target, limit=CHAIN_NS):
    index = bisect.bisect_right(sequence, target) - 1
    if index < 0 or target - sequence[index] > limit:
        return None
    return sequence[index]


def load_probe_times(directory):
    frequency, events = analyze.load_probe(os.path.join(directory, "probe.csv"))
    times = {
        name: [row[0] * 1_000_000_000 // frequency for row in rows]
        for name, rows in events.items()
    }
    return frequency, events, times


def dirty_events(events, times, frequency):
    """(painted input time, dirty mark time, painted x) for every dirty mark."""
    starts = times.get("stroke_begin", [])
    result = []
    for row in events.get("stroke_dirty_issued", []):
        mark = row[0] * 1_000_000_000 // frequency
        index = bisect.bisect_right(starts, mark) - 1
        if index >= 0:
            result.append((starts[index] + row[3] * 1_000_000, mark, row[1]))
    result.sort()
    return result


def analyze_run(directory, run_index=0):
    frequency, events, times = load_probe_times(directory)
    dirty = dirty_events(events, times, frequency)
    dirty_times = [entry[0] for entry in dirty]
    inject = capture_analyze.read_inject(os.path.join(directory, "inject.csv"))
    inject_times = [row[0] for row in inject]
    passes = capture_analyze.passes(inject)
    frame_times, _, _, samples = capture_analyze.frame_samples(directory)
    qt = times.get("qt_tablet_move", [])
    outline = times.get("outline_request", [])
    paint_begin = times.get("paintgl_begin", [])
    paint_end = times.get("paintgl_end", [])
    swapped = times.get("frame_swapped", [])
    projection = times.get("projection_update", [])
    dab = times.get("stroke_dab", [])
    paint = times.get("stroke_paint", [])

    rows = []
    previous = {}
    previous_position = {}
    for sample in samples:
        kind, frame, crossed = sample[0], sample[1], sample[2]
        band_key = (kind, sample[9])
        entry = {
            "kind": kind,
            "frame": frame,
            "capture": (frame - crossed) / 1e6,
            "tail": (frame - crossed) / 1e6 > TAIL_MS,
            "pass": sample[9],
            "run": run_index,
            "repeat": False,
            "same_position": (band_key in previous_position
                              and abs(previous_position[band_key] - sample[11]) < 0.01),
        }
        previous_position[band_key] = sample[11]
        if 0 <= sample[9] < len(passes):
            pass_ = passes[sample[9]]
            if pass_.times and pass_.times[-1] > pass_.times[0]:
                entry["position"] = min(1.0, max(
                    0.0, (crossed - pass_.times[0]) / (pass_.times[-1] - pass_.times[0])))

        if kind == "ink":
            painted, _ = nearest(dirty_times, crossed, MATCH_NS)
            if painted is None:
                rows.append(entry)
                continue
            dirty_index = bisect.bisect_left(dirty_times, painted)
            dirty_time = dirty[dirty_index][1]
            dab_time = last_at_or_before(dab, dirty_time, 5_000_000)
            paint_time = last_at_or_before(paint, dab_time, 5_000_000) if dab_time else None
            qt_time = last_at_or_before(qt, paint_time, 5_000_000) if paint_time else None
            projection_time = first_at_or_after(projection, dirty_time, 20_000_000)
            begin_time = first_at_or_after(paint_begin, projection_time, 20_000_000) if projection_time else None
            end_time = first_at_or_after(paint_end, begin_time, 20_000_000) if begin_time else None
            swap_time = first_at_or_after(swapped, end_time, CHAIN_NS) if end_time else None
            input_index = bisect.bisect_right(inject_times, qt_time) - 1 if qt_time else -1
            if (None in (dab_time, paint_time, qt_time, projection_time, begin_time,
                         end_time, swap_time) or input_index < 0
                    or qt_time - inject_times[input_index] > 20_000_000):
                rows.append(entry)
                continue
            if not (inject_times[input_index] <= qt_time <= paint_time <= dab_time
                    <= dirty_time <= projection_time <= begin_time <= end_time):
                rows.append(entry)
                continue
            stages = collections.OrderedDict()
            previous_time = inject_times[input_index]
            for name, mark in (("inject_qt", qt_time), ("qt_paint", paint_time),
                               ("paint_dab", dab_time), ("dab_dirty", dirty_time),
                               ("dirty_proj", projection_time),
                               ("proj_begin", begin_time), ("begin_end", end_time)):
                stages[name] = (mark - previous_time) / 1e6
                previous_time = mark
            stages["end_display"] = (frame - end_time) / 1e6
            if swap_time <= frame:
                stages["end_swap"] = (swap_time - end_time) / 1e6
                stages["swap_display"] = (frame - swap_time) / 1e6
            else:
                stages["end_swap"] = None
                stages["swap_display"] = None
            stages["total"] = (frame - inject_times[input_index]) / 1e6
            entry["stages"] = stages
            entry["update"] = ("ink", dirty_index)
        else:
            qt_time, _ = nearest(qt, crossed, 4_000_000)
            if qt_time is None:
                rows.append(entry)
                continue
            outline_time = first_at_or_after(outline, qt_time, 5_000_000)
            begin_time = first_at_or_after(paint_begin, outline_time, 20_000_000) if outline_time else None
            end_time = first_at_or_after(paint_end, begin_time, 20_000_000) if begin_time else None
            swap_time = first_at_or_after(swapped, end_time, CHAIN_NS) if end_time else None
            input_index = bisect.bisect_right(inject_times, qt_time) - 1
            if (None in (outline_time, begin_time, end_time, swap_time)
                    or input_index < 0
                    or qt_time - inject_times[input_index] > 20_000_000):
                rows.append(entry)
                continue
            stages = collections.OrderedDict()
            previous_time = inject_times[input_index]
            for name, mark in (("inject_qt", qt_time), ("qt_outline", outline_time),
                               ("outline_begin", begin_time), ("begin_end", end_time)):
                stages[name] = (mark - previous_time) / 1e6
                previous_time = mark
            stages["end_display"] = (frame - end_time) / 1e6
            if swap_time <= frame:
                stages["end_swap"] = (swap_time - end_time) / 1e6
                stages["swap_display"] = (frame - swap_time) / 1e6
            else:
                stages["end_swap"] = None
                stages["swap_display"] = None
            stages["total"] = (frame - inject_times[input_index]) / 1e6
            entry["stages"] = stages
            entry["update"] = ("hover", bisect.bisect_left(outline, outline_time))

        key = (kind, sample[9])
        if entry.get("update") is not None:
            entry["repeat"] = previous.get(key) == entry["update"]
            previous[key] = entry["update"]
        rows.append(entry)
    counts = {name: len(values) for name, values in events.items()}
    counts["capture_frames"] = len(frame_times)
    return rows, counts


def stage_values(entries, name):
    return [entry["stages"][name] for entry in entries
            if entry.get("stages") and entry["stages"].get(name) is not None]


def describe_stages(entries, names):
    return {name: {"n": len(stage_values(entries, name)),
                   "p50": statistics.median(stage_values(entries, name)) if stage_values(entries, name) else None,
                   "p95": percentile(stage_values(entries, name), 0.95) if stage_values(entries, name) else None}
            for name in names}


def print_group(tag, kind, entries, stages):
    group = [entry for entry in entries if entry["kind"] == kind]
    fresh = [entry for entry in group if not entry["repeat"]]
    repeats = [entry for entry in group if entry["repeat"]]
    tails = [entry for entry in group if entry["tail"]]
    fresh_tails = [entry for entry in fresh if entry["tail"]]
    capture = [entry["capture"] for entry in group]
    match_tail = [entry for entry in tails if entry.get("stages")]
    unmatched_tail = [entry for entry in tails if not entry.get("stages")]
    stale_tail = [entry for entry in unmatched_tail if entry["same_position"]]
    print("  %s n=%d p50=%.2f p95=%.2f tail>16.7=%d (%.1f%%) matched=%d" % (
        kind, len(group), statistics.median(capture), percentile(capture, 0.95),
        len(tails), 100.0 * len(tails) / len(group), sum(1 for entry in group if entry.get("stages"))))
    print("    tail breakdown: matched_repeat=%d matched_new=%d unmatched_stale=%d unmatched_new=%d" % (
        sum(1 for entry in match_tail if entry["repeat"]),
        sum(1 for entry in match_tail if not entry["repeat"]),
        len(stale_tail), len(unmatched_tail) - len(stale_tail)))
    print("    fresh n=%d tail=%d (%.1f%%)  repeats n=%d tail=%d" % (
        len(fresh), len(fresh_tails), 100.0 * len(fresh_tails) / len(fresh) if fresh else 0.0,
        len(repeats), sum(1 for entry in repeats if entry["tail"])))
    histogram = collections.Counter(int(entry["capture"] // 2) * 2 for entry in group)
    fresh_histogram = collections.Counter(int(entry["capture"] // 2) * 2 for entry in fresh)
    print("    hist all   " + " ".join("%d:%d" % (bin_, histogram[bin_]) for bin_ in sorted(histogram)))
    print("    hist fresh " + " ".join("%d:%d" % (bin_, fresh_histogram[bin_]) for bin_ in sorted(fresh_histogram)))
    for label, subset in (("all", group), ("fresh", fresh), ("fresh_tail", fresh_tails),
                          ("repeat", repeats)):
        print("    %s n=%d matched=%d" % (label, len(subset),
                                          sum(1 for entry in subset if entry.get("stages"))))
        for name, value in describe_stages(subset, stages).items():
            if value["n"]:
                print("      %-13s n=%4d p50=%6.2f p95=%6.2f" % (
                    name, value["n"], value["p50"], value["p95"]))


def tail_shape(entries, kind):
    group = [entry for entry in entries if entry["kind"] == kind]
    tails = [entry for entry in group if entry["tail"]]
    fresh = [entry for entry in tails if not entry["repeat"]]
    ordered = sorted(group, key=lambda entry: (entry["run"], entry["pass"], entry["frame"]))
    longest = 0
    run = 0
    previous = None
    for entry in ordered:
        if previous is None or previous["run"] != entry["run"] or previous["pass"] != entry["pass"]:
            run = 0
        run = run + 1 if entry["tail"] else 0
        longest = max(longest, run)
        previous = entry
    for label, subset in (("all", tails), ("fresh", fresh)):
        positions = [entry["position"] for entry in subset if "position" in entry]
        deciles = [sum(1 for value in positions if i / 10 <= value < (i + 1) / 10)
                   for i in range(10)]
        print("    tail %s deciles %s" % (label, deciles))
    print("    longest_consecutive_tail_captures=%d" % longest)


def run_counts(counts):
    names = ("stroke_dab", "stroke_dirty_issued", "projection_update",
             "paintgl_begin", "frame_swapped", "pacer_arm", "pacer_issue",
             "pacer_pull", "canvas_busy_defer", "qt_update_deferred",
             "canvas_update_dispatch", "capture_frames")
    print("    counts " + " ".join("%s=%d" % (name, counts.get(name, 0)) for name in names))


def main(directories):
    runs = collections.defaultdict(list)
    counts = collections.defaultdict(collections.Counter)
    for run_index, directory in enumerate(directories):
        rows, run_count = analyze_run(directory, run_index)
        tag = "qglw" if "qglw" in os.path.basename(directory) else "glchild"
        runs[tag].extend(rows)
        counts[tag].update(run_count)
        print("%s: samples=%d" % (os.path.basename(directory), len(rows)))
    for tag, entries in runs.items():
        print("== %s" % tag)
        print_group(tag, "ink", entries, INK_STAGES)
        tail_shape(entries, "ink")
        print_group(tag, "hover", entries, HOVER_STAGES)
        run_counts(counts[tag])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directories", nargs="+", help="run directories")
    main(parser.parse_args().directories)
