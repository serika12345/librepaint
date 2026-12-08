#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Break the iPad pen input-to-display delay into probe-marked intervals.

A run directory holds probe.csv, inject.csv, capture.csv and the two
clock-*.json calibrations that scripts/perf/ipad-pen/run-ipad.sh writes. For
every captured ink and hover frame the script follows the probe marks that
produced the displayed content:

    input -> ios_pencil_sample -> qt_tablet_move -> stroke_paint
          -> projection_update -> frame_swapped -> display

input is the time the injected pen reached the displayed position (the
capture analyzer's crossing of inject.csv) and display is the captured
frame_ns. Hover frames pass through outline_request instead of stroke_paint
and projection_update.

The iPad and the Mac keep separate clocks. clock-*.json maps the iOS uptime of
UITouch.timestamp and CADisplayLink to the Mac clock. The probe's own clock
(std::chrono::steady_clock) is not that uptime: it also counts the time the
device spent asleep. ios_pencil_sample rows carry the sample's iOS uptime in
extra, so the difference between that value and the row's probe time gives the
shift between the two clocks. The largest difference is the row with the
smallest dispatch delay, so it is the closest estimate of the shift.

An interval whose marks are missing from probe.csv is reported as "記録なし"
(not recorded) instead of being inferred.

With several directories the script prints, for every interval, the per-run
median, the median of those medians, the per-run P95 and the median of those
P95 values.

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
                 "outline_request", "frame_swapped")
INK_CHAIN = ("ios_pencil_sample", "qt_tablet_move", "stroke_paint",
             "projection_update", "frame_swapped")
HOVER_CHAIN = ("ios_pencil_sample", "qt_tablet_move", "outline_request",
               "frame_swapped")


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


def probe_shift(events):
    """iOS time minus probe time, in nanoseconds, or None without samples.

    A touch is timestamped by the system before Qt records the mark, so the
    difference of a row is the shift minus the dispatch delay. The largest
    value has the smallest delay.
    """
    rows = events.get("ios_pencil_sample", [])
    if not rows:
        return None
    return max(entry[3] * 1000 - entry[0] for entry in rows)


def ios_pencil_sample_to_mac(extra_us, calibration):
    return int(extra_us) * 1000 + offset_at(calibration, int(extra_us) / 1e6)


def probe_time_to_mac(time_ns, shift, calibration):
    ios_ns = time_ns + shift
    return ios_ns + offset_at(calibration, ios_ns / 1e9)


def mark_series(events, calibration, shift):
    """Every chain mark on the Mac clock; empty when the clocks are unknown."""
    if calibration is None or shift is None:
        return {}
    series = {}
    for name in PROBE_MARKERS:
        series[name] = sorted(probe_time_to_mac(entry[0], shift, calibration)
                              for entry in events.get(name, []))
    series["ios_pencil_sample"] = sorted(
        ios_pencil_sample_to_mac(entry[3], calibration)
        for entry in events.get("ios_pencil_sample", []))
    return series


def interval_keys(chain):
    points = ("input",) + tuple(chain) + ("display",)
    return ["%s_to_%s" % (start, end) for start, end in zip(points, points[1:])]


def frame_intervals(series, chain, input_ns, display_ns):
    """Interval values in milliseconds for one captured frame.

    A missing mark is skipped and the next mark is looked for after the last
    one that was found, as in ink_breakdown.py. The interval of a missing mark
    is None.
    """
    limit = LIMIT_MS * 1e6
    marks = {"input": input_ns}
    cursor = input_ns
    for name in chain:
        times = series.get(name, [])
        index = bisect.bisect_left(times, cursor)
        if (index < len(times) and times[index] - cursor <= limit
                and times[index] <= display_ns):
            marks[name] = times[index]
            cursor = times[index]
    if display_ns >= cursor:
        marks["display"] = display_ns
    values = {}
    for start, end in zip(("input",) + tuple(chain),
                          tuple(chain) + ("display",)):
        first, second = marks.get(start), marks.get(end)
        key = "%s_to_%s" % (start, end)
        if first is None or second is None or second < first:
            values[key] = None
            continue
        values[key] = (second - first) / 1e6
    return values


