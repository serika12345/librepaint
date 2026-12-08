#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Report the front buffer prototype of build/agent-loop/andfb0-spec.md.

A run directory written by latency.sh contains ``latency.csv`` (the
KisLatencyProbe record), ``logcat.txt`` and ``meta.txt``. With
LIBREPAINT_ANDROID_FRONT_BUFFER=1 and LIBREPAINT_CANVAS_CHILD_WINDOW=1 the
canvas writes the pen square into the surface control's AHardwareBuffer and
records these marks:

- front_write_begin and front_write_done: around each write of the square.
  x/y is the pen position in buffer pixels.
- android_ink_input: the input manager's mark for the same pen move. Its own
  time is the application delivery and extra is the kernel event time
  (MotionEvent.getEventTimeNanos, CLOCK_MONOTONIC).

The report has two distributions:

1. input to write: the kernel input time of the nearest android_ink_input to
   each front_write_done, subtracted from the write time. The child canvas
   writes before the input manager processes the same event, so the match is
   the nearest input in time, not the latest one before the write.
2. input to estimated display: the write marks the row that shows the square.
   The display scans from the top of the canvas to the bottom once per
   period, so the row leaves the display at ``frame + row / height * period``.
   The frame start is the first AChoreographer frame time after the write
   reached its row. The frame times are reconstructed from the pacer's marks:
   pacer_arm carries the microseconds to the target vertical blank in y and
   pacer_issue in x. The period is the median distance between the frame
   times and the phase is their earliest time. The canvas height in buffer
   pixels is the front_buffer_size mark that the prototype writes when it
   allocates the buffer; android_egl_surface answers for a run that has no
   such mark.

The estimate treats the canvas as starting at the top of the display: a
canvas that sits below a toolbar scans its rows later by the offset of the
canvas divided by the display height times one period.

For comparison the report also prints the normal ink path of the same run
(input to display present of the frames that show the stroke), the values
that analyze_latency.py reports.

Usage: frontbuf_analyze.py RUN_DIR [RUN_DIR ...]
"""

import argparse
import bisect
import math
import os
import statistics
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PEN_LATENCY = os.path.normpath(os.path.join(HERE, "..", "pen-latency"))
sys.path.insert(0, HERE)
sys.path.insert(0, PEN_LATENCY)
import analyze  # noqa: E402
import analyze_latency  # noqa: E402

# A pen move produces one front_write_done and one android_ink_input within a
# few milliseconds of each other. A wider gap is a move that the other path
# did not record.
INPUT_MATCH_LIMIT_NS = 50_000_000
# The display periods that the AChoreographer frame times may have: 240 Hz to
# 25 Hz. A longer or shorter gap is a dropped or repeated callback.
FRAME_PERIOD_RANGE_NS = (4_000_000, 40_000_000)


def vblank_times(events):
    """Return the AChoreographer frame times that the pacer planned around."""
    times = []
    for entry in events.get("pacer_arm", []):
        # y = microseconds from the mark to the target vertical blank. A plan
        # that has no display timing records 0 there.
        micros = entry[2]
        if 0 <= micros <= FRAME_PERIOD_RANGE_NS[1] / 1000:
            times.append(int(entry[0]) + int(round(micros * 1000.0)))
    for entry in events.get("pacer_issue", []):
        # x = microseconds from the mark to the target vertical blank.
        micros = entry[1]
        if 0 <= micros <= FRAME_PERIOD_RANGE_NS[1] / 1000:
            times.append(int(entry[0]) + int(round(micros * 1000.0)))
    return sorted(times)


def display_period_ns(vblank):
    """Return the median distance between the frame times, or 0."""
    diffs = [b - a for a, b in zip(vblank, vblank[1:]) if b > a]
    diffs = [diff for diff in diffs
             if FRAME_PERIOD_RANGE_NS[0] <= diff <= FRAME_PERIOD_RANGE_NS[1]]
    return int(statistics.median(diffs)) if diffs else 0


def estimate_display_time_ns(write_time_ns, row_fraction, anchor_ns, period_ns):
    """Return the first scanout of the row after the write, or None.

    ``anchor_ns`` is a frame start and ``period_ns`` one full scan. The row at
    ``row_fraction`` of the height leaves the display at ``frame + fraction *
    period``; the first frame with that time at or after the write shows the
    square.
    """
    if period_ns <= 0:
        return None
    offset_ns = row_fraction * period_ns
    steps = math.ceil((write_time_ns - offset_ns - anchor_ns) / period_ns)
    return int(round(anchor_ns + steps * period_ns + offset_ns))


def front_buffer_height(events):
    """Return the canvas height in buffer pixels, or 0.

    front_buffer_size is the prototype's own allocation; android_egl_surface
    is the fallback for a run whose log predates the mark.
    """
    surfaces = events.get("front_buffer_size", [])
    if surfaces:
        return int(surfaces[-1][2])
    surfaces = events.get("android_egl_surface", [])
    return int(surfaces[-1][2]) if surfaces else 0


def front_writes(events):
    """Return [(time, x, y)] of the front_write_done marks."""
    return [(int(entry[0]), entry[1], entry[2])
            for entry in events.get("front_write_done", [])]


def nearest_input(inputs, input_times, write_time):
    index = bisect.bisect_left(input_times, write_time)
    candidates = []
    if index < len(inputs):
        candidates.append(inputs[index])
    if index > 0:
        candidates.append(inputs[index - 1])
    if not candidates:
        return None
    return min(candidates, key=lambda entry: abs(entry[0] - write_time))


def input_and_display_samples(events):
    """Return (input to write ms, input to estimated display ms, unmatched).

    Every front_write_done takes the nearest android_ink_input; the write time
    and the estimated display time are both measured from that input's kernel
    event time in extra.
    """
    inputs = events.get("android_ink_input", [])
    input_times = [entry[0] for entry in inputs]
    writes = front_writes(events)

    vblank = vblank_times(events)
    period_ns = display_period_ns(vblank)
    anchor_ns = vblank[0] if vblank else 0
    height = front_buffer_height(events)

    write_samples = []
    display_samples = []
    unmatched = 0
    for write_time, _x, y in writes:
        delivery = nearest_input(inputs, input_times, write_time)
        if delivery is None or abs(delivery[0] - write_time) > INPUT_MATCH_LIMIT_NS:
            unmatched += 1
            continue
        kernel_ns = delivery[3]
        write_samples.append((write_time - kernel_ns) / 1e6)
        if height > 0 and period_ns > 0:
            display = estimate_display_time_ns(write_time, y / height,
                                               anchor_ns, period_ns)
            if display is not None:
                display_samples.append((display - kernel_ns) / 1e6)
    return write_samples, display_samples, unmatched


def normal_ink_samples(run):
    """Return the input to display present samples of the stroke frames."""
    samples, _stroke_start, _contact_move, _unmatched, _frames = \
        analyze_latency.match_ink(run)
    return samples.get("input_to_present", [])


def allocation_line(directory):
    """Return the prototype's allocation line from logcat, or an empty list."""
    path = os.path.join(directory, "logcat.txt")
    if not os.path.exists(path):
        return []
    lines = []
    with open(path, encoding="utf-8", errors="replace") as handle:
        for line in handle:
            if "Front buffer layer:" in line:
                lines.append(line.strip())
    return lines


