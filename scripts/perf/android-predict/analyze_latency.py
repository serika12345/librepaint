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
       [--group-env NAME] [--group-values A,B]
       analyze_latency.py --guard RUN_DIR [--package ID]

With --group-env the report groups and pairs the runs by the environment
value that latency.sh recorded as env.NAME, in the order of --group-values,
instead of by the prediction condition. The paired difference is B - A.
"""

import argparse
import bisect
import collections
import csv
import io
import json
import os
import re
import shutil
import statistics
import subprocess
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

# The intervals of the every-input metric. Every stylus input counts once, and
# the frame is the first one swapped after the app received the input. The
# chain therefore starts at the kernel event time, not at the input mark.
ALL_INPUT_LINKS = (
    "input_to_delivery",
    "delivery_to_swap",
    "swap_to_present",
    "input_to_present",
)

# The display of the measured device runs at 120 Hz. The stage table also
# shows every interval as a share of this period.
DISPLAY_PERIOD_MS = 1000.0 / 120.0
DISPLAY_PERIOD_NS = DISPLAY_PERIOD_MS * 1e6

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
    "input_to_swap",
)
# Sub-splits that only a run with the frame pacer records.
PACED_STAGES = ("projection_to_pickup", "pickup_to_paint")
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


def display_height(run):
    """Return the display height in pixels from meta.txt's WxH value."""
    match = re.match(r"\d+x(\d+)$", run["meta"].get("display", ""))
    if not match:
        return 0
    return int(match.group(1))


def surfaceflinger_composition(directory):
    """Return the composition type of the app's SurfaceView layer.

    The HWC layer table of dumpsys SurfaceFlinger prints one line for the
    layer name and the next line with Z, window type and composition type.
    DEVICE means the hardware overlay displays the layer; CLIENT means the
    GPU compositor draws it into a client target. The reference app draws
    into a ReferenceActivity SurfaceView and LibrePaint into the MainActivity
    one, so both names select the layer of the app under measurement.
    """
    lines = read_text(os.path.join(directory, "surfaceflinger-during.txt")).splitlines()
    for index, line in enumerate(lines):
        if "SurfaceView[" not in line:
            continue
        if "ReferenceActivity" not in line and "MainActivity" not in line:
            continue
        for follow in lines[index + 1:index + 4]:
            fields = follow.split("|")
            if len(fields) >= 3 and fields[0].strip().isdigit():
                return fields[2].strip()
    return ""


def front_buffer_auto_refresh(directory):
    """Return whether the shared-buffer auto refresh is on.

    EGL_ANDROID_front_buffer_auto_refresh defaults to enabled and the
    reference app never sets EGL_FRONT_BUFFER_AUTO_REFRESH_ANDROID, so the
    extension's presence in the surface's extension string means enabled.
    """
    text = read_text(os.path.join(directory, "surfaceflinger-during.txt"))
    if "EGL_ANDROID_front_buffer_auto_refresh" in text:
        return "enabled(default)"
    return "unavailable"


FRONT_BUFFER_FINISH_MARKS = ("front_gpu_finish", "android_front_buffer_finish")


def front_buffer_finish_events(events):
    """Return the GPU finish marks of front-buffer frames, oldest first.

    The reference app writes front_gpu_finish after the glFinish of a frame
    drawn into the front buffer. LibrePaint writes android_front_buffer_finish
    after the glFinish of the single front-buffer frame, so both marks name
    the GPU completion of a frame drawn into the front buffer.
    """
    entries = []
    for name in FRONT_BUFFER_FINISH_MARKS:
        entries.extend(events.get(name, []))
    entries.sort(key=lambda entry: entry[0])
    return entries


def is_front_buffer_run(run):
    """Return whether the records show a front-buffer round.

    A round belongs to the front-buffer path by what it recorded, not by the
    target name: LibrePaint marks each contact frame with
    android_front_buffer_finish, and the reference app's front-buffer target
    keeps its declared condition.
    """
    if run["meta"].get("condition") == "front-buffer":
        return True
    return bool(front_buffer_finish_events(run["events"]))


def find_trace_processor():
    """Return the trace_processor_shell path, or None when it is unavailable."""
    candidate = os.environ.get("TRACE_PROCESSOR", "")
    if candidate and os.access(candidate, os.X_OK):
        return candidate
    return shutil.which("trace_processor_shell")


