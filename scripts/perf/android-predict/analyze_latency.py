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

The report gives the last stroke_paint minus the last projection_update inside
each stroke and prints an ANOMALY line when the difference is above 50 ms. It
also prints an ANOMALY line when the recorded stroke count differs from the
presses in strokes.json.

The guard counts dabs per stroke, between stroke_begin and the pen release,
because a total can hide a stroke that painted only its first dab.

Usage: analyze_latency.py RUN_DIR [RUN_DIR ...] [--json OUT]
       [--include-warmup] [--include-excluded] [--conditions on,off]
       [--group-env NAME] [--group-values A,B]
       analyze_latency.py --guard RUN_DIR [--package ID]

With --group-env the report groups and pairs the runs by the environment
value that latency.sh recorded as env.NAME, in the order of --group-values,
instead of by the prediction condition. The paired difference is B - A.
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

    run = {
        "directory": directory,
        "name": os.path.basename(os.path.normpath(directory)),
        "meta": read_meta(directory),
        "events": events,
        "times": {event: [entry[0] for entry in entries]
                  for event, entries in events.items()},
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
    differences, anomalies = stroke_anomalies(run)
    return {
        "name": run["name"],
        "meta": run["meta"],
        "hover": hover,
        "ink": ink,
        "stroke_start": stroke_start,
        "contact_move": contact_move,
        "hover_unmatched": hover_unmatched,
        "ink_unmatched": ink_unmatched,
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
    first, second = groups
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
    # The frame pipeline marks are what separates the GPU finish, the queue
    # time and the composition latch; a run without them cannot answer where
    # the frame waited.
    if frames["presented"] and not events.get("android_render_complete"):
        reasons.append("no rendering complete timestamps")
    if frames["presented"] and not events.get("android_requested_present"):
        reasons.append("no requested present timestamps")
    if frames["presented"] == 0:
        reasons.append("no display present times")
    elif frames["frame_ids"] and frames["presented"] < frames["frame_ids"] // 2:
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
    if longest_missing > 30:
        reasons.append("present times missing for %d consecutive frames" % longest_missing)

    hover, hover_unmatched = match_hover(run)
    ink, _start, _move, ink_unmatched, ink_excluded, contact_frames = match_ink(run)
    if not hover.get("input_to_present"):
        reasons.append("no matched hover frames")
    if not ink.get("input_to_present"):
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

    results = []
    for run in select_runs(args.runs, args.include_warmup, args.include_excluded):
        result = collect(run)
        results.append(result)
        print_run(result)

    conditions = [value for value in args.conditions.split(",") if value]
    groups = None
    if args.group_env:
        conditions = [value for value in args.group_values.split(",") if value]
        groups = tuple(conditions)
    print_per_run(results, args.group_env)
    print_pooled(results, conditions, args.group_env)
    print_paired(results, conditions, args.group_env)
    paired = paired_comparisons(
        results, ("hover", "ink", "stroke_start", "contact_move"),
        args.group_env, groups)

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
