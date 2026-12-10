#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Attribute the Android Qt GUI thread stalls of the P99 ink inputs to calls.

Reads latency.sh run directories. A call interval comes from a duration mark
written at the end of the call: the mark's x is the elapsed microseconds, so
the interval is [time - x * 1000, time]. The P99 or slower ink samples are the
ones input_path.py groups, and a stall is selected when it overlaps the
kernel-to-input interval of one of those samples.

The top-level calls are the ones that do not overlap each other, so their
shares of a stall add up: canvas_paint_time (the QOpenGLWidget paint event),
frame_compose_time (the composition through the swap), projection_upload_time,
canvas_busy_time, stroke_job_time and the child window's swap and context
calls. The context switch and fence marks are nested in those and are reported
separately. The remainder is the time in Qt and the application that no mark
covers.

Usage: stall_calls.py RUN_DIR [RUN_DIR ...]
"""

import argparse
import bisect
import collections
import csv
import os
import statistics
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import input_path  # noqa: E402

MS = 1e6
GUI_STALL = "android_qt_stall"
DURATION_MARKS = (
    "canvas_paint_time",
    "frame_compose_time",
    "projection_upload_time",
    "canvas_busy_time",
    "stroke_job_time",
    "surface_swap_time",
    "surface_make_current_time",
    "surface_done_current_time",
    "gl_make_current_time",
    "gl_context_restore_time",
    "gl_done_current_time",
    "gpu_sync_create_time",
    "gpu_sync_status_time",
    "gpu_sync_wait_time",
)
TOP_LEVEL = (
    "frame_compose_time",
    "canvas_paint_time",
    "projection_upload_time",
    "canvas_busy_time",
    "stroke_job_time",
    "surface_swap_time",
    "surface_make_current_time",
    "surface_done_current_time",
)
NESTED = (
    "gl_make_current_time",
    "gl_context_restore_time",
    "gl_done_current_time",
    "gpu_sync_create_time",
    "gpu_sync_status_time",
    "gpu_sync_wait_time",
)
# paintgl_end carries the paintGL duration in x and is the only mark whose
# name does not end in _time.
DURATION_EVENTS = DURATION_MARKS + ("paintgl_end",)


def load(directory):
    return input_path.load_events(directory)


def mark_intervals(events, name, thread):
    """Return the (begin, end, x) intervals of one duration mark on a thread."""
    intervals = []
    for entry in events.get(name, []):
        if entry[4] != thread:
            continue
        duration_ns = int(round(entry[1] * 1000))
        intervals.append((entry[0] - duration_ns, entry[0], entry[1]))
    return intervals


def all_intervals(events, thread):
    return {name: mark_intervals(events, name, thread)
            for name in DURATION_EVENTS}


def overlap(begin, end, interval):
    return max(0, min(end, interval[1]) - max(begin, interval[0]))


def clipped_union(intervals, begin, end):
    spans = sorted((max(begin, item[0]), min(end, item[1])) for item in intervals
                   if item[0] < end and item[1] > begin)
    total = 0
    current_begin = current_end = None
    for span_begin, span_end in spans:
        if current_end is None or span_begin > current_end:
            if current_end is not None:
                total += current_end - current_begin
            current_begin, current_end = span_begin, span_end
        else:
            current_end = max(current_end, span_end)
    if current_end is not None:
        total += current_end - current_begin
    return total


def percentile(values, fraction):
    return input_path.analyze.percentile(values, fraction)


def distribution(values):
    if not values:
        return "n=0"
    return ("n=%d p50=%.2f p95=%.2f p99=%.2f max=%.2f"
            % (len(values), statistics.median(values),
               percentile(values, 0.95), percentile(values, 0.99), max(values)))


def gui_thread(events):
    threads = collections.Counter()
    for name in (GUI_STALL + "_end", "paintgl_begin", "frame_swapped"):
        for entry in events.get(name, []):
            threads[entry[4]] += 1
    return threads.most_common(1)[0][0] if threads else 0


def selected_stalls(events, samples, thread):
    """Return the GUI stalls that overlap a P99 sample's kernel-to-input span."""
    stalls = [stall for stall in input_path.stall_intervals(events)
              if stall["name"] == GUI_STALL and stall["thread"] == thread]
    chosen = {}
    for sample in samples:
        begin = sample["times"]["kernel"]
        end = sample["times"]["ink"]
        for stall in stalls:
            if stall["begin"] < end and stall["end"] > begin:
                chosen[(stall["thread"], stall["begin"], stall["end"])] = stall
    return sorted(chosen.values(), key=lambda stall: stall["begin"])


def attribute(events, thread, stalls):
    intervals = all_intervals(events, thread)
    rows = []
    for stall in stalls:
        begin, end = stall["begin"], stall["end"]
        duration = end - begin
        shares = {}
        for name in DURATION_EVENTS:
            shares[name] = sum(overlap(begin, end, item)
                               for item in intervals[name]) / duration
        top = [item for name in TOP_LEVEL for item in intervals[name]]
        shares["unaccounted"] = max(0.0, (duration - clipped_union(top, begin, end))
                                    / duration)
        rows.append((stall, shares))
    return rows