def load_display_frames(directory, trace_processor):
    """Return the composited display frames of the perfetto trace.

    The frame timeline records one slice per frame SurfaceFlinger presented.
    Its timestamp is converted to CLOCK_MONOTONIC, the clock of the kernel
    input time, so the first fence after a GPU finish can be taken directly.
    """
    trace = os.path.join(directory, "perfetto.pftrace")
    if not trace_processor or not os.path.exists(trace):
        return []
    query = ("select to_monotonic(ts) as present_ns, dur, gpu_composition "
             "from actual_frame_timeline_slice order by ts")
    try:
        completed = subprocess.run(
            [trace_processor, "query", "--no-agent", "--quiet", trace, query],
            capture_output=True, text=True, timeout=120)
    except (OSError, subprocess.SubprocessError):
        return []
    if completed.returncode != 0:
        return []
    frames = []
    for row in csv.DictReader(io.StringIO(completed.stdout)):
        try:
            present_ns = int(row["present_ns"])
            duration_ns = int(row["dur"])
            gpu = int(row["gpu_composition"])
        except (KeyError, TypeError, ValueError):
            continue
        if present_ns <= 0:
            continue
        frames.append({"present_ns": present_ns, "duration_ns": duration_ns,
                       "gpu_composition": gpu})
    return frames


def load_hardware_vsyncs(directory, trace_processor):
    """Return the panel hardware vsync marks of the perfetto trace.

    The SurfaceFlinger atrace category records one slice per hardware vsync
    (``VSYNC-sf`` and ``VSYNC-app``). An empty list means the recording has no
    hardware vsync mark, in which case the Choreographer ``android_vsync``
    marks are the only vsync clock.
    """
    trace = os.path.join(directory, "perfetto.pftrace")
    if not trace_processor or not os.path.exists(trace):
        return []
    query = ("select to_monotonic(ts) as vsync_ns from slice "
             "where lower(name) like '%vsync%' order by ts")
    try:
        completed = subprocess.run(
            [trace_processor, "query", "--no-agent", "--quiet", trace, query],
            capture_output=True, text=True, timeout=120)
    except (OSError, subprocess.SubprocessError):
        return []
    if completed.returncode != 0:
        return []
    vsyncs = []
    for row in csv.DictReader(io.StringIO(completed.stdout)):
        try:
            vsync_ns = int(row["vsync_ns"])
        except (KeyError, TypeError, ValueError):
            continue
        if vsync_ns > 0:
            vsyncs.append(vsync_ns)
    return sorted(vsyncs)


PANEL_TRANSFORM_RE = re.compile(
    r"transform \(ROT_\d+\).*?\n"
    r"\s*([-0-9.]+)\s+([-0-9.]+)\s+([-0-9.]+)\s*\n"
    r"\s*([-0-9.]+)\s+([-0-9.]+)\s+([-0-9.]+)\s*\n")
PANEL_SPACE_RE = re.compile(
    r"(layerStackSpace|displaySpace)=ProjectionSpace"
    r"\{bounds=Rect\((\d+), (\d+), (\d+), (\d+)\)")


def panel_space(text, name):
    """Return the width and height of one ProjectionSpace, or (0, 0)."""
    for match in PANEL_SPACE_RE.finditer(text):
        if match.group(1) == name:
            return (int(match.group(4)) - int(match.group(2)),
                    int(match.group(5)) - int(match.group(3)))
    return (0, 0)


def display_panel(directory):
    """Return the mapping from the app's logical position to the panel.

    ``dumpsys SurfaceFlinger`` prints the layer stack and the display space of
    the active display. The layer stack is the app's logical orientation and
    the display space is the panel's natural orientation. The transform matrix
    between them rotates the drawn position into the panel coordinates. The
    active mode resolution and the dpi give the panel's physical size, which
    identifies the display space as the natural orientation because its long
    side is horizontal. A missing state returns None and leaves the caller on
    the logical orientation.
    """
    text = read_text(os.path.join(directory, "surfaceflinger-during.txt"))
    matrix = PANEL_TRANSFORM_RE.search(text)
    layer_width, layer_height = panel_space(text, "layerStackSpace")
    width, height = panel_space(text, "displaySpace")
    if matrix is None or width == 0 or height == 0:
        return None
    values = [float(value) for value in matrix.groups()]
    dpi = re.search(r"dpi=([0-9.]+)x([0-9.]+)", text)
    mode = re.search(r"activeMode=.*?resolution=(\d+)x(\d+)", text)
    return {
        "matrix": values,
        "width": width,
        "height": height,
        "layer_width": layer_width,
        "layer_height": layer_height,
        "dpi": (float(dpi.group(1)), float(dpi.group(2))) if dpi else None,
        "mode": (int(mode.group(1)), int(mode.group(2))) if mode else (width, height),
        "physical_in": (
            (width / float(dpi.group(1)), height / float(dpi.group(2)))
            if dpi else None),
    }


