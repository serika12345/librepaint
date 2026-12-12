#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Report Android stylus hover and ink input-to-display latency.

A run directory written by latency.sh contains ``latency.csv`` (the
KisLatencyProbe record), ``logcat.txt`` and ``meta.txt``. The probe marks used
here are:

- android_hover_input: written when the Activity receives a stylus hover
  generic motion event. The mark's own time is app delivery; extra is the
  kernel event time in nanoseconds (MotionEvent.getEventTimeNanos,
  CLOCK_MONOTONIC).
- android_ink_input: written when QTabletEvent reaches the input manager. The
  mark's own time is app delivery; extra is the kernel event time in
  nanoseconds (MotionEvent.getEventTimeNanos, recorded by MainActivity).
- android_java_receive: written when the Activity receives a stylus touch
  event. The mark's own time is that app delivery time; extra is the kernel
  event time. The input_to_delivery interval of an ink sample splits into
  input_to_java (kernel to the Activity) and java_to_delivery (the Activity to
  the input manager) when this mark carries the sample's kernel time.
- android_ui_dispatched, android_qt_dequeue, android_ui_stall_begin/end and
  android_qt_stall_begin/end split the java_to_delivery interval into the view
  dispatch, the window system event queue wait and the Qt widget dispatch, and
  bracket the stalls of the two threads; input_path.py reads them.
- qt_tablet_move, outline_request, stroke_begin, stroke_paint, stroke_dab,
  projection_update, paintgl_begin, paintgl_end, frame_swapped.
- android_frame_id: x = the EGL frame id of the frame just swapped.
- android_present: x = frame id, y = EGL display present time in nanoseconds,
  extra = composition latch time; android_compose_start: x = frame id,
  y = first composition start time.
- android_render_complete, android_requested_present, android_dequeue_ready
  and android_compose_gpu_finished: x = frame id, y = the timestamp in
  nanoseconds. They separate the GPU finish, the queue time, the buffer
  handoff and the composition GPU finish inside swap -> latch -> present.
- android_compositor_timing, android_swap_interval, android_timestamp_support
  and android_frame_rate_request: one mark per process with the display path
  settings of that run.
- android_present_missing: x = a frame id whose timestamps did not arrive.

Hover keeps the input-centric chain: an input is matched to the first frame
whose paint started after the outline change. Ink counts every presented
contact frame from the newest ink input drawn into that frame: the input
delivered before the frame's paint, and the stroke_paint of that input. The
projection_update before the paint splits the wait after the dab into the
stroke processing and the wait for the frame.

A frame whose latest projection_update was already used by the previous
contact frame does not pick up a new canvas state; it displays the content of
an earlier frame again. Such frames are excluded from the ink samples, counted
in ``excluded``, and the metric stays a kernel input -> display time of the
content the frame first shows. Stroke start is a separate secondary sample:
the first contact frame of each stroke. The breakdown also separates swap ->
composition latch -> display.

The report prints one median and P95 per run before pooling, then pairs the
on and off runs by their order and gives the 95 % t interval of the per-run
medians' differences with scripts/perf/run.py's paired_interval. A whole run
that swaps twice per display period and replaces a frame in the queue has a
different ink value from a run that swaps once, so pooled samples alone would
hide the two states.

With --stages the report splits every ink sample at the paint end, the
composition, the swap, the latch and the display present, and prints the
median and P95 of every interval and its share of the 120 Hz period. Runs
with the frame pacer also show the projection pickup and the pacer pull
sub-splits, and every group shows the paint end, the composition and the swap
as offsets from the compositor's requested present time of the frame.

The report gives the last stroke_paint minus the last projection_update inside
each stroke and prints an ANOMALY line when the difference is above 50 ms. It
also prints an ANOMALY line when the recorded stroke count differs from the
presses in strokes.json.

The guard counts dabs per stroke, between stroke_begin and the pen release,
because a total can hide a stroke that painted only its first dab.

Usage: analyze_latency.py RUN_DIR [RUN_DIR ...] [--json OUT]
       [--include-warmup] [--include-excluded] [--conditions on,off]
       [--group-env NAME] [--group-values A,B] [--summary-grouped DIR]
       analyze_latency.py --guard RUN_DIR [--package ID]

