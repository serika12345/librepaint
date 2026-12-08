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
(not recorded) instead of being inferred. When the probe recorded the stroke
job, merge and canvas notification marks, stroke_paint -> projection_update
is split into the steps between them.

When the Wayland presentation probe recorded present_sequence and
present_refresh, the report also gives two distributions for hover and ink:
the number of display periods from the commit of a frame to its display
(present_feedback) and the step between the retrace counters of successive
captured frames. The per-frame values are kept in the JSON output.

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

# How far a capture frame time may lie from the presentation time of the
# frame. The capture tool timestamps the page flip, so the two agree within a
# few microseconds on Wayland; half a refresh keeps a missing reply from
# matching the neighbouring frame.
PRESENTATION_MATCH_MS = 8.0

INPUT_MARKERS = ("native_pointer", "qt_mouse_move", "qt_tablet_move")
CHAIN_MARKERS = ("stroke_paint", "projection_update", "outline_request",
                 "paintgl_begin", "frame_swapped")

# The marks inside stroke_paint -> projection_update of an ink frame: the
# stroke job, the update queue and the updater thread. They split the interval
# into the steps the application controls. The update job queues the merge
# before it returns, so projection_merge_queued precedes stroke_job_end.
# update_hold and update_deferred repeat for every scheduler pass, so they
# stay out of the chain.
INK_BREAKDOWN_MARKERS = ("stroke_job_start", "update_enqueue",
                         "projection_merge_queued", "stroke_job_end",
                         "projection_merge_enter", "projection_merge_start",
                         "projection_merge_end", "canvas_update_signal")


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


def presentation_records(events):
    """Return (requests, replies) keyed by request number.

    requests holds the time of every present_request. replies holds, for the
    answered requests, the reply time, the retrace counter of the output (the
    presentation sequence number) and the refresh interval. A frame whose own
    request was discarded or answered without those values is not recorded.
    """
    requests = {}
    sequences = {}
    refreshes = {}
    replied = {}
    for entry in events.get("present_request", []):
        requests[int(entry[1])] = entry[0]
    for entry in events.get("present_sequence", []):
        sequences[int(entry[1])] = entry[3]
    for entry in events.get("present_refresh", []):
        refreshes[int(entry[1])] = entry[3]
    for entry in events.get("present_feedback", []):
        replied[int(entry[1])] = entry[3]
    swaps = [entry[0] for entry in events.get("frame_swapped", [])]
    replies = {}
    for number, reply in replied.items():
        if number not in requests or number not in sequences:
            continue
        refresh = refreshes.get(number, 0)
        if refresh <= 0:
            continue
        request = requests[number]
        index = bisect.bisect_right(swaps, request)
        if index >= len(swaps) or swaps[index] > reply:
            continue
        replies[number] = {
            "commit": swaps[index],
            "reply": reply,
            "sequence": sequences[number],
            "refresh": refresh,
        }
    return requests, replies


def presentation_index(replies):
    """(reply time, request number) pairs sorted by reply time."""
    return sorted((record["reply"], number) for number, record in replies.items())