def panel_point(panel, x, y):
    """Return the panel position of a drawn logical position."""
    values = panel["matrix"]
    return (values[0] * x + values[1] * y + values[2],
            values[3] * x + values[4] * y + values[5])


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
        # The frame timeline chosen for swap-deadline: x = frame id,
        # y = expected presentation, extra = deadline.
        "deadlines": {int(entry[1]): {"expected": int(entry[2]),
                                      "deadline": int(entry[3])}
                      for entry in events.get("android_deadline_present", [])
                      if int(entry[1]) != 0},
        # Vsync times recorded while front-buffer draws into the front buffer.
        "vsyncs": sorted(int(entry[1]) for entry in events.get("android_vsync", [])
                         if float(entry[1]) > 0),
        # The time after glFinish of each front-buffer frame.
        "front_finishes": [entry[0] for entry in front_buffer_finish_events(events)],
    }
    run["swaps_by_frame"] = swaps_by_frame(run)
    run["sent_strokes"] = count_sent_strokes(os.path.join(directory, "strokes.json"))
    # The display path of this run: the HWC composition type of the reference
    # SurfaceView layer and whether the shared buffer refreshes itself.
    run["composition"] = surfaceflinger_composition(directory)
    run["auto_refresh"] = front_buffer_auto_refresh(directory)
    run["panel"] = display_panel(directory)
    trace_processor = find_trace_processor()
    run["display_frames"] = load_display_frames(directory, trace_processor)
    run["hardware_vsyncs"] = load_hardware_vsyncs(directory, trace_processor)
    if run["display_frames"]:
        gpu = sum(1 for frame in run["display_frames"] if frame["gpu_composition"])
        run["composition_method"] = "gpu" if gpu > len(run["display_frames"]) / 2 \
            else "overlay"
    elif run["composition"] == "DEVICE":
        run["composition_method"] = "overlay"
    elif run["composition"] == "CLIENT":
        run["composition_method"] = "gpu"
    else:
        run["composition_method"] = "unknown"
    vsyncs = run["vsyncs"]
    intervals = [(b - a) / 1e6 for a, b in zip(vsyncs, vsyncs[1:])]
    run["vsync_period_ms"] = statistics.median(intervals) if intervals \
        else DISPLAY_PERIOD_MS
    return run


def vsync_phase_ms(run):
    """Return the median offset of the Choreographer vsync from the panel.

    The offset is the nearest hardware vsync minus the ``android_vsync``
    mark, wrapped into one period. None means the recording has no hardware
    vsync mark, so the phase cannot be separated from the Choreographer clock.
    """
    hardware = run.get("hardware_vsyncs", [])
    vsyncs = run.get("vsyncs", [])
    period_ns = run.get("vsync_period_ms", DISPLAY_PERIOD_MS) * 1e6
    if not hardware or not vsyncs or period_ns <= 0:
        return None
    offsets = []
    for vsync in vsyncs:
        index = bisect.bisect_left(hardware, vsync)
        candidates = []
        if index < len(hardware):
            candidates.append(hardware[index] - vsync)
        if index > 0:
            candidates.append(hardware[index - 1] - vsync)
        offset = min(candidates, key=abs)
        offsets.append(((offset + period_ns / 2) % period_ns - period_ns / 2) / 1e6)
    return statistics.median(offsets) if offsets else None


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


def first_time_at_or_after(times, time, limit=MATCH_LIMIT_NS):
    """Return the first mark time at or after time within limit, or None."""
    index = bisect.bisect_left(times, time)
    if index < len(times) and times[index] - time <= limit:
        return times[index]
    return None


