#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Estimate the input to scan time of the Android ink in both canvas modes.

The default canvas draws into a back buffer and the compositor shows the
buffer at the display present time. The front buffer contact mode draws into
the window's single buffer and waits for glFinish; the panel scans that buffer
directly, so the estimate starts at the finish.

Assumptions, the same as andfront4:

- The panel's natural orientation is its display space. The scan starts at the
  top row at a vertical blank and reaches the bottom row in one period, so row
  ``y`` is scanned at ``v + y / height * period`` for the blank ``v``.
- The front buffer estimate is the first scan at or after glFinish; the scan
  of the cycling blank already in progress counts when it reaches the row
  after the finish.
- The default estimate is the display present time plus the row's share of
  one period.

The vertical blanks are the Choreographer frame times (android_vsync). A frame
counts when it picked up a projection update newer than the previous frame's,
so a frame that repeats earlier content is left out. The drawn row comes from
the newest contact input the frame shows, in the top-level window's device
pixels, rotated into the panel space by the dumpsys SurfaceFlinger transform.
"""

import argparse
import bisect
import collections
import os
import re
import statistics
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PEN_LATENCY = os.path.normpath(os.path.join(HERE, "..", "pen-latency"))
PERF = os.path.normpath(os.path.join(HERE, ".."))
sys.path.insert(0, PEN_LATENCY)
sys.path.insert(0, PERF)
import analyze  # noqa: E402
import analyze_latency  # noqa: E402
import run as perf_run  # noqa: E402

PANEL_TRANSFORM_RE = re.compile(
    r"transform \(ROT_\d+\).*?\n"
    r"\s*([-0-9.]+)\s+([-0-9.]+)\s+([-0-9.]+)\s*\n"
    r"\s*([-0-9.]+)\s+([-0-9.]+)\s+([-0-9.]+)\s*\n")
PANEL_SPACE_RE = re.compile(
    r"(layerStackSpace|displaySpace)=ProjectionSpace"
    r"\{bounds=Rect\((\d+), (\d+), (\d+), (\d+)\)")

# A vertical blank difference outside this range is a missed callback, not the
# refresh period.
PERIOD_MIN_NS = 5_000_000
PERIOD_MAX_NS = 30_000_000


def read_text(path):
    try:
        with open(path, encoding="utf-8") as handle:
            return handle.read()
    except OSError:
        return ""


def panel_space(text, name):
    for match in PANEL_SPACE_RE.finditer(text):
        if match.group(1) == name:
            return (int(match.group(4)) - int(match.group(2)),
                    int(match.group(5)) - int(match.group(3)))
    return (0, 0)


def display_panel(path):
    """Return the mapping from the layer's device pixels to the panel space."""
    text = read_text(path)
    matrix = PANEL_TRANSFORM_RE.search(text)
    layer_width, layer_height = panel_space(text, "layerStackSpace")
    width, height = panel_space(text, "displaySpace")
    if matrix is None or width == 0 or height == 0:
        return None
    return {
        "matrix": [float(value) for value in matrix.groups()],
        "width": width,
        "height": height,
        "layer_width": layer_width,
        "layer_height": layer_height,
    }


def panel_point(panel, x, y):
    values = panel["matrix"]
    return (values[0] * x + values[1] * y + values[2],
            values[3] * x + values[4] * y + values[5])


def vsync_grid(run):
    """Return the sorted vertical blanks and the median refresh period."""
    times = sorted(int(entry[1]) for entry in run["events"].get("android_vsync", [])
                   if int(entry[1]) > 0)
    periods = [later - earlier for earlier, later in zip(times, times[1:])
               if PERIOD_MIN_NS <= later - earlier <= PERIOD_MAX_NS]
    period = statistics.median(periods) if periods else 0
    return times, period


def first_scan(vsyncs, period, finish_ns, fraction):
    """The first vertical blank whose scan reaches the row at or after finish."""
    if not vsyncs or period <= 0:
        return None
    index = bisect.bisect_left(vsyncs, finish_ns - fraction * period)
    if index >= len(vsyncs):
        return None
    return vsyncs[index] + fraction * period


def frame_estimates(run, panel, vsyncs, period):
    """Return the input to scan estimates of the counted frames, in ms."""
    events = run["events"]
    times = run["times"]
    spans = analyze_latency.contact_spans(events)
    paints = times.get("paintgl_begin", [])
    projection_times = times.get("projection_update", [])
    frame_swaps = times.get("frame_swapped", [])
    values = []
    last_update = None
    marks = []
    for event in ("android_front_buffer_finish", "android_contact_frame"):
        for entry in events.get(event, []):
            marks.append((entry[0], entry[1], entry[2], int(entry[3]), event))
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
        if not 0 <= mark_time - kernel_ns <= analyze_latency.LINK_LIMIT_NS:
            continue

        panel_x, panel_y = panel_point(panel, x, y)
        if not 0 <= panel_y <= panel["height"]:
            continue
        fraction = panel_y / panel["height"]

        if event == "android_front_buffer_finish":
            scan_ns = first_scan(vsyncs, period, mark_time, fraction)
            if scan_ns is None:
                continue
            values.append((scan_ns - kernel_ns) / 1e6)
            continue

        # The default canvas presents the frame with a swap after the paint.
        swap_index = bisect.bisect_left(frame_swaps, mark_time)
        if swap_index >= len(frame_swaps):
            continue
        present = analyze_latency.frame_for_swap(run, frame_swaps[swap_index])
        if present is None:
            continue
        present_ns = present["present_ns"]
        if not 0 <= present_ns - kernel_ns <= analyze_latency.LINK_LIMIT_NS:
            continue
        values.append((present_ns + fraction * period - kernel_ns) / 1e6)
    return values


