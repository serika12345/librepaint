#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Report how the Android ink latency changes during long strokes.

Reads one latency.sh run directory or its latency.csv and uses the
input_to_scan estimate of front6_scan.py as the ink latency: the kernel input
time to the first panel scan that reaches the drawn row after the frame is
finished. For each contact stroke it reports:

- the median and P95 of input_to_scan in every one-second bin of the stroke,
- the slope of a linear regression against the elapsed stroke time in ms/s,
- the median of the first two seconds, the median of the last two seconds
  and their difference,
- the time from the last stroke input to the last displayed update, when the
  record has the marks for it.

The panel transform comes from dumpsys SurfaceFlinger while a stroke runs.
Without --panel the script looks for surfaceflinger-during.txt next to
latency.csv. If neither exists it falls back to the display size in meta.txt
without a rotation transform.

Usage:
  lag_over_stroke.py RUN_DIR [--panel FILE] [--json OUT]
  lag_over_stroke.py latency.csv [--panel FILE] [--json OUT]
"""

import argparse
import bisect
import collections
import json
import math
import os
import statistics
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PEN_LATENCY = os.path.normpath(os.path.join(HERE, "..", "pen-latency"))
sys.path.insert(0, PEN_LATENCY)
sys.path.insert(0, HERE)
import analyze  # noqa: E402
import analyze_latency  # noqa: E402
import front6_scan  # noqa: E402


def load_run(path):
    """Load one measurement directory or its latency.csv."""
    if os.path.isdir(path):
        directory = path
        csv_path = os.path.join(directory, "latency.csv")
    else:
        directory = os.path.dirname(os.path.abspath(path))
        csv_path = path
    if os.path.abspath(csv_path) != os.path.abspath(os.path.join(directory, "latency.csv")):
        raise SystemExit("error: expected a run directory or its latency.csv: %s" % path)
    return analyze_latency.load_run(directory)


def fallback_panel(run):
    display = run["meta"].get("display", "")
    try:
        width, height = (int(value) for value in display.lower().split("x"))
    except ValueError:
        width, height = 0, 0
    if width <= 0 or height <= 0:
        return None
    return {
        "matrix": [1.0, 0.0, 0.0, 0.0, 1.0, 0.0],
        "width": width,
        "height": height,
        "layer_width": width,
        "layer_height": height,
        "fallback": True,
    }


def load_panel(run, panel_path):
    directory = run["directory"]
    if panel_path is None:
        candidate = os.path.join(directory, "surfaceflinger-during.txt")
        if os.path.exists(candidate):
            panel_path = candidate
    if panel_path is not None and os.path.exists(panel_path):
        panel = front6_scan.display_panel(panel_path)
        if panel is None:
            raise SystemExit("error: no display transform in %s" % panel_path)
        return panel
    panel = fallback_panel(run)
    if panel is None:
        raise SystemExit("error: no panel transform and no display size in meta.txt")
    return panel


def scan_samples(run, panel):
    """Return (samples, drawn_samples, spans) for every counted contact frame."""
    events = run["events"]
    times = run["times"]
    spans = analyze_latency.contact_spans(events)
    paints = times.get("paintgl_begin", [])
    projection_times = times.get("projection_update", [])
    frame_swaps = times.get("frame_swapped", [])
    vsyncs, period = front6_scan.vsync_grid(run)
    if not vsyncs or period <= 0:
        return [], [], spans

    drawn_marks = sorted(events.get("stroke_drawn", []),
                         key=lambda entry: entry[0])
    drawn_times = [entry[0] for entry in drawn_marks]

    marks = []
    for event in ("android_front_buffer_finish", "android_contact_frame"):
        for entry in events.get(event, []):
            marks.append((entry[0], entry[1], entry[2], int(entry[3]), event))
    samples = []
    drawn_samples = []
    last_update = None
    for mark_time, x, y, kernel_ns, event in sorted(marks):
        if not analyze_latency.in_contact(spans, mark_time):
            continue
        paint_index = bisect.bisect_right(paints, mark_time) - 1
        if paint_index < 0:
            continue
        begin = paints[paint_index]
        if mark_time - begin > analyze_latency.LINK_LIMIT_NS:
            continue
        update = analyze_latency.entry_before(
            events.get("projection_update", []), projection_times, begin)
        if update is None or begin - update[0] > analyze_latency.LINK_LIMIT_NS:
            continue
        if update[0] == last_update:
            continue
        last_update = update[0]

        panel_x, panel_y = front6_scan.panel_point(panel, x, y)
        if not 0 <= panel_y <= panel["height"]:
            continue
        fraction = panel_y / panel["height"]
        present_ns = None
        if event == "android_front_buffer_finish":
            scan_ns = front6_scan.first_scan(vsyncs, period, mark_time, fraction)
            if scan_ns is None:
                continue
        else:
            swap_index = bisect.bisect_left(frame_swaps, mark_time)
            if swap_index >= len(frame_swaps):
                continue
            present = analyze_latency.frame_for_swap(run, frame_swaps[swap_index])
            if present is None:
                continue
            present_ns = present["present_ns"]
            scan_ns = present_ns + fraction * period

        stroke = analyze_latency.stroke_index(spans, mark_time)
        if (0 <= mark_time - kernel_ns <= analyze_latency.LINK_LIMIT_NS
                and (present_ns is None
                     or 0 <= present_ns - kernel_ns
                     <= analyze_latency.LINK_LIMIT_NS)):
            samples.append({
                "stroke": stroke + 1,
                "elapsed_s": (kernel_ns - spans[stroke][0]) / 1e9,
                "latency_ms": (scan_ns - kernel_ns) / 1e6,
                "input_ns": kernel_ns,
                "update_ns": scan_ns,
                "mark_time": mark_time,
                "x": panel_x,
                "row_fraction": fraction,
            })

        if drawn_times:
            drawn_index = bisect.bisect_right(drawn_times, mark_time) - 1
            if drawn_index >= 0:
                drawn_time, _drawn_x, _drawn_y, drawn_input = \
                    drawn_marks[drawn_index][:4]
                drawn_input = int(drawn_input)
                if (drawn_time >= spans[stroke][0]
                        and 0 <= scan_ns - drawn_input
                        <= analyze_latency.LINK_LIMIT_NS):
                    drawn_samples.append({
                        "stroke": stroke + 1,
                        "elapsed_s": (drawn_input - spans[stroke][0]) / 1e9,
                        "latency_ms": (scan_ns - drawn_input) / 1e6,
                        "input_ns": drawn_input,
                        "update_ns": scan_ns,
                        "mark_time": mark_time,
                        "drawn_time": drawn_time,
                        "x": panel_x,
                        "row_fraction": fraction,
                    })
    return samples, drawn_samples, spans


def input_to_scan_samples(run, panel):
    """Return the input_to_scan samples of every counted contact frame."""
    samples, _drawn_samples, spans = scan_samples(run, panel)
    return samples, spans


def drawn_point_samples(run, panel):
    """Return the drawn point input time to scan samples of counted frames."""
    _samples, drawn_samples, spans = scan_samples(run, panel)
    return drawn_samples, spans


def slope(xs, ys):
    """Least squares slope of ys against xs, or None when undefined."""
    count = len(xs)
    if count < 2:
        return None
    mean_x = sum(xs) / count
    mean_y = sum(ys) / count
    denominator = sum((x - mean_x) ** 2 for x in xs)
    if denominator == 0.0:
        return None
    numerator = sum((x - mean_x) * (y - mean_y) for x, y in zip(xs, ys))
    return numerator / denominator


def describe_bins(stroke_samples):
    bins = collections.defaultdict(list)
    for sample in stroke_samples:
        second = int(math.floor(max(0.0, sample["elapsed_s"])))
        bins[second].append(sample["latency_ms"])
    described = []
    for second in sorted(bins):
        values = bins[second]
        described.append({
            "second": second,
            "n": len(values),
            "p50": statistics.median(values),
            "p95": analyze.percentile(values, 0.95),
        })
    return described


def last_input_to_update_ms(run, span, stroke_samples):
    events = run["events"]
    inputs = events.get("android_ink_input", [])
    start, end = span
    in_stroke = [entry for entry in inputs if start <= entry[0] <= end]
    if not in_stroke or not stroke_samples:
        return None
    last_input = max(in_stroke, key=lambda entry: entry[0])
    last_update = max(sample["update_ns"] for sample in stroke_samples)
    return (last_update - last_input[3]) / 1e6


def analyze_stroke(run, span, index, stroke_samples):
    duration_s = (span[1] - span[0]) / 1e9
    values = [sample["latency_ms"] for sample in stroke_samples]
    elapsed = [sample["elapsed_s"] for sample in stroke_samples]
    first = [sample["latency_ms"] for sample in stroke_samples
             if sample["elapsed_s"] <= 2.0]
    last = [sample["latency_ms"] for sample in stroke_samples
            if sample["elapsed_s"] >= duration_s - 2.0]
    first_median = statistics.median(first) if first else None
    last_median = statistics.median(last) if last else None
    difference = (last_median - first_median
                  if first_median is not None and last_median is not None else None)
    return {
        "stroke": index + 1,
        "n": len(values),
        "duration_s": duration_s,
        "bins": describe_bins(stroke_samples),
        "slope_ms_per_s": slope(elapsed, values),
        "first2_median_ms": first_median,
        "last2_median_ms": last_median,
        "last2_minus_first2_ms": difference,
        "last_input_to_last_update_ms": last_input_to_update_ms(
            run, span, stroke_samples),
    }


def report(run, panel):
    samples, drawn_samples, spans = scan_samples(run, panel)
    by_stroke = collections.defaultdict(list)
    for sample in samples:
        by_stroke[sample["stroke"]].append(sample)
    drawn_by_stroke = collections.defaultdict(list)
    for sample in drawn_samples:
        drawn_by_stroke[sample["stroke"]].append(sample)
    strokes = []
    drawn_strokes = []
    for index, span in enumerate(spans):
        strokes.append(analyze_stroke(
            run, span, index, by_stroke.get(index + 1, [])))
        drawn_strokes.append(analyze_stroke(
            run, span, index, drawn_by_stroke.get(index + 1, [])))
    _, period = front6_scan.vsync_grid(run)
    return {
        "run": run["name"],
        "panel": {
            "width": panel["width"],
            "height": panel["height"],
            "layer_width": panel.get("layer_width", panel["width"]),
            "layer_height": panel.get("layer_height", panel["height"]),
            "matrix": panel["matrix"],
            "fallback": bool(panel.get("fallback")),
        },
        "refresh_period_ms": period / 1e6 if period else None,
        "normal_present_row": "android_present",
        "strokes": strokes,
        "drawn_strokes": drawn_strokes,
    }


def format_value(value, digits=3):
    return "-" if value is None else ("%." + str(digits) + "f") % value


def print_stroke(prefix, stroke):
    print("%s: samples=%d duration=%.2fs slope=%s ms/s "
          "first2=%s last2=%s diff=%s last_input_to_update=%s ms" % (
              prefix, stroke["n"], stroke["duration_s"],
              format_value(stroke["slope_ms_per_s"]),
              format_value(stroke["first2_median_ms"]),
              format_value(stroke["last2_median_ms"]),
              format_value(stroke["last2_minus_first2_ms"]),
              format_value(stroke["last_input_to_last_update_ms"])))


def print_report(result):
    print("normal present row: %s" % result["normal_present_row"])
    for index, stroke in enumerate(result["strokes"]):
        print_stroke("stroke %d" % stroke["stroke"], stroke)
        for entry in stroke["bins"]:
            print("   second %d n=%d p50=%.3f p95=%.3f" % (
                entry["second"], entry["n"], entry["p50"], entry["p95"]))
        drawn = result["drawn_strokes"][index]
        print_stroke("stroke %d drawn" % drawn["stroke"], drawn)
        for entry in drawn["bins"]:
            print("   drawn second %d n=%d p50=%.3f p95=%.3f" % (
                entry["second"], entry["n"], entry["p50"], entry["p95"]))


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("path", help="run directory or latency.csv")
    parser.add_argument("--panel",
                        help="dumpsys SurfaceFlinger text of the app during a stroke")
    parser.add_argument("--json")
    args = parser.parse_args(argv[1:])
    run = load_run(args.path)
    panel = load_panel(run, args.panel)
    result = report(run, panel)
    print_report(result)
    if args.json:
        with open(args.json, "w", encoding="utf-8") as handle:
            json.dump(result, handle, indent=2, sort_keys=True)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