def all_input_samples(run):
    """Return (samples, unmatched) for every stylus input.

    Each input is attributed once, whether or not a frame painted it: the
    value is the display time of the first frame swapped after the app
    received the input, minus the kernel event time. Counting a dropped input
    against the frame that finally reached the display keeps a scheme that
    exchanges every other period from improving its median by keeping only
    the newest input of each frame.
    """
    inputs = run["events"].get("android_ink_input", [])
    swaps = sorted(run["swaps_by_frame"].items(), key=lambda item: item[1])
    swap_times = [swap for _frame_id, swap in swaps]
    samples = collections.defaultdict(list)
    unmatched = 0
    for entry in inputs:
        delivery, kernel_ns = entry[0], entry[3]
        if not 0 <= delivery - kernel_ns <= LINK_LIMIT_NS:
            unmatched += 1
            continue
        chosen = None
        index = bisect.bisect_left(swap_times, delivery)
        for frame_id, swap in swaps[index:]:
            present = run["presents"].get(frame_id)
            if present is None:
                continue
            chosen = (swap, present)
            break
        if chosen is None:
            unmatched += 1
            continue
        swap, present = chosen
        display = present["present_ns"]
        if not 0 <= display - kernel_ns <= LINK_LIMIT_NS:
            unmatched += 1
            continue
        samples["input_to_delivery"].append((delivery - kernel_ns) / 1e6)
        samples["delivery_to_swap"].append((swap - delivery) / 1e6)
        samples["swap_to_present"].append((display - swap) / 1e6)
        samples["input_to_present"].append((display - kernel_ns) / 1e6)
    return samples, unmatched


def stroke_swap_intervals(run):
    """Return the exchange intervals with both swaps inside one contact stroke."""
    spans = contact_spans(run["events"])
    swaps = [entry[0] for entry in run["frame_swaps"]]
    intervals = []
    for start, end in zip(swaps, swaps[1:]):
        for span_start, span_end in spans:
            if span_start <= start and end <= span_end:
                intervals.append((end - start) / 1e6)
                break
    return intervals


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
            "input_to_swap": (swap - sample["kernel_ns"]) / 1e6,
        }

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
    for name in INK_STAGES + PACED_STAGES + PULL_STAGES:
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


def front_buffer_samples(run):
    """Return the display-time estimates of every front-buffer frame.

    A frame is one front-buffer render. The sample starts at the newest ink
    input before the frame's paintgl_begin and ends the GPU work at the
    front_gpu_finish mark after glFinish.

    - input_to_display_end: the first composited display frame whose end
      (``ts`` plus ``dur``) is at or after the finish, minus the kernel input
      time. It is a composition reference, because the frame timeline
      follows the composited frame and a frame already in progress at the
      finish is included.
    - input_to_display_fence: the same with the frame start ``ts``. It stays
      for the runs and tests recorded before the end-time estimate.
    - input_to_scan: the first vsync ``v`` whose scan reaches the drawn row
      at ``v + fraction * period`` at or after the finish, minus the kernel
      input time. ``v`` is the vsync just before the finish when the scan
      reaches the row in that cycle. The drawn logical position is rotated
      into the panel's natural orientation and the scan starts at the panel
      top row at the vsync and reaches the bottom in one period.
      input_to_scan_reverse gives the bottom-to-top scan of the same row and
      picks its own vsync the same way. Only runs whose layer the hardware
      overlay composes contribute.
    """
    events = run["events"]
    spans = contact_spans(events)
    times = run["times"]
    paints = times.get("paintgl_begin", [])
    finishes = front_buffer_finish_events(events)
    finish_times = [entry[0] for entry in finishes]
    inputs = events.get("android_ink_input", [])
    input_times = times.get("android_ink_input", [])
    vsyncs = run["vsyncs"]
    display_frames = run.get("display_frames", [])
    display_times = [frame["present_ns"] for frame in display_frames]
    display_ends = [frame["present_ns"] + frame["duration_ns"]
                    for frame in display_frames]
    panel = run.get("panel")
    height = display_height(run)
    period_ns = run.get("vsync_period_ms", DISPLAY_PERIOD_MS) * 1e6
    overlay = run.get("composition_method") == "overlay"
    samples = []
    for index, begin in enumerate(paints):
        limit = paints[index + 1] if index + 1 < len(paints) else begin + LINK_LIMIT_NS
        finish_index = bisect.bisect_left(finish_times, begin)
        if finish_index >= len(finish_times):
            continue
        finish_entry = finishes[finish_index]
        finish = finish_entry[0]
        if finish >= limit:
            continue
        if not in_contact(spans, begin):
            continue
        delivery = entry_before(inputs, input_times, begin)
        if delivery is None or begin - delivery[0] > LINK_LIMIT_NS:
            continue
        vsync_index = bisect.bisect_left(vsyncs, finish)
        if vsync_index >= len(vsyncs):
            continue
        next_vsync = vsyncs[vsync_index]
        kernel_ns = delivery[3]
        if not 0 <= finish - kernel_ns <= LINK_LIMIT_NS:
            continue
        sample = {
            "input_to_gpu_finish": (finish - kernel_ns) / 1e6,
            "gpu_finish_to_next_vsync": (next_vsync - finish) / 1e6,
            "input_to_next_vsync": (next_vsync - kernel_ns) / 1e6,
        }
        fence_index = bisect.bisect_left(display_times, finish)
        if fence_index < len(display_times):
            fence = display_times[fence_index]
            if fence - finish <= LINK_LIMIT_NS:
                sample["input_to_display_fence"] = (fence - kernel_ns) / 1e6
                sample["gpu_finish_to_display_fence"] = (fence - finish) / 1e6
        end_index = bisect.bisect_left(display_ends, finish)
        if end_index < len(display_ends):
            end = display_ends[end_index]
            if end - finish <= LINK_LIMIT_NS:
                sample["input_to_display_end"] = (end - kernel_ns) / 1e6
                sample["gpu_finish_to_display_end"] = (end - finish) / 1e6
        x = finish_entry[1]
        row = finish_entry[2]
        if panel and panel["height"] > 0 and 0 <= row <= height:
            _panel_x, panel_y = panel_point(panel, x, row)
            fraction = panel_y / panel["height"]
            panel_height = panel["height"]
        elif height > 0 and 0 <= row <= height:
            fraction = row / height
            panel_height = height
        else:
            fraction = None
        if overlay and fraction is not None:
            scan_index = bisect.bisect_left(
                vsyncs, finish - fraction * period_ns)
            reverse_index = bisect.bisect_left(
                vsyncs, finish - (1.0 - fraction) * period_ns)
            if scan_index < len(vsyncs) and reverse_index < len(vsyncs):
                scan_ns = vsyncs[scan_index] + fraction * period_ns
                reverse_ns = vsyncs[reverse_index] \
                    + (1.0 - fraction) * period_ns
                sample["input_to_scan"] = (scan_ns - kernel_ns) / 1e6
                sample["input_to_scan_reverse"] = (reverse_ns - kernel_ns) / 1e6
                sample["row_fraction"] = fraction
                sample["row_fraction_reverse"] = 1.0 - fraction
                sample["panel_height"] = panel_height
        samples.append(sample)
    return samples


