#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 LibrePaint contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Summarize one stroke that a person drew with a pen or a mouse.

The application writes the record when ``LIBREPAINT_STROKE_RECORD`` names the
output file (``libs/global/KisStrokeRecorder``). The format is the JSON that
``libs/global/KisStrokeRecordFormat`` writes: a header with the source of the
record and a ``rows`` array with one input event per line.

Usage: stroke_record.py summary FILE
       stroke_record.py to-replay-csv FILE OUTPUT.csv

The summary counts the events by kind and reports the pressed intervals: their
length, the event intervals of both clocks, the movement, the bounding rect,
the maximum speed, the pressure range, the direction changes and the stops.
Times come from ``event_ms``, the time of the input event, because the replay
uses that time. The speed is logical pixels per second.

``to-replay-csv`` splits a record into the intervals from a press to its
release, numbers them from 0, and writes the rows that
``KisStrokePredictionReplay`` reads:

    stroke,arrival_ns,event_ms,x,y,pressure

The position columns keep the widget logical coordinates of the record. The
record's ``mono_ns`` becomes ``arrival_ns`` and its ``event_ms`` stays
``event_ms``; the source ``device_pixel_ratio`` is display metadata and is not
applied to the positions.
"""

import argparse
import json
import math
import sys
from pathlib import Path

FORMAT = "librepaint-stroke-record"
VERSION = 1
COLUMNS = [
    "event_ms",
    "mono_ns",
    "kind",
    "x",
    "y",
    "pressure",
    "x_tilt",
    "y_tilt",
    "rotation",
    "tangential",
    "buttons",
    "pointer_type",
    "device_type",
]

KINDS = [
    "tablet_press",
    "tablet_move",
    "tablet_release",
    "tablet_enter",
    "tablet_leave",
    "mouse_press",
    "mouse_move",
    "mouse_release",
]
PRESSES = {"tablet_press", "mouse_press"}
MOVES = {"tablet_move", "mouse_move"}
RELEASES = {"tablet_release", "mouse_release"}

# A direction change counts only between two segments that both move this far.
DIRECTION_MIN_PX = 2.0
DIRECTION_MIN_DEG = 60.0
# A stop is slower than this for at least this long.
STOP_MAX_PX_S = 5.0
STOP_MIN_MS = 50.0


class RecordError(Exception):
    """The file is not a record that this script can read."""


def percentile(values, fraction):
    ordered = sorted(values)
    return ordered[min(len(ordered) - 1, int(fraction * len(ordered)))]


def load(path):
    """Reads a record and returns its source info and its samples.

    The checks are the ones that ``fromJson`` makes: the format name, the
    version, the columns and the length of every row.
    """
    try:
        text = Path(path).read_text(encoding="utf-8")
    except OSError as error:
        raise RecordError(f"cannot read {path}: {error}") from error

    try:
        document = json.loads(text)
    except json.JSONDecodeError as error:
        raise RecordError(f"json parse error: {error}") from error

    if not isinstance(document, dict):
        raise RecordError("the root is not an object")
    if document.get("format") != FORMAT:
        raise RecordError("format is not librepaint-stroke-record")
    if document.get("version") != VERSION:
        raise RecordError("version is not 1")
    if document.get("columns") != COLUMNS:
        raise RecordError("columns do not match")
    rows = document.get("rows")
    if not isinstance(rows, list):
        raise RecordError("rows is not an array")

    samples = []
    for index, row in enumerate(rows):
        if not isinstance(row, list) or len(row) != len(COLUMNS):
            width = len(row) if isinstance(row, list) else 0
            raise RecordError(f"row {index} has {width} columns")
        if row[2] not in KINDS:
            raise RecordError(f"row {index} has an unknown kind")
        samples.append(
            {
                "event_ms": row[0],
                "mono_ns": row[1],
                "kind": row[2],
                "x": row[3],
                "y": row[4],
                "pressure": row[5],
                "x_tilt": row[6],
                "y_tilt": row[7],
                "rotation": row[8],
                "tangential": row[9],
                "buttons": row[10],
                "pointer_type": row[11],
                "device_type": row[12],
            }
        )

    source = document.get("source")
    if not isinstance(source, dict):
        source = {}
    info = {
        "os": source.get("os", ""),
        "commit": source.get("commit", ""),
        "recorded_at": document.get("recorded_at", ""),
        "view_width": source.get("view_width"),
        "view_height": source.get("view_height"),
        "device_pixel_ratio": source.get("device_pixel_ratio"),
        "zoom": source.get("zoom"),
        "brush_size": source.get("brush_size"),
    }
    return info, samples


def pressed_intervals(samples):
    """Groups the samples into the intervals between a press and its release."""
    intervals = []
    current = None
    for sample in samples:
        kind = sample["kind"]
        if kind in PRESSES:
            if current is not None:
                intervals.append(current)
            current = [sample]
        elif kind in MOVES:
            if current is not None:
                current.append(sample)
        elif kind in RELEASES:
            if current is None:
                current = []
            current.append(sample)
            intervals.append(current)
            current = None
    if current is not None:
        intervals.append(current)
    return intervals


def segment_metrics(interval):
    """Distance, duration, speed and direction of the segments of one interval."""
    segments = []
    for first, second in zip(interval, interval[1:]):
        dx = second["x"] - first["x"]
        dy = second["y"] - first["y"]
        distance = math.hypot(dx, dy)
        dt_ms = second["event_ms"] - first["event_ms"]
        speed = distance / (dt_ms / 1000.0) if dt_ms > 0 else None
        segments.append(
            {
                "dx": dx,
                "dy": dy,
                "distance": distance,
                "dt_ms": dt_ms,
                "speed": speed,
            }
        )
    return segments


def direction_changes(segments):
    count = 0
    for first, second in zip(segments, segments[1:]):
        if first["distance"] < DIRECTION_MIN_PX or second["distance"] < DIRECTION_MIN_PX:
            continue
        dot = first["dx"] * second["dx"] + first["dy"] * second["dy"]
        cosine = dot / (first["distance"] * second["distance"])
        angle = math.degrees(math.acos(max(-1.0, min(1.0, cosine))))
        if angle > DIRECTION_MIN_DEG:
            count += 1
    return count


def stop_count(segments):
    count = 0
    slow_ms = 0.0
    for segment in segments:
        if segment["speed"] is not None and segment["speed"] < STOP_MAX_PX_S:
            slow_ms += segment["dt_ms"]
            if slow_ms >= STOP_MIN_MS:
                count += 1
                slow_ms = 0.0
        else:
            slow_ms = 0.0
    return count


def summarize(samples):
    counts = {kind: 0 for kind in KINDS}
    for sample in samples:
        counts[sample["kind"]] += 1

    intervals = [interval for interval in pressed_intervals(samples) if interval]
    event_gaps = []
    mono_gaps = []
    durations = []
    distances = []
    speeds = []
    pressures = []
    xs = []
    ys = []
    changes = 0
    stops = 0

    for interval in intervals:
        durations.append(interval[-1]["event_ms"] - interval[0]["event_ms"])
        for first, second in zip(interval, interval[1:]):
            event_gaps.append(second["event_ms"] - first["event_ms"])
            mono_gaps.append((second["mono_ns"] - first["mono_ns"]) / 1e6)
        segments = segment_metrics(interval)
        for segment in segments:
            distances.append(segment["distance"])
            if segment["speed"] is not None:
                speeds.append(segment["speed"])
        changes += direction_changes(segments)
        stops += stop_count(segments)
        for sample in interval:
            pressures.append(sample["pressure"])
            xs.append(sample["x"])
            ys.append(sample["y"])

    return {
        "counts": counts,
        "intervals": len(intervals),
        "durations": durations,
        "event_gaps": event_gaps,
        "mono_gaps": mono_gaps,
        "movement": sum(distances),
        "x_min": min(xs) if xs else None,
        "y_min": min(ys) if ys else None,
        "x_max": max(xs) if xs else None,
        "y_max": max(ys) if ys else None,
        "max_speed": max(speeds) if speeds else None,
        "pressure_min": min(pressures) if pressures else None,
        "pressure_max": max(pressures) if pressures else None,
        "direction_changes": changes,
        "stops": stops,
    }


def number(value):
    if value is None:
        return "-"
    if isinstance(value, bool):
        return str(int(value))
    if isinstance(value, int):
        return str(value)
    if isinstance(value, float):
        if math.isfinite(value):
            return f"{value:.3f}"
        return str(value)
    return str(value)


def table(rows):
    lines = ["| item | value |", "| --- | --- |"]
    for key, value in rows:
        lines.append(f"| {key} | {number(value)} |")
    return "\n".join(lines)


def render(info, summary):
    counts = [("kind", "samples")]
    counts += [(kind, summary["counts"][kind]) for kind in KINDS]

    event_gaps = summary["event_gaps"]
    mono_gaps = summary["mono_gaps"]
    metrics = [
        ("pressed_intervals", summary["intervals"]),
        ("duration_median_ms", _median(summary["durations"])),
        ("duration_max_ms", max(summary["durations"]) if summary["durations"] else None),
        ("event_ms_interval_median_ms", _median(event_gaps)),
        ("event_ms_interval_p95_ms", percentile(event_gaps, 0.95) if event_gaps else None),
        ("event_ms_interval_max_ms", max(event_gaps) if event_gaps else None),
        ("mono_ns_interval_median_ms", _median(mono_gaps)),
        ("mono_ns_interval_p95_ms", percentile(mono_gaps, 0.95) if mono_gaps else None),
        ("mono_ns_interval_max_ms", max(mono_gaps) if mono_gaps else None),
        ("movement_px", summary["movement"] if summary["intervals"] else None),
        ("bounds_x_min", summary["x_min"]),
        ("bounds_y_min", summary["y_min"]),
        ("bounds_width", _difference(summary["x_max"], summary["x_min"])),
        ("bounds_height", _difference(summary["y_max"], summary["y_min"])),
        ("max_speed_px_s", summary["max_speed"]),
        ("pressure_min", summary["pressure_min"]),
        ("pressure_max", summary["pressure_max"]),
        ("direction_changes_gt_60deg", summary["direction_changes"]),
        ("stops_ge_50ms", summary["stops"]),
    ]

    return "\n\n".join(
        [
            "# stroke record summary",
            "## source\n\n" + table(list(info.items())),
            "## samples\n\n" + table(counts),
            "## pressed intervals\n\n" + table(metrics),
        ]
    )


def _median(values):
    if not values:
        return None
    ordered = sorted(values)
    middle = len(ordered) // 2
    if len(ordered) % 2:
        return float(ordered[middle])
    return (ordered[middle - 1] + ordered[middle]) / 2.0


def _difference(high, low):
    if high is None or low is None:
        return None
    return high - low


REPLAY_HEADER = "stroke,arrival_ns,event_ms,x,y,pressure"


def replay_strokes(samples):
    """The press-to-release intervals that become replay strokes.

    A release without a press in front of it is not a stroke.
    """
    return [
        interval
        for interval in pressed_intervals(samples)
        if interval and interval[0]["kind"] in PRESSES
    ]


def replay_row(stroke_index, sample):
    return "%d,%d,%.10g,%.10g,%.10g,%.10g" % (
        stroke_index,
        int(sample["mono_ns"]),
        sample["event_ms"],
        sample["x"],
        sample["y"],
        sample["pressure"],
    )


def write_replay_csv(samples, output_path):
    strokes = replay_strokes(samples)
    with open(output_path, "w", encoding="ascii", newline="") as handle:
        handle.write(REPLAY_HEADER + "\n")
        for stroke_index, interval in enumerate(strokes):
            for sample in interval:
                handle.write(replay_row(stroke_index, sample) + "\n")
    return len(strokes)


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Summarize or convert a recorded stroke (LIBREPAINT_STROKE_RECORD)."
    )
    commands = parser.add_subparsers(dest="command", required=True)
    summary = commands.add_parser("summary", help="print the summary tables")
    summary.add_argument("file", help="JSON file that KisStrokeRecorder wrote")
    replay = commands.add_parser(
        "to-replay-csv",
        help="write the replay input CSV with one stroke per press-to-release interval",
    )
    replay.add_argument("file", help="JSON file that KisStrokeRecorder wrote")
    replay.add_argument("output", help="CSV for KisStrokePredictionReplay")
    arguments = parser.parse_args(argv)

    try:
        info, samples = load(arguments.file)
    except RecordError as error:
        print(f"error: {error}", file=sys.stderr)
        return 1

    if arguments.command == "summary":
        print(render(info, summarize(samples)))
        return 0

    if arguments.command == "to-replay-csv":
        count = write_replay_csv(samples, arguments.output)
        print(f"wrote {count} strokes to {arguments.output}")
        return 0

    parser.error(f"unknown command {arguments.command}")


if __name__ == "__main__":
    sys.exit(main())