def chain_for(kind):
    return INK_CHAIN if kind == "ink" else HOVER_CHAIN


def run_breakdown(directory):
    """Per-run hover and ink metrics, interval medians and P95 values."""
    probe = os.path.join(directory, "probe.csv")
    if not os.path.exists(probe):
        raise SystemExit("%s: probe.csv is required" % directory)
    frequency, events = analyze.load_probe(probe)
    if frequency != PROBE_FREQUENCY:
        raise SystemExit("%s: probe.csv must use the 1 GHz clock" % directory)
    calibration = load_calibration(directory)
    shift = probe_shift(events)
    series = mark_series(events, calibration, shift)
    _, _, _, samples = capture_analyze.frame_samples(directory)

    latencies = {"hover": [], "ink": []}
    collected = {kind: {key: [] for key in interval_keys(chain_for(kind))}
                 for kind in latencies}
    for sample in samples:
        kind, display_ns, input_ns = sample[0], sample[1], sample[2]
        if kind not in collected:
            continue
        latencies[kind].append((display_ns - input_ns) / 1e6)
        values = frame_intervals(series, chain_for(kind), input_ns, display_ns)
        for key in collected[kind]:
            value = values.get(key)
            if value is not None:
                collected[kind][key].append(value)
    return {
        "directory": directory,
        "name": os.path.basename(os.path.normpath(directory)),
        "frequency": frequency,
        "clock": None if calibration is None or shift is None else {
            "offset_t0_s": calibration[0],
            "offset_ns": calibration[1],
            "slope_ns_per_s": calibration[2],
            "probe_shift_ms": shift / 1e6,
        },
        "metrics": {kind + ".input_to_capture": analyze.describe(values)
                    for kind, values in latencies.items()},
        "intervals": {
            kind: {key: {
                "n": len(values),
                "median_ms": statistics.median(values) if values else None,
                "p95_ms": analyze.describe(values).get("p95"),
            } for key, values in collected[kind].items()}
            for kind in collected
        },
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
            p95s = [entry.get("p95_ms") for entry in entries]
            present = [value for value in medians if value is not None]
            present95 = [value for value in p95s if value is not None]
            summary["intervals"][kind][key] = {
                "per_run_ms": medians,
                "median_ms": statistics.median(present) if present else None,
                "p95_per_run_ms": p95s,
                "p95_ms": statistics.median(present95) if present95 else None,
                "n": sum(entry.get("n", 0) for entry in entries
                         if entry.get("median_ms") is not None),
            }
        for metric in ("p50", "p95"):
            values = [run["metrics"][kind + ".input_to_capture"].get(metric)
                      for run in runs]
            present = [value for value in values if value is not None]
            summary["metrics"][kind + ".input_to_capture." + metric] = {
                "per_run_ms": values,
                "median_ms": statistics.median(present) if present else None,
            }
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
            lines.append("  clock offset %.3f s slope %.1f ns/s probe shift %.3f s" % (
                clock["offset_ns"] / 1e9, clock["slope_ns_per_s"],
                clock["probe_shift_ms"] / 1e3))
        lines.append("  hover input_to_capture n=%d p50=%s p95=%s" % (
            hover.get("n", 0), format_value(hover.get("p50")),
            format_value(hover.get("p95"))))
        lines.append("  ink   input_to_capture n=%d p50=%s p95=%s" % (
            ink.get("n", 0), format_value(ink.get("p50")),
            format_value(ink.get("p95"))))
    for kind in ("hover", "ink"):
        intervals = summary["intervals"][kind]
        if not intervals:
            continue
        width = max([len(key) for key in intervals] + [12])
        header = pad(kind, width, left=True)
        header += "".join(" %8d" % number for number in range(1, len(runs) + 1))
        header += " %10s %10s %6s" % ("median", "p95", "n")
        lines.append(header)
        for key, entry in intervals.items():
            row = pad(key, width, left=True)
            row += "".join(" %s" % pad(format_value(value), 8)
                           for value in entry["per_run_ms"])
            row += " %s %s %s" % (pad(format_value(entry["median_ms"]), 10),
                                  pad(format_value(entry["p95_ms"]), 10),
                                  pad(str(entry["n"]), 6))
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