def print_front_buffer(runs, group_env=""):
    """Print the present coverage and the two display-time estimates."""
    grouped = collections.OrderedDict()
    coverage = collections.OrderedDict()
    for run in runs:
        if not is_front_buffer_run(run):
            continue
        group = run_group(run, group_env)
        grouped.setdefault(group, []).extend(front_buffer_samples(run))
        frames = summarize_frames(run)
        entry = coverage.setdefault(
            group, {"presented": 0, "frames": 0, "rates": [],
                    "composition": collections.Counter(),
                    "auto_refresh": collections.Counter()})
        entry["presented"] += frames["presented"]
        entry["frames"] += frames["frame_ids"]
        entry["composition"][run.get("composition") or "unknown"] += 1
        entry["auto_refresh"][run.get("auto_refresh") or "unknown"] += 1
        if frames["frame_ids"]:
            entry["rates"].append(frames["presented"] / frames["frame_ids"])
    if not grouped:
        return
    print("## front-buffer display-time coverage, composition and estimates")
    for group, samples in grouped.items():
        entry = coverage[group]
        rates = entry["rates"]
        rate_text = "%.3f" % (entry["presented"] / entry["frames"]) \
            if entry["frames"] else "-"
        range_text = "%.3f..%.3f" % (min(rates), max(rates)) if rates else "-"
        composition = ",".join("%s=%d" % item
                               for item in sorted(entry["composition"].items()))
        refresh = ",".join("%s=%d" % item
                           for item in sorted(entry["auto_refresh"].items()))
        methods = collections.Counter(run.get("composition_method") or "unknown"
                                      for run in runs
                                      if is_front_buffer_run(run)
                                      and run_group(run, group_env) == group)
        frames = sum(len(run.get("display_frames", [])) for run in runs
                     if is_front_buffer_run(run)
                     and run_group(run, group_env) == group)
        periods = [run.get("vsync_period_ms") for run in runs
                   if is_front_buffer_run(run)
                   and run_group(run, group_env) == group
                   and run.get("vsync_period_ms")]
        method = ",".join("%s=%d" % item for item in sorted(methods.items()))
        period = statistics.median(periods) if periods else DISPLAY_PERIOD_MS
        group_runs = [run for run in runs
                      if is_front_buffer_run(run)
                      and run_group(run, group_env) == group]
        panels = [run.get("panel") for run in group_runs if run.get("panel")]
        panel = panels[0] if panels else None
        if panel:
            physical = panel.get("physical_in")
            physical_text = "%.2fx%.2fin" % physical if physical else "-"
            print("      panel=%dx%d layer=%dx%d physical=%s" % (
                panel["width"], panel["height"],
                panel["layer_width"], panel["layer_height"], physical_text))
        phases = [vsync_phase_ms(run) for run in group_runs]
        phases = [phase for phase in phases if phase is not None]
        hardware = sum(1 for run in group_runs if run.get("hardware_vsyncs"))
        phase_text = "%.3fms" % statistics.median(phases) if phases else "unavailable"
        print("   condition=%s present=%d/%d=%s per-run=%s samples=%d" % (
            group, entry["presented"], entry["frames"], rate_text,
            range_text, len(samples)))
        print("      hwc=%s method=%s trace_frames=%d vsync_period=%.3fms" % (
            composition, method, frames, period))
        print("      auto_refresh=%s hardware_vsync_runs=%d phase=%s" % (
            refresh, hardware, phase_text))
        print("      %-30s %6s %8s %8s" % ("mark", "n", "p50", "p95"))
        for name in ("input_to_gpu_finish", "gpu_finish_to_next_vsync",
                     "input_to_next_vsync", "input_to_display_fence",
                     "gpu_finish_to_display_fence", "input_to_display_end",
                     "gpu_finish_to_display_end", "input_to_scan",
                     "input_to_scan_reverse"):
            stat = analyze.describe([sample[name] for sample in samples
                                     if name in sample])
            if not stat.get("n"):
                continue
            print("      %-30s %6d %8.3f %8.3f" % (
                name, stat["n"], stat["p50"], stat["p95"]))


