#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 LibrePaint contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure the prediction error on the convex parts of recorded strokes.

The input is the replay CSV written by ``stroke_record.py to-replay-csv`` and
the predictions CSV written by ``KisStrokePredictionReplay --dump-predictions``:

    stroke,index,event_ms,x,y,predicted_x,predicted_y

The real position at the event time ``t + h`` is the linear interpolation of
the recorded positions at that time. A sample whose ``t + h`` lies past the
last recorded event is left out.

The curvature of a sample comes from a circumcircle through three points of
the recorded stroke: the sample and the points at 8 px along the polyline
before and after it. Its absolute value is ``1 / R``. Samples that lack that
much polyline on either side are left out of the curvature ranking. A
collinear triple has curvature 0. A circumcircle with a radius below 4 px
(curvature above 0.25 px^-1) is treated as position noise and left out of the
ranking as well. The convex samples of a stroke are the samples whose
curvature is nonzero and in the top 10% of that stroke.

The outward normal and the tangent follow the curve metric of
KisStrokePredictionReplay: outward is positive away from the centre of
curvature, and along is positive in the travel direction.

Usage:
    real_curve_metrics.py REPLAY.csv PREDICTIONS.csv --horizon-ms H
"""

import argparse
import bisect
import json
import math
import sys
from pathlib import Path

CURVATURE_WINDOW_PX = 8.0
MIN_CIRCLE_RADIUS_PX = 4.0
MAX_CURVATURE = 1.0 / MIN_CIRCLE_RADIUS_PX
PEAK_FRACTION = 0.10
EPSILON = 1e-12


class MetricsError(Exception):
    """The input files do not have the expected columns."""


def load_replay_csv(path):
    """Read replay strokes the way KisStrokePredictionReplay loads them."""
    try:
        lines = Path(path).read_text(encoding="utf-8").splitlines()
    except OSError as error:
        raise MetricsError(f"cannot read {path}: {error}") from error

    strokes = []
    current_label = None
    for line_number, raw in enumerate(lines, start=1):
        line = raw.strip()
        if not line:
            continue
        if line_number == 1 and line.startswith("stroke"):
            continue
        fields = line.split(",")
        if len(fields) < 6:
            raise MetricsError(f"{path}:{line_number}: expected 6 columns")
        try:
            label = fields[0]
            arrival_ns = float(fields[1])
            event_ms = float(fields[2])
            x = float(fields[3])
            y = float(fields[4])
            pressure = float(fields[5])
        except ValueError as error:
            raise MetricsError(f"{path}:{line_number}: a field is not a number") from error
        if label != current_label:
            current_label = label
            strokes.append([])
        strokes[-1].append({
            "arrival_ns": arrival_ns,
            "event_ms": event_ms,
            "x": x,
            "y": y,
            "pressure": pressure,
        })

    for stroke in strokes:
        stroke.sort(key=lambda sample: sample["arrival_ns"])
    return strokes


def load_predictions(path):
    """Read the valid predicted tips keyed by (stroke, ordered index)."""
    try:
        lines = Path(path).read_text(encoding="utf-8").splitlines()
    except OSError as error:
        raise MetricsError(f"cannot read {path}: {error}") from error

    predictions = {}
    for line_number, raw in enumerate(lines, start=1):
        line = raw.strip()
        if not line:
            continue
        if line_number == 1 and line.startswith("stroke"):
            continue
        fields = line.split(",")
        if len(fields) < 7:
            raise MetricsError(f"{path}:{line_number}: expected 7 columns")
        try:
            stroke = int(fields[0])
            index = int(fields[1])
            predicted_x = float(fields[5])
            predicted_y = float(fields[6])
        except ValueError as error:
            raise MetricsError(f"{path}:{line_number}: a field is not a number") from error
        predictions[(stroke, index)] = (predicted_x, predicted_y)
    return predictions


def point_at_profile(points, profile, target):
    """Point at the polyline arc length @p target, or None outside the span."""
    if target < profile[0] - EPSILON or target > profile[-1] + EPSILON:
        return None
    if target <= profile[0]:
        return points[0]
    if target >= profile[-1]:
        return points[-1]
    index = bisect.bisect_right(profile, target) - 1
    index = max(0, min(len(points) - 2, index))
    span = profile[index + 1] - profile[index]
    if span <= EPSILON:
        return points[index]
    fraction = (target - profile[index]) / span
    x1, y1 = points[index]
    x2, y2 = points[index + 1]
    return (x1 + fraction * (x2 - x1), y1 + fraction * (y2 - y1))


def _cross(ax, ay, bx, by):
    return ax * by - ay * bx


def curvature_analysis(points, window_px=CURVATURE_WINDOW_PX):
    """Curvature and the two window points at every sample of a stroke."""
    profile = [0.0]
    for (x1, y1), (x2, y2) in zip(points, points[1:]):
        profile.append(profile[-1] + math.hypot(x2 - x1, y2 - y1))

    analysis = []
    for index, current in enumerate(points):
        before = point_at_profile(points, profile, profile[index] - window_px)
        after = point_at_profile(points, profile, profile[index] + window_px)
        if before is None or after is None:
            analysis.append(None)
            continue

        ax = before[0]
        ay = before[1]
        bx, by = current
        cx = after[0]
        cy = after[1]
        first_x = bx - ax
        first_y = by - ay
        second_x = cx - bx
        second_y = cy - by
        chord_x = cx - ax
        chord_y = cy - ay
        ab = math.hypot(first_x, first_y)
        bc = math.hypot(second_x, second_y)
        ca = math.hypot(chord_x, chord_y)
        if ab <= EPSILON or bc <= EPSILON or ca <= EPSILON:
            analysis.append(None)
            continue

        double_area = abs(_cross(first_x, first_y, chord_x, chord_y))
        if double_area <= EPSILON:
            analysis.append({
                "curvature": 0.0,
                "before": before,
                "after": after,
                "cross": _cross(first_x, first_y, second_x, second_y),
            })
            continue

        curvature = 2.0 * double_area / (ab * bc * ca)
        if not math.isfinite(curvature) or curvature > MAX_CURVATURE:
            analysis.append(None)
            continue
        analysis.append({
            "curvature": curvature,
            "before": before,
            "after": after,
            "cross": _cross(first_x, first_y, second_x, second_y),
        })
    return analysis


def convex_sample_indices(analysis, fraction=PEAK_FRACTION):
    """The indices in the top curvature fraction of one stroke."""
    defined = [
        (index, entry["curvature"])
        for index, entry in enumerate(analysis)
        if entry is not None
    ]
    if not defined:
        return set()
    values = sorted(curvature for _, curvature in defined)
    count = len(values)
    threshold = values[min(count - 1, int((1.0 - fraction) * count))]
    return {
        index
        for index, curvature in defined
        if curvature > 0.0 and curvature >= threshold * (1.0 - 1e-9)
    }


def actual_position_at(samples, target_ms):
    """Linear interpolation of the recorded positions at @p target_ms."""
    for first, second in zip(samples, samples[1:]):
        from_ms = first["event_ms"]
        to_ms = second["event_ms"]
        if to_ms > from_ms and from_ms <= target_ms <= to_ms:
            fraction = (target_ms - from_ms) / (to_ms - from_ms)
            return (
                first["x"] + fraction * (second["x"] - first["x"]),
                first["y"] + fraction * (second["y"] - first["y"]),
            )
    return None


def summarize(values):
    ordered = sorted(values)
    count = len(ordered)
    if count == 0:
        return {"n": 0}
    if count % 2:
        median = ordered[count // 2]
    else:
        median = (ordered[count // 2 - 1] + ordered[count // 2]) / 2.0
    return {
        "n": count,
        "p50": median,
        "p95": ordered[min(count - 1, int(0.95 * count))],
        "max": ordered[-1],
    }


def compute_metrics(strokes, predictions, horizon_ms, window_px=CURVATURE_WINDOW_PX):
    all_errors = []
    outward_errors = []
    along_errors = []

    for stroke_index, samples in enumerate(strokes):
        points = [(sample["x"], sample["y"]) for sample in samples]
        analysis = curvature_analysis(points, window_px)
        peaks = convex_sample_indices(analysis)

        for index, sample in enumerate(samples):
            predicted = predictions.get((stroke_index, index))
            if predicted is None:
                continue
            actual = actual_position_at(samples, sample["event_ms"] + horizon_ms)
            if actual is None:
                continue

            difference_x = predicted[0] - actual[0]
            difference_y = predicted[1] - actual[1]
            all_errors.append(math.hypot(difference_x, difference_y))

            if index not in peaks:
                continue
            entry = analysis[index]
            before = entry["before"]
            after = entry["after"]
            current_x = sample["x"]
            current_y = sample["y"]
            chord_x = after[0] - before[0]
            chord_y = after[1] - before[1]
            chord_length = math.hypot(chord_x, chord_y)
            if chord_length <= EPSILON:
                continue
            tangent_x = chord_x / chord_length
            tangent_y = chord_y / chord_length
            left_x = -tangent_y
            left_y = tangent_x
            cross = entry["cross"]
            if cross > 0.0:
                outward_x = -left_x
                outward_y = -left_y
            else:
                outward_x = left_x
                outward_y = left_y
            outward = difference_x * outward_x + difference_y * outward_y
            if cross == 0.0:
                outward = 0.0
            along = difference_x * tangent_x + difference_y * tangent_y
            outward_errors.append(outward)
            along_errors.append(along)

    return {
        "curvature_window_px": window_px,
        "min_circle_radius_px": MIN_CIRCLE_RADIUS_PX,
        "horizon_ms": horizon_ms,
        "strokes": len(strokes),
        "convex": {
            "n": len(outward_errors),
            "outward": summarize(outward_errors),
            "along": summarize(along_errors),
        },
        "all": {
            "n": len(all_errors),
            "error": summarize(all_errors),
        },
    }


def main(argv=None):
    parser = argparse.ArgumentParser(
        description="Measure prediction errors on the convex parts of recorded strokes."
    )
    parser.add_argument("replay_csv", help="CSV written by stroke_record.py to-replay-csv")
    parser.add_argument("predictions_csv", help="CSV written by KisStrokePredictionReplay")
    parser.add_argument("--horizon-ms", type=float, required=True, help="prediction length h")
    parser.add_argument("--output", help="write the JSON here instead of stdout")
    arguments = parser.parse_args(argv)

    try:
        strokes = load_replay_csv(arguments.replay_csv)
        predictions = load_predictions(arguments.predictions_csv)
    except MetricsError as error:
        print(f"error: {error}", file=sys.stderr)
        return 1

    result = compute_metrics(strokes, predictions, arguments.horizon_ms)
    text = json.dumps(result, indent=2, sort_keys=True) + "\n"
    if arguments.output:
        Path(arguments.output).write_text(text, encoding="utf-8")
    else:
        print(text, end="")
    return 0


if __name__ == "__main__":
    sys.exit(main())