def summarize(rows):
    names = list(TOP_LEVEL) + list(NESTED) + ["unaccounted"]
    table = {}
    total_stall = sum(stall["end"] - stall["begin"] for stall, _shares in rows)
    for name in names:
        values = [shares.get(name, 0.0) for _stall, shares in rows]
        present = [value for value in values if value > 0.0]
        weighted = sum(value * (stall["end"] - stall["begin"])
                       for (stall, _shares), value in zip(rows, values))
        table[name] = (len(present), statistics.median(present) if present else 0.0,
                       weighted / total_stall if total_stall else 0.0)
    return table


def chosen_call(table):
    """Return the call with the largest share of the selected stall time."""
    candidates = [(table[name][2], name) for name in TOP_LEVEL + NESTED]
    return max(candidates)[1], max(candidates)[0]


def frame_marks(events, thread):
    swaps = [(entry[0], int(round(entry[1])), entry[3])
             for entry in events.get("android_frame_id", [])
             if entry[4] == thread]
    present = {}
    for entry in events.get("android_present", []):
        frame = int(round(entry[1]))
        present[frame] = (int(round(entry[2])), int(round(entry[3])))
    return swaps, present


def frame_examples(events, thread, call, stalls, limit=5):
    """Return the chosen call samples with the three frames before each."""
    intervals = mark_intervals(events, call, thread)
    swaps, present = frame_marks(events, thread)
    swap_times = [item[0] for item in swaps]
    examples = []
    for interval in sorted(intervals):
        if not any(overlap(stall["begin"], stall["end"], interval) > 0
                   for stall in stalls):
            continue
        index = bisect.bisect_left(swap_times, interval[1])
        # The frame id mark of the call ends within a millisecond after the
        # frameSwapped mark.
        frame_index = None
        for candidate in (index - 1, index, index - 2):
            if 0 <= candidate < len(swaps):
                if abs(swaps[candidate][0] - interval[1]) < 2_000_000:
                    frame_index = candidate
                    break
        if frame_index is None:
            continue
        frames = []
        for previous in range(frame_index - 3, frame_index + 1):
            if previous < 0:
                continue
            swap_time, frame_id, queue = swaps[previous]
            display = present.get(frame_id)
            frames.append({
                "frame": frame_id,
                "swap": swap_time,
                "queue": queue,
                "latch": display[1] if display else None,
                "present": display[0] if display else None,
            })
        examples.append((interval, frames))
    examples.sort(key=lambda item: item[0][1] - item[0][0], reverse=True)
    return examples[:limit]


def print_run(directory):
    events = load(directory)
    thread = gui_thread(events)
    samples, missing = input_path.collect_samples(events)
    p99, _median, above, _middle = input_path.group_samples(samples)
    stalls = selected_stalls(events, above, thread)
    rows = attribute(events, thread, stalls)
    table = summarize(rows)
    name = os.path.basename(os.path.normpath(directory))
    print("== %s p99=%.2fms above=%d missing=%d gui=%d stalls=%d"
          % (name, p99, len(above), missing, thread, len(stalls)))
    if stalls:
        durations = [(stall["end"] - stall["begin"]) / MS for stall in stalls]
        print("stall_ms min=%.2f median=%.2f max=%.2f"
              % (min(durations), statistics.median(durations), max(durations)))
        crossing = sum(1 for sample in above
                       if any(stall["begin"] < sample["times"]["ink"]
                              and stall["end"] > sample["times"]["kernel"]
                              for stall in stalls))
        print("P99 samples crossing a selected stall: %d" % crossing)
    print("call                          stalls  median_share  total_share")
    for call, (count, median_share, total_share) in table.items():
        print("%-28s %6d %12.3f %12.3f" % (call, count, median_share, total_share))
    call, share = chosen_call(table)
    print("longest call: %s share=%.3f" % (call, share))
    return events, thread, stalls, above, call


def print_examples(events, thread, call, stalls):
    examples = frame_examples(events, thread, call, stalls)
    if not examples:
        return
    print("-- %s samples with the previous three frames" % call)
    for interval, frames in examples:
        print("call end=+0.00ms duration=%.2fms"
              % ((interval[1] - interval[0]) / MS))
        for frame in frames:
            latch = ("%.3f" % ((frame["latch"] - interval[1]) / MS)
                     if frame["latch"] is not None else "-")
            present = ("%.3f" % ((frame["present"] - interval[1]) / MS)
                       if frame["present"] is not None else "-")
            print("  frame %-4d swap=%+8.3fms latch=%8s present=%8s queue=%d"
                  % (frame["frame"], (frame["swap"] - interval[1]) / MS,
                     latch, present, frame["queue"]))


def print_distribution(events, thread, call, stalls):
    inside = []
    outside = []
    for interval in mark_intervals(events, call, thread):
        value = (interval[1] - interval[0]) / MS
        if any(overlap(stall["begin"], stall["end"], interval) > 0
               for stall in stalls):
            inside.append(value)
        else:
            outside.append(value)
    print("-- %s duration inside and outside the selected stalls" % call)
    print("inside  " + distribution(inside))
    print("outside " + distribution(outside))


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("runs", nargs="+", help="latency.sh run directories")
    arguments = parser.parse_args()

    for directory in arguments.runs:
        events, thread, stalls, _above, call = print_run(directory)
        print_examples(events, thread, call, stalls)
        print_distribution(events, thread, call, stalls)
        print()


if __name__ == "__main__":
    main()
