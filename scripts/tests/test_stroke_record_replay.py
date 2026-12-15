# SPDX-License-Identifier: GPL-3.0-or-later
"""Contract of the stroke record replay conversion and real curve metrics."""

import contextlib
import importlib.util
import io
import json
import math
import os
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
STROKES = os.path.join(ROOT, "scripts", "perf", "strokes")


def load(name):
    spec = importlib.util.spec_from_file_location(name, os.path.join(STROKES, name + ".py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


record = load("stroke_record")
metrics = load("real_curve_metrics")

COLUMNS = [
    "event_ms", "mono_ns", "kind", "x", "y", "pressure", "x_tilt",
    "y_tilt", "rotation", "tangential", "buttons", "pointer_type",
    "device_type",
]


def sample(event_ms, kind, x, y, pressure=1.0, mono_ns=None):
    return [
        int(event_ms),
        int(event_ms * 1000000 if mono_ns is None else mono_ns),
        kind,
        x,
        y,
        pressure,
        0.0, 0.0, 0.0, 0.0, 0, 0, 0,
    ]


def write_record(path, rows, device_pixel_ratio=2.0):
    document = {
        "format": "librepaint-stroke-record",
        "version": 1,
        "recorded_at": "2026-12-15T00:00:00.000Z",
        "source": {
            "os": "Linux",
            "commit": "test",
            "view_width": 1000.0,
            "view_height": 800.0,
            "device_pixel_ratio": device_pixel_ratio,
            "zoom": 0.0,
            "brush_size": 0.0,
        },
        "columns": COLUMNS,
        "rows": rows,
    }
    with open(path, "w", encoding="utf-8") as handle:
        json.dump(document, handle)


def read_csv(path):
    with open(path, encoding="utf-8") as handle:
        return [line.strip().split(",") for line in handle if line.strip()]


def circle_rows(center, radius, speed_px_per_ms=1.0, samples=700):
    rows = []
    for index in range(samples):
        distance = speed_px_per_ms * index
        angle = distance / radius
        x = center + radius * math.cos(angle)
        y = center + radius * math.sin(angle)
        kind = "tablet_press" if index == 0 else (
            "tablet_release" if index == samples - 1 else "tablet_move")
        rows.append(sample(index, kind, x, y))
    return rows


class StrokeRecordReplayTest(unittest.TestCase):
    def test_press_move_release_become_multiple_strokes(self):
        rows = [
            sample(0, "tablet_enter", 10.0, 10.0, 0.0),
            sample(1, "tablet_press", 20.0, 30.0, 0.4),
            sample(2, "tablet_move", 21.0, 30.0, 0.5),
            sample(3, "tablet_move", 22.0, 30.0, 0.6),
            sample(4, "tablet_release", 22.0, 30.0, 0.0),
            sample(5, "tablet_move", 500.0, 500.0, 0.0),
            sample(6, "mouse_press", 100.0, 120.0, 1.0),
            sample(7, "mouse_move", 101.0, 121.0, 1.0),
            sample(8, "mouse_release", 102.0, 122.0, 1.0),
            sample(9, "tablet_leave", 500.0, 500.0, 0.0),
            sample(10, "mouse_release", 999.0, 999.0, 1.0),
        ]
        with tempfile.TemporaryDirectory() as directory:
            record_path = os.path.join(directory, "record.json")
            csv_path = os.path.join(directory, "replay.csv")
            write_record(record_path, rows)
            output = io.StringIO()
            with contextlib.redirect_stdout(output):
                self.assertEqual(record.main(["to-replay-csv", record_path, csv_path]), 0)
            csv_rows = read_csv(csv_path)

        self.assertEqual(csv_rows[0], ["stroke", "arrival_ns", "event_ms", "x", "y", "pressure"])
        self.assertEqual([row[0] for row in csv_rows[1:]],
                         ["0", "0", "0", "0", "1", "1", "1"])
        self.assertEqual(len(csv_rows[1:]), 7)
        self.assertNotIn("500", [row[3] for row in csv_rows[1:]])
        self.assertAlmostEqual(float(csv_rows[1][3]), 20.0)
        self.assertAlmostEqual(float(csv_rows[5][3]), 100.0)
        self.assertEqual(csv_rows[1][1], "1000000")
        self.assertAlmostEqual(float(csv_rows[1][5]), 0.4)

    def test_curvature_of_a_circle_of_radius_100_is_one_over_100(self):
        with tempfile.TemporaryDirectory() as directory:
            record_path = os.path.join(directory, "circle.json")
            csv_path = os.path.join(directory, "circle.csv")
            write_record(record_path, circle_rows(500.0, 100.0))
            record.write_replay_csv(record.load(record_path)[1], csv_path)
            strokes = metrics.load_replay_csv(csv_path)
        points = [(item["x"], item["y"]) for item in strokes[0]]
        analysis = metrics.curvature_analysis(points)
        for index in (100, 300, 500):
            self.assertIsNotNone(analysis[index])
            self.assertAlmostEqual(analysis[index]["curvature"], 1.0 / 100.0, delta=1e-4)

    def test_points_past_the_end_after_the_horizon_are_left_out(self):
        rows = [
            sample(index, "tablet_move", float(index), 0.0)
            for index in range(100)
        ]
        rows[0][2] = "tablet_press"
        rows[-1][2] = "tablet_release"
        with tempfile.TemporaryDirectory() as directory:
            record_path = os.path.join(directory, "line.json")
            csv_path = os.path.join(directory, "line.csv")
            predictions_path = os.path.join(directory, "predictions.csv")
            write_record(record_path, rows)
            record.write_replay_csv(record.load(record_path)[1], csv_path)
            with open(predictions_path, "w", encoding="utf-8") as handle:
                handle.write("stroke,index,event_ms,x,y,predicted_x,predicted_y\n")
                for index in range(100):
                    handle.write("0,%d,%d,%f,0,%f,0\n" % (
                        index, index, float(index), float(index + 50)))
            strokes = metrics.load_replay_csv(csv_path)
            predictions = metrics.load_predictions(predictions_path)
        result = metrics.compute_metrics(strokes, predictions, 50.0)
        self.assertEqual(result["all"]["n"], 50)
        self.assertEqual(result["all"]["error"]["p50"], 0.0)
        self.assertEqual(result["all"]["error"]["max"], 0.0)

    def test_convex_error_uses_outward_and_travel_direction(self):
        with tempfile.TemporaryDirectory() as directory:
            record_path = os.path.join(directory, "circle.json")
            csv_path = os.path.join(directory, "circle.csv")
            predictions_path = os.path.join(directory, "predictions.csv")
            write_record(record_path, circle_rows(500.0, 100.0))
            record.write_replay_csv(record.load(record_path)[1], csv_path)
            strokes = metrics.load_replay_csv(csv_path)
            with open(predictions_path, "w", encoding="utf-8") as handle:
                handle.write("stroke,index,event_ms,x,y,predicted_x,predicted_y\n")
                for index, item in enumerate(strokes[0]):
                    target = item["event_ms"] + 20.0
                    actual = metrics.actual_position_at(strokes[0], target)
                    if actual is None:
                        continue
                    # One pixel outward and one pixel ahead of the tangent at
                    # the sample itself.
                    dx = item["x"] - 500.0
                    dy = item["y"] - 500.0
                    length = math.hypot(dx, dy)
                    tangent_x = -dy / length
                    tangent_y = dx / length
                    predicted_x = actual[0] + dx / length + tangent_x
                    predicted_y = actual[1] + dy / length + tangent_y
                    handle.write("%d,%d,%f,%f,%f,%f,%f\n" % (
                        0, index, item["event_ms"], item["x"], item["y"],
                        predicted_x, predicted_y))
            predictions = metrics.load_predictions(predictions_path)
        result = metrics.compute_metrics(strokes, predictions, 20.0)
        self.assertGreater(result["convex"]["n"], 0)
        self.assertAlmostEqual(result["convex"]["outward"]["p50"], 1.0, delta=0.02)
        self.assertAlmostEqual(result["convex"]["along"]["p50"], 1.0, delta=0.02)
        self.assertGreater(result["all"]["n"], result["convex"]["n"])


if __name__ == "__main__":
    unittest.main()