def presentation_of_frame(order, replies, display, limit):
    """Presentation of the frame displayed at display ticks.

    A capture frame is the frame the compositor presented, so the reply
    nearest to its time belongs to it. cycles is the number of display
    periods between the surface commit, the frame_swapped mark that follows
    the request, and the display, rounded up: a frame shown at the next
    refresh takes one period.
    """
    if not order:
        return None
    index = bisect.bisect_left(order, (display, 0))
    candidates = [i for i in (index - 1, index) if 0 <= i < len(order)]
    best = min(candidates, key=lambda i: abs(order[i][0] - display))
    if abs(order[best][0] - display) > limit:
        return None
    record = replies[order[best][1]]
    elapsed = record["reply"] - record["commit"]
    if elapsed < 0:
        return None
    return {"sequence": record["sequence"], "cycles": -(-elapsed // record["refresh"])}


def sequence_steps(presented):
    """Count the steps between retrace counters in display order."""
    steps = {}
    previous = None
    for _, sequence in sorted(presented):
        if previous is not None:
            step = sequence - previous
            steps[step] = steps.get(step, 0) + 1
        previous = sequence
    return steps


def breakdown_intervals(events, frequency, marks):
    """Interval values for the steps between the ink breakdown marks.

    The marks are taken in the order the frame passes them, starting at
    stroke_paint and ending at projection_update. A mark that is missing or
    later than the projection update is skipped, so the neighbouring steps
    span the gap. Probe files written before the marks existed produce no
    steps.
    """
    if "stroke_paint" not in marks or "projection_update" not in marks:
        return {}
    limit = LIMIT_MS * frequency / 1000.0
    series = {name: [entry[0] for entry in events.get(name, [])]
              for name in INK_BREAKDOWN_MARKERS}
    cursor = marks["stroke_paint"]
    found = []
    for name in INK_BREAKDOWN_MARKERS:
        value = first_after(series[name], cursor, limit)
        if value is None or value > marks["projection_update"]:
            continue
        found.append((name, value))
        cursor = value
    points = ([("stroke_paint", marks["stroke_paint"])] + found +
              [("projection_update", marks["projection_update"])])
    values = {}
    for (start, first), (end, second) in zip(points, points[1:]):
        duration = (second - first) * 1000.0 / frequency
        values["%s_to_%s" % (start, end)] = (
            duration if duration <= LIMIT_MS else None)
    return values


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
    if kind == "ink":
        values.update(breakdown_intervals(events, frequency, marks))
    return values


def interval_keys(kind, receive):
    """Reported interval keys, with the ink steps after the total interval."""
    keys = []
    for pair in chain_for(kind, receive):
        keys.append("%s_to_%s" % pair)
        if kind == "ink" and pair == ("stroke_paint", "projection_update"):
            points = (["stroke_paint"] + list(INK_BREAKDOWN_MARKERS) +
                      ["projection_update"])
            keys.extend("%s_to_%s" % step for step in zip(points, points[1:]))
    return keys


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
    _, replies = presentation_records(events)
    order = presentation_index(replies)
    presentation_limit = PRESENTATION_MATCH_MS * frequency / 1000.0
    presentation = {kind: {"cycles": {}, "frames": 0, "missing": 0} for kind in latencies}
    presented = {kind: [] for kind in latencies}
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
        shown = presentation_of_frame(order, replies, to_ticks(display_ns, frequency),
                                      presentation_limit)
        if shown is None:
            presentation[kind]["missing"] += 1
            continue
        presentation[kind]["frames"] += 1
        cycles = shown["cycles"]
        presentation[kind]["cycles"][cycles] = presentation[kind]["cycles"].get(cycles, 0) + 1
        presented[kind].append((display_ns, shown["sequence"]))
    for kind in latencies:
        presentation[kind]["sequence_steps"] = sequence_steps(presented[kind])
    return {
        "directory": directory,
        "name": os.path.basename(os.path.normpath(directory)),
        "frequency": frequency,
        "metrics": {kind + ".input_to_capture": analyze.describe(values)
                    for kind, values in latencies.items()},
        "intervals": {
            kind: {key: {"n": len(values),
                         "median_ms": statistics.median(values) if values else None,
                         "p95_ms": analyze.percentile(values, 0.95) if values else None}
                   for key, values in collected[kind].items()}
            for kind in collected
        },
        "receive": receive,
        "presentation": presentation,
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
            p95s = [entry.get("p95_ms") for entry in entries]
            present_p95 = [value for value in p95s if value is not None]
            summary["intervals"][kind][key] = {
                "per_run_ms": medians,
                "median_ms": statistics.median(present) if present else None,
                "per_run_p95_ms": p95s,
                "p95_ms": statistics.median(present_p95) if present_p95 else None,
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
    summary["presentation"] = {}
    for kind in ("hover", "ink"):
        merged = {"cycles": {}, "sequence_steps": {}, "frames": 0, "missing": 0}
        for run in runs:
            entry = run.get("presentation", {}).get(kind) or {}
            for key in ("cycles", "sequence_steps"):
                for value, count in entry.get(key, {}).items():
                    merged[key][int(value)] = merged[key].get(int(value), 0) + count
            merged["frames"] += entry.get("frames", 0)
            merged["missing"] += entry.get("missing", 0)
        summary["presentation"][kind] = merged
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
    lines.extend(presentation_report(summary.get("presentation") or {}))
    return "\n".join(lines)


def presentation_report(presentation):
    """Tables of the presentation cycles and the retrace counter steps."""
    lines = []
    for key, title in (("cycles", "presentation cycles"),
                       ("sequence_steps", "presentation sequence steps")):
        values = sorted({value for kind in ("hover", "ink")
                         for value in (presentation.get(kind) or {}).get(key, {})})
        if not values:
            continue
        lines.append(title)
        lines.append("%12s %8s %8s" % (key, "hover", "ink"))
        for value in values:
            row = "%12d" % value
            for kind in ("hover", "ink"):
                row += " %8d" % (presentation.get(kind) or {}).get(key, {}).get(value, 0)
            lines.append(row)
        frames = "%12s" % "frames"
        missing = "%12s" % "missing"
        for kind in ("hover", "ink"):
            entry = presentation.get(kind) or {}
            frames += " %8d" % entry.get("frames", 0)
            missing += " %8d" % entry.get("missing", 0)
        lines.append(frames)
        lines.append(missing)
    return lines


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