def front_buffer_medians(results, link, group_env=""):
    """Return the per-run median of one front-buffer estimate."""
    values = []
    for result in results:
        if result["meta"].get("warmup") == "1":
            continue
        if group_of(result, group_env) != "front-buffer":
            continue
        stat = analyze.describe([sample[link] for sample in result["front_buffer"]
                                 if link in sample])
        if stat["n"]:
            values.append(stat["p50"])
    return values


def ink_medians(results, condition, link="input_to_present", group_env=""):
    """Return the per-run median of the contact ink samples of a condition.

    The ink samples are the presented contact frames that pick up a new
    projection update, so a frame that displays earlier content is left out.
    This is the contact ink metric the front-buffer estimate is compared with.
    """
    values = []
    for result in results:
        if result["meta"].get("warmup") == "1":
            continue
        if group_of(result, group_env) != condition:
            continue
        stat = analyze.describe(result["ink"].get(link, []))
        if stat["n"]:
            values.append(stat["p50"])
    return values


def print_front_buffer_comparison(results, reference="swap-deadline", group_env=""):
    """Print the paired difference of the front-buffer estimates from the reference."""
    base = ink_medians(results, reference, "input_to_present", group_env)
    if not base:
        return
    print("## front-buffer estimates minus %s contact ink input_to_present" % reference)
    for link, label in (("input_to_display_end", "composition-reference"),
                        ("input_to_display_fence", "composition-start"),
                        ("input_to_next_vsync", "next-vsync"),
                        ("input_to_scan", "scan"),
                        ("input_to_scan_reverse", "scan-reverse")):
        other = front_buffer_medians(results, link, group_env)
        interval = perf_run.paired_interval(base, other)
        if interval is None:
            continue
        pairs = interval["pairs"]
        print("   %-18s fb=%6.2f %s=%6.2f pairs=%d diff=%+6.2f "
              "ci=[%+6.2f, %+6.2f] %s" % (
                  label, statistics.median(other[:pairs]), reference,
                  statistics.median(base[:pairs]), pairs, interval["mean"],
                  interval["low"], interval["high"], interval["verdict"]))


