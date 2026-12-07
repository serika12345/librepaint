#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Break the pen input-to-display delay of a run into probe-marked intervals.

A run directory holds probe.csv, inject.csv and capture.csv from a
capture-based measurement. For every captured hover outline and ink frame the
script follows the probe marks that produced the displayed content:

    input -> receive -> stroke_paint -> projection_update -> paintgl_begin
          -> frame_swapped -> display

``input`` is the time the injected pen reached the displayed position and
``display`` is the captured frame time. The intermediate marks are the probe
events with the same names. The receive mark is native_pointer when the run
has it (Windows), or qt_mouse_move / qt_tablet_move otherwise. Hover frames
pass through outline_request instead of stroke_paint and projection_update.

An interval whose marks are missing from probe.csv is reported as "記録なし"
(not recorded) instead of being inferred. The Windows pacer records
projection_update, while the immediate child-window canvas draws without it,
so a Linux Wayland run is expected to leave those two intervals unrecorded.

With several directories the script prints, for every interval, the per-run
median and the median of those medians. It also prints the per-run median and
P95 of the capture analyzer's input_to_capture for hover and ink.

Usage: ink_breakdown.py [--json OUT] RUN_DIR [RUN_DIR ...]
"""

import argparse
import bisect
import json
import os
import statistics
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import analyze  # noqa: E402
import capture_analyze  # noqa: E402

# Longest step between two marks of one frame. The capture analyzer uses the
# same limit for the links of its own chain (analyze.MAX_LINK_MS).
LIMIT_MS = analyze.MAX_LINK_MS

INPUT_MARKERS = ("native_pointer", "qt_mouse_move", "qt_tablet_move")
CHAIN_MARKERS = ("stroke_paint", "projection_update", "outline_request",
                 "paintgl_begin", "frame_swapped")


def input_series(events, ink):
    """Return (marker name, times) for the frame's input receive mark.

    qt_mouse_move carries the pressed buttons in extra, so hover and ink use
    different subsets. An event without a usable series is skipped.
    """
    for name in INPUT_MARKERS:
        series = events.get(name)
        if not series:
            continue
        if name == "qt_mouse_move":
            times = [entry[0] for entry in series if (entry[3] != 0) == ink]
        else:
            times = [entry[0] for entry in series]
        if times:
            return name, times
    return None, []


def chain_for(kind, receive):
    """Return the (start, end) marks of one frame, in time order."""
    if kind == "ink":
        return [
            ("input", receive),
            (receive, "stroke_paint"),
            ("stroke_paint", "projection_update"),
            ("projection_update", "paintgl_begin"),
            ("paintgl_begin", "frame_swapped"),
            ("frame_swapped", "display"),
        ]
    return [
        ("input", receive),
        (receive, "outline_request"),
        ("outline_request", "paintgl_begin"),
        ("paintgl_begin", "frame_swapped"),
        ("frame_swapped", "display"),
    ]


def to_ticks(nanoseconds, frequency):
    return int(nanoseconds) * int(frequency) // 1_000_000_000


def first_after(times, after, limit):
    """The first mark later than after, if it lies within limit ticks."""
    index = bisect.bisect_right(times, after)
    if index >= len(times):
        return None
    value = times[index]
    if value - after > limit:
        return None
    return value


def locate_marks(events, frequency, kind, input_ns, display_ns):
    """Time of every mark that produced the frame, in probe ticks.

    A missing mark is left out; the next mark is looked for after the last
    one that was found, so an absent projection_update does not hide the
    paint and swap of the frame.
    """
    limit = LIMIT_MS * frequency / 1000.0
    begin = to_ticks(input_ns, frequency)
    end = to_ticks(display_ns, frequency)
    receive, receive_times = input_series(events, kind == "ink")
    if receive is None:
        return {}, None
    series = {receive: receive_times}
    for name in CHAIN_MARKERS:
        series[name] = [entry[0] for entry in events.get(name, [])]
    marks = {"input": begin}
    cursor = begin
    order = [receive]
    if kind == "ink":
        order.extend(["stroke_paint", "projection_update", "paintgl_begin", "frame_swapped"])
    else:
        order.extend(["outline_request", "paintgl_begin", "frame_swapped"])
    for name in order:
        value = first_after(series.get(name, []), cursor, limit)
        if value is None or value > end:
            continue
        marks[name] = value
        cursor = value
    if end >= cursor:
        marks["display"] = end
    return marks, receive


def frame_intervals(events, frequency, kind, input_ns, display_ns):
    """Interval values in milliseconds for one captured frame."""
    marks, receive = locate_marks(events, frequency, kind, input_ns, display_ns)
    if receive is None:
        return {}
    values = {}
    for start, end in chain_for(kind, receive):
        first = marks.get(start)
        second = marks.get(end)
        key = "%s_to_%s" % (start, end)
        if first is None or second is None or second < first:
            values[key] = None
            continue
        duration = (second - first) * 1000.0 / frequency
        values[key] = duration if duration <= LIMIT_MS else None
    return values


def interval_keys(kind, receive):
    return ["%s_to_%s" % pair for pair in chain_for(kind, receive)]


def run_breakdown(directory):
    """Per-run hover and ink metrics and interval medians."""
    probe = os.path.join(directory, "probe.csv")
    if not os.path.exists(probe):
        raise SystemExit("%s: probe.csv is required" % directory)
    frequency, events = analyze.load_probe(probe)
    if not frequency:
        raise SystemExit("%s: probe.csv needs a '# frequency=' header" % directory)
    _, _, _, samples = capture_analyze.frame_samples(directory)
    latencies = {"hover": [], "ink": []}
    receive = {kind: input_series(events, kind == "ink")[0] for kind in latencies}
    collected = {
        kind: {key: [] for key in interval_keys(kind, receive[kind])} if receive[kind] else {}
        for kind in latencies
    }
    for sample in samples:
        kind, display_ns, input_ns = sample[0], sample[1], sample[2]
        if kind not in collected:
            continue
        latencies[kind].append((display_ns - input_ns) / 1e6)
        values = frame_intervals(events, frequency, kind, input_ns, display_ns)
        for key in collected[kind]:
            value = values.get(key)
            if value is not None:
                collected[kind][key].append(value)
    return {
        "directory": directory,
        "name": os.path.basename(os.path.normpath(directory)),
        "frequency": frequency,
        "metrics": {kind + ".input_to_capture": analyze.describe(values)
                    for kind, values in latencies.items()},
        "intervals": {
            kind: {key: {"n": len(values), "median_ms": statistics.median(values) if values else None}
                   for key, values in collected[kind].items()}
            for kind in collected
        },
        "receive": receive,
    }


def summarize(runs):
    """Merge per-run results; None stands for an unrecorded interval."""
    summary = {"runs": runs, "intervals": {}, "metrics": {}}
    for kind in ("hover", "ink"):
        keys = []
        for run in runs:
            for key in run["intervals"][kind]:
                if key not in keys:
                    keys.append(key)
        summary["intervals"][kind] = {}
        for key in keys:
            entries = [run["intervals"][kind].get(key, {}) for run in runs]
            medians = [entry.get("median_ms") for entry in entries]
            present = [value for value in medians if value is not None]
            summary["intervals"][kind][key] = {
                "per_run_ms": medians,
                "median_ms": statistics.median(present) if present else None,
                "n": sum(entry.get("n", 0) for entry in entries
                         if entry.get("median_ms") is not None),
            }
        for metric in ("p50", "p95"):
            values = [run["metrics"][kind + ".input_to_capture"].get(metric) for run in runs]
            present = [value for value in values if value is not None]
            summary["metrics"][kind + ".input_to_capture." + metric] = {
                "per_run_ms": values,
                "median_ms": statistics.median(present) if present else None,
            }
    return summary


def format_value(value):
    return "記録なし" if value is None else "%.2f" % value


def format_report(summary):
    runs = summary["runs"]
    lines = []
    for number, run in enumerate(runs, 1):
        metric = run["metrics"]
        hover = metric["hover.input_to_capture"]
        ink = metric["ink.input_to_capture"]
        lines.append("run %d %s" % (number, run["name"]))
        lines.append("  hover input_to_capture n=%d p50=%s p95=%s" % (
            hover.get("n", 0), format_value(hover.get("p50")), format_value(hover.get("p95"))))
        lines.append("  ink   input_to_capture n=%d p50=%s p95=%s" % (
            ink.get("n", 0), format_value(ink.get("p50")), format_value(ink.get("p95"))))
    for kind in ("hover", "ink"):
        intervals = summary["intervals"][kind]
        if not intervals:
            continue
        width = max([len(key) for key in intervals] + [12])
        header = "%-*s" % (width, kind)
        header += "".join(" %8d" % number for number in range(1, len(runs) + 1))
        header += " %10s %6s" % ("median", "n")
        lines.append(header)
        for key, entry in intervals.items():
            row = "%-*s" % (width, key)
            row += "".join(" %8s" % format_value(value) for value in entry["per_run_ms"])
            row += " %10s %6d" % (format_value(entry["median_ms"]), entry["n"])
            lines.append(row)
    return "\n".join(lines)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--json", help="write the per-run results and the summary here")
    parser.add_argument("runs", nargs="+", help="run directories holding probe.csv")
    args = parser.parse_args(argv)
    runs = [run_breakdown(directory) for directory in args.runs]
    summary = summarize(runs)
    if args.json:
        with open(args.json, "w", encoding="utf-8") as handle:
            json.dump(summary, handle, indent=1, ensure_ascii=False)
            handle.write("\n")
    print(format_report(summary))
    return 0


if __name__ == "__main__":
    sys.exit(main())
