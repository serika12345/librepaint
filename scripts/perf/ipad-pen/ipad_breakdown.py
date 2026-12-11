#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Break the iPad pen input-to-display delay into probe-marked intervals.

A run directory holds probe.csv, inject.csv, capture.csv and the two
clock-*.json calibrations that scripts/perf/ipad-pen/run-ipad.sh writes. For
every captured ink and hover frame the script follows the probe marks that
produced the displayed content:

    input -> ios_pencil_sample -> ios_pencil_receipt -> qt_tablet_move
          -> stroke_paint -> projection_update -> frame_swapped -> display

input is the time the injected pen reached the displayed position (the
capture analyzer's crossing of inject.csv) and display is the captured
frame_ns. ios_pencil_sample is the touch timestamp in the row's extra column
and ios_pencil_receipt is the row's first column, the time the probe recorded
the touch. Hover frames pass through outline_request instead of stroke_paint
and projection_update.

The iPad and the Mac keep separate clocks. clock-*.json maps the iOS uptime of
UITouch.timestamp and CADisplayLink to the Mac clock. On iOS the probe records
CLOCK_UPTIME_RAW, the same uptime, so a probe mark is already on the iOS clock
and no shift is applied. ios_pencil_sample rows carry the sample's iOS uptime
in extra as well, so the row's probe time can be matched to that value.

An interval whose marks are missing from probe.csv is reported as "記録なし"
(not recorded) instead of being inferred.

The fine section splits projection_update to frame_swapped by the marks that
the canvas records around a frame: the projection upload (gl_make_current,
gpu_sync_create), canvas_update_issued, canvas_paint_event, paintgl_begin,
paintgl_end and canvas_about_to_compose. The order is the one the code records,
not the order the marks appear in a list: the upload runs before the canvas
update is issued.

The samples section describes the dispatch of ios_pencil_sample rows: how many
samples one coalesced UIKit touch event carries, the delay of each sample from
its iOS timestamp to the row's probe time, and the interval between Qt moves.
It also reports the merged qt_tablet_move to projection_update interval.

The display section relates frame_swapped to the captured frames: the wait for
the next captured frame, the signal to display delay and the delay left after
that wait.

With several directories the script prints, for every interval, the per-run
median, the median of those medians, the per-run P95 and the median of those
P95 values.

A run counts only when the canvas ran on OpenGL: canvas_backend must be 1 or 2
and no opengl_shader_failure mark may be present. Otherwise the script names
the runs on stderr and exits with status 1, because the QPainter canvas does
not have the pen input path these intervals split and accepts no option to
include it.

Usage: ipad_breakdown.py [--json OUT] RUN_DIR [RUN_DIR ...]
"""

import argparse
import bisect
import json
import os
import statistics
import sys
import unicodedata

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "pen-latency"))
import analyze  # noqa: E402
import capture_analyze  # noqa: E402

# Longest step between two marks of one frame, as in ink_breakdown.py.
LIMIT_MS = analyze.MAX_LINK_MS

PROBE_FREQUENCY = 1_000_000_000
PROBE_MARKERS = ("qt_tablet_move", "stroke_paint", "projection_update",
                 "outline_request", "frame_swapped",
                 "canvas_about_to_compose")
INK_CHAIN = ("ios_pencil_sample", "ios_pencil_receipt", "qt_tablet_move",
             "stroke_paint", "projection_update", "frame_swapped")
HOVER_CHAIN = ("ios_pencil_sample", "ios_pencil_receipt", "qt_tablet_move",
               "outline_request", "frame_swapped")
# Marks between projection_update and frame_swapped, in the order probe.csv
# records them. projection_update hands the update to the canvas, and the
# upload that follows takes the canvas context (gl_make_current), creates the
# upload fence (gpu_sync_create) and then issues the widget update
# (canvas_update_issued). Qt delivers the paint (canvas_paint_event), the paint
# runs from paintgl_begin to paintgl_end, Qt's compositor takes the frame
# (canvas_about_to_compose), and the swap follows. See
# kis_canvas2.cpp, kis_opengl_canvas2.cpp, KisOpenGLContextSwitchLock.cpp and
# kis_opengl_image_textures.cpp.
FINE_MARKERS = ("gl_make_current", "gpu_sync_create", "canvas_update_issued",
                "canvas_paint_event", "paintgl_begin", "paintgl_end",
                "canvas_about_to_compose")
FINE_CHAIN = FINE_MARKERS + ("frame_swapped",)
FINE_POINTS = ("projection_update",) + FINE_CHAIN
# ios_pencil_sample rows marked closer than this belong to one coalesced
# UIKit touch event: the rows of one event are marked within microseconds,
# while the events themselves arrive about one display frame apart.
DISPATCH_GAP_NS = 100_000
# A Qt move closer than this to the previous one is the second event of the
# same dispatch turn; a longer interval waits for the next display frame.
MOVE_BURST_MS = 4.0
# canvas_backend values of the OpenGL canvas: 1 is the QOpenGLWidget canvas and
# 2 the OpenGL child window canvas (libs/ui/canvas/kis_canvas2.cpp). The value 3
# is the QPainter canvas, which does not run the pen input path this script
# splits.
OPENGL_CANVAS_BACKENDS = (1, 2)
# Marks that make a run unusable: a shader compilation failure disables the
# OpenGL canvas and switches the run to QPainter.
ANOMALY_EVENTS = ("opengl_shader_failure",)


def load_calibration(directory):
    """Return (t0_s, offset_ns, slope_ns_per_s) from the clock-*.json files.

    ipad_measure.py writes one point before and one after the strokes. The
    iPad clock drifts against the Mac clock, so the offset is interpolated
    between the two points.
    """
    points = []
    for name in ("clock-before.json", "clock-after.json"):
        path = os.path.join(directory, name)
        if not os.path.exists(path):
            continue
        with open(path, encoding="utf-8") as handle:
            data = json.load(handle)
        if int(data.get("pairs", 0)) <= 0:
            continue
        points.append((float(data["ipad_time_s"]), int(data["offset_ns"])))
    if not points:
        return None
    points.sort()
    t0, offset0 = points[0]
    t1, offset1 = points[-1]
    slope = (offset1 - offset0) / (t1 - t0) if t1 > t0 else 0.0
    return t0, offset0, slope


def offset_at(calibration, time_s):
    """Mac time minus iOS time at a time on the iOS clock."""
    t0, offset0, slope = calibration
    return int(round(offset0 + slope * (time_s - t0)))


def ios_pencil_sample_to_mac(extra_us, calibration):
    return int(extra_us) * 1000 + offset_at(calibration, int(extra_us) / 1e6)


def probe_time_to_mac(time_ns, calibration):
    return time_ns + offset_at(calibration, time_ns / 1e9)


def mark_series(events, calibration):
    """Every chain mark on the Mac clock; empty without a calibration.

    A sample row gives two marks: its extra column is the touch timestamp and
    its first column is the receipt. Both lists are ordered by the touch
    timestamp, so an index picks the receipt of the same row.
    """
    if calibration is None:
        return {}
    series = {}
    for name in tuple(PROBE_MARKERS) + tuple(FINE_MARKERS):
        series[name] = sorted(probe_time_to_mac(entry[0], calibration)
                              for entry in events.get(name, []))
    rows = sorted(events.get("ios_pencil_sample", []),
                  key=lambda entry: entry[3])
    series["ios_pencil_sample"] = [
        ios_pencil_sample_to_mac(entry[3], calibration) for entry in rows]
    series["ios_pencil_receipt"] = [
        probe_time_to_mac(entry[0], calibration) for entry in rows]
    return series


def interval_keys(chain):
    points = ("input",) + tuple(chain) + ("display",)
    return ["%s_to_%s" % (start, end) for start, end in zip(points, points[1:])]


def frame_marks(series, chain, input_ns, display_ns):
    """The marks found for one captured frame, keyed by mark name.

    A missing mark is skipped and the next mark is looked for after the last
    one that was found, as in ink_breakdown.py.
    """
    limit = LIMIT_MS * 1e6
    marks = {"input": input_ns}
    cursor = input_ns
    for name in chain:
        if name == "ios_pencil_receipt":
            continue
        times = series.get(name, [])
        index = bisect.bisect_left(times, cursor)
        if not (index < len(times) and times[index] - cursor <= limit
                and times[index] <= display_ns):
            continue
        marks[name] = times[index]
        cursor = times[index]
        if name != "ios_pencil_sample":
            continue
        # The receipt is the first column of the same row, at the same index
        # because both lists are ordered by the touch timestamp.
        receipts = series.get("ios_pencil_receipt", [])
        if (index < len(receipts) and receipts[index] - cursor <= limit
                and receipts[index] <= display_ns):
            marks["ios_pencil_receipt"] = receipts[index]
            cursor = receipts[index]
    return marks


def intervals_from_marks(marks, points):
    """Interval values in milliseconds for adjacent points of a chain."""
    values = {}
    for start, end in zip(points, points[1:]):
        first, second = marks.get(start), marks.get(end)
        key = "%s_to_%s" % (start, end)
        if first is None or second is None or second < first:
            values[key] = None
            continue
        values[key] = (second - first) / 1e6
    return values


def frame_intervals(series, chain, input_ns, display_ns):
    """Interval values in milliseconds for one captured frame.

    A missing mark is skipped and the next mark is looked for after the last
    one that was found, as in ink_breakdown.py. The interval of a missing mark
    is None.
    """
    marks = frame_marks(series, chain, input_ns, display_ns)
    if display_ns >= max(marks.values()):
        marks["display"] = display_ns
    return intervals_from_marks(marks, ("input",) + tuple(chain) + ("display",))


def describe_ms(values):
    return {
        "n": len(values),
        "median_ms": statistics.median(values) if values else None,
        "p95_ms": analyze.describe(values).get("p95"),
    }


def batching(events):
    """Dispatch statistics of the ios_pencil_sample rows of one run."""
    rows = events.get("ios_pencil_sample", [])
    moves = [entry[0] for entry in events.get("qt_tablet_move", [])]
    ages = [(entry[0] - entry[3] * 1000) / 1e6 for entry in rows]
    groups = []
    for entry in rows:
        if groups and entry[0] - groups[-1][-1][0] <= DISPATCH_GAP_NS:
            groups[-1].append(entry)
        else:
            groups.append([entry])
    per_dispatch = [len(group) for group in groups]
    intervals = [(end - start) / 1e6 for start, end in zip(moves, moves[1:])]
    same_turn = [value for value in intervals if value < MOVE_BURST_MS]
    next_frame = [value for value in intervals if value >= MOVE_BURST_MS]
    ages_stats = describe_ms(ages)
    move_count = len(moves)
    return {
        "ios_pencil_sample_age": {
            "n": ages_stats["n"],
            "median": ages_stats["median_ms"],
            "p95": ages_stats["p95_ms"],
            "unit": "ms",
        },
        "qt_tablet_move_interval": {
            "n": len(intervals),
            "median": statistics.median(intervals) if intervals else None,
            "p95": analyze.describe(intervals).get("p95"),
            "unit": "ms",
        },
        "qt_tablet_move_interval_below_4ms": {
            "n": len(same_turn),
            "median": statistics.median(same_turn) if same_turn else None,
            "p95": analyze.describe(same_turn).get("p95"),
            "unit": "ms",
        },
        "qt_tablet_move_interval_from_4ms": {
            "n": len(next_frame),
            "median": statistics.median(next_frame) if next_frame else None,
            "p95": analyze.describe(next_frame).get("p95"),
            "unit": "ms",
        },
        "ios_pencil_samples_per_dispatch": {
            "n": len(per_dispatch),
            "median": statistics.median(per_dispatch) if per_dispatch else None,
            "unit": "count",
        },
        "ios_pencil_samples_per_qt_tablet_move": {
            "n": move_count,
            "median": len(rows) / move_count if move_count else None,
            "unit": "count",
        },
    }


def chain_for(kind):
    return INK_CHAIN if kind == "ink" else HOVER_CHAIN


def run_breakdown(directory, exclude_frames=None):
    """Per-run hover and ink metrics, interval medians and P95 values.

    exclude_frames holds captured frame times whose samples are left out; the
    display after a capture drop is one such frame.
    """
    excluded = exclude_frames or set()
    probe = os.path.join(directory, "probe.csv")
    if not os.path.exists(probe):
        raise SystemExit("%s: probe.csv is required" % directory)
    frequency, events = analyze.load_probe(probe)
    if frequency != PROBE_FREQUENCY:
        raise SystemExit("%s: probe.csv must use the 1 GHz clock" % directory)
    calibration = load_calibration(directory)
    series = mark_series(events, calibration)
    frame_times, _, _, samples = capture_analyze.frame_samples(directory)

    latencies = {"hover": [], "ink": []}
    collected = {kind: {key: [] for key in interval_keys(chain_for(kind))}
                 for kind in latencies}
    fine = {"%s_to_%s" % (start, end): []
            for start, end in zip(FINE_POINTS, FINE_POINTS[1:])}
    merged = []
    display_delay = []
    display_wait = []
    display_after_wait = []
    for sample in samples:
        kind, display_ns, input_ns = sample[0], sample[1], sample[2]
        if kind not in collected or display_ns in excluded:
            continue
        chain = chain_for(kind)
        latencies[kind].append((display_ns - input_ns) / 1e6)
        marks = frame_marks(series, chain, input_ns, display_ns)
        if display_ns >= max(marks.values()):
            marks["display"] = display_ns
        values = intervals_from_marks(
            marks, ("input",) + tuple(chain) + ("display",))
        for key in collected[kind]:
            value = values.get(key)
            if value is not None:
                collected[kind][key].append(value)
        if kind != "ink":
            continue
        if "qt_tablet_move" in marks and "projection_update" in marks:
            merged.append(
                (marks["projection_update"] - marks["qt_tablet_move"]) / 1e6)
        swapped = marks.get("frame_swapped")
        if "projection_update" in marks:
            limit_ns = display_ns if swapped is None else min(display_ns, swapped)
            fine_marks = frame_marks(series, FINE_CHAIN,
                                     marks["projection_update"], limit_ns)
            fine_marks["projection_update"] = marks["projection_update"]
            for key, value in intervals_from_marks(
                    fine_marks, FINE_POINTS).items():
                if value is not None:
                    fine[key].append(value)
        if swapped is not None and frame_times:
            index = bisect.bisect_right(frame_times, swapped)
            if index < len(frame_times):
                wait = frame_times[index] - swapped
                if display_ns >= swapped:
                    display_delay.append((display_ns - swapped) / 1e6)
                    display_wait.append(wait / 1e6)
                    display_after_wait.append(
                        (display_ns - swapped - wait) / 1e6)

    swaps = series.get("frame_swapped", [])
    swap_intervals = [(end - start) / 1e6
                      for start, end in zip(swaps, swaps[1:])]
    capture_intervals = [(end - start) / 1e6
                         for start, end in zip(frame_times, frame_times[1:])
                         ] if frame_times else []
    return {
        "directory": directory,
        "name": os.path.basename(os.path.normpath(directory)),
        "frequency": frequency,
        "clock": None if calibration is None else {
            "offset_t0_s": calibration[0],
            "offset_ns": calibration[1],
            "slope_ns_per_s": calibration[2],
        },
        "metrics": {kind + ".input_to_capture": analyze.describe(values)
                    for kind, values in latencies.items()},
        "intervals": {
            kind: {key: describe_ms(values)
                   for key, values in collected[kind].items()}
            for kind in collected
        },
        "fine": {key: describe_ms(values) for key, values in fine.items()},
        "auxiliary": {
            "qt_tablet_move_to_projection_update": describe_ms(merged),
        },
        "display": {
            "frame_swapped_to_display": describe_ms(display_delay),
            "frame_swapped_to_next_capture": describe_ms(display_wait),
            "display_after_next_capture": describe_ms(display_after_wait),
            "capture_interval": describe_ms(capture_intervals),
            "frame_swapped_interval": describe_ms(swap_intervals),
        },
        "batching": batching(events),
        "canvas_backend": [int(entry[1])
                           for entry in events.get("canvas_backend", [])],
        "anomaly_counts": {name: len(events.get(name, []))
                           for name in ANOMALY_EVENTS},
    }


def run_anomalies(run):
    """Reasons a run cannot be measured, one message per condition.

    A run measures the OpenGL canvas only when canvas_backend is 1 or 2 and no
    shader compilation failure disabled OpenGL during the run.
    """
    anomalies = []
    backends = run.get("canvas_backend") or []
    if not backends:
        anomalies.append("canvas_backend 記録なし")
    outside = [value for value in backends
               if value not in OPENGL_CANVAS_BACKENDS]
    if outside:
        anomalies.append("canvas_backend=%s"
                         % ",".join(str(value) for value in outside))
    counts = run.get("anomaly_counts") or {}
    for name in ANOMALY_EVENTS:
        count = counts.get(name, 0)
        if count:
            anomalies.append("%s %d件" % (name, count))
    return anomalies


def merge_ms(per_run):
    """Merge a metric dict of one section over the runs."""
    keys = []
    for run in per_run:
        for key in run:
            if key not in keys:
                keys.append(key)
    merged = {}
    for key in keys:
        entries = [run.get(key, {}) for run in per_run]
        medians = [entry.get("median_ms") for entry in entries]
        p95s = [entry.get("p95_ms") for entry in entries]
        present = [value for value in medians if value is not None]
        present95 = [value for value in p95s if value is not None]
        merged[key] = {
            "per_run_ms": medians,
            "median_ms": statistics.median(present) if present else None,
            "p95_per_run_ms": p95s,
            "p95_ms": statistics.median(present95) if present95 else None,
            "n": sum(entry.get("n", 0) for entry in entries
                     if entry.get("median_ms") is not None),
        }
    return merged


def merge_counts(per_run):
    """Merge a count dict over the runs; each run contributes its median."""
    keys = []
    for run in per_run:
        for key in run:
            if key not in keys:
                keys.append(key)
    merged = {}
    for key in keys:
        entries = [run.get(key, {}) for run in per_run]
        values = [entry.get("median") for entry in entries]
        p95s = [entry.get("p95") for entry in entries]
        present = [value for value in values if value is not None]
        present95 = [value for value in p95s if value is not None]
        merged[key] = {
            "per_run": values,
            "median": statistics.median(present) if present else None,
            "p95": statistics.median(present95) if present95 else None,
            "unit": next((entry["unit"] for entry in entries if "unit" in entry),
                         "count"),
            "n": sum(entry.get("n", 0) for entry in entries),
        }
    return merged


def summarize(runs):
    """Merge per-run results; None stands for an unrecorded interval."""
    summary = {"runs": runs, "intervals": {}, "metrics": {}}
    for kind in ("hover", "ink"):
        summary["intervals"][kind] = merge_ms(
            [run["intervals"][kind] for run in runs])
        for metric in ("p50", "p95"):
            values = [run["metrics"][kind + ".input_to_capture"].get(metric)
                      for run in runs]
            present = [value for value in values if value is not None]
            summary["metrics"][kind + ".input_to_capture." + metric] = {
                "per_run_ms": values,
                "median_ms": statistics.median(present) if present else None,
            }
    summary["fine"] = merge_ms([run["fine"] for run in runs])
    summary["auxiliary"] = merge_ms([run["auxiliary"] for run in runs])
    summary["display"] = merge_ms([run["display"] for run in runs])
    summary["batching"] = merge_counts([run["batching"] for run in runs])
    return summary


def format_value(value):
    return "記録なし" if value is None else "%.2f" % value


def text_width(text):
    """Display width, with the wide characters of "記録なし" counted as two."""
    return sum(2 if unicodedata.east_asian_width(character) in ("W", "F") else 1
               for character in text)


def pad(text, width, left=False):
    gap = " " * max(0, width - text_width(text))
    return text + gap if left else gap + text


def format_ms_table(title, entries, runs):
    width = max([len(key) for key in entries] + [12])
    header = pad(title, width, left=True)
    header += "".join(" %8d" % number for number in range(1, len(runs) + 1))
    header += " %10s %10s %6s" % ("median", "p95", "n")
    lines = [header]
    for key, entry in entries.items():
        row = pad(key, width, left=True)
        row += "".join(" %s" % pad(format_value(value), 8)
                       for value in entry["per_run_ms"])
        row += " %s %s %s" % (pad(format_value(entry["median_ms"]), 10),
                              pad(format_value(entry["p95_ms"]), 10),
                              pad(str(entry["n"]), 6))
        lines.append(row)
    return lines


def format_counts_table(title, entries, runs):
    width = max([len(key) for key in entries] + [12])
    header = pad(title, width, left=True)
    header += "".join(" %8d" % number for number in range(1, len(runs) + 1))
    header += " %10s %10s %6s" % ("median", "p95", "n")
    lines = [header]
    for key, entry in entries.items():
        fmt = "%d" if entry.get("unit") == "count" else "%.2f"
        row = pad(key, width, left=True)
        for value in entry["per_run"]:
            text = "記録なし" if value is None else fmt % value
            row += " %s" % pad(text, 8)
        median = entry["median"]
        p95 = entry.get("p95")
        row += " %s %s %s" % (
            pad("記録なし" if median is None else fmt % median, 10),
            pad("記録なし" if p95 is None else fmt % p95, 10),
            pad(str(entry["n"]), 6))
        lines.append(row)
    return lines


def format_report(summary):
    runs = summary["runs"]
    lines = []
    for number, run in enumerate(runs, 1):
        metric = run["metrics"]
        hover = metric["hover.input_to_capture"]
        ink = metric["ink.input_to_capture"]
        clock = run["clock"]
        lines.append("run %d %s" % (number, run["name"]))
        if clock is None:
            lines.append("  clock 記録なし")
        else:
            lines.append("  clock offset %.3f s slope %.1f ns/s" % (
                clock["offset_ns"] / 1e9, clock["slope_ns_per_s"]))
        lines.append("  hover input_to_capture n=%d p50=%s p95=%s" % (
            hover.get("n", 0), format_value(hover.get("p50")),
            format_value(hover.get("p95"))))
        lines.append("  ink   input_to_capture n=%d p50=%s p95=%s" % (
            ink.get("n", 0), format_value(ink.get("p50")),
            format_value(ink.get("p95"))))
        backends = ",".join(str(value)
                            for value in run.get("canvas_backend") or [])
        counts = run.get("anomaly_counts") or {}
        lines.append("  canvas_backend %s %s" % (
            backends or "記録なし",
            " ".join("%s %d" % (name, counts.get(name, 0))
                     for name in ANOMALY_EVENTS)))
    for kind in ("hover", "ink"):
        intervals = summary["intervals"][kind]
        if not intervals:
            continue
        lines.extend(format_ms_table(kind, intervals, runs))
    lines.append("")
    lines.extend(format_ms_table("fine", summary["fine"], runs))
    lines.append("")
    lines.extend(format_ms_table("auxiliary", summary["auxiliary"], runs))
    lines.append("")
    lines.extend(format_counts_table("samples", summary["batching"], runs))
    lines.append("")
    lines.extend(format_ms_table("display", summary["display"], runs))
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
    anomalies = ["run %d %s: %s" % (number, run["name"], message)
                 for number, run in enumerate(runs, 1)
                 for message in run_anomalies(run)]
    for line in anomalies:
        print("異常: " + line, file=sys.stderr)
    return 1 if anomalies else 0


if __name__ == "__main__":
    sys.exit(main())