def selected_runs(directory):
    runs = []
    for name in sorted(os.listdir(directory)):
        path = os.path.join(directory, name)
        if not name.startswith("run-") or not os.path.isdir(path):
            continue
        meta = analyze_latency.read_meta(path)
        if meta.get("warmup") == "1" or meta.get("excluded") == "1":
            continue
        runs.append(analyze_latency.load_run(path))
    return runs


def condition_of(run):
    value = run["meta"].get("alternate_value", "?")
    # The unset default and the explicit 1 both select the front buffer; only
    # the explicit 0 selects the back buffer.
    return "1" if value in ("", "1") else value


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory")
    parser.add_argument("--panel", required=True,
                        help="dumpsys SurfaceFlinger text of the app while a stroke runs")
    parser.add_argument("--json")
    args = parser.parse_args(argv[1:])

    panel = display_panel(args.panel)
    if panel is None:
        print("error: no display transform in %s" % args.panel, file=sys.stderr)
        return 2

    runs = selected_runs(args.directory)
    if not runs:
        print("error: no measured runs in %s" % args.directory, file=sys.stderr)
        return 2

    per_run = collections.OrderedDict()
    pooled = collections.defaultdict(list)
    periods = []
    for run in runs:
        vsyncs, period = vsync_grid(run)
        periods.append(period)
        values = frame_estimates(run, panel, vsyncs, period)
        condition = condition_of(run)
        stat = analyze.describe(values)
        per_run[run["name"]] = {
            "condition": condition,
            "period_ms": period / 1e6,
            "n": stat.get("n", 0),
            "p50": stat.get("p50"),
            "p95": stat.get("p95"),
        }
        pooled[condition].extend(values)

    print("## panel")
    print("   layer=%dx%d display=%dx%d matrix=%s" % (
        panel["layer_width"], panel["layer_height"],
        panel["width"], panel["height"], panel["matrix"]))
    print("## refresh")
    print("   runs=%d period median=%.3f ms" % (
        len(runs), statistics.median(periods) / 1e6))

    print("## frames")
    print("   %-8s %-4s %6s %8s %8s" % ("run", "mode", "n", "p50", "p95"))
    for name, row in per_run.items():
        print("   %-8s %-4s %6d %8.3f %8.3f" % (
            name, row["condition"], row["n"],
            row["p50"] if row["p50"] is not None else -1,
            row["p95"] if row["p95"] is not None else -1))

    print("## pooled")
    for condition in sorted(pooled):
        stat = analyze.describe(pooled[condition])
        label = "front" if condition == "1" else "back"
        print("   %-5s n=%d p50=%.3f p95=%.3f" % (
            label, stat["n"], stat["p50"], stat["p95"]))

    def medians(condition):
        return [row["p50"] for row in per_run.values()
                if row["condition"] == condition and row["p50"] is not None]

    back = medians("0")
    front = medians("1")
    print("## paired per-run medians")
    for index, (a, b) in enumerate(zip(back, front)):
        print("   pair %d back=%7.3f front=%7.3f diff=%+7.3f" % (
            index + 1, a, b, b - a))
    interval = perf_run.paired_interval(back, front)
    if interval:
        print("   pairs=%d back=%.3f front=%.3f diff=%+.3f ci=[%+.3f, %+.3f] %s" % (
            interval["pairs"], statistics.median(back[:interval["pairs"]]),
            statistics.median(front[:interval["pairs"]]), interval["mean"],
            interval["low"], interval["high"], interval["verdict"]))
    back95 = [row["p95"] for row in per_run.values()
              if row["condition"] == "0" and row["p95"] is not None]
    front95 = [row["p95"] for row in per_run.values()
               if row["condition"] == "1" and row["p95"] is not None]
    interval = perf_run.paired_interval(back95, front95)
    if interval:
        print("   p95 pairs=%d back=%.3f front=%.3f diff=%+.3f ci=[%+.3f, %+.3f] %s" % (
            interval["pairs"], statistics.median(back95[:interval["pairs"]]),
            statistics.median(front95[:interval["pairs"]]), interval["mean"],
            interval["low"], interval["high"], interval["verdict"]))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
