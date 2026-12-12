#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Which link of the frame-pull chain makes the ink miss a display period.

A run directory holds probe.csv, capture.csv, presentmon.csv and inject.csv
from a Windows child-window canvas measurement (Issue #108). For every
pacer_pull this script follows the update the pull causes through
stroke_dirty_issued, projection_update, pacer_issue, paintgl_begin,
paintgl_end, frame_swapped, and the displayed frame, then reports each link
time and whether the ink reached the vertical blank the pacer targeted.

The pacer targets the first vertical blank at or after
``now + paintBudget + margin`` (KisCanvasFramePacer::schedule). ``pacer_pull``
and ``pacer_issue`` record the distance to that target in x, so the target is
recovered from the mark. ``dwm_timing`` records the latest composition after
a reported vertical blank and the time since it, which gives the refresh
grid. The displayed time is the capture frame's LastPresentTime: the
presentmon rows of this "Composed: Copy with GPU GDI" mode put their
MsUntilDisplayed two refreshes after the captured display change, so that
column cannot time the ink. PresentMon still identifies the present that
carries the frame (its TimeInQPC is within a millisecond of frame_swapped);
the script reports the difference between its display estimate and the
captured display change. MsRenderPresentLatency gives the time from the
Present() call to GPU completion (the same column is named
MsUntilRenderComplete in PresentMon 1.x), and MsGPUTime its GPU work.

Steady motion is the span from the first to the last stroke_dirty_issued of
a stroke. Chain rows are the pulls from one refresh before the first dirty
to the last dirty, so the pull that produced the first steady dirty is
included. For a build that marks projection_pickup, each chain also names
the pickup that delivered the projection (extra 0 at the event loop turn,
1 just before the issue). The summary counts the projection_update marks
between consecutive pacer_issue rows, which stands in for the uploads of
one issued frame when the build has no per-upload mark.

Usage: ink_chain.py [--json OUT] RUN_DIR [RUN_DIR ...]
"""

import argparse
import bisect
import collections
import csv
import json
import os
import statistics
import sys

DEFAULT_MARGIN_MS = 1.0
PROJECTION_LIMIT_NS = 200_000_000
PRESENT_LIMIT_NS = 2_000_000
PICKUP_LIMIT_TICKS = 20_000  # 2 ms at the 10 MHz probe clock
ISSUE_TARGET_TICKS = 200
# A capture frame is written after the vertical blank it shows; the measured
# offset stays under 3.2 ms, less than half a refresh.
DISPLAY_LIMIT_REFRESHES = 2.0


def load_probe(path):
    """Return (frequency_hz, {event: [(time, x, y, extra, thread)]})."""
    with open(path, encoding="utf-8-sig") as handle:
        lines = handle.read().splitlines()
    frequency = None
    for line in lines:
        if line.startswith("# frequency="):
            frequency = int(line.split("=", 1)[1])
            break
    if not frequency:
        raise SystemExit("%s: no frequency header" % path)
    events = collections.defaultdict(list)
    rows = csv.reader(line for line in lines if not line.startswith("#"))
    next(rows)
    for row in rows:
        if len(row) < 6:
            continue
        events[row[1]].append((int(row[0]), float(row[2]), float(row[3]),
                               int(row[4]), int(row[5])))
    for series in events.values():
        series.sort()
    return frequency, events


def load_capture(path, frequency):
    """Sorted display-change times in probe ticks from DXGI LastPresentTime."""
    times = set()
    with open(path, encoding="utf-8-sig") as handle:
        for row in csv.DictReader(handle):
            nanoseconds = int(row["frame_ns"])
            times.add(nanoseconds * frequency // 1_000_000_000)
    return sorted(times)


def float_or_none(value):
    try:
        return float(value)
    except (TypeError, ValueError):
        return None


def offset_ticks(origin, milliseconds, frequency):
    """Probe ticks from ``origin`` after ``milliseconds``, or None."""
    value = float_or_none(milliseconds)
    if value is None:
        return None
    return origin + int(round(value * frequency / 1000.0))


def load_presents(path, frequency):
    """PresentMon rows in probe ticks, by the Present() call time."""
    presents = []
    with open(path, encoding="utf-8-sig") as handle:
        for row in csv.DictReader(handle):
            try:
                present = int(row["TimeInQPC"])
            except (KeyError, TypeError, ValueError):
                continue
            render = row.get("MsRenderPresentLatency")
            if float_or_none(render) is None:
                render = row.get("MsUntilRenderComplete")
            presents.append({
                "present": present,
                "display": offset_ticks(present, row.get("MsUntilDisplayed"),
                                        frequency),
                "gpu": offset_ticks(present, render, frequency),
                "mode": row.get("PresentMode"),
                "gpu_time": float_or_none(row.get("MsGPUTime")),
                "gpu_busy": float_or_none(row.get("MsGPUBusy")),
                "gpu_latency": float_or_none(row.get("MsGPULatency")),
                "gpu_wait": float_or_none(row.get("MsGPUWait")),
            })
    presents.sort(key=lambda entry: entry["present"])
    return presents


def fit_vsync_grid(marks):
    """Least-squares vertical-blank grid (phase, period) in probe ticks.

    Each dwm_timing row gives the reported vertical blank as
    time - y microseconds; rows may skip whole refreshes, so the integer
    refresh number comes from a first guess at the median period.
    """
    blanks = sorted({row[0] - int(round(row[2] * 10)) for row in marks})
    if len(blanks) < 3:
        return None
    periods = [b - a for a, b in zip(blanks, blanks[1:]) if 150_000 < b - a < 180_000]
    if not periods:
        return None
    guess = statistics.median(periods)
    numbers = [round((blank - blanks[0]) / guess) for blank in blanks]
    count = len(numbers)
    sum_x = sum(numbers)
    sum_y = sum(blanks)
    sum_xx = sum(n * n for n in numbers)
    sum_xy = sum(n * blank for n, blank in zip(numbers, blanks))
    denominator = count * sum_xx - sum_x * sum_x
    if denominator == 0:
        return None
    period = (count * sum_xy - sum_x * sum_y) / denominator
    phase = (sum_y - period * sum_x) / count
    return phase, period


def refresh_index(grid, time):
    phase, period = grid
    return (time - phase) / period


def percentile(values, fraction):
    ordered = sorted(values)
    return ordered[min(len(ordered) - 1, int(len(ordered) * fraction))]


def first_at_or_after(sequence, target):
    index = bisect.bisect_left(sequence, target)
    return sequence[index] if index < len(sequence) else None


def nearest_with_distance(sequence, target, limit):
    """(value, distance) of the closest element, or (None, None)."""
    index = bisect.bisect_left(sequence, target)
    candidates = [sequence[i] for i in (index - 1, index) if 0 <= i < len(sequence)]
    if not candidates:
        return None, None
    choice = min(candidates, key=lambda value: abs(value - target))
    distance = abs(choice - target)
    return (choice, distance) if distance <= limit else (None, None)


def nearest(sequence, target, limit):
    index = bisect.bisect_left(sequence, target)
    candidates = [sequence[i] for i in (index - 1, index) if 0 <= i < len(sequence)]
    if not candidates:
        return None
    choice = min(candidates, key=lambda value: abs(value - target))
    return choice if abs(choice - target) <= limit else None


def steady_windows(events):
    """(first dirty, last dirty) of every stroke, in probe ticks."""
    begins = [row[0] for row in events.get("stroke_begin", [])]
    dirty = [row[0] for row in events.get("stroke_dirty_issued", [])]
    windows = []
    for index, begin in enumerate(begins):
        end = begins[index + 1] if index + 1 < len(begins) else float("inf")
        inside = [time for time in dirty if begin <= time < end]
        if inside:
            windows.append((inside[0], inside[-1]))
    return windows


def pull_issue(issues, pull_time, target):
    """The issue the pacer made for this pull's target, or None."""
    choices = []
    for row in issues:
        time, distance = row[0], row[0] + row[1] * 10.0
        if time < pull_time - 50_000:
            continue
        if abs(distance - target) <= ISSUE_TARGET_TICKS:
            choices.append(row)
    return min(choices, key=lambda row: row[0]) if choices else None


def issue_after(issues, time):
    for row in issues:
        if row[0] >= time:
            return row
    return None


def analyze_run(directory):
    frequency, events = load_probe(os.path.join(directory, "probe.csv"))
    tick_ns = 1_000_000_000.0 / frequency
    capture = load_capture(os.path.join(directory, "capture.csv"), frequency)
    presents = load_presents(os.path.join(directory, "presentmon.csv"), frequency)
    present_times = [row["present"] for row in presents]
    present_rows = {row["present"]: row for row in presents}
    present_limit = PRESENT_LIMIT_NS * frequency // 1_000_000_000
    grid = fit_vsync_grid(events.get("dwm_timing", []))
    if grid is None:
        raise SystemExit("%s: no vertical-blank grid" % directory)
    period = grid[1]

    pulls = events.get("pacer_pull", [])
    issues = events.get("pacer_issue", [])
    dirty = [row[0] for row in events.get("stroke_dirty_issued", [])]
    projection = [row[0] for row in events.get("projection_update", [])]
    pickups = sorted((row[0], row[3]) for row in events.get("projection_pickup", []))
    pickup_times = [row[0] for row in pickups]
    cache_updates = [row[0] for row in events.get("canvas_cache_updated", [])]
    paint_begin = [row[0] for row in events.get("paintgl_begin", [])]
    paint_end = [row[0] for row in events.get("paintgl_end", [])]
    swapped = [row[0] for row in events.get("frame_swapped", [])]
    dabs = [row[0] for row in events.get("stroke_dab", [])]
    windows = steady_windows(events)
    stroke_begins = [row[0] for row in events.get("stroke_begin", [])]
    segments = []
    for index, begin in enumerate(stroke_begins):
        end = stroke_begins[index + 1] if index + 1 < len(stroke_begins) else float("inf")
        inside = [time for time in dirty if begin <= time < end]
        first, last = (inside[0], inside[-1]) if inside else (begin, begin)
        segments.append((begin, end, first, last))

    chains = []
    unanswered = []
    all_unanswered = []
    present_difference = []
    steady_pulls = 0
    for index, pull in enumerate(pulls):
        time, distance, paint_budget, stroke_budget = (
            pull[0], pull[1], pull[2], pull[3] / 1000.0)
        next_pull = pulls[index + 1][0] if index + 1 < len(pulls) else time + 2 * period
        after = bisect.bisect_left(dirty, time)
        update = dirty[after] if after < len(dirty) else None
        answered = update is not None and update < next_pull
        if not answered:
            entry = {
                "pull": time, "next_pull": next_pull, "paint_budget": paint_budget,
                "stroke_budget": stroke_budget, "update": update,
            }
            all_unanswered.append(entry)
            if any(first <= time <= last for first, last in windows):
                unanswered.append(entry)
        steady = any(first <= time <= last for first, last in windows)
        if steady:
            steady_pulls += 1
        if not any(first - period <= time <= last for first, last in windows):
            continue
        if not answered:
            continue

        target = time + distance * 10.0
        projected = first_at_or_after(projection, update)
        if projected is not None and projected - update > PROJECTION_LIMIT_NS:
            projected = None
        base = max(update, projected or 0)
        issue = issue_after(issues, base)
        if issue is None:
            continue
        begin = first_at_or_after(paint_begin, issue[0])
        if begin is None:
            continue
        end = first_at_or_after(paint_end, begin)
        if end is None:
            continue
        swap = first_at_or_after(swapped, end)
        if swap is None:
            continue
        present = nearest(present_times, swap, present_limit)
        present_row = present_rows.get(present) if present is not None else None
        present_shown = present_row["display"] if present_row is not None else None
        displayed = first_at_or_after(capture, end)
        if displayed is None or displayed - end > DISPLAY_LIMIT_REFRESHES * period:
            continue

        target_issue = pull_issue(issues, time, target)
        issue_target = (target_issue[0] + target_issue[1] * 10.0
                        if target_issue is not None else target)
        gpu = present_row["gpu"] if present_row is not None else None
        late = projected is None or target_issue is None or projected > target_issue[0]
        pickup = None
        pickup_distance = None
        pickup_extra = None
        if projected is not None:
            pickup, pickup_distance = nearest_with_distance(
                pickup_times, projected, PICKUP_LIMIT_TICKS)
            if pickup is not None:
                pickup_extra = pickups[bisect.bisect_left(pickup_times, pickup)][1]
        cache_time = first_at_or_after(cache_updates, update)
        if cache_time is not None and (projected is None or cache_time > projected):
            cache_time = None
        if present_shown is not None:
            present_difference.append((present_shown - displayed) * tick_ns / 1e6)
        chains.append({
            "run": os.path.basename(directory),
            "pull": time,
            "update": update,
            "projected": projected,
            "issue": issue[0],
            "target_issue": target_issue[0] if target_issue else None,
            "begin": begin,
            "end": end,
            "swap": swap,
            "present": present,
            "displayed": displayed,
            "late": late,
            "target_index": round(refresh_index(grid, target)),
            "display_index": round(refresh_index(grid, displayed)),
            "issue_target_ticks": issue[0] + issue[1] * 10.0,
            "target_ticks": target,
            "paint_budget": paint_budget,
            "stroke_budget": stroke_budget,
            "pull_dirty": (update - time) * tick_ns / 1e6,
            "dirty_projection": None if projected is None else (projected - update) * tick_ns / 1e6,
            "dirty_projection_minus_slack": (
                None if projected is None or target_issue is None
                else (projected - target_issue[0]) * tick_ns / 1e6),
            "update_issue": (issue[0] - base) * tick_ns / 1e6,
            "issue_begin": (begin - issue[0]) * tick_ns / 1e6,
            "begin_end": (end - begin) * tick_ns / 1e6,
            "end_swap": (swap - end) * tick_ns / 1e6,
            "swap_display": (displayed - swap) * tick_ns / 1e6,
            "swap_present": None if present is None else (present - swap) * tick_ns / 1e6,
            "present_mode": present_row["mode"] if present_row is not None else None,
            "swap_gpu": None if gpu is None else (gpu - swap) * tick_ns / 1e6,
            "gpu_target": None if gpu is None else (issue_target - gpu) * tick_ns / 1e6,
            "swap_target": (issue_target - swap) * tick_ns / 1e6,
            "present_gpu_time": (present_row["gpu_time"]
                                 if present_row is not None else None),
            "present_gpu_busy": (present_row["gpu_busy"]
                                 if present_row is not None else None),
            "present_gpu_latency": (present_row["gpu_latency"]
                                    if present_row is not None else None),
            "present_gpu_wait": (present_row["gpu_wait"]
                                 if present_row is not None else None),
            "present_display_target": (
                None if present_shown is None
                else (present_shown - issue_target) * tick_ns / 1e6),
            "begin_display": (displayed - begin) * tick_ns / 1e6,
            "pull_display": (displayed - time) * tick_ns / 1e6,
            "target_distance": (target - time) * tick_ns / 1e6,
            "display_target": (displayed - target) * tick_ns / 1e6,
            "issue_render": (end - issue[0]) * tick_ns / 1e6,
            "issue_to_target": (target - issue[0]) * tick_ns / 1e6,
            "end_to_display": (displayed - end) * tick_ns / 1e6,
            "end_to_target": (target - end) * tick_ns / 1e6,
            "pickup_extra": pickup_extra,
            "pickup_lag": (None if pickup is None
                           else pickup_distance * tick_ns / 1e6),
            "dirty_cache": (None if cache_time is None
                            else (cache_time - update) * tick_ns / 1e6),
            "cache_projection": (None if cache_time is None or projected is None
                                 else (projected - cache_time) * tick_ns / 1e6),
            "update_after_target_issue": (None if target_issue is None
                                          else update > target_issue[0]),
            "period": period * tick_ns / 1e6,
        })

    start_rows = []
    inject = load_inject(os.path.join(directory, "inject.csv"), frequency)
    begins = [row[0] for row in events.get("stroke_begin", [])]
    for index, begin in enumerate(begins):
        end = begins[index + 1] if index + 1 < len(begins) else float("inf")
        inside = [time for time in dirty if begin <= time < end]
        if not inside:
            continue
        band = "stroke%d" % index
        samples = [sample for sample in inject if sample["band"] == band]
        moving = [sample["time"] for sample in samples if sample["phase"] == "move"]
        pressed = [sample["time"] for sample in samples if sample["pressed"]]
        first_paint = first_at_or_after(
            [row[0] for row in events.get("stroke_paint", [])], begin)
        pulls_before = [row[0] for row in pulls if begin <= row[0] < inside[0]]
        stationary = True
        if samples:
            start = pressed[0] if pressed else begin
            spot = [sample for sample in samples if start <= sample["time"] <= moving[0]] \
                if moving else []
            if spot:
                xs = [sample["x"] for sample in spot]
                ys = [sample["y"] for sample in spot]
                stationary = max(xs) - min(xs) < 0.5 and max(ys) - min(ys) < 0.5
        start_rows.append({
            "stroke_begin": begin,
            "first_dirty": inside[0],
            "delay": (inside[0] - begin) * tick_ns / 1e6,
            "first_paint": None if first_paint is None else (first_paint - begin) * tick_ns / 1e6,
            "press": None if not pressed else (begin - pressed[0]) * tick_ns / 1e6,
            "move": None if not moving else (moving[0] - begin) * tick_ns / 1e6,
            "dirty_after_move": None if not moving else (inside[0] - moving[0]) * tick_ns / 1e6,
            "pulls": len(pulls_before),
            "stationary": stationary,
        })

    stroke_paints = [row[0] for row in events.get("stroke_paint", [])]
    stroke_spans = []
    for index, begin in enumerate(begins):
        end = begins[index + 1] if index + 1 < len(begins) else float("inf")
        segment = [time for time in stroke_paints if begin <= time < end]
        if segment:
            stroke_spans.append((begin, segment[-1]))
    hover_rows = []
    for begin, end, swap in zip(paint_begin, paint_end, swapped):
        if any(first <= begin <= last for first, last in stroke_spans):
            continue
        displayed = first_at_or_after(capture, end)
        if displayed is None or displayed - end > DISPLAY_LIMIT_REFRESHES * period:
            continue
        hover_rows.append({
            "begin_end": (end - begin) * tick_ns / 1e6,
            "end_swap": (swap - end) * tick_ns / 1e6,
            "swap_display": (displayed - swap) * tick_ns / 1e6,
            "begin_display": (displayed - begin) * tick_ns / 1e6,
        })

    issue_uploads = []
    issue_times = [row[0] for row in issues]
    for first, second in zip(issue_times, issue_times[1:]):
        issue_uploads.append(bisect.bisect_left(projection, second)
                             - bisect.bisect_left(projection, first))

    return {
        "directory": directory,
        "frequency": frequency,
        "period_ms": period * tick_ns / 1e6,
        "pulls": len(pulls),
        "dirty": len(dirty),
        "steady_pulls": steady_pulls,
        "chains": chains,
        "issue_uploads": issue_uploads,
        "unanswered": unanswered,
        "all_unanswered": all_unanswered,
        "starts": start_rows,
        "hover": hover_rows,
        "present_difference_ms": present_difference,
        "_dirty": dirty,
        "_dabs": dabs,
        "_windows": windows,
        "_segments": segments,
        "_period": period,
    }


def load_inject(path, frequency):
    samples = []
    with open(path, encoding="utf-8-sig") as handle:
        for row in csv.DictReader(handle):
            if "time_ns" in row:
                time = int(row["time_ns"]) * frequency // 1_000_000_000
            else:
                time = int(row["qpc"])
            samples.append({
                "time": time,
                "phase": row.get("phase", ""),
                "band": row.get("band", ""),
                "pressed": row.get("pressed", "0") == "1",
                "x": float(row.get("x") or 0.0),
                "y": float(row.get("y") or 0.0),
            })
    samples.sort(key=lambda sample: sample["time"])
    return samples


def classify_unanswered(run, steady_only=True):
    """Name the cause of every unanswered pull in one run."""
    counts = collections.Counter()
    details = []
    events_dirty = run["_dirty"]
    dabs = run["_dabs"]
    segments = run["_segments"]
    entries = run["unanswered"] if steady_only else run["all_unanswered"]
    for entry in entries:
        time = entry["pull"]
        window = next((s for s in segments if s[0] <= time < s[1]), None)
        if window is None:
            counts["outside a stroke"] += 1
            continue
        _, _, first, last = window
        before = bisect.bisect_right(events_dirty, time) - 1
        previous = events_dirty[before] if before >= 0 else None
        new_dabs = 0
        if previous is not None:
            new_dabs = bisect.bisect_left(dabs, time) - bisect.bisect_right(dabs, previous)
        dabs_after = bisect.bisect_left(dabs, entry["next_pull"]) - bisect.bisect_left(dabs, time)
        if time < first:
            cause = "start dwell: no new dab since the last update"
        elif time > last:
            cause = "end dwell: no new dab since the last update"
        elif new_dabs == 0:
            cause = "no new dab since the last update"
        elif entry["update"] is not None and dabs_after > 0:
            cause = "previous stroke job still running"
        elif dabs_after > 0:
            cause = "stroke queue busy"
        else:
            cause = "other"
        counts[cause] += 1
        details.append(dict(entry, cause=cause, new_dabs=new_dabs,
                            dabs_after=dabs_after,
                            previous_dirty=previous))
    return counts, details


def summarize(runs):
    chains = [row for run in runs for row in run["chains"]]
    link_names = ("pull_dirty", "dirty_projection", "update_issue", "issue_begin",
                  "begin_end", "end_swap", "swap_display", "pull_display")
    links = {}
    for name in link_names:
        values = [row[name] for row in chains if row[name] is not None]
        links[name] = {
            "n": len(values),
            "p50": percentile(values, 0.50),
            "p90": percentile(values, 0.90),
            "p99": percentile(values, 0.99),
        }
    deltas = collections.Counter(row["display_index"] - row["target_index"] for row in chains)
    late = [row for row in chains if row["display_index"] > row["target_index"]]
    late_causes = collections.Counter()
    budget_exceeded = collections.Counter()
    late_pickup_paths = collections.Counter()
    late_projection_pickup_paths = collections.Counter()
    late_dirty_relation = collections.Counter()
    for row in late:
        late_pickup_paths[row["pickup_extra"]] += 1
        if row["projected"] is None:
            late_causes["no projection_update"] += 1
        elif row["target_issue"] is None:
            late_causes["no issue for the pull target"] += 1
        elif row["projected"] > row["target_issue"]:
            late_causes["dirty->projection after the target issue"] += 1
            late_projection_pickup_paths[row["pickup_extra"]] += 1
            if row["update_after_target_issue"]:
                late_dirty_relation["dirty after the target issue"] += 1
            else:
                late_dirty_relation["dirty before the target issue"] += 1
        elif row["target_issue"] > row["target_ticks"]:
            late_causes["pacer issue after the target"] += 1
        elif row["end"] > row["target_ticks"]:
            late_causes["paint ended after the target"] += 1
        else:
            late_causes["display handoff after the target"] += 1
        if row["projected"] is not None and row["target_issue"] is not None:
            if row["projected"] > row["target_issue"]:
                budget_exceeded["dirty->projection later than the target issue"] += 1
            if row["dirty_projection"] > row["stroke_budget"]:
                budget_exceeded["dirty->projection over the recorded stroke budget"] += 1
        if row["target_issue"] is not None and row["target_issue"] > row["target_ticks"]:
            budget_exceeded["pacer issue later than the target"] += 1
        if row["issue_to_target"] >= 0 and row["issue_render"] > row["issue_to_target"]:
            budget_exceeded["paint over the paint budget plus margin"] += 1
        if row["projected"] is not None and row["target_issue"] is not None \
                and row["projected"] <= row["target_issue"] \
                and row["target_issue"] <= row["target_ticks"] \
                and row["end"] <= row["target_ticks"]:
            budget_exceeded["present closer to the target than the margin"] += 1
    late_links = {}
    for name in ("pull_dirty", "dirty_projection", "dirty_cache", "cache_projection",
                 "pickup_lag", "update_issue", "issue_render",
                 "end_to_display", "issue_to_target", "end_to_target",
                 "dirty_projection_minus_slack"):
        values = [row[name] for row in late if row[name] is not None]
        if not values:
            continue
        late_links[name] = {
            "n": len(values),
            "p50": percentile(values, 0.50),
            "p90": percentile(values, 0.90),
        }
    comparison = {}
    for name in ("pull_dirty", "dirty_projection", "update_issue", "issue_begin",
                 "begin_end", "end_swap", "swap_display", "pull_display"):
        on = [row[name] for row in chains
              if row["display_index"] == row["target_index"] and row[name] is not None]
        late_values = [row[name] for row in late if row[name] is not None]
        comparison[name] = {
            "on_p50": percentile(on, 0.50) if on else None,
            "late_p50": percentile(late_values, 0.50) if late_values else None,
        }
    unanswered = collections.Counter()
    all_unanswered = collections.Counter()
    for run in runs:
        counts, _ = classify_unanswered(run)
        unanswered.update(counts)
        counts, _ = classify_unanswered(run, steady_only=False)
        all_unanswered.update(counts)
    starts = [row for run in runs for row in run["starts"]]
    hover = [row for run in runs for row in run["hover"]]
    present = [value for run in runs for value in run["present_difference_ms"]]
    swap_present = [row["swap_present"] for row in chains if row["swap_present"] is not None]
    present_matched = len(swap_present)
    swap_gpu = [row["swap_gpu"] for row in chains if row["swap_gpu"] is not None]
    gpu_target = [row["gpu_target"] for row in chains if row["gpu_target"] is not None]
    present_modes = collections.Counter(
        row["present_mode"] for row in chains if row["present_mode"] is not None)
    uploads = collections.Counter()
    for run in runs:
        uploads.update(run["issue_uploads"])
    return {
        "runs": len(runs),
        "chains": len(chains),
        "late": len(late),
        "delta": {str(key): value for key, value in sorted(deltas.items())},
        "links": links,
        "late_causes": dict(late_causes),
        "budget_exceeded": dict(budget_exceeded),
        "late_links": late_links,
        "late_pickup_paths": {
            "none" if key is None else str(key): value
            for key, value in sorted(late_pickup_paths.items(), key=lambda item: str(item[0]))},
        "late_projection_pickup_paths": {
            "none" if key is None else str(key): value
            for key, value in sorted(late_projection_pickup_paths.items(),
                                     key=lambda item: str(item[0]))},
        "late_dirty_relation": dict(late_dirty_relation),
        "issue_uploads": {str(key): value for key, value in sorted(uploads.items())},
        "comparison": comparison,
        "unanswered": dict(unanswered),
        "all_unanswered": dict(all_unanswered),
        "starts": {
            "n": len(starts),
            "delay_p50": percentile([row["delay"] for row in starts], 0.50),
            "delay_min": min(row["delay"] for row in starts),
            "delay_max": max(row["delay"] for row in starts),
            "move_p50": percentile([row["move"] for row in starts if row["move"] is not None], 0.50),
            "move_min": min(row["move"] for row in starts if row["move"] is not None),
            "move_max": max(row["move"] for row in starts if row["move"] is not None),
            "dirty_after_move_p50": percentile(
                [row["dirty_after_move"] for row in starts if row["dirty_after_move"] is not None], 0.50),
            "dirty_after_move_min": min(
                row["dirty_after_move"] for row in starts if row["dirty_after_move"] is not None),
            "dirty_after_move_max": max(
                row["dirty_after_move"] for row in starts if row["dirty_after_move"] is not None),
            "first_paint_p50": percentile(
                [row["first_paint"] for row in starts if row["first_paint"] is not None], 0.50),
            "press_p50": percentile(
                [row["press"] for row in starts if row["press"] is not None], 0.50),
            "pulls_p50": percentile([row["pulls"] for row in starts], 0.50),
            "stationary": sum(1 for row in starts if row["stationary"]),
        },
        "stroke_begin_display": {
            "p50": percentile([row["begin_display"] for row in chains], 0.50),
            "p90": percentile([row["begin_display"] for row in chains], 0.90),
            "p99": percentile([row["begin_display"] for row in chains], 0.99),
        },
        "hover": {
            "n": len(hover),
            "begin_end_p50": percentile([row["begin_end"] for row in hover], 0.50),
            "end_swap_p50": percentile([row["end_swap"] for row in hover], 0.50),
            "swap_display_p50": percentile([row["swap_display"] for row in hover], 0.50),
            "begin_display_p50": percentile([row["begin_display"] for row in hover], 0.50),
            "begin_display_p90": percentile([row["begin_display"] for row in hover], 0.90),
            "begin_display_p99": percentile([row["begin_display"] for row in hover], 0.99),
            "begin_display_max": max(row["begin_display"] for row in hover),
            "over_16_7": sum(1 for row in hover if row["begin_display"] > 16.7),
        },
        "present": {
            "matched": present_matched,
            "swap_present_p50": percentile(swap_present, 0.50) if swap_present else None,
            "swap_present_p90": percentile(swap_present, 0.90) if swap_present else None,
            "difference_p50": percentile(present, 0.50) if present else None,
            "difference_p90": percentile(present, 0.90) if present else None,
            "modes": dict(present_modes),
            "swap_gpu_p50": percentile(swap_gpu, 0.50) if swap_gpu else None,
            "gpu_target_p05": percentile(gpu_target, 0.05) if gpu_target else None,
            "gpu_target_p50": percentile(gpu_target, 0.50) if gpu_target else None,
            "gpu_target_p95": percentile(gpu_target, 0.95) if gpu_target else None,
            "gpu_after_target": sum(1 for value in gpu_target if value < 0),
        },
    }


def print_report(run, summary):
    print("run %s: %.3f ms refresh, %d pulls, %d dirty, %d steady pulls, %d chains, %d late"
          % (os.path.basename(run["directory"]), run["period_ms"], run["pulls"],
             run["dirty"], run["steady_pulls"], len(run["chains"]),
             sum(1 for row in run["chains"] if row["late"])))
    hover = run["hover"]
    if hover:
        print("  hover %d frames, begin->display p50 %.2f ms"
              % (len(hover), percentile([row["begin_display"] for row in hover], 0.50)))
    counts, _ = classify_unanswered(run)
    print("  unanswered %d: %s" % (sum(counts.values()), dict(counts)))
    print("  present display - captured display p50 %.2f ms"
          % percentile(run["present_difference_ms"], 0.50)
          if run["present_difference_ms"] else "  no present display times")
    print("  start delay p50 %.1f ms, pulls before first dirty p50 %d"
          % (percentile([row["delay"] for row in run["starts"]], 0.50),
             percentile([row["pulls"] for row in run["starts"]], 0.50)))
    if summary is None:
        return
    print("aggregate over %d runs, %d chains, %d late" % (summary["runs"], summary["chains"], summary["late"]))
    for name, values in summary["links"].items():
        print("  %-16s n %4d  p50 %6.2f  p90 %6.2f  p99 %6.2f"
              % (name, values["n"], values["p50"], values["p90"], values["p99"]))
    print("  display vs target: %s" % summary["delta"])
    present_summary = summary["present"]
    print("  present modes: %s, GPU after target %d of %d"
          % (present_summary["modes"], present_summary["gpu_after_target"],
             present_summary["matched"]))
    print("  swap->GPU p50 %s ms, GPU->target p05/p50/p95 %s/%s/%s ms"
          % (present_summary["swap_gpu_p50"], present_summary["gpu_target_p05"],
             present_summary["gpu_target_p50"], present_summary["gpu_target_p95"]))
    print("  late causes: %s" % summary["late_causes"])
    print("  late pickup paths: %s" % summary["late_pickup_paths"])
    print("  late projection pickup paths: %s" % summary["late_projection_pickup_paths"])
    print("  projection updates per issued frame: %s" % summary["issue_uploads"])
    print("  unanswered: %s" % summary["unanswered"])
    print("  hover begin->display p50 %.2f p90 %.2f p99 %.2f (n %d)"
          % (summary["hover"]["begin_display_p50"], summary["hover"]["begin_display_p90"],
             summary["hover"]["begin_display_p99"], summary["hover"]["n"]))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--json", help="write the summary as JSON")
    parser.add_argument("runs", nargs="+")
    arguments = parser.parse_args()
    runs = [analyze_run(os.path.abspath(directory)) for directory in arguments.runs]
    summary = summarize(runs)
    for run in runs:
        print_report(run, None)
    print_report(runs[0], summary)
    if arguments.json:
        public = [{key: value for key, value in run.items() if not key.startswith("_")}
                  for run in runs]
        with open(arguments.json, "w", encoding="utf-8") as handle:
            json.dump({"runs": public, "summary": summary}, handle, indent=1)
            handle.write("\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