def print_deadline_landing(runs, group_env=""):
    """Print how many swaps arrived at or before the requested present.

    The reference app records the requested present just before the swap, so
    this figure does not tell whether a frame met its deadline. The chosen
    FrameTimeline deadline is the figure for that decision.
    """
    grouped = collections.OrderedDict()
    for run in runs:
        if run["meta"].get("warmup") == "1":
            continue
        group = run_group(run, group_env)
        requested = run["frame_times"]["android_requested_present"]
        entry = grouped.setdefault(
            group, {"landed": 0, "total": 0, "chosen": 0, "frames": 0})
        for frame_id, target in requested.items():
            swap = run["swaps_by_frame"].get(frame_id)
            if swap is None or target <= 0:
                continue
            entry["total"] += 1
            if swap <= target:
                entry["landed"] += 1
        entry["chosen"] += len(run["deadlines"])
        entry["frames"] += len(run["frame_ids"])
    if not grouped:
        return
    print("## swap before the requested present (not a deadline check)")
    for group, entry in grouped.items():
        fraction = entry["landed"] / entry["total"] if entry["total"] else 0.0
        print("   condition=%-16s landed=%d/%d=%.3f chosen_timeline=%d/%d" % (
            group, entry["landed"], entry["total"], fraction,
            entry["chosen"], entry["frames"]))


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
        for name in INK_STAGES + PACED_STAGES + PULL_STAGES + DEADLINE_OFFSETS:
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
    all_input, all_input_unmatched = all_input_samples(run)
    differences, anomalies = stroke_anomalies(run)
    return {
        "name": run["name"],
        "meta": run["meta"],
        "hover": hover,
        "ink": ink,
        "stroke_start": stroke_start,
        "contact_move": contact_move,
        "all_input": all_input,
        "stroke_swap_interval_ms": stroke_swap_intervals(run),
        "hover_unmatched": hover_unmatched,
        "ink_unmatched": ink_unmatched,
        "all_input_unmatched": all_input_unmatched,
        "ink_excluded": ink_excluded,
        "contact_frames": frames,
        "stroke_differences": differences,
        "stroke_anomalies": anomalies,
        "frames": summarize_frames(run),
        "front_buffer": front_buffer_samples(run),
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
    stats = link_stats(result["all_input"], ALL_INPUT_LINKS)
    print("   %-12s input_to_present %s unmatched=%d stroke_swap_interval=%s" % (
        "all-input", analyze.format_stat(stats["input_to_present"]),
        result["all_input_unmatched"],
        analyze.format_stat(analyze.describe(result["stroke_swap_interval_ms"]))))
    for link in ALL_INPUT_LINKS:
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
        all_input = collections.defaultdict(list)
        for result in selected:
            for link, values in result["all_input"].items():
                all_input[link].extend(values)
        print("   %-12s input_to_present %s" % (
            "all-input",
            analyze.format_stat(analyze.describe(all_input.get("input_to_present", [])))))
        for link in ALL_INPUT_LINKS:
            print("         %-22s %s" % (
                link, analyze.format_stat(analyze.describe(all_input.get(link, [])))))
        intervals = [value for result in selected
                     for value in result["stroke_swap_interval_ms"]]
        print("   %-12s stroke_swap_interval %s" % (
            "all-input", analyze.format_stat(analyze.describe(intervals))))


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
    print("   %-8s %-3s %-15s %-15s %-15s %-15s %-15s %8s %6s %6s %5s" % (
        "run", "cond", "hover", "ink", "stroke_start", "contact_move",
        "all-input", "swap_ms", "miss", "close", "excl"))
    for result in results:
        cells = []
        for mode in ("hover", "ink", "stroke_start", "contact_move"):
            stat = run_median(result, mode)
            cells.append("%.2f/%.2f" % (stat["p50"], stat["p95"]) if stat else "-")
        stat = analyze.describe(result["all_input"].get("input_to_present", []))
        all_cell = "%.2f/%.2f" % (stat["p50"], stat["p95"]) if stat["n"] else "-"
        interval = analyze.describe(result["stroke_swap_interval_ms"])
        interval_cell = "%.2f" % interval["p50"] if interval["n"] else "-"
        frames = result["frames"]
        print("   %-8s %-3s %-15s %-15s %-15s %-15s %-15s %8s %6d %6d %5d" % (
            result["name"], group_of(result, group_env)[:3],
            cells[0], cells[1], cells[2], cells[3], all_cell, interval_cell,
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


def all_input_medians(results, condition, link, group_env=""):
    values = []
    for result in results:
        if result["meta"].get("warmup") == "1":
            continue
        if group_of(result, group_env) != condition:
            continue
        stat = analyze.describe(result["all_input"].get(link, []))
        if stat["n"]:
            values.append(stat["p50"])
    return values


def print_all_input_paired(results, groups, group_env=""):
    """Print the paired difference of the every-input metric against the first group."""
    if not groups:
        groups = ("off", "on")
    reference = groups[0]
    base = all_input_medians(results, reference, "input_to_present", group_env)
    print("## paired per-run medians of the every-input metric, "
          "difference = other - %s" % reference)
    for condition in groups[1:]:
        other = all_input_medians(results, condition, "input_to_present", group_env)
        interval = perf_run.paired_interval(base, other)
        if interval is None:
            continue
        pairs = interval["pairs"]
        print("   %-24s other=%6.2f %s=%6.2f pairs=%d diff=%+6.2f "
              "ci=[%+6.2f, %+6.2f] %s" % (
                  condition, statistics.median(other[:pairs]),
                  reference, statistics.median(base[:pairs]),
                  pairs, interval["mean"],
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
    condition = run["meta"].get("condition", "")
    front_buffer = is_front_buffer_run(run)
    deadline_mode = condition == "swap-deadline"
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
        # The single-buffer contact path shows the canvas without a swap
        # handoff, so a missing display present time is not a failure there.
        if not front_buffer:
            reasons.append("no display present times")
    elif not front_buffer and frames["frame_ids"] \
            and frames["presented"] < frames["frame_ids"] // 2:
        # Isolated swaps without a present time are frames the compositor
        # dropped; they are not displayed, so they do not enter the metric.
        # Only a mostly missing record, or a long consecutive run, means the
        # presentation probe failed. Front-buffer frames legitimately have a
        # low present rate and use the vsync lower bound for the rest.
        reasons.append("present times missing for most frames: %d of %d" % (
            frames["presented"], frames["frame_ids"]))
    if front_buffer:
        if not run["front_finishes"]:
            reasons.append("no front-buffer GPU finish marks")
        if not run["vsyncs"]:
            reasons.append("no vsync marks")
    if deadline_mode and not run["deadlines"]:
        reasons.append("no frame timeline choice")
    missing_ids = sorted(int(entry[1]) for entry in events.get("android_present_missing", []))
    longest_missing = 0
    run_length = 0
    previous = None
    for frame_id in missing_ids:
        run_length = run_length + 1 if previous is not None and frame_id == previous + 1 else 1
        previous = frame_id
        longest_missing = max(longest_missing, run_length)
    if longest_missing > 30 and not front_buffer:
        reasons.append("present times missing for %d consecutive frames" % longest_missing)

    hover, hover_unmatched = match_hover(run)
    ink, _start, _move, ink_unmatched, ink_excluded, contact_frames = match_ink(run)
    if not hover.get("input_to_present") and not front_buffer:
        reasons.append("no matched hover frames")
    if not ink.get("input_to_present") and not (front_buffer
                                                and front_buffer_samples(run)):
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
        conditions = [value for value in args.group_values.split(",") if value]
        groups = tuple(conditions)
    print_per_run(results, args.group_env)
    print_pooled(results, conditions, args.group_env)
    print_paired(results, conditions, args.group_env)
    print_all_input_paired(results, conditions, args.group_env)
    if args.stages:
        print_stages(selected, args.group_env)
    print_deadline_landing(selected, args.group_env)
    print_front_buffer(selected, args.group_env)
    print_front_buffer_comparison(results, "swap-deadline", args.group_env)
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
                    "all_input": link_stats(result["all_input"], ALL_INPUT_LINKS),
                    "stroke_swap_interval_ms": analyze.describe(
                        result["stroke_swap_interval_ms"]),
                    "hover_unmatched": result["hover_unmatched"],
                    "ink_unmatched": result["ink_unmatched"],
                    "all_input_unmatched": result["all_input_unmatched"],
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
            "all_input_pooled": {
                condition: {
                    "links": link_stats(
                        collections.defaultdict(list, {
                            link: [value for result in results
                                   if group_of(result, args.group_env) == condition
                                   and result["meta"].get("warmup") != "1"
                                   for value in result["all_input"].get(link, [])]
                            for link in ALL_INPUT_LINKS
                        }), ALL_INPUT_LINKS),
                    "stroke_swap_interval_ms": analyze.describe(
                        [value for result in results
                         if group_of(result, args.group_env) == condition
                         and result["meta"].get("warmup") != "1"
                         for value in result["stroke_swap_interval_ms"]]),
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