def analyze_directory(directory):
    frequency, events = analyze.load_probe(os.path.join(directory, "latency.csv"))
    del frequency
    run = analyze_latency.load_run(directory)
    write_samples, display_samples, unmatched = input_and_display_samples(events)
    return {
        "name": os.path.basename(os.path.normpath(directory)),
        "writes": len(front_writes(events)),
        "unmatched": unmatched,
        "input_to_write": write_samples,
        "input_to_display": display_samples,
        "normal_ink": normal_ink_samples(run),
        "period_ms": display_period_ns(vblank_times(events)) / 1e6,
        "allocation": allocation_line(directory),
    }


def print_run(result):
    print("== %s" % result["name"])
    print("   front writes: %d written, %d without an input, period %.2f ms" % (
        result["writes"], result["unmatched"], result["period_ms"]))
    for line in result["allocation"]:
        print("   %s" % line)
    print("   input to write:     %s" % analyze.format_stat(
        analyze.describe(result["input_to_write"])))
    print("   input to display:   %s" % analyze.format_stat(
        analyze.describe(result["input_to_display"])))
    print("   normal ink display: %s" % analyze.format_stat(
        analyze.describe(result["normal_ink"])))


def print_pooled(results):
    pooled = {
        "input_to_write": [value for result in results
                           for value in result["input_to_write"]],
        "input_to_display": [value for result in results
                             for value in result["input_to_display"]],
        "normal_ink": [value for result in results
                       for value in result["normal_ink"]],
    }
    print("== pooled %d runs" % len(results))
    for name in ("input_to_write", "input_to_display", "normal_ink"):
        print("   %-18s %s" % (name + ":", analyze.format_stat(
            analyze.describe(pooled[name]))))


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Report the front buffer prototype's write and display times.")
    parser.add_argument("directories", nargs="+", metavar="RUN_DIR")
    args = parser.parse_args(argv)

    results = [analyze_directory(directory) for directory in args.directories]
    for result in results:
        print_run(result)
    if len(results) > 1:
        print_pooled(results)
    return 0


if __name__ == "__main__":
    sys.exit(main())
