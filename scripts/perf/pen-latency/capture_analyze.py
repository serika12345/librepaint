#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Pointer input-to-capture latency from screen-capture measurement runs.

A run directory holds inject.csv and capture.csv as written by
mutter_capture.py, macos_capture.mm, or windows_capture.cpp (times in
nanoseconds of one monotonic clock, positions in captured pixels).

For every captured frame during a pass, the script reads where the brush
outline (hover band: center of the dark pixels) or the ink (stroke band:
right edge of the dense dark columns) is shown, finds the time at which the
injected pointer was at the corresponding position, and reports the frame
time minus that input time.

The position offset between pointer and drawing comes from the screen at the
end of the still dwells around every pass: outline center minus pointer position for hover,
ink edge minus pointer position (about the brush radius) for strokes.

Each run also gets a hover state ("low", "high" or "unknown") from the frame
delivery delay and the Qt tablet move interval, and a note whether
presentmon.csv exists. The states alternate from one launch to the next, so
hover comparisons are made within a state (L1 of Issue #108).

Usage: capture_analyze.py [--json OUT] [--exclude X0,Y0,X1,Y1] RUN_DIR [RUN_DIR ...]

--exclude drops a band detection when its ink tip lies inside the screen
rectangle, so a selection panel that covers part of a band stays out of the
detection and the calibration while the rest of the band still counts. Without
it the result is unchanged.
"""

import argparse
import bisect
import collections
import csv
import json
import os
import statistics
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import analyze  # noqa: E402  (describe, compare)

EDGE_PX = 12  # ignore positions this close to the dwell positions
MAX_LATENCY_NS = 300_000_000

# Below this speed the pen tip to line end distance stays in pixels: the
# milliseconds conversion would divide by a near-zero speed and report a
# meaningless time (docs/perf/l2p-prediction.md).
MIN_SPEED_FOR_MS = 0.2

# Hover latency alternates between two states from one launch to the next
# (L1 of Issue #108). The states are recognised by when the capture tool
# receives a frame after its present time and by whether Qt receives the pen
# moves evenly or in bursts. The limits come from the 2026-11-09 runs: the low
# state had 11.2 ms and 3.0-3.3 ms, the high state 9.6-9.8 ms and 0.5-2.0 ms.
# Values between the low and high limits are left unknown rather than guessed.
FRAME_TO_ARRIVAL_LOW_MS = 10.8
FRAME_TO_ARRIVAL_HIGH_MS = 10.2
TABLET_INTERVAL_LOW_MS = 2.8
TABLET_INTERVAL_HIGH_MS = 2.4
STATE_UNKNOWN = "unknown"

# A captured stroke narrower than this fraction of the injected stroke is
# missing its ink. A white foreground on the white canvas left only the brush
# outline and the prediction line in the capture (2026-11-21).
INK_MISSING_RATIO = 0.5

# The ink offset is the median of the line end minus the pen position at the
# end of every still dwell. Clean runs agree within 7 px on every platform; a
# predicted segment left on screen while the pen was still moved single dwells
# 13 to 81 px ahead and the median with them, so the ink latency of a run
# swung between 5 and 40 ms (Windows, 2026-12-02). Hover is not checked: its
# offset comes from the outline centre, which no prediction moves.
CALIBRATION_SPREAD_MAX_PX = 10.0


def capture_entry(row):
    """One capture.csv row as the analysis reads it."""
    return {
        "xmin": int(row["xmin"]),
        "xmax": int(row["xmax"]),
        "dense_xmax": int(row["dense_xmax"]) if row["dense_xmax"] else None,
        "dense_gap": int(row["dense_gap"]) if row.get("dense_gap") else None,
        "arrival": int(row["arrival_ns"]),
        "ymin": int(row["ymin"]) if row.get("ymin") else None,
        "ymax": int(row["ymax"]) if row.get("ymax") else None,
    }


def detection_meets_rect(entry, rect):
    """Whether a band detection's dark-pixel rectangle meets an excluded rectangle.

    The capture tools write one row per band and frame with the screen
    rectangle of the dark pixels they counted. An excluded rectangle
    (x0, y0, x1, y1) cannot be taken out of that rectangle after the fact, so
    the ink coverage cuts the rectangle's x range out of the span
    (visible_x_width). A row without a y range says nothing about where its
    pixels are and does not meet any rectangle.
    """
    if entry.get("ymin") is None or entry.get("ymax") is None:
        return False
    x0, y0, x1, y1 = rect
    return (entry["xmin"] < x1 and entry["xmax"] + 1 > x0
            and entry["ymin"] < y1 and entry["ymax"] + 1 > y0)


def tip_inside_rect(entry, rect, kind):
    """Whether the ink tip of a band detection lies inside an excluded rectangle.

    The analysis takes a detection's value from its ink tip (position()): the
    right edge of the dense dark columns for a stroke and the centre of the
    outline for the hover band. A detection whose tip lies outside the
    rectangle keeps its value, because the pixels the panel hides move no
    measurement that the analysis reads: the band's ink passes under the panel
    while its leading edge stays in view. The tip can lie inside the rectangle
    only where the band's rows meet it, so a row without a y range or without a
    dense column has no tip to place and stays.
    """
    if entry.get("ymin") is None or entry.get("ymax") is None:
        return False
    x0, y0, x1, y1 = rect
    if not (entry["ymin"] < y1 and entry["ymax"] + 1 > y0):
        return False
    tip = position(kind, entry)
    return tip is not None and x0 <= tip < x1


def parse_rect(text):
    """Parse "x0,y0,x1,y1" screen pixels into an exclusion rectangle."""
    try:
        parts = tuple(int(part) for part in text.split(","))
    except ValueError:
        raise argparse.ArgumentTypeError("rectangle must be x0,y0,x1,y1")
    if len(parts) != 4 or parts[0] >= parts[2] or parts[1] >= parts[3]:
        raise argparse.ArgumentTypeError("rectangle must be x0,y0,x1,y1 with x0<x1 and y0<y1")
    return parts


def read_inject(path):
    with open(path) as handle:
        rows = list(csv.DictReader(handle))
    return [
        (int(r["time_ns"]), r["phase"], r["band"], float(r["x"]), float(r["y"]), r["pressed"] == "1")
        for r in rows
    ]


def read_capture(path, exclude=()):
    frames = collections.defaultdict(dict)
    with open(path) as handle:
        for r in csv.DictReader(handle):
            if r["xmin"] == "":
                continue
            entry = capture_entry(r)
            kind = "hover" if r["band"] == "hover" else "ink"
            if any(tip_inside_rect(entry, rect, kind) for rect in exclude):
                continue
            frames[int(r["frame_ns"])][r["band"]] = entry
    return dict(sorted(frames.items()))


def excluded_detections(directory, exclude):
    """Count the band detections that the excluded rectangles drop.

    "ink" collects the stroke bands and "hover" the hover band. total is
    every band detection the capture recorded and dropped is the part whose
    ink tip lay inside an excluded rectangle. Both are 0 without an excluded
    rectangle.
    """
    result = {"ink": {"dropped": 0, "total": 0}, "hover": {"dropped": 0, "total": 0}}
    path = os.path.join(directory, "capture.csv")
    if not exclude or not os.path.exists(path):
        return result
    with open(path) as handle:
        for r in csv.DictReader(handle):
            if r["xmin"] == "":
                continue
            entry = capture_entry(r)
            kind = "hover" if r["band"] == "hover" else "ink"
            result[kind]["total"] += 1
            if any(tip_inside_rect(entry, rect, kind) for rect in exclude):
                result[kind]["dropped"] += 1
    return result


def phase_kind(phase):
    """Classify a phase; speed profiles name their moving parts move*."""
    return "move" if phase.startswith("move") else phase


def segments(samples):
    """Split the injected samples into consecutive runs with the same band, phase kind and pressed state."""
    result = []
    for sample in samples:
        key = (sample[2], phase_kind(sample[1]), sample[5])
        if result and result[-1]["key"] == key:
            result[-1]["samples"].append(sample)
        else:
            result.append({"key": key, "samples": [sample]})
    return result


# The injector can send two samples a fraction of a millisecond apart when it
# catches up after a scheduling delay. The positions still advance one step,
# so that pair alone reports a speed many times the trajectory's (18.14 px/ms
# in a 0.9 px/ms run, 2026-11-11 08:47). A pair shorter than this fraction of
# the usual interval is collapsed; the speed then comes from the nearest pair
# that is not.
COLLAPSED_INTERVAL_RATIO = 0.5


def median_interval_ms(times):
    """Median sample interval of a time series, or 0 when it has fewer than two."""
    intervals = [(b - a) / 1e6 for a, b in zip(times, times[1:]) if b > a]
    return statistics.median(intervals) if intervals else 0.0


def pair_speed(times, xs, second):
    """Pointer speed from the two samples that end at second."""
    duration_ms = (times[second] - times[second - 1]) / 1e6
    if duration_ms <= 0:
        return 0.0
    return abs(xs[second] - xs[second - 1]) / duration_ms


def robust_pair_speed(times, xs, second, interval_ms, span=6):
    """Speed at the pair ending at second, skipping a collapsed interval.

    interval_ms is the usual sample interval of the trajectory. When the
    bracketing pair is shorter than half of it, the nearest pair whose
    interval is closest to the usual one gives the speed that applied at that
    position. The crossing time is unaffected: it still comes from the actual
    bracketing pair.
    """
    if not interval_ms:
        return pair_speed(times, xs, second)
    duration_ms = (times[second] - times[second - 1]) / 1e6
    if duration_ms >= interval_ms * COLLAPSED_INTERVAL_RATIO:
        return pair_speed(times, xs, second)
    best = None
    for candidate in range(max(1, second - span), min(len(times), second + span + 1)):
        candidate_ms = (times[candidate] - times[candidate - 1]) / 1e6
        if candidate_ms < interval_ms * COLLAPSED_INTERVAL_RATIO:
            continue
        score = (abs(candidate_ms / interval_ms - 1.0), abs(candidate - second))
        if best is None or score < best[0]:
            best = (score, candidate)
    if best is None:
        return pair_speed(times, xs, second)
    return pair_speed(times, xs, best[1])


class Pass:
    """One moving part of the trajectory with the dwells around it."""

    def __init__(self, band, kind, before, move, after):
        self.band, self.kind = band, kind
        self.before, self.move, self.after = before, move, after
        self.times = [s[0] for s in move]
        self.xs = [s[3] for s in move]
        self.interval_ms = median_interval_ms(self.times)
        self.start_x, self.end_x = self.xs[0], self.xs[-1]
        self.direction = 1 if self.end_x > self.start_x else -1

    def locate(self, x):
        """Return (input time, pointer speed in px/ms) where the pointer crossed x.

        The speed comes from the two injected samples that bracket the
        crossing, so a trajectory that changes speed inside the line still
        gets the speed that applied at that position. A collapsed interval
        is replaced by the nearest pair with the usual interval.
        """
        lo, hi = sorted((self.start_x, self.end_x))
        if not lo + EDGE_PX < x < hi - EDGE_PX:
            return None
        keys = self.xs if self.direction > 0 else [-v for v in self.xs]
        target = x if self.direction > 0 else -x
        i = bisect.bisect_left(keys, target)
        if i <= 0 or i >= len(keys):
            return None
        x0, x1 = keys[i - 1], keys[i]
        t0, t1 = self.times[i - 1], self.times[i]
        speed = robust_pair_speed(self.times, self.xs, i, self.interval_ms)
        time = t0 + (t1 - t0) * (target - x0) / (x1 - x0) if x1 != x0 else t0
        return time, speed

    def time_at(self, x):
        located = self.locate(x)
        return None if located is None else located[0]


def pen_tip_at(inject_times, inject_xs, time_ns, interval_ms=None):
    """Return (pointer x, pointer speed in px/ms) at a capture frame time.

    The pointer position comes from the two injected samples that bracket the
    frame time, so it is the pen tip when the display was captured rather
    than the older position the frame shows. The speed is measured over the
    same two samples, as the milliseconds conversion of the pen tip to line
    end distance requires (docs/perf/l2p-prediction.md). A collapsed
    interval gets the speed of the nearest normal pair.
    """
    if not inject_times:
        return None, 0.0
    if len(inject_times) < 2:
        return inject_xs[0], 0.0
    index = bisect.bisect_right(inject_times, time_ns)
    if index <= 0:
        first, second = 0, min(1, len(inject_times) - 1)
        x = inject_xs[first]
    elif index >= len(inject_times):
        first, second = max(0, len(inject_times) - 2), len(inject_times) - 1
        x = inject_xs[-1]
    else:
        first, second = index - 1, index
        t0, t1 = inject_times[first], inject_times[second]
        x0, x1 = inject_xs[first], inject_xs[second]
        x = x0 + (x1 - x0) * (time_ns - t0) / (t1 - t0) if t1 != t0 else x0
    speed = robust_pair_speed(
        inject_times, inject_xs, max(1, second),
        median_interval_ms(inject_times) if interval_ms is None else interval_ms)
    return x, speed


def passes(samples):
    parts = segments(samples)
    found = []
    for i, part in enumerate(parts):
        band, phase, pressed = part["key"]
        if phase != "move":
            continue
        before = parts[i - 1]["samples"] if i > 0 and parts[i - 1]["key"][0] == band else []
        after = parts[i + 1]["samples"] if i + 1 < len(parts) and parts[i + 1]["key"][0] == band else []
        found.append(Pass(band, "ink" if pressed else "hover", before, part["samples"], after))
    return found


def position(kind, detection):
    if kind == "hover":
        return (detection["xmin"] + detection["xmax"]) / 2.0
    return detection["dense_xmax"]


def dwell_offsets(pass_, frames, frame_times):
    """Displayed position minus pointer position at the end of both dwells.

    Capture APIs deliver a frame only when the screen changes, so the screen
    at the end of a dwell is the last frame delivered inside that dwell. The
    dwell is long enough for the drawing to catch up with the still pointer.
    A frame outside the dwell shows the pointer from before or after the still
    interval and would shift the calibration, so a dwell whose frames all lie
    outside it, or carry no usable detection, gives no offset and is counted
    as skipped (2026-12-14: a dropped detection made this function read a
    frame from the middle of the move, 1491 px off).
    """
    offsets = []
    skipped = 0
    for dwell in (pass_.before, pass_.after):
        if not dwell or (pass_.kind == "ink" and not dwell[0][5]):
            continue
        begin, end, x = dwell[0][0], dwell[-1][0], dwell[0][3]
        first = bisect.bisect_left(frame_times, begin)
        last = bisect.bisect_right(frame_times, end)
        value = None
        for t in reversed(frame_times[first:last]):
            detection = frames[t].get(pass_.band)
            if detection is None:
                continue
            candidate = position(pass_.kind, detection)
            if candidate is None:
                continue
            value = candidate
            break
        if value is None:
            skipped += 1
            continue
        offsets.append(value - x)
    return offsets, skipped


def dwell_calibration(passes_, frames, frame_times):
    """Dwell offsets and skipped dwells per kind, from the passes of one run."""
    offsets = {"hover": [], "ink": []}
    skipped = {"hover": 0, "ink": 0}
    for pass_ in passes_:
        values, dropped = dwell_offsets(pass_, frames, frame_times)
        offsets[pass_.kind].extend(values)
        skipped[pass_.kind] += dropped
    return offsets, skipped


def frame_samples(directory, exclude=()):
    """Return (frames, offsets, samples) for a run.

    samples lists (kind, frame_ns, crossed_ns, arrival_ns, speed_px_ms,
    pen_x, pen_speed_px_ms, signed_gap_px, dense_gap_px, pass_id, direction,
    line_end_px). The middle three describe the pen tip at the capture frame
    time: its x, its speed there, and the signed distance from the displayed
    line end to the pen tip. A positive signed gap means the line end is
    behind the pen tip (latency left); a negative one means it is ahead
    (prediction overshoot). dense_gap_px is the capture tool's dense_gap
    (None for a tool that did not write the column), pass_id identifies the
    pass in all_passes, direction is the pass direction, and line_end_px is
    the displayed line end after the calibration offset.
    """
    injected = read_inject(os.path.join(directory, "inject.csv"))
    frames = read_capture(os.path.join(directory, "capture.csv"), exclude)
    frame_times = list(frames)
    all_passes = passes(injected)
    inject_times = [sample[0] for sample in injected]
    inject_xs = [sample[3] for sample in injected]
    inject_interval_ms = median_interval_ms(inject_times)

    offsets, _skipped = dwell_calibration(all_passes, frames, frame_times)
    offset = {kind: statistics.median(values) if values else None for kind, values in offsets.items()}

    samples = []
    for pass_id, pass_ in enumerate(all_passes):
        if offset[pass_.kind] is None:
            continue
        begin, end = pass_.times[0], pass_.times[-1] + MAX_LATENCY_NS
        for t in frame_times[bisect.bisect_left(frame_times, begin): bisect.bisect_right(frame_times, end)]:
            detection = frames[t].get(pass_.band)
            if detection is None:
                continue
            value = position(pass_.kind, detection)
            if value is None:
                continue
            located = pass_.locate(value - offset[pass_.kind])
            if located is None:
                continue
            crossed, speed = located
            if not 0 <= t - crossed < MAX_LATENCY_NS:
                continue
            pen_x, pen_speed = pen_tip_at(inject_times, inject_xs, t, inject_interval_ms)
            line_end = value - offset[pass_.kind]
            signed_gap = pass_.direction * (pen_x - line_end) if pen_x is not None else None
            samples.append((pass_.kind, t, crossed, detection["arrival"], speed,
                            pen_x, pen_speed, signed_gap, detection.get("dense_gap"),
                            pass_id, pass_.direction, line_end))
    return frame_times, offsets, offset, samples


def all_input_records(directory, exclude=()):
    """Return (records, unmatched) for every moving ink injection point.

    Each record is (value_ms, crossed_frame_ns). The value is the time from one
    injected moving ink sample to the first captured frame at or after it whose
    displayed line end, after the same calibration offset as frame_samples, is
    at or beyond the injected position in the pass direction; crossed_frame_ns
    is the time of that frame. A point whose frame is not captured within
    MAX_LATENCY_NS is not counted and is added to unmatched instead.
    """
    injected = read_inject(os.path.join(directory, "inject.csv"))
    frames = read_capture(os.path.join(directory, "capture.csv"), exclude)
    frame_times = list(frames)
    all_passes = passes(injected)
    offsets, _skipped = dwell_calibration(all_passes, frames, frame_times)
    offset = statistics.median(offsets["ink"]) if offsets["ink"] else None
    if offset is None:
        return [], sum(len(pass_.move) for pass_ in all_passes if pass_.kind == "ink")
    records = []
    unmatched = 0
    for pass_ in all_passes:
        if pass_.kind != "ink":
            continue
        shown = []
        begin = bisect.bisect_left(frame_times, pass_.times[0])
        end = bisect.bisect_right(frame_times, pass_.times[-1] + MAX_LATENCY_NS)
        for t in frame_times[begin:end]:
            detection = frames[t].get(pass_.band)
            if detection is None:
                continue
            line_end = position("ink", detection)
            if line_end is None:
                continue
            shown.append((t, line_end - offset))
        shown_times = [entry[0] for entry in shown]
        for sample in pass_.move:
            injected_ns, x = sample[0], sample[3]
            crossed = None
            index = bisect.bisect_left(shown_times, injected_ns)
            for t, line_end in shown[index:]:
                if pass_.direction * (line_end - x) >= 0:
                    crossed = t
                    break
            if crossed is None:
                unmatched += 1
            else:
                records.append(((crossed - injected_ns) / 1e6, crossed))
    return records, unmatched


def all_input_samples(directory, exclude=()):
    """Return (values_ms, unmatched) for every moving ink injection point."""
    records, unmatched = all_input_records(directory, exclude)
    return [value for value, _ in records], unmatched


def capture_frame_times(directory):
    """Sorted unique captured frame times from capture/frames.csv."""
    path = os.path.join(directory, "capture", "frames.csv")
    with open(path) as handle:
        return sorted({int(row["frame_ns"]) for row in csv.DictReader(handle)})


def capture_drop_frames(directory, threshold_ns):
    """Captured frames whose preceding capture interval exceeds threshold_ns.

    A frame that arrives more than the threshold after the frame before it is
    the first frame that can show a change made during the missed interval.
    """
    times = capture_frame_times(directory)
    return {second for first, second in zip(times, times[1:])
            if second - first > threshold_ns}


def all_input_stats(directory, exclude=()):
    """Median, P95, P99, sample count and unmatched count of all_input_samples."""
    values, unmatched = all_input_samples(directory, exclude)
    stat = {"n": len(values), "unmatched": unmatched}
    if values:
        stat["p50"] = statistics.median(values)
        stat["p95"] = analyze.percentile(values, 0.95)
        stat["p99"] = analyze.percentile(values, 0.99)
    return stat


def format_all_input(stat):
    if not stat.get("n"):
        return "n=0 unmatched=%d" % stat.get("unmatched", 0)
    return "p50=%5.1f p95=%5.1f p99=%5.1f n=%d unmatched=%d" % (
        stat["p50"], stat["p95"], stat["p99"], stat["n"], stat.get("unmatched", 0))


META_FOREGROUND = "app_foreground_capture"
META_FOREGROUND_INJECT = "foreground_inject_start"
PRESENTATION_MIN_RATIO = 0.8


def read_meta(directory):
    """Return the key=value lines of a run's meta.txt (empty when absent)."""
    path = os.path.join(directory, "meta.txt")
    values = {}
    if not os.path.exists(path):
        return values
    with open(path, encoding="utf-8", errors="replace") as handle:
        for line in handle:
            name, separator, value = line.partition("=")
            if separator:
                values[name.strip()] = value.strip()
    return values


def foreground_state(directory):
    """Whether the application was the foreground window when capture began.

    run-surface.ps1 records app_foreground_capture=True or False. A run whose
    application was not in front is a candidate for leaving out of the
    aggregation. Runs before that line existed stay usable (known False).
    """
    value = read_meta(directory).get(META_FOREGROUND)
    if value is None:
        return {"known": False, "foreground": None}
    return {"known": True, "foreground": value.lower() == "true"}


def inject_foreground_state(directory):
    """Whether the application was in front just before the first sample.

    PenInject.cs records pid, name, visible, same_window, app and retried after
    it retried SetForegroundWindow. The capture-time value above only says
    that the app was in front when the capture started; this one says that it
    was still in front when the synthetic input began, which a run whose
    canvas stopped repainting needs to separate from a tool that dropped the
    press.
    """
    value = read_meta(directory).get(META_FOREGROUND_INJECT)
    if value is None:
        return {"known": False, "foreground": None, "retried": None}
    fields = {}
    for part in value.split():
        name, separator, field = part.partition("=")
        if separator:
            fields[name] = field
    app = fields.get("app")
    retried = fields.get("retried")
    return {
        "known": app is not None,
        "foreground": None if app is None else app.lower() == "true",
        "retried": None if retried is None else retried.lower() == "true",
        "pid": fields.get("pid"),
        "name": fields.get("name"),
    }


def presentation_state(directory, frame_interval_ms):
    """How often the application presented frames while the pen was moving.

    The probe records frame_swapped. Windows throttles a window that another
    window covers, so it presents far fewer frames than the display refresh
    and its frames no longer follow the input. A rate near the display rate
    means the application stayed visible even when it did not hold the
    keyboard focus (for example while a shell surface did).
    """
    probe = os.path.join(directory, "probe.csv")
    inject = os.path.join(directory, "inject.csv")
    if not os.path.exists(probe) or not os.path.exists(inject) or not frame_interval_ms:
        return None
    frequency, events = analyze.load_probe(probe)
    with open(inject) as handle:
        times = [int(row["time_ns"]) for row in csv.DictReader(handle)]
    if len(times) < 2 or not frequency:
        return None
    begin, end = min(times), max(times)
    to_ns = 1_000_000_000 / frequency
    swaps = [t for t, *_ in events.get("frame_swapped", []) if begin <= t * to_ns <= end]
    span = (end - begin) / 1e9
    if span <= 0:
        return None
    expected = 1000.0 / frame_interval_ms
    rate = len(swaps) / span
    return {"n": len(swaps), "span_s": span, "per_s": rate,
            "expected_per_s": expected, "ratio": rate / expected}


def exclusion_reason(foreground, presentation):
    """Why a run measured another window, or None when it stays usable."""
    if foreground.get("foreground") is not False:
        return None
    ratio = (presentation or {}).get("ratio")
    if ratio is None:
        return "app not foreground"
    if ratio < PRESENTATION_MIN_RATIO:
        return "app not foreground and presented at %.0f%% of the display rate" % (100 * ratio)
    return None


def presentmon_state(directory):
    """PresentMon coverage of the injected trajectory for one run.

    The capture clock and the probe clock are both nanoseconds; PresentMon
    writes TimeInQPC ticks, so the probe frequency converts the injected span.
    """
    path = os.path.join(directory, "presentmon.csv")
    inject_path = os.path.join(directory, "inject.csv")
    frequency = analyze.probe_frequency(directory)
    window = None
    if frequency and os.path.exists(inject_path):
        with open(inject_path) as handle:
            times = [int(row["time_ns"]) for row in csv.DictReader(handle)]
        if len(times) >= 2:
            window = (min(times) * frequency // 1_000_000_000,
                      max(times) * frequency // 1_000_000_000)
    presents = analyze.load_presents(path) if os.path.exists(path) else []
    return analyze.presentmon_state(path, presents, window)


def tablet_move_interval_p05(directory):
    """p05 of the interval between Qt tablet moves, or None without a probe log."""
    path = os.path.join(directory, "probe.csv")
    if not os.path.exists(path):
        return None
    frequency, events = analyze.load_probe(path)
    if not frequency:
        return None
    times = [entry[0] for entry in events.get("qt_tablet_move", [])]
    gaps = [(b - a) * 1000.0 / frequency for a, b in zip(times, times[1:])
            if (b - a) * 1000.0 / frequency < 200.0]
    return analyze.percentile(gaps, 0.05) if gaps else None


def classify_hover_state(frame_to_arrival_p50_ms, tablet_interval_p05_ms):
    """Return (label, reason) for the hover state of one run.

    Both indicators vote; disagreement or a value between the limits gives
    "unknown". A run with one indicator absent uses the other.
    """
    votes = []
    if frame_to_arrival_p50_ms is not None:
        if frame_to_arrival_p50_ms >= FRAME_TO_ARRIVAL_LOW_MS:
            votes.append(("low", "hover.frame_to_arrival p50 %.1f ms >= %.1f" % (
                frame_to_arrival_p50_ms, FRAME_TO_ARRIVAL_LOW_MS)))
        elif frame_to_arrival_p50_ms <= FRAME_TO_ARRIVAL_HIGH_MS:
            votes.append(("high", "hover.frame_to_arrival p50 %.1f ms <= %.1f" % (
                frame_to_arrival_p50_ms, FRAME_TO_ARRIVAL_HIGH_MS)))
    if tablet_interval_p05_ms is not None:
        if tablet_interval_p05_ms >= TABLET_INTERVAL_LOW_MS:
            votes.append(("low", "rate.qt_tablet_move_interval p05 %.1f ms >= %.1f" % (
                tablet_interval_p05_ms, TABLET_INTERVAL_LOW_MS)))
        elif tablet_interval_p05_ms <= TABLET_INTERVAL_HIGH_MS:
            votes.append(("high", "rate.qt_tablet_move_interval p05 %.1f ms <= %.1f" % (
                tablet_interval_p05_ms, TABLET_INTERVAL_HIGH_MS)))
    labels = {label for label, _ in votes}
    if len(labels) != 1:
        reason = "no indicator in the low or high range" if not votes else "indicators disagree"
        return STATE_UNKNOWN, reason
    return labels.pop(), "; ".join(reason for _, reason in votes)


def visible_x_width(entry, exclude):
    """Width of a detection's x span that stays outside the excluded rectangles.

    A rectangle removes its x range only where the detection's y range meets
    it, so a rectangle across a band's middle leaves the dark columns on both
    sides of it.
    """
    spans = [(entry["xmin"], entry["xmax"] + 1)]
    for rect in exclude:
        if not detection_meets_rect(entry, rect):
            continue
        x0, _, x1, _ = rect
        kept = []
        for start, end in spans:
            if end <= x0 or start >= x1:
                kept.append((start, end))
                continue
            if start < x0:
                kept.append((start, x0))
            if end > x1:
                kept.append((x1, end))
        spans = kept
    return sum(end - start for start, end in spans)


def ink_coverage(directory, exclude=()):
    """Width of the captured stroke against the injected stroke, per band.

    planned_px is the x range of the pressed samples of a stroke band in
    inject.csv. seen_px is the widest x width the capture recorded for the same
    band outside the excluded rectangles. A band whose ink never reached the
    canvas shows only the brush outline, so seen_px stays far below planned_px
    (2026-11-21). A band whose every detection lies inside the excluded
    rectangles carries "excluded", so the caller reports it as out of the
    analysis rather than missing.
    """
    inject_path = os.path.join(directory, "inject.csv")
    capture_path = os.path.join(directory, "capture.csv")
    if not os.path.exists(inject_path) or not os.path.exists(capture_path):
        return {}
    planned = {}
    for _, _, band, x, _, pressed in read_inject(inject_path):
        if not band.startswith("stroke") or not pressed:
            continue
        low, high = planned.get(band, (x, x))
        planned[band] = (min(low, x), max(high, x))
    seen = {}
    detected = set()
    with open(capture_path) as handle:
        for row in csv.DictReader(handle):
            if row["xmin"] == "":
                continue
            detected.add(row["band"])
            width = visible_x_width(capture_entry(row), exclude)
            if width > seen.get(row["band"], 0):
                seen[row["band"]] = width
    result = {}
    for band, (low, high) in planned.items():
        planned_px = high - low
        if planned_px <= 0:
            continue
        seen_px = seen.get(band, 0)
        result[band] = {"planned_px": planned_px, "seen_px": seen_px,
                        "ratio": seen_px / planned_px,
                        "excluded": band in detected and seen_px == 0}
    return result


def analyze_run(directory, exclude=()):
    frame_times, offsets, offset, samples = frame_samples(directory, exclude)
    stats = collections.defaultdict(list)
    ink_samples = []
    for sample in samples:
        kind, t, crossed, arrival, speed = sample[:5]
        stats[kind + ".input_to_capture"].append((t - crossed) / 1e6)
        stats[kind + ".frame_to_arrival"].append((arrival - t) / 1e6)
        if kind == "ink":
            ink_samples.append(sample)
            stats["ink.pen_tip_to_edge_px"].append((t - crossed) / 1e6 * speed)

    intervals = [(b - a) / 1e6 for a, b in zip(frame_times, frame_times[1:]) if b - a < 100_000_000]
    result = {key: analyze.describe(values) for key, values in sorted(stats.items())}
    result["ink.all_input_to_capture"] = all_input_stats(directory, exclude)
    result.update(l2p_summary(l2p_tip_samples(directory, exclude)))
    result.update(l2p_settle(directory, exclude))
    result.update(l2p_stop_metrics(directory, exclude))
    if exclude:
        result["capture_exclude"] = {
            "rects": [list(rect) for rect in exclude],
            "detections": excluded_detections(directory, exclude),
        }
    result["frames"] = {"n": len(frame_times), "interval": analyze.describe(intervals)}
    _, skipped_dwells = dwell_calibration(
        passes(read_inject(os.path.join(directory, "inject.csv"))),
        read_capture(os.path.join(directory, "capture.csv"), exclude),
        frame_times)
    result["calibration"] = {
        kind: {"offset_px": offset[kind], "spread_px": (max(v) - min(v)) if v else None,
               "n": len(v), "skipped_dwells": skipped_dwells[kind]}
        for kind, v in offsets.items()
    }
    if ink_samples:
        result["ink.speed_groups"] = ink_speed_groups(ink_samples)
        changes = speed_change_entries(ink_samples)
        result["ink.speed_change"] = changes
        result["l2p.speed_groups"] = l2p_speed_groups(samples)
        result["l2p.speed_change"] = changes
    frame_to_arrival = result.get("hover.frame_to_arrival", {}).get("p50")
    tablet_interval = tablet_move_interval_p05(directory)
    label, reason = classify_hover_state(frame_to_arrival, tablet_interval)
    result["state"] = {
        "label": label,
        "reason": reason,
        "hover_p50_ms": result.get("hover.input_to_capture", {}).get("p50"),
        "frame_to_arrival_p50_ms": frame_to_arrival,
        "tablet_move_interval_p05_ms": tablet_interval,
    }
    result["presentmon"] = presentmon_state(directory)
    foreground = foreground_state(directory)
    presentation = presentation_state(directory, result["frames"]["interval"].get("p50"))
    result["foreground"] = foreground
    result["foreground_inject"] = inject_foreground_state(directory)
    result["presentation"] = presentation
    result["ink_coverage"] = ink_coverage(directory, exclude)
    result["ink_excluded"] = [band for band, value in result["ink_coverage"].items()
                              if value["excluded"]]
    ink_missing = [band for band, value in result["ink_coverage"].items()
                   if value["ratio"] < INK_MISSING_RATIO and not value["excluded"]]
    result["ink_missing"] = ink_missing
    result["excluded"] = exclusion_reason(foreground, presentation)
    if result["excluded"] is None and ink_missing:
        result["excluded"] = "ink missing in " + ", ".join(ink_missing)
    ink_spread = result["calibration"]["ink"]["spread_px"]
    result["ink_calibration_disagrees"] = (ink_spread is not None
                                           and ink_spread > CALIBRATION_SPREAD_MAX_PX)
    if result["excluded"] is None and result["ink_calibration_disagrees"]:
        result["excluded"] = "ink dwell offsets disagree by %.0f px" % ink_spread
    return result


PRIMARY = ("hover.input_to_capture", "ink.input_to_capture")

# A stroke that changes speed shows its delay just after the change and its
# steady delay in the following stretch. These windows are analysis choices,
# not measured constants: 80 ms covers several displayed frames and fits
# inside the fast half of a stroke (3 widths per second lasts about 167 ms
# for half a line), and 250 ms leaves room for the steady value.
SPEED_CHANGE_RATIO = 2.0
SPEED_CHANGE_WINDOW_MS = 80.0
SPEED_STEADY_END_MS = 250.0
SPEED_SETTLE_THRESHOLD_MS = 3.0


def l2p_summary(samples):
    """Pen tip to displayed line end distance for the ink frames.

    The distance uses the pen tip position at the capture frame time from
    inject.csv and the displayed line end from capture.csv. A positive signed
    gap means the line end is behind the pen tip (latency remains); a negative
    one means it is ahead (prediction overshoot). The milliseconds variant
    divides by the pointer speed at the frame time and is omitted below
    MIN_SPEED_FOR_MS.
    """
    gaps = []
    gaps_ms = []
    for sample in samples:
        if sample[0] != "ink" or sample[7] is None:
            continue
        gaps.append(sample[7])
        if sample[6] is not None and sample[6] >= MIN_SPEED_FOR_MS:
            gaps_ms.append(sample[7] / sample[6])
    if not gaps:
        return {}
    result = {
        "l2p.signed_gap_px": analyze.describe(gaps),
        "l2p.residual_px": analyze.describe([max(0.0, gap) for gap in gaps]),
        "l2p.overshoot_px": analyze.describe([max(0.0, -gap) for gap in gaps]),
    }
    if gaps_ms:
        result["l2p.signed_gap_ms"] = analyze.describe(gaps_ms)
    holes = [sample[8] for sample in samples if sample[0] == "ink" and sample[8] is not None]
    if holes:
        result["l2p.hole_px"] = analyze.describe(holes)
    ends = collections.defaultdict(list)
    for sample in samples:
        if sample[0] == "ink":
            ends[sample[9]].append(sample)
    retracts = []
    for group in ends.values():
        group = sorted(group, key=lambda sample: sample[1])
        for before, after in zip(group, group[1:]):
            retracts.append(max(0.0, -before[10] * (after[11] - before[11])))
    if retracts:
        result["l2p.retract_px"] = analyze.describe(retracts)
    return result


SETTLE_WINDOW_NS = 100_000_000
SETTLE_GAP_PX = -1.0
STOP_WINDOW_NS = 200_000_000


def l2p_settle(directory, exclude=()):
    """Time from the last injection of each ink pass until the line end settles.

    A pass settles at the first frame between its last injection T_end and
    T_end + 100 ms whose line end is at most 1.0 px ahead of the last injected
    position, in the pass direction. Frames are read without Pass.locate so
    that a predicted line end outside the input range is still inspected. A
    pass with no such frame is not counted.
    """
    injected = read_inject(os.path.join(directory, "inject.csv"))
    frames = read_capture(os.path.join(directory, "capture.csv"), exclude)
    frame_times = list(frames)
    all_passes = passes(injected)
    if not all_passes:
        return {}
    offsets, _skipped = dwell_calibration(all_passes, frames, frame_times)
    ink_offset = statistics.median(offsets["ink"]) if offsets["ink"] else None
    if ink_offset is None:
        return {}
    values = []
    peaks = []
    for pass_ in all_passes:
        if pass_.kind != "ink" or not pass_.times:
            continue
        t_end, last_x = pass_.times[-1], pass_.xs[-1]
        begin = bisect.bisect_left(frame_times, t_end)
        end = bisect.bisect_right(frame_times, t_end + SETTLE_WINDOW_NS)
        settled = None
        peak = 0.0
        for t in frame_times[begin:end]:
            detection = frames[t].get(pass_.band)
            if detection is None:
                continue
            value = position("ink", detection)
            if value is None:
                continue
            gap = pass_.direction * (last_x - (value - ink_offset))
            peak = max(peak, -gap)
            if settled is None and gap >= SETTLE_GAP_PX:
                settled = (t - t_end) / 1e6
        if settled is not None:
            values.append(settled)
        peaks.append(peak)
    result = {}
    if values:
        result["l2p.settle_ms"] = analyze.describe(values)
    if peaks:
        # How far the line end passed the final pointer position after the
        # last injection: the visible overshoot of a stroke that stops.
        result["l2p.stop_overshoot_px"] = analyze.describe(peaks)
    return result


def l2p_stop_metrics(directory, exclude=()):
    """What the displayed line end does after a stroke stops.

    For every ink pass the frames from the last injection T_end to
    T_end + STOP_WINDOW_NS are read without Pass.locate, so a predicted line
    end beyond the last injected position stays visible. ahead is the signed
    distance from the last injected position to the calibrated line end in
    the pass direction; a positive value means the line end passed it. The
    end speed comes from the injection pairs in the last 12 ms before T_end.
    A pass with no frame in the window has no value. The probe keys appear
    only when probe.csv exists.
    """
    injected = read_inject(os.path.join(directory, "inject.csv"))
    frames = read_capture(os.path.join(directory, "capture.csv"), exclude)
    frame_times = list(frames)
    all_passes = passes(injected)
    offsets, _skipped = dwell_calibration(all_passes, frames, frame_times)
    ink_offset = statistics.median(offsets["ink"]) if offsets["ink"] else None
    if ink_offset is None:
        return {}
    overshoot_ms = []
    retracts = []
    settles = []
    pass_speeds = []
    examined = 0
    unsettled = 0
    for pass_ in all_passes:
        if pass_.kind != "ink" or not pass_.times:
            continue
        t_end, x_end = pass_.times[-1], pass_.xs[-1]
        begin = bisect.bisect_left(frame_times, t_end)
        end = bisect.bisect_right(frame_times, t_end + STOP_WINDOW_NS)
        aheads = []
        times = []
        for t in frame_times[begin:end]:
            detection = frames[t].get(pass_.band)
            if detection is None:
                continue
            value = position("ink", detection)
            if value is None:
                continue
            aheads.append(pass_.direction * ((value - ink_offset) - x_end))
            times.append(t)
        if not aheads:
            continue
        examined += 1
        end_speeds = []
        for k in range(1, len(pass_.times)):
            if pass_.times[k] < t_end - 12_000_000:
                continue
            duration_ms = (pass_.times[k] - pass_.times[k - 1]) / 1e6
            if duration_ms > 0:
                end_speeds.append(abs(pass_.xs[k] - pass_.xs[k - 1]) / duration_ms)
        v_end = statistics.median(end_speeds) if end_speeds else 0.0
        peak = max(aheads)
        if v_end >= MIN_SPEED_FOR_MS:
            overshoot_ms.append(max(0.0, peak) / v_end)
        peak_index = aheads.index(peak)
        retract = 0.0
        for k in range(peak_index, len(aheads) - 1):
            retract = max(retract, max(0.0, aheads[k] - aheads[k + 1]))
        retracts.append(retract)
        settle = None
        for k in range(peak_index, len(aheads) - 1):
            if aheads[k] <= 1.0 and aheads[k + 1] <= 1.0:
                settle = (times[k] - t_end) / 1e6
                break
        if settle is None:
            unsettled += 1
        else:
            settles.append(settle)
        speeds = []
        for k in range(1, len(pass_.move)):
            if pass_.move[k - 1][1] == "move_decel" or pass_.move[k][1] == "move_decel":
                continue
            duration_ms = (pass_.move[k][0] - pass_.move[k - 1][0]) / 1e6
            if duration_ms > 0:
                speeds.append(abs(pass_.move[k][3] - pass_.move[k - 1][3]) / duration_ms)
        if speeds:
            pass_speeds.append(statistics.median(speeds))
    result = {}
    if overshoot_ms:
        result["l2p.stop_overshoot_ms"] = dict(analyze.describe(overshoot_ms), max=max(overshoot_ms))
    if retracts:
        result["l2p.stop_retract_px"] = dict(analyze.describe(retracts), max=max(retracts))
    if settles:
        result["l2p.stop_settle_ms"] = dict(analyze.describe(settles), max=max(settles))
    if examined:
        result["l2p.stop_unsettled"] = {"n": unsettled, "of": examined}
    if pass_speeds:
        result["l2p.pass_speed_px_ms"] = dict(analyze.describe(pass_speeds), max=max(pass_speeds))
    probe_path = os.path.join(directory, "probe.csv")
    if os.path.exists(probe_path):
        frequency, events = analyze.load_probe(probe_path)
        clears = events.get("prediction_clear", [])
        updates = [entry[0] for entry in events.get("prediction_update", [])]
        stale = []
        last_update = None
        next_update = 0
        for clear in clears:
            while next_update < len(updates) and updates[next_update] <= clear[0]:
                last_update = updates[next_update]
                next_update += 1
            if last_update is not None and frequency:
                stale.append((clear[0] - last_update) * 1000.0 / frequency)
        if stale:
            result["l2p.stale_prediction_ms"] = dict(analyze.describe(stale), max=max(stale))
        reasons = collections.Counter(str(entry[3]) for entry in clears)
        if reasons:
            result["l2p.prediction_clear_reason"] = {key: reasons[key] for key in sorted(reasons)}
    return result


def l2p_tip_samples(directory, exclude=()):
    """Ink frames during each pass, kept without Pass.locate.

    Pass.locate drops a frame whose displayed line end lies beyond the
    positions the pointer has crossed. A prediction line ahead of the pen tip
    is such a frame, so the located samples never show the overshoot and bias
    the residual. These samples keep every ink frame between the first and
    the last injection of a pass. The line end is the calibrated displayed
    position, the pen tip is the interpolated injected position at the frame
    time, and the tuple has the layout of frame_samples() (crossed time and
    line speed are None) so that l2p_summary() reads it unchanged.
    """
    injected = read_inject(os.path.join(directory, "inject.csv"))
    frames = read_capture(os.path.join(directory, "capture.csv"), exclude)
    frame_times = list(frames)
    all_passes = passes(injected)
    inject_times = [sample[0] for sample in injected]
    inject_xs = [sample[3] for sample in injected]
    inject_interval_ms = median_interval_ms(inject_times)
    calibration, _skipped = dwell_calibration(all_passes, frames, frame_times)
    offsets = calibration["ink"]
    if not offsets:
        return []
    ink_offset = statistics.median(offsets)
    samples = []
    for pass_id, pass_ in enumerate(all_passes):
        if pass_.kind != "ink":
            continue
        begin, end = pass_.times[0], pass_.times[-1]
        for t in frame_times[bisect.bisect_left(frame_times, begin): bisect.bisect_right(frame_times, end)]:
            detection = frames[t].get(pass_.band)
            if detection is None:
                continue
            value = position("ink", detection)
            if value is None:
                continue
            line_end = value - ink_offset
            pen_x, pen_speed = pen_tip_at(inject_times, inject_xs, t, inject_interval_ms)
            if pen_x is None:
                continue
            samples.append(("ink", t, None, detection["arrival"], None, pen_x, pen_speed,
                            pass_.direction * (pen_x - line_end), detection.get("dense_gap"),
                            pass_id, pass_.direction, line_end))
    return samples


def ink_speed_groups(samples):
    """Latency and pen-tip-to-edge distance grouped by pointer speed.

    A constant-speed stroke gives one group; a stroke that changes speed
    gives one group per speed. The distance is the pointer's travel during
    the measured delay, in captured pixels. The direct pen tip to line end
    distance is reported separately by l2p_speed_groups(), which groups by
    the pointer speed at the capture frame time.
    """
    entries = []
    for sample in samples:
        frame, crossed, speed = sample[1], sample[2], sample[4]
        latency = (frame - crossed) / 1e6
        entries.append((speed, (latency, latency * speed)))
    groups = []
    for cluster in analyze.speed_clusters(entries):
        latencies = [payload[0] for payload in cluster["payloads"]]
        distances = [payload[1] for payload in cluster["payloads"]]
        groups.append({
            "speed_px_ms": cluster["speed"],
            "n": len(latencies),
            "input_to_capture": analyze.describe(latencies),
            "pen_tip_to_edge_px": analyze.describe(distances),
        })
    return groups


def l2p_speed_groups(samples):
    """Pen tip to line end distance grouped by pointer speed at frame time.

    The group speed is the speed that applied when the frame was captured,
    so the milliseconds conversion uses the same interval as the distance.
    """
    entries = []
    for sample in samples:
        if (sample[0] != "ink" or sample[7] is None or sample[6] is None
                or sample[6] < MIN_SPEED_FOR_MS):
            continue
        gap = sample[7]
        gap_ms = gap / sample[6]
        entries.append((sample[6], (gap, gap_ms)))
    groups = []
    for cluster in analyze.speed_clusters(entries):
        gaps = [payload[0] for payload in cluster["payloads"]]
        gaps_ms = [payload[1] for payload in cluster["payloads"] if payload[1] is not None]
        groups.append({
            "speed_px_ms": cluster["speed"],
            "n": len(gaps),
            "l2p_signed_gap_px": analyze.describe(gaps),
            "l2p_signed_gap_ms": analyze.describe(gaps_ms),
            "l2p_residual_px": analyze.describe([max(0.0, gap) for gap in gaps]),
            "l2p_overshoot_px": analyze.describe([max(0.0, -gap) for gap in gaps]),
        })
    return groups


def speed_change_entries(samples):
    """Delay just after each speed change and the time to its steady value.

    The pointer speed is smoothed over five injected samples so that the one
    interval that straddles a change does not look like a change of its own.
    A change is a sustained doubling or halving of the speed. Each entry also
    carries the pen tip to line end distance in the 80 ms window after the
    change, so the value is reported without mixing it with a steady stretch.
    """
    ordered = sorted(samples, key=lambda sample: sample[2])
    if len(ordered) < 10:
        return []
    speeds = [sample[4] for sample in ordered]
    smoothed = [statistics.median(speeds[max(0, i - 2): i + 3]) for i in range(len(speeds))]

    changes = []
    for i in range(3, len(ordered) - 1):
        previous, current, following = smoothed[i - 1], smoothed[i], smoothed[i + 1]
        if previous <= 0.0:
            continue
        ratio = current / previous
        if ratio >= SPEED_CHANGE_RATIO:
            sustained = following >= previous * 1.5
        elif ratio <= 1.0 / SPEED_CHANGE_RATIO:
            sustained = following <= previous / 1.5
        else:
            continue
        if not sustained:
            continue
        if changes and ordered[i][2] - changes[-1]["time"] < 100_000_000:
            if abs(ratio) <= changes[-1]["ratio"]:
                continue
            changes.pop()
        changes.append({"time": ordered[i][2], "ratio": abs(ratio)})

    result = []
    for change in changes:
        at = change["time"]
        window_end = at + int(SPEED_CHANGE_WINDOW_MS * 1e6)
        steady_end = at + int(SPEED_STEADY_END_MS * 1e6)
        after = [s for s in ordered if at <= s[2] <= window_end]
        before = [s for s in ordered if at - int(SPEED_CHANGE_WINDOW_MS * 1e6) <= s[2] < at]
        steady = [s for s in ordered if window_end < s[2] <= steady_end]
        if not after:
            continue
        reference = steady if len(steady) >= 5 else (before or after)
        steady_ms = statistics.median((s[1] - s[2]) / 1e6 for s in reference)
        threshold = steady_ms + max(SPEED_SETTLE_THRESHOLD_MS, 0.1 * steady_ms)
        latencies = [(s[1] - s[2]) / 1e6 for s in after]
        settle_ms = None
        for index in range(len(after) - 2):
            if all((after[index + offset][1] - after[index + offset][2]) / 1e6 <= threshold
                   for offset in range(3)):
                settle_ms = (after[index][2] - at) / 1e6
                break
        gaps = [s[7] for s in after if s[7] is not None]
        gaps_ms = [s[7] / s[6] for s in after
                   if s[7] is not None and s[6] is not None and s[6] >= MIN_SPEED_FOR_MS]
        result.append({
            "at_ms": (at - ordered[0][2]) / 1e6,
            "before_speed_px_ms": statistics.median([s[4] for s in before]) if before else None,
            "after_speed_px_ms": statistics.median([s[4] for s in after]),
            "max_latency_ms": max(latencies),
            "steady_latency_ms": steady_ms,
            "settle_ms": settle_ms,
            "max_pen_tip_to_edge_px": max((s[1] - s[2]) / 1e6 * s[4] for s in after),
            "l2p_signed_gap_px": analyze.describe(gaps),
            "l2p_signed_gap_ms": analyze.describe(gaps_ms),
            "l2p_speed_change_residual_px": max([max(0.0, gap) for gap in gaps], default=0.0),
            "l2p_speed_change_overshoot_px": max([max(0.0, -gap) for gap in gaps], default=0.0),
            "n": len(after),
        })
    return result


def display_gap_metrics(directory, exclude=()):
    """Pen tip to line end metrics for a run, without the rest of the analysis.

    analyze.py reads the same capture.csv and inject.csv columns and adds
    these keys to its own result, so both scripts report the distance for the
    same run.
    """
    _, _, _, samples = frame_samples(directory, exclude)
    result = l2p_summary(samples)
    ink_samples = [sample for sample in samples if sample[0] == "ink"]
    if ink_samples:
        result["l2p.speed_groups"] = l2p_speed_groups(samples)
        result["l2p.speed_change"] = speed_change_entries(ink_samples)
    return result




def format_speed_groups(groups):
    if not groups:
        return "none"
    return " ; ".join(
        "%.2f px/ms n=%d %s tip=%s" % (
            group["speed_px_ms"], group["n"],
            analyze.format_stat(group["input_to_capture"]),
            analyze.format_stat(group["pen_tip_to_edge_px"]))
        for group in groups)


def format_speed_changes(changes):
    if not changes:
        return "none"
    return " ; ".join(
        "at %.0fms %.2f->%.2f px/ms max %.1f steady %.1f settle %s tip %.0fpx n=%d" % (
            change["at_ms"],
            change["before_speed_px_ms"] if change["before_speed_px_ms"] is not None else 0.0,
            change["after_speed_px_ms"], change["max_latency_ms"], change["steady_latency_ms"],
            "none" if change["settle_ms"] is None else "%.1fms" % change["settle_ms"],
            change["max_pen_tip_to_edge_px"], change["n"])
        for change in changes)


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("runs", nargs="+")
    parser.add_argument("--json")
    parser.add_argument("--exclude", action="append", type=parse_rect, default=None, metavar="X0,Y0,X1,Y1",
                        help="screen rectangle that drops a band detection whose ink tip lies inside it; repeatable")
    args = parser.parse_args(argv)
    results = collections.OrderedDict()
    for directory in args.runs:
        results[os.path.basename(os.path.normpath(directory))] = analyze_run(directory, args.exclude or ())
    for name, result in results.items():
        frames = result["frames"]
        presentmon = result["presentmon"].get("status") or (
            "present" if result["presentmon"].get("present") else "none")
        coverage = result["presentmon"].get("coverage")
        if coverage is not None and presentmon == "partial":
            presentmon += " (coverage %.1f%%)" % (100 * coverage)
        foreground = result["foreground"]
        foreground_text = "-" if not foreground["known"] else (
            "ok" if foreground["foreground"] else "not-foreground")
        presentation = result.get("presentation") or {}
        ratio = presentation.get("ratio")
        inject = result.get("foreground_inject") or {}
        inject_text = "-" if not inject.get("known") else (
            "ok" if inject.get("foreground") else "not-foreground")
        print("== %s  frames=%d interval %s  state=%s  PresentMon=%s  foreground=%s inject-foreground=%s%s" % (
            name, frames["n"], analyze.format_stat(frames["interval"]), result["state"]["label"],
            presentmon, foreground_text, inject_text,
            "" if ratio is None else " presented=%.0f%%" % (100 * ratio)))
        if result.get("excluded"):
            print("   left out: %s" % result["excluded"])
        if "capture_exclude" in result:
            excluded = result["capture_exclude"]
            print("   excluded rects: %s  ink dropped=%d of=%d  hover dropped=%d of=%d" % (
                " ".join("%d,%d,%d,%d" % tuple(rect) for rect in excluded["rects"]),
                excluded["detections"]["ink"]["dropped"], excluded["detections"]["ink"]["total"],
                excluded["detections"]["hover"]["dropped"], excluded["detections"]["hover"]["total"]))
        print("   state: %s" % result["state"]["reason"])
        for kind, entry in result["calibration"].items():
            skipped = entry.get("skipped_dwells") or 0
            print("   calibration %-5s offset=%s px spread=%s px n=%d skipped=%d" % (
                kind, entry["offset_px"], entry["spread_px"], entry["n"], skipped))
        for key, stat in result.items():
            if key in ("frames", "calibration", "state", "presentmon", "foreground",
                       "foreground_inject", "presentation", "excluded", "capture_exclude",
                       "ink_coverage", "ink_missing", "ink_excluded",
                       "ink_calibration_disagrees"):
                continue
            if key == "ink.speed_groups":
                print("   %-28s %s" % (key, format_speed_groups(stat)))
                continue
            if key == "ink.speed_change":
                print("   %-28s %s" % (key, format_speed_changes(stat)))
                continue
            if key == "l2p.speed_groups":
                print("   %-28s %s" % (key, analyze.format_l2p_speed_groups(stat)))
                continue
            if key == "l2p.speed_change":
                print("   %-28s %s" % (key, analyze.format_l2p_speed_changes(stat)))
                continue
            if key == "l2p.stop_unsettled":
                print("   %-28s n=%d of=%d" % (key, stat["n"], stat["of"]))
                continue
            if key == "ink.all_input_to_capture":
                print("   %-28s %s" % (key, format_all_input(stat)))
                continue
            if key == "l2p.prediction_clear_reason":
                print("   %-28s %s" % (key, " ".join(
                    "%s=%d" % (reason, count) for reason, count in sorted(stat.items()))))
                continue
            print("   %-28s %s" % (key, analyze.format_stat(stat)))
    comparison = analyze.compare(results, PRIMARY, require_presentmon=False)
    if comparison:
        print("== spread of run medians ((max - min) / median)")
        for metric, entry in comparison.items():
            print("   %-28s median=%6.1f min=%6.1f max=%6.1f spread=%5.1f%% runs=%d" % (
                metric, entry["median_of_medians"], entry["min"], entry["max"], 100 * entry["spread"], entry["runs"]))
    if args.json:
        with open(args.json, "w") as handle:
            json.dump({"runs": results, "comparison": comparison}, handle, indent=2)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