With --group-env the report groups and pairs the runs by the environment
value that latency.sh recorded as env.NAME, in the order of --group-values,
instead of by the prediction condition. The paired difference is B - A.
Each group shows the frame samples and every input of the ink and the hover,
with the sample count, median, P95 and P99 of both. --summary-grouped writes
the grouped table and its JSON to DIR/summary-grouped.txt and .json.
"""

import argparse
import bisect
import collections
import json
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
import run as perf_run  # noqa: E402

LINK_LIMIT_NS = 200_000_000  # 200 ms
MATCH_LIMIT_NS = 50_000_000  # 50 ms for adjacent app-path marks
PAINT_TO_PRESENT_NS = 100_000_000  # 100 ms, the desktop analyzer's limit
FRAME_ID_DELAY_NS = 2_000_000  # android_frame_id follows frame_swapped

HOVER_LINKS = (
    "input_to_delivery",
    "delivery_to_outline",
    "outline_to_paint",
    "paint_to_swap",
    "swap_to_render_complete",
    "render_complete_to_latch",
    "requested_present_to_latch",
    "swap_to_latch",
    "latch_to_compose_start",
    "compose_start_to_present",
    "latch_to_present",
    "swap_to_present",
    "dequeue_ready_to_swap",
    "dequeue_ready_to_render_complete",
    "swap_to_requested_present",
    "requested_present_to_present",
    "latch_to_compose_gpu_finished",
    "compose_gpu_finished_to_present",
)
INK_LINKS = (
    "input_to_delivery",
    "input_to_java",
    "java_to_delivery",
    "delivery_to_stroke",
    "stroke_to_projection",
    "projection_to_paint",
    "paint_to_swap",
    "swap_to_render_complete",
    "render_complete_to_latch",
    "requested_present_to_latch",
    "swap_to_latch",
    "latch_to_compose_start",
    "compose_start_to_present",
    "latch_to_present",
    "swap_to_present",
)
INK_MODES = ("ink", "stroke_start", "contact_move")
STROKE_ANOMALY_MS = 50.0

# The display of the measured device runs at 120 Hz. The stage table also
# shows every interval as a share of this period.
DISPLAY_PERIOD_MS = 1000.0 / 120.0

# The intervals between the marks of one ink sample, in display order. The
# input_to_delivery interval runs from the kernel event time to the mark.
INK_STAGES = (
    "input_to_delivery",
    "delivery_to_stroke",
    "stroke_to_projection",
    "projection_to_paint",
    "paint_to_paint_end",
    "paint_end_to_compose",
    "compose_to_swap",
    "swap_to_latch",
    "latch_to_present",
)
# Sub-splits that only a run with the frame pacer records.
PACED_STAGES = ("projection_to_pickup", "pickup_to_paint")
# Sub-splits of input_to_delivery that only a run which records the Activity's
# delivery has. They replace input_to_delivery in the stage split.
JAVA_STAGES = ("input_to_java", "java_to_delivery")
PULL_STAGES = ("stroke_to_pull", "pull_to_projection")
# Offsets of the frame marks from the compositor's requested present time.
# A negative value means the mark is before that time, a positive one after.
DEADLINE_OFFSETS = (
    "paint_end_to_requested_present",
    "compose_to_requested_present",
    "swap_to_requested_present",
)

ABORT_PATTERNS = (
    re.compile(r"Fatal signal \d+ \(SIGABRT\)"),
    re.compile(r"Abort message:"),
    re.compile(r"has died:"),
)


def read_meta(directory):
    meta = {}
    path = os.path.join(directory, "meta.txt")
    if not os.path.exists(path):
        return meta
    with open(path, encoding="utf-8") as handle:
        for line in handle:
            key, separator, value = line.strip().partition("=")
            if separator:
                meta[key] = value
    return meta


def read_text(path):
    if not os.path.exists(path):
        return ""
    with open(path, encoding="utf-8", errors="replace") as handle:
        return handle.read()


def first_at_or_after(entries, time, limit=MATCH_LIMIT_NS):
    times = [entry[0] for entry in entries]
    index = bisect.bisect_left(times, time)
    if index < len(entries) and entries[index][0] - time <= limit:
        return entries[index]
    return None


def entry_before(entries, times, limit):
    index = bisect.bisect_right(times, limit) - 1
    return entries[index] if index >= 0 else None


def java_receive_before(run, kernel_ns, delivery, limit=MATCH_LIMIT_NS):
    """Return the Activity's delivery time of the event with kernel_ns.

    The ink mark is written after the Activity has received the same platform
    event, so the matching Activity mark is the last one at or before it.
    """
    times = run["java_receives"].get(kernel_ns)
    if not times:
        return None
    index = bisect.bisect_right(times, delivery) - 1
    if index < 0 or delivery - times[index] > limit:
        return None
    return times[index]


def contact_spans(events):
    """Return [(start, end)] of contact from stroke_begin to pen release."""
    starts = [entry[0] for entry in events.get("stroke_begin", [])]
    releases = [entry[0] for entry in events.get("qt_event", [])
                if int(entry[1]) == 4]  # TabletRelease
    spans = []
    for index, start in enumerate(starts):
        next_start = starts[index + 1] if index + 1 < len(starts) else None
        release_index = bisect.bisect_right(releases, start)
        release = releases[release_index] if release_index < len(releases) else None
        if next_start is not None and (release is None or next_start < release):
            end = next_start
        elif release is not None:
            end = release
        else:
            end = start + 5_000_000_000
        spans.append((start, end))
    return spans


def in_contact(spans, time):
    starts = [span[0] for span in spans]
    index = bisect.bisect_right(starts, time) - 1
    return index >= 0 and time < spans[index][1]


def stroke_index(spans, time):
    starts = [span[0] for span in spans]
    return bisect.bisect_right(starts, time) - 1


def last_in_range(entries, start, end):
    index = bisect.bisect_left(entries, end) - 1
    if index >= 0 and entries[index] >= start:
        return entries[index]
    return None


def count_sent_strokes(path):
    """Return the number of presses in a uinput recording, or None."""
    if not os.path.exists(path):
        return None
    pressed = False
    count = 0
    with open(path, encoding="utf-8") as handle:
        for line in handle:
            entry = json.loads(line)
            if entry.get("command") != "inject":
                continue
            events = entry.get("events", [])
            for index in range(0, len(events) - 2, 3):
                if events[index] != "0x1" or events[index + 1] != "0x14a":
                    continue
                now_pressed = events[index + 2] != "0"
                if now_pressed and not pressed:
                    count += 1
                pressed = now_pressed
    return count


def swaps_by_frame(run):
    """Map frame id -> swap time from the frame_swapped/android_frame_id pair."""
    swaps = run["frame_swaps"]
    swap_times = [entry[0] for entry in swaps]
    result = {}
    for entry in run["frame_ids"]:
        frame_id = int(entry[1])
        index = bisect.bisect_right(swap_times, entry[0]) - 1
        if index < 0:
            continue
        if entry[0] - swap_times[index] <= FRAME_ID_DELAY_NS:
            result[frame_id] = swap_times[index]
    return result


def load_run(directory):
    frequency, events = analyze.load_probe(os.path.join(directory, "latency.csv"))
    ticks_per_ms = frequency / 1000.0

    presents = {}
    for entry in events.get("android_present", []):
        frame_id = int(entry[1])
        presents[frame_id] = {
            "frame_id": frame_id,
            "time": entry[0],
            "present_ns": int(entry[2]),
            "latch_ns": int(entry[3]),
        }
    compose_starts = {}
    for entry in events.get("android_compose_start", []):
        compose_starts[int(entry[1])] = int(entry[2])
    # Frame timestamps added for the swap -> latch investigation. Runs
    # recorded before these marks have empty maps and the links are skipped.
    frame_times = {}
    for event in ("android_render_complete", "android_requested_present",
                  "android_dequeue_ready", "android_compose_gpu_finished"):
        frame_times[event] = {int(entry[1]): int(entry[2])
                              for entry in events.get(event, [])}

    frame_ids = events.get("android_frame_id", [])
    frame_swaps = events.get("frame_swapped", [])
    missing = len(events.get("android_present_missing", []))

    # The Activity's delivery of one kernel event time. A stylus press can
    # reach the Activity once with a given kernel time, so the times of one
    # kernel time are kept in order for the lookup before the ink mark.
    java_receives = collections.defaultdict(list)
    for entry in events.get("android_java_receive", []):
        java_receives[int(entry[3])].append(entry[0])

    run = {
        "directory": directory,
        "name": os.path.basename(os.path.normpath(directory)),
        "meta": read_meta(directory),
        "events": events,
        "times": {event: [entry[0] for entry in entries]
                  for event, entries in events.items()},
        "java_receives": java_receives,
        "ticks_per_ms": ticks_per_ms,
        "presents": presents,
        "compose_starts": compose_starts,
        "frame_times": frame_times,
        "frame_swaps": frame_swaps,
        "frame_ids": frame_ids,
        "missing": missing,
        "settings": {name: events.get(name, [])[-1] if events.get(name) else None
                     for name in ("android_compositor_timing", "android_swap_interval",
                                  "android_swap_interval_context", "android_timestamp_support",
                                  "android_frame_rate_request", "android_present_clock")},
    }
    run["swaps_by_frame"] = swaps_by_frame(run)
    run["sent_strokes"] = count_sent_strokes(os.path.join(directory, "strokes.json"))
    return run


def frame_for_swap(run, swap_time):
    """Return the present record of the frame whose swap is at swap_time."""
    id_entry = first_at_or_after(run["frame_ids"], swap_time, FRAME_ID_DELAY_NS)
    if id_entry is None:
        return None
    frame_id = int(id_entry[1])
    return run["presents"].get(frame_id)


def frame_links(run, swap, present):
    """Return the buffer handoff links of one presented frame.

    The timeline is dequeue (the app got a buffer), rendering complete (the
    GPU fence signalled), swap (the app queued the frame), requested present
    (the platform's target present time), composition latch and display
    present. A link is kept only when both ends are known and ordered.
    """
    display = present["present_ns"]
    latch = present["latch_ns"]
    frame_id = present["frame_id"]
    dequeue = run["frame_times"]["android_dequeue_ready"].get(frame_id, 0)
    render = run["frame_times"]["android_render_complete"].get(frame_id, 0)
    requested = run["frame_times"]["android_requested_present"].get(frame_id, 0)
    compose_gpu = run["frame_times"]["android_compose_gpu_finished"].get(frame_id, 0)

    values = {}

    def add(name, start, end):
        if start > 0 and end > 0 and end >= start:
            values[name] = (end - start) / 1e6

    add("dequeue_ready_to_swap", dequeue, swap)
    add("dequeue_ready_to_render_complete", dequeue, render)
    add("swap_to_render_complete", swap, render)
    if latch > 0:
        add("render_complete_to_latch", render, latch)
    add("swap_to_requested_present", swap, requested)
    if requested > 0:
        add("requested_present_to_latch", requested, latch)
        add("requested_present_to_present", requested, display)
    if latch > 0:
        add("latch_to_compose_gpu_finished", latch, compose_gpu)
        add("compose_gpu_finished_to_present", compose_gpu, display)
    return values


def match_hover(run):
    events = run["events"]
    moves = events.get("qt_tablet_move", [])
    outlines = events.get("outline_request", [])
    paints = events.get("paintgl_begin", [])
    swaps = run["frame_swaps"]

    samples = collections.defaultdict(list)
    unmatched = 0
    for entry in events.get("android_hover_input", []):
        delivery, kernel_ns = entry[0], entry[3]
        move = first_at_or_after(moves, delivery)
        if move is None:
            continue
        outline = first_at_or_after(outlines, move[0])
        if outline is None:
            continue
        paint = first_at_or_after(paints, outline[0])
        if paint is None:
            continue
        swap = first_at_or_after(swaps, paint[0])
        if swap is None:
            continue
        present = frame_for_swap(run, swap[0])
        if present is None:
            unmatched += 1
            continue
        present_ns = present["present_ns"]
        if not 0 <= present_ns - kernel_ns <= LINK_LIMIT_NS:
            unmatched += 1
            continue
        samples["input_to_delivery"].append((delivery - kernel_ns) / 1e6)
        samples["delivery_to_outline"].append((outline[0] - delivery) / 1e6)
        samples["outline_to_paint"].append((paint[0] - outline[0]) / 1e6)
        samples["paint_to_swap"].append((swap[0] - paint[0]) / 1e6)
        samples["swap_to_present"].append((present_ns - swap[0]) / 1e6)
        latch = present["latch_ns"]
        compose = run["compose_starts"].get(present["frame_id"])
        if 0 < latch and swap[0] <= latch <= present_ns:
            samples["swap_to_latch"].append((latch - swap[0]) / 1e6)
            samples["latch_to_present"].append((present_ns - latch) / 1e6)
            if compose is not None and latch <= compose <= present_ns:
                samples["latch_to_compose_start"].append((compose - latch) / 1e6)
                samples["compose_start_to_present"].append((present_ns - compose) / 1e6)
        for name, value in frame_links(run, swap[0], present).items():
            samples[name].append(value)
        samples["input_to_present"].append((present_ns - kernel_ns) / 1e6)
    return samples, unmatched


def all_input_samples(run, event):
    """Return every input of one kind against the first frame swapped after it.

    The value is that frame's display time minus the input's kernel time. An
    input is counted once even when several inputs reach the same frame. It is
    kept only when both the app delivery and the display are within the link
    limit of the kernel time.
    """
    inputs = run["events"].get(event, [])
    swaps = sorted(run["swaps_by_frame"].items(), key=lambda item: item[1])
    swap_times = [swap for _frame_id, swap in swaps]
    values = []
    unmatched = 0
    for entry in inputs:
        delivery, kernel_ns = entry[0], entry[3]
        if not 0 <= delivery - kernel_ns <= LINK_LIMIT_NS:
            unmatched += 1
            continue
        chosen = None
        index = bisect.bisect_left(swap_times, delivery)
        for frame_id, _swap in swaps[index:]:
            present = run["presents"].get(frame_id)
            if present is not None:
                chosen = present
                break
        if chosen is None:
            unmatched += 1
            continue
        display = chosen["present_ns"]
        if not 0 <= display - kernel_ns <= LINK_LIMIT_NS:
            unmatched += 1
            continue
        values.append((display - kernel_ns) / 1e6)
    return values, unmatched


def input_stats(values):
    """Return the count, median, P95 and P99 of one input metric."""
    if not values:
        return {"n": 0}
    return {
        "n": len(values),
        "p50": statistics.median(values),
        "p95": analyze.percentile(values, 0.95),
        "p99": analyze.percentile(values, 0.99),
    }


def all_input_values(result, mode):
    return result["all_ink"] if mode == "ink" else result["all_hover"]


def ink_frame_samples(run):
    """Return (samples, unmatched, excluded) for every presented contact frame.

    Each sample starts at the newest ink input drawn into the frame: the input
    delivered before the paint, and the stroke_paint of that input. The latest
    projection_update before the paint splits the wait after the dab into the
    stroke processing and the frame wait. ``new_projection`` is False when the
    frame reused the projection update of the previous sample, which means the
    canvas picked up no new state and the frame repeated earlier content; those
    samples are counted in ``excluded`` and left out of the metric.

    Each entry carries the matched marks, the segment values and the stroke
    index, in present order, so a per-frame analysis reads the same attribution
    as match_ink.
    """
    events = run["events"]
    spans = contact_spans(events)
    paints = events.get("paintgl_begin", [])
    projections = events.get("projection_update", [])
    strokes = events.get("stroke_paint", [])
    inputs = events.get("android_ink_input", [])
    times = run["times"]

    samples = []
    unmatched = 0
    excluded = 0
    last_paint = None
    last_update = None

    for frame_id, present in sorted(run["presents"].items(),
                                    key=lambda item: item[1]["present_ns"]):
        display = present["present_ns"]
        swap = run["swaps_by_frame"].get(frame_id)
        if swap is None:
            continue
        # The frame shows the newest paint that finished before its swap. The
        # next frame's paint can start before this frame is displayed, so the
        # display time cannot be the boundary for choosing the paint.
        paint = entry_before(paints, times.get("paintgl_begin", []), swap)
        if paint is None or swap - paint[0] > PAINT_TO_PRESENT_NS:
            continue
        begin = paint[0]
        if last_paint == begin:
            # A later composition without a new paint shows the same content.
            continue
        if not in_contact(spans, begin):
            continue
        last_paint = begin

        update = entry_before(projections, times.get("projection_update", []), begin)
        if update is None or begin - update[0] > LINK_LIMIT_NS:
            continue
        job = entry_before(strokes, times.get("stroke_paint", []), begin)
        if job is None:
            continue
        delivery = entry_before(inputs, times.get("android_ink_input", []), begin)
        if delivery is None or begin - delivery[0] > LINK_LIMIT_NS:
            continue
        kernel_ns = delivery[3]
        if not 0 <= display - kernel_ns <= LINK_LIMIT_NS:
            unmatched += 1
            continue
        java_receive = java_receive_before(run, kernel_ns, delivery[0])

        new_projection = update[0] != last_update
        if new_projection:
            last_update = update[0]
        else:
            excluded += 1
        # The projection update picks up the canvas after the dab of the newest
        # input. When it is older than that dab, the frame still draws the dab,
        # and the wait after it belongs to the frame rather than the projection.
        split = max(update[0], job[0])

        values = {
            "input_to_delivery": (delivery[0] - kernel_ns) / 1e6,
            "delivery_to_stroke": (job[0] - delivery[0]) / 1e6,
            "stroke_to_projection": (split - job[0]) / 1e6,
            "projection_to_paint": (begin - split) / 1e6,
            "paint_to_swap": (swap - begin) / 1e6,
            "swap_to_present": (display - swap) / 1e6,
            "input_to_present": (display - kernel_ns) / 1e6,
        }
        if java_receive is not None:
            values["input_to_java"] = (java_receive - kernel_ns) / 1e6
            values["java_to_delivery"] = (delivery[0] - java_receive) / 1e6
        latch = present["latch_ns"]
        compose = run["compose_starts"].get(frame_id)
        if 0 < latch and swap <= latch <= display:
            values["swap_to_latch"] = (latch - swap) / 1e6
            values["latch_to_present"] = (display - latch) / 1e6
            if compose is not None and latch <= compose <= display:
                values["latch_to_compose_start"] = (compose - latch) / 1e6
                values["compose_start_to_present"] = (display - compose) / 1e6
        values.update(frame_links(run, swap, present))

        samples.append({
            "frame_id": frame_id,
            "present": present,
            "swap": swap,
            "paint_begin": begin,
            "update": update[0],
            "job": job[0],
            "delivery": delivery[0],
            "kernel_ns": kernel_ns,
            "values": values,
            "stroke_index": stroke_index(spans, begin),
            "new_projection": new_projection,
        })

    return samples, unmatched, excluded


def first_time_at_or_after(times, time, limit=MATCH_LIMIT_NS):
    """Return the first mark time at or after time within limit, or None."""
    index = bisect.bisect_left(times, time)
    if index < len(times) and times[index] - time <= limit:
        return times[index]
    return None


def stage_samples(run):
    """Return the mark-to-mark stage split of every ink sample.

    The samples are the ink frames of ink_frame_samples that pick up a new
    projection update. Each sample is split at the paint end, the composition,
    the swap, the latch and the display present, so every interval of the
    displayed frame is named. Runs with the frame pacer add the projection
    pickup and the pacer pull sub-splits.

    ``deadline_past_ms`` is the swap time minus the compositor's requested
    present time for the frame; a positive value means the frame was handed
    over after the requested present and waits for a later display.
    """
    frame_samples, _unmatched, _excluded = ink_frame_samples(run)
    times = run["times"]
    paint_end_times = times.get("paintgl_end", [])
    compose_times = times.get("canvas_about_to_compose", [])
    pickup_times = times.get("projection_pickup", [])
    pull_times = times.get("pacer_pull", [])
    requested = run["frame_times"]["android_requested_present"]
    frame_by_swap = {swap: frame_id
                     for frame_id, swap in run["swaps_by_frame"].items()}

    samples = []
    for sample in frame_samples:
        if not sample["new_projection"]:
            continue
        begin = sample["paint_begin"]
        swap = sample["swap"]
        update = sample["update"]
        job = sample["job"]
        paint_end = first_time_at_or_after(paint_end_times, begin)
        if paint_end is None or paint_end > swap:
            continue
        compose = first_time_at_or_after(compose_times, paint_end)
        if compose is None or compose > swap:
            continue
        present = sample["present"]
        latch = present["latch_ns"]
        if not 0 < latch < present["present_ns"]:
            continue

        # A projection update older than the dab still belongs to the frame;
        # the wait after it then belongs to the frame, as in match_ink.
        split = max(update, job)
        stages = {
            "input_to_delivery": sample["values"]["input_to_delivery"],
            "delivery_to_stroke": (job - sample["delivery"]) / 1e6,
            "stroke_to_projection": (split - job) / 1e6,
            "projection_to_paint": (begin - split) / 1e6,
            "paint_to_paint_end": (paint_end - begin) / 1e6,
            "paint_end_to_compose": (compose - paint_end) / 1e6,
            "compose_to_swap": (swap - compose) / 1e6,
            "swap_to_latch": (latch - swap) / 1e6,
            "latch_to_present": (present["present_ns"] - latch) / 1e6,
        }
        # A run that records the Activity's delivery splits the input to
        # input manager interval at that mark instead of keeping it whole.
        if "input_to_java" in sample["values"]:
            stages.pop("input_to_delivery")
            stages["input_to_java"] = sample["values"]["input_to_java"]
            stages["java_to_delivery"] = sample["values"]["java_to_delivery"]

        pickup = first_time_at_or_after(pickup_times, update)
        if pickup is not None and pickup <= begin:
            stages["projection_to_pickup"] = (pickup - update) / 1e6
            stages["pickup_to_paint"] = (begin - pickup) / 1e6
        pull = first_time_at_or_after(pull_times, job)
        if pull is not None and pull <= split:
            stages["stroke_to_pull"] = (pull - job) / 1e6
            stages["pull_to_projection"] = (split - pull) / 1e6

        frame_id = frame_by_swap.get(swap)
        target = requested.get(frame_id, 0) if frame_id is not None else 0
        offsets = {}
        if target > 0:
            offsets = {
                "paint_end_to_requested_present": (paint_end - target) / 1e6,
                "compose_to_requested_present": (compose - target) / 1e6,
                "swap_to_requested_present": (swap - target) / 1e6,
            }
        samples.append({
            "frame_id": sample["frame_id"],
            "swap": swap,
            "stages": stages,
            "deadline_past_ms": offsets.get("swap_to_requested_present"),
            "deadline_offsets": offsets,
        })
    return samples


def describe_stages(samples):
    """Return {stage: statistic} plus the requested-present offsets."""
    described = {}
    for name in INK_STAGES + JAVA_STAGES + PACED_STAGES + PULL_STAGES:
        values = [sample["stages"][name] for sample in samples
                  if name in sample["stages"]]
        described[name] = analyze.describe(values)
    for name in DEADLINE_OFFSETS:
        values = [sample["deadline_offsets"][name] for sample in samples
                  if name in sample["deadline_offsets"]]
        described[name] = analyze.describe(values)
    return described


def run_group(run, group_env=""):
    if group_env:
        return run["meta"].get("env." + group_env, "?")
    return run["meta"].get("condition", "?")


def stages_by_group(runs, group_env=""):
    """Return {group: {"samples": n, "stages": {name: statistic}}}."""
    grouped = collections.OrderedDict()
    counts = collections.OrderedDict()
    for run in runs:
        if run["meta"].get("warmup") == "1":
            continue
        group = run_group(run, group_env)
        grouped.setdefault(group, []).extend(stage_samples(run))
        counts[group] = counts.get(group, 0) + 1
    result = collections.OrderedDict()
    for group, samples in grouped.items():
        result[group] = {
            "runs": counts[group],
            "samples": len(samples),
            "stages": describe_stages(samples),
        }
    return result


def period_share(stat):
    """Return the p50 and p95 of a statistic as a share of the period."""
    if not stat.get("n"):
        return 0.0, 0.0
    return stat["p50"] / DISPLAY_PERIOD_MS, stat["p95"] / DISPLAY_PERIOD_MS


def print_stages(runs, group_env=""):
    groups = stages_by_group(runs, group_env)
    if not groups:
        return
    print("## ink stage split, period=%.2f ms" % DISPLAY_PERIOD_MS)
    for group, entry in groups.items():
        print("   condition=%s runs=%d samples=%d" % (
            group, entry["runs"], entry["samples"]))
        stages = entry["stages"]
        print("      %-30s %6s %8s %8s %7s %7s" % (
            "mark", "n", "p50", "p95", "p50/p", "p95/p"))
        for name in INK_STAGES + JAVA_STAGES + PACED_STAGES + PULL_STAGES + DEADLINE_OFFSETS:
            stat = stages[name]
            if not stat.get("n"):
                continue
            p50_share, p95_share = period_share(stat)
            print("      %-30s %6d %8.3f %8.3f %7.3f %7.3f" % (
                name, stat["n"], stat["p50"], stat["p95"],
                p50_share, p95_share))


def match_ink(run):
    """Aggregate the samples of ink_frame_samples by link and stroke part."""
    frame_samples, unmatched, excluded = ink_frame_samples(run)

    samples = collections.defaultdict(list)
    start_samples = collections.defaultdict(list)
    move_samples = collections.defaultdict(list)
    starts_seen = set()

    for sample in frame_samples:
        if not sample["new_projection"]:
            continue
        values = sample["values"]
        index = sample["stroke_index"]
        for link, value in values.items():
            samples[link].append(value)
        if index not in starts_seen:
            starts_seen.add(index)
            for link, value in values.items():
                start_samples[link].append(value)
        else:
            for link, value in values.items():
                move_samples[link].append(value)

    return (samples, start_samples, move_samples, unmatched, excluded,
            len(frame_samples))


def summarize_frames(run):
    presents = sorted(record["present_ns"] for record in run["presents"].values())
    intervals = [(b - a) / 1e6 for a, b in zip(presents, presents[1:])]
    swaps = [entry[0] for entry in run["frame_swaps"]]
    swap_intervals = [(b - a) / 1e6 for a, b in zip(swaps, swaps[1:])]
    period = analyze.percentile(intervals, 0.5) if intervals else 0.0
    return {
        "swaps": len(run["frame_swaps"]),
        "frame_ids": len(run["frame_ids"]),
        "presented": len(run["presents"]),
        "missing": run["missing"],
        "present_interval_ms": analyze.describe(intervals),
        "swap_interval_ms": analyze.describe(swap_intervals),
        "display_period_ms": period,
        "close_swaps": sum(1 for value in swap_intervals
                           if period and 0 < value < 0.75 * period),
        "present_times_ns": presents,
        "timestamp_marks": {name: len(values)
                            for name, values in run["frame_times"].items()},
    }


def stroke_anomalies(run):
    """Return (per-stroke differences, anomaly lines) for the recorded strokes.

    The difference is the last stroke_paint minus the last projection_update
    inside one contact span. A positive value above STROKE_ANOMALY_MS means the
    projection update stopped while the stroke kept painting. A recorded count
    that differs from the injected presses is also an anomaly.
    """
    spans = contact_spans(run["events"])
    paints = run["times"].get("stroke_paint", [])
    projections = run["times"].get("projection_update", [])
    differences = []
    anomalies = []

    sent = run.get("sent_strokes")
    if sent is not None and len(spans) != sent:
        anomalies.append("recorded %d strokes, sent %d" % (len(spans), sent))

    for index, (start, end) in enumerate(spans, 1):
        paint = last_in_range(paints, start, end)
        update = last_in_range(projections, start, end)
        if paint is None:
            anomalies.append("stroke %d: no stroke_paint" % index)
            continue
        if update is None:
            anomalies.append("stroke %d: no projection_update" % index)
            continue
        difference = (paint - update) / 1e6
        differences.append((index, difference))
        if difference > STROKE_ANOMALY_MS:
            anomalies.append(
                "stroke %d: last stroke_paint is %.1f ms after the last "
                "projection_update" % (index, difference))
    return differences, anomalies


def collect(run):
    hover, hover_unmatched = match_hover(run)
    ink, stroke_start, contact_move, ink_unmatched, ink_excluded, frames = match_ink(run)
    all_ink, all_ink_unmatched = all_input_samples(run, "android_ink_input")
    all_hover, all_hover_unmatched = all_input_samples(run, "android_hover_input")
    differences, anomalies = stroke_anomalies(run)
    return {
        "name": run["name"],
        "meta": run["meta"],
        "hover": hover,
        "ink": ink,
        "stroke_start": stroke_start,
        "contact_move": contact_move,
        "all_ink": all_ink,
        "all_hover": all_hover,
        "hover_unmatched": hover_unmatched,
        "all_hover_unmatched": all_hover_unmatched,
        "ink_unmatched": ink_unmatched,
        "all_ink_unmatched": all_ink_unmatched,
        "ink_excluded": ink_excluded,
        "contact_frames": frames,
        "stroke_differences": differences,
        "stroke_anomalies": anomalies,
        "frames": summarize_frames(run),
        "settings": run["settings"],
    }


def link_stats(samples, links):
    return {link: analyze.describe(samples.get(link, [])) for link in links}


def print_run(result):
    condition = result["meta"].get("condition", "?")
    warmup = result["meta"].get("warmup", "0")
    frames = result["frames"]
    print("== %s condition=%s warmup=%s" % (result["name"], condition, warmup))
    print("   frames: swaps=%d ids=%d presented=%d missing=%d close=%d interval=%s swap=%s" % (
        frames["swaps"], frames["frame_ids"], frames["presented"], frames["missing"],
        frames["close_swaps"], analyze.format_stat(frames["present_interval_ms"]),
        analyze.format_stat(frames["swap_interval_ms"])))
    if any(frames.get("timestamp_marks", {}).values()):
        print("   timestamps: %s" % " ".join(
            "%s=%d" % (name.replace("android_", ""), count)
            for name, count in sorted(frames["timestamp_marks"].items())))
    for name, entry in sorted(result["settings"].items()):
        if entry is None:
            continue
        print("   setting %s: x=%s y=%s extra=%s" % (
            name.replace("android_", ""), entry[1], entry[2], entry[3]))
    for index, difference in result["stroke_differences"]:
        print("   stroke %d last_paint_minus_last_projection %+.2f ms"
              % (index, difference))
    for anomaly in result["stroke_anomalies"]:
        print("   ANOMALY %s" % anomaly)
    for mode in ("hover", "ink", "stroke_start", "contact_move"):
        links = HOVER_LINKS if mode == "hover" else INK_LINKS
        stats = link_stats(result[mode], links + ("input_to_present",))
        unmatched = result["hover_unmatched"] if mode == "hover" else result["ink_unmatched"]
        extra = ""
        if mode == "ink":
            extra = " excluded=%d" % result["ink_excluded"]
        print("   %-12s input_to_present %s unmatched=%d%s" % (
            mode, analyze.format_stat(stats["input_to_present"]), unmatched, extra))
        for link in links:
            print("         %-22s %s" % (link, analyze.format_stat(stats[link])))


def pooled(results, mode, links):
    combined = collections.defaultdict(list)
    for result in results:
        for link, values in result[mode].items():
            combined[link].extend(values)
    return {link: analyze.describe(combined.get(link, [])) for link in links}


def group_of(result, group_env):
    if group_env:
        return result["meta"].get("env." + group_env, "?")
    return result["meta"].get("condition", "?")


def print_pooled(results, groups, group_env=""):
    for condition in groups:
        selected = [result for result in results
                    if group_of(result, group_env) == condition
                    and result["meta"].get("warmup") != "1"]
        print("## condition=%s runs=%d" % (condition, len(selected)))
        if not selected:
            continue
        for mode in ("hover", "ink", "stroke_start", "contact_move"):
            links = HOVER_LINKS if mode == "hover" else INK_LINKS
            print("   %-12s input_to_present %s" % (
                mode, analyze.format_stat(pooled(selected, mode, ["input_to_present"])["input_to_present"])))
            stats = pooled(selected, mode, links)
            for link in links:
                print("         %-22s %s" % (link, analyze.format_stat(stats[link])))


def run_median(result, mode, link="input_to_present"):
    stat = analyze.describe(result[mode].get(link, []))
    return stat if stat["n"] else None


def print_per_run(results, group_env=""):
    """Print one median and P95 per run, before any pooling.

    Pooled samples hide that a run stayed in a different frame state: the ink
    median of the 2026-12-07 measurement was either about 46.6 ms or about
    55.0 ms in a whole run.
    """
    print("## per-run input_to_present median/P95")
    print("   %-8s %-3s %-15s %-15s %-15s %-15s %6s %6s %5s" % (
        "run", "cond", "hover", "ink", "stroke_start", "contact_move",
        "miss", "close", "excl"))
    for result in results:
        cells = []
        for mode in ("hover", "ink", "stroke_start", "contact_move"):
            stat = run_median(result, mode)
            cells.append("%.2f/%.2f" % (stat["p50"], stat["p95"]) if stat else "-")
        frames = result["frames"]
        print("   %-8s %-3s %-15s %-15s %-15s %-15s %6d %6d %5d" % (
            result["name"], group_of(result, group_env)[:3],
            cells[0], cells[1], cells[2], cells[3],
            frames["missing"], frames["close_swaps"], result["ink_excluded"]))


def condition_medians(results, mode, link, condition, group_env=""):
    values = []
    for result in results:
        if result["meta"].get("warmup") == "1":
            continue
        if group_of(result, group_env) != condition:
            continue
        stat = run_median(result, mode, link)
        if stat is not None:
            values.append(stat["p50"])
    return values


def paired_comparisons(results, modes, group_env="", groups=None):
    """Return {mode: {link: interval}} of the second group minus the first.

    The runs alternate groups, and the i-th run of the second group is paired
    with the i-th run of the first group, as scripts/perf/run.py pairs the
    runs of a comparison. Without group_env the groups are off and on.
    """
    if groups is None:
        groups = ("off", "on") if not group_env else ("0", "1")
    first, second = groups[:2]
    paired = {}
    for mode in modes:
        links = HOVER_LINKS if mode == "hover" else INK_LINKS
        paired[mode] = {}
        for link in links + ("input_to_present",):
            on = condition_medians(results, mode, link, second, group_env)
            off = condition_medians(results, mode, link, first, group_env)
            interval = perf_run.paired_interval(off, on)
            if interval is not None:
                interval["on_median"] = statistics.median(on[:interval["pairs"]])
                interval["off_median"] = statistics.median(off[:interval["pairs"]])
                paired[mode][link] = interval
    return paired


def print_paired(results, groups, group_env=""):
    first, second = (groups[0], groups[1]) if group_env else ("off", "on")
    if not (first in groups and second in groups):
        return
    paired = paired_comparisons(
        results, ("hover", "ink", "stroke_start", "contact_move"),
        group_env, (first, second))
    print("## paired per-run medians, difference = %s - %s" % (second, first))
    for mode, links in paired.items():
        print("   %s" % mode)
        for link, interval in links.items():
            print("      %-24s on=%6.2f off=%6.2f pairs=%d diff=%+6.2f "
                  "ci=[%+6.2f, %+6.2f] %s" % (
                      link, interval["on_median"], interval["off_median"],
                      interval["pairs"], interval["mean"],
                      interval["low"], interval["high"], interval["verdict"]))


def condition_all_input_medians(results, mode, condition, group_env=""):
    values = []
    for result in results:
        if result["meta"].get("warmup") == "1":
            continue
        if group_of(result, group_env) != condition:
            continue
        all_values = all_input_values(result, mode)
        if all_values:
            values.append(statistics.median(all_values))
    return values


def all_input_paired(results, group_env="", groups=None):
    """Return {mode: interval} of the second group minus the first.

    Each run contributes the median of its own all-input samples, so a run
    with more inputs does not outweigh another run. The pairing follows the
    run order, as paired_comparisons does for the frame samples.
    """
    if groups is None:
        groups = ("off", "on") if not group_env else ("0", "1")
    first, second = groups
    paired = {}
    for mode in ("ink", "hover"):
        on = condition_all_input_medians(results, mode, second, group_env)
        off = condition_all_input_medians(results, mode, first, group_env)
        interval = perf_run.paired_interval(off, on)
        if interval is not None:
            interval["on_median"] = statistics.median(on[:interval["pairs"]])
            interval["off_median"] = statistics.median(off[:interval["pairs"]])
            paired[mode] = interval
    return paired


def grouped_summary(results, group_env="", groups=None):
    """Return {group: {"runs": n, mode: {frame, all_input: statistic}}}."""
    if groups is None:
        ordered = collections.OrderedDict()
        for result in results:
            if result["meta"].get("warmup") != "1":
                ordered[group_of(result, group_env)] = None
        groups = list(ordered)
    summary = collections.OrderedDict()
    for condition in groups:
        selected = [result for result in results
                    if result["meta"].get("warmup") != "1"
                    and group_of(result, group_env) == condition]
        entry = {"runs": len(selected)}
        for mode in ("ink", "hover"):
            frame_values = [value for result in selected
                            for value in result[mode].get("input_to_present", [])]
            all_values = [value for result in selected
                          for value in all_input_values(result, mode)]
            entry[mode] = {
                "frame": input_stats(frame_values),
                "all_input": input_stats(all_values),
            }
        summary[condition] = entry
    return summary


def grouped_summary_text(results, group_env="", groups=None):
    summary = grouped_summary(results, group_env, groups)
    if groups is None:
        groups = list(summary)
    first, second = (groups[0], groups[1]) if len(groups) > 1 else (None, None)
    lines = ["## frame samples and all inputs, input_to_present"]
    if group_env:
        lines.append("group_env=%s" % group_env)
    lines.append("   %-6s %5s %8s %9s %9s %9s %11s %12s %12s %12s" % (
        "metric", "runs", "n_frame", "p50_frame", "p95_frame", "p99_frame",
        "n_all_input", "p50_all_input", "p95_all_input", "p99_all_input"))
    for condition, entry in summary.items():
        for mode in ("ink", "hover"):
            frame = entry[mode]["frame"]
            all_input = entry[mode]["all_input"]
            lines.append("   %-6s %5d %8d %9s %9s %9s %11d %12s %12s %12s" % (
                "%s/%s" % (mode, condition), entry["runs"],
                frame.get("n", 0), _format_optional(frame.get("p50")),
                _format_optional(frame.get("p95")), _format_optional(frame.get("p99")),
                all_input.get("n", 0), _format_optional(all_input.get("p50")),
                _format_optional(all_input.get("p95")),
                _format_optional(all_input.get("p99"))))
    if first is not None and second is not None:
        paired = all_input_paired(results, group_env, (first, second))
        if paired:
            lines.append("## paired per-run all-input medians, difference = %s - %s"
                         % (second, first))
            for mode, interval in paired.items():
                lines.append(
                    "   %-8s all_input on=%6.2f off=%6.2f pairs=%d diff=%+6.2f "
                    "ci=[%+6.2f, %+6.2f] %s" % (
                        mode, interval["on_median"], interval["off_median"],
                        interval["pairs"], interval["mean"],
                        interval["low"], interval["high"], interval["verdict"]))
    return "\n".join(lines) + "\n"


def _format_optional(value):
    return "%.2f" % value if value is not None else "-"


def write_grouped_summary(results, group_env, groups, directory):
    """Write summary-grouped.txt and summary-grouped.json into directory."""
    if groups is None:
        groups = list(grouped_summary(results, group_env))
    payload = {
        "group_env": group_env,
        "groups": grouped_summary(results, group_env, groups),
        "paired_all_input": all_input_paired(results, group_env, tuple(groups[:2])),
    }
    text = grouped_summary_text(results, group_env, groups)
    os.makedirs(directory, exist_ok=True)
    with open(os.path.join(directory, "summary-grouped.txt"), "w",
              encoding="utf-8") as handle:
        handle.write(text)
    with open(os.path.join(directory, "summary-grouped.json"), "w",
              encoding="utf-8") as handle:
        json.dump(payload, handle, indent=2, sort_keys=True)
        handle.write("\n")


def select_runs(directories, include_warmup=False, include_excluded=False):
    selected = []
    for directory in directories:
        run = load_run(directory)
        if run["meta"].get("excluded") == "1" and not include_excluded:
            continue
        if run["meta"].get("warmup") == "1" and not include_warmup:
            continue
        selected.append(run)
    return selected


def guard_run(run, logcat_text, package=""):
    """Judge one run. Return (metrics, reasons); an empty list of reasons passes."""
    reasons = []
    for pattern in ABORT_PATTERNS:
        for line in logcat_text.splitlines():
            if not pattern.search(line):
                continue
            # The SIGABRT and "Abort message:" lines of an app crash do not
            # always carry the package name, so accept them directly. A
            # process death line is accepted only for this app.
            if pattern.pattern == r"has died:" and package \
                    and package not in line and "librepaint" not in line:
                continue
            reasons.append("abort: %s" % line.strip()[:160])
            break
        if reasons:
            break

    events = run["events"]
    strokes = len(events.get("stroke_begin", []))
    dabs = len(events.get("stroke_dab", []))
    paints = len(events.get("stroke_paint", []))
    ink_inputs = len(events.get("android_ink_input", []))
    # A total count can hide one stroke that painted only its first dab: the
    # andlat0 failure had one dab and about 190 inputs in each of six strokes.
    # Count each stroke's own dabs and paints between stroke_begin and the pen
    # release, and require at least one dab per four inputs, with a floor of
    # two dabs for a short stroke.
    spans = contact_spans(events)
    dab_times = run["times"].get("stroke_dab", [])
    paint_times = run["times"].get("stroke_paint", [])
    input_times = run["times"].get("android_ink_input", [])
    dabs_per_stroke = []
    paints_per_stroke = []
    inputs_per_stroke = []
    for start, end in spans:
        dabs_per_stroke.append(sum(1 for time in dab_times if start <= time < end))
        paints_per_stroke.append(sum(1 for time in paint_times if start <= time < end))
        inputs_per_stroke.append(sum(1 for time in input_times if start <= time < end))
    if strokes == 0:
        reasons.append("no stroke started")
    else:
        for index, count in enumerate(dabs_per_stroke):
            required = max(2, inputs_per_stroke[index] // 4)
            if count < required:
                reasons.append(
                    "too few dabs in stroke %d: %d for %d ink inputs"
                    % (index + 1, count, inputs_per_stroke[index]))
        for index, count in enumerate(paints_per_stroke):
            if count < 1:
                reasons.append("no stroke paint in stroke %d" % (index + 1))

    frames = summarize_frames(run)
    # The single-buffer contact mode shows the canvas without a swap handoff,
    # so its contact frames carry an android_front_buffer_finish mark and no
    # display present time. The present checks below describe the back buffered
    # path only; the finish marks replace the contact frame count.
    # An empty value records the unset default, which this build makes the
    # single-buffer contact mode; 0 records the back buffered path.
    front_buffer = run["meta"].get("env.LIBREPAINT_ANDROID_FRONT_BUFFER", "0") in ("1", "")
    # The frame pipeline marks are what separates the GPU finish, the queue
    # time and the composition latch; a run without them cannot answer where
    # the frame waited.
    if frames["presented"] and not events.get("android_render_complete"):
        reasons.append("no rendering complete timestamps")
    if frames["presented"] and not events.get("android_requested_present"):
        reasons.append("no requested present timestamps")
    if frames["presented"] == 0:
        reasons.append("no display present times")
    elif not front_buffer and frames["frame_ids"] \
            and frames["presented"] < frames["frame_ids"] // 2:
        # Isolated swaps without a present time are frames the compositor
        # dropped; they are not displayed, so they do not enter the metric.
        # Only a mostly missing record, or a long consecutive run, means the
        # presentation probe failed.
        reasons.append("present times missing for most frames: %d of %d" % (
            frames["presented"], frames["frame_ids"]))
    missing_ids = sorted(int(entry[1]) for entry in events.get("android_present_missing", []))
    longest_missing = 0
    run_length = 0
    previous = None
    for frame_id in missing_ids:
        run_length = run_length + 1 if previous is not None and frame_id == previous + 1 else 1
        previous = frame_id
        longest_missing = max(longest_missing, run_length)
    if not front_buffer and longest_missing > 30:
        reasons.append("present times missing for %d consecutive frames" % longest_missing)

    hover, hover_unmatched = match_hover(run)
    ink, _start, _move, ink_unmatched, ink_excluded, contact_frames = match_ink(run)
    if not hover.get("input_to_present"):
        reasons.append("no matched hover frames")
    if front_buffer:
        finishes = events.get("android_front_buffer_finish", [])
        if not finishes:
            reasons.append("no front buffer finishes")
        mode = {int(entry[1]) for entry in events.get("android_front_buffer_mode", [])}
        if 1 not in mode or 0 not in mode:
            reasons.append("the canvas did not switch to the single buffer and back")
    elif not ink.get("input_to_present"):
        reasons.append("no matched contact frames")
    if ink_unmatched > max(5, contact_frames // 10):
        reasons.append("unmatched contact frames: %d" % ink_unmatched)

    metrics = {
        "strokes": strokes,
        "dabs": dabs,
        "dabs_per_stroke": dabs_per_stroke,
        "inputs_per_stroke": inputs_per_stroke,
        "stroke_paints": paints,
        "ink_inputs": ink_inputs,
        "contact_frames": contact_frames,
        "hover_samples": len(hover.get("input_to_present", [])),
        "ink_unmatched": ink_unmatched,
        "ink_excluded": ink_excluded,
        "longest_missing_run": longest_missing,
        "frames": {key: value for key, value in frames.items()
                   if key != "present_times_ns"},
    }
    return metrics, reasons


def guard_directory(directory, package=""):
    logcat = read_text(os.path.join(directory, "logcat.txt"))
    try:
        run = load_run(directory)
    except Exception as error:
        return {
            "ok": False,
            "reasons": ["cannot read the probe record: %s" % error],
            "frames": {},
        }
    metrics, reasons = guard_run(run, logcat, package)
    metrics["ok"] = not reasons
    metrics["reasons"] = reasons
    return metrics


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runs", nargs="*")
    parser.add_argument("--json")
    parser.add_argument("--include-warmup", action="store_true")
    parser.add_argument("--include-excluded", action="store_true")
    parser.add_argument("--conditions", default="on,off")
    parser.add_argument("--group-env", default="",
                        help="group and pair by env.NAME recorded per run")
    parser.add_argument("--group-values", default="0,1",
                        help="the two env values, A,B; the difference is B - A")
    parser.add_argument("--guard", metavar="RUN_DIR",
                        help="judge one run and print JSON; exit 3 when it fails")
    parser.add_argument("--stages", action="store_true",
                        help="print the mark-to-mark stage table of the ink samples")
    parser.add_argument("--stages-json",
                        help="write the stage table of the ink samples here")
    parser.add_argument("--summary-grouped", metavar="DIR",
                        help="write DIR/summary-grouped.txt and .json")
    parser.add_argument("--package", default="")
    args = parser.parse_args()

    if args.guard:
        metrics = guard_directory(args.guard, args.package)
        print(json.dumps(metrics, indent=2, sort_keys=True))
        sys.exit(0 if metrics["ok"] else 3)

    for directory in args.runs:
        meta = read_meta(directory)
        if meta.get("excluded") == "1" and not args.include_excluded:
            print("-- %s excluded: %s" % (
                os.path.basename(os.path.normpath(directory)),
                meta.get("exclude_reason", "")))

    selected = select_runs(args.runs, args.include_warmup, args.include_excluded)
    results = []
    for run in selected:
        result = collect(run)
        results.append(result)
        print_run(result)

    conditions = [value for value in args.conditions.split(",") if value]
    groups = None
    if args.group_env:
        # The empty value is the unset default, so it stays in the list.
        conditions = args.group_values.split(",")
        groups = tuple(conditions)
    print_per_run(results, args.group_env)
    print_pooled(results, conditions, args.group_env)
    print_paired(results, conditions, args.group_env)
    if args.group_env:
        print(grouped_summary_text(results, args.group_env, groups), end="")
    if args.stages:
        print_stages(selected, args.group_env)
    paired = paired_comparisons(
        results, ("hover", "ink", "stroke_start", "contact_move"),
        args.group_env, groups)

    if args.stages_json:
        with open(args.stages_json, "w", encoding="utf-8") as handle:
            json.dump({
                "period_ms": DISPLAY_PERIOD_MS,
                "group_env": args.group_env,
                "groups": stages_by_group(selected, args.group_env),
            }, handle, indent=2, sort_keys=True)
            handle.write("\n")

    if args.summary_grouped:
        write_grouped_summary(
            results, args.group_env,
            tuple(groups) if groups is not None else None, args.summary_grouped)

    if args.json:
        payload = {
            "runs": [
                {
                    "name": result["name"],
                    "meta": result["meta"],
                    "hover": link_stats(result["hover"], HOVER_LINKS + ("input_to_present",)),
                    "ink": link_stats(result["ink"], INK_LINKS + ("input_to_present",)),
                    "stroke_start": link_stats(
                        result["stroke_start"], INK_LINKS + ("input_to_present",)),
                    "contact_move": link_stats(
                        result["contact_move"], INK_LINKS + ("input_to_present",)),
                    "all_input": {
                        "ink": input_stats(result["all_ink"]),
                        "hover": input_stats(result["all_hover"]),
                    },
                    "hover_unmatched": result["hover_unmatched"],
                    "ink_unmatched": result["ink_unmatched"],
                    "ink_excluded": result["ink_excluded"],
                    "contact_frames": result["contact_frames"],
                    "stroke_differences": [
                        {"stroke": index, "last_paint_minus_last_projection_ms": difference}
                        for index, difference in result["stroke_differences"]
                    ],
                    "stroke_anomalies": result["stroke_anomalies"],
                    "settings": {
                        name: entry[1:] if entry else None
                        for name, entry in result["settings"].items()
                    },
                    "frames": {
                        key: value for key, value in result["frames"].items()
                        if key != "present_times_ns"
                    },
                }
                for result in results
            ],
            "pooled": {
                condition: {
                    mode: link_stats(
                        collections.defaultdict(list, {
                            link: [value for result in results
                                   if group_of(result, args.group_env) == condition
                                   and result["meta"].get("warmup") != "1"
                                   for value in result[mode].get(link, [])]
                            for link in (HOVER_LINKS if mode == "hover" else INK_LINKS)
                            + ("input_to_present",)
                        }),
                        (HOVER_LINKS if mode == "hover" else INK_LINKS) + ("input_to_present",))
                    for mode in ("hover", "ink", "stroke_start", "contact_move")
                }
                for condition in conditions
            },
            "group_env": args.group_env,
            "paired": paired,
        }
        with open(args.json, "w", encoding="utf-8") as handle:
            json.dump(payload, handle, indent=2, sort_keys=True)
            handle.write("\n")


if __name__ == "__main__":
    main()
