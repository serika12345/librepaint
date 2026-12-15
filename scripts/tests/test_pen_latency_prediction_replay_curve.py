# SPDX-License-Identifier: GPL-3.0-or-later
"""Contract of scripts/perf/pen-latency/prediction_replay_curve.py.

The curve input covers every combination of the sine and arc parameters, uses
the replay columns, and keeps the straight approach, the three periods of the
curve and the straight exit at a constant speed.
"""

import importlib.util
import math
import os
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOLS = os.path.join(ROOT, "scripts", "perf", "pen-latency")


def load(name):
    spec = importlib.util.spec_from_file_location(name, os.path.join(TOOLS, name + ".py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


curve = load("prediction_replay_curve")


def read_rows(path):
    with open(path) as handle:
        header = handle.readline().strip()
        if header != "stroke,arrival_ns,event_ms,x,y,pressure":
            raise AssertionError("unexpected header: " + header)
        rows = []
        for line in handle:
            fields = line.strip().split(",")
            rows.append((
                int(fields[0]),
                int(fields[1]),
                float(fields[2]),
                float(fields[3]),
                float(fields[4]),
                float(fields[5]),
            ))
    return rows


def grouped(rows):
    strokes = {}
    for row in rows:
        strokes.setdefault(row[0], []).append(row)
    return strokes


class CurveReplayInputTest(unittest.TestCase):
    def convert(self):
        with tempfile.TemporaryDirectory() as directory:
            output = os.path.join(directory, "input.csv")
            count = curve.write_csv(output)
            return count, read_rows(output)

    def test_the_catalog_has_every_combination(self):
        entries = curve.catalog()
        self.assertEqual(len(entries), 72)
        sine = [e for e in entries if e["kind"] == "sine"]
        arcs = [e for e in entries if e["kind"] == "arc"]
        self.assertEqual(len(sine), 3 * 3 * 3 * 2)
        self.assertEqual(len(arcs), 3 * 3 * 2)
        self.assertEqual(
            sorted(set(e["amplitude_px"] for e in sine)), [30.0, 80.0, 160.0])
        self.assertEqual(
            sorted(set(e["wavelength_px"] for e in sine)), [200.0, 400.0, 800.0])
        self.assertEqual(
            sorted(set(e["radius_px"] for e in arcs)), [50.0, 100.0, 200.0])
        self.assertEqual(sorted(set(e["speed_px_per_ms"] for e in entries)),
                         [0.5, 1.5, 3.0])
        self.assertEqual(sorted(set(e["rate_hz"] for e in entries)), [120.0, 240.0])

    def test_the_csv_has_the_replay_columns_and_equal_times(self):
        count, rows = self.convert()
        self.assertEqual(count, 72)
        strokes = grouped(rows)
        self.assertEqual(sorted(strokes), list(range(72)))
        for stroke_rows in strokes.values():
            self.assertTrue(stroke_rows)
            self.assertEqual(stroke_rows[0][1], 0)
            self.assertAlmostEqual(stroke_rows[0][2], 0.0, places=6)
            for row in stroke_rows:
                self.assertEqual(row[5], 1.0)
                self.assertAlmostEqual(row[2], row[1] / 1e6, delta=1e-6)

    def test_every_stroke_has_the_sampling_rate_of_its_catalog_entry(self):
        _, rows = self.convert()
        strokes = grouped(rows)
        for index, entry in enumerate(curve.catalog()):
            stroke_rows = strokes[index]
            interval_ms = 1000.0 / entry["rate_hz"]
            for first, second in zip(stroke_rows, stroke_rows[1:]):
                self.assertAlmostEqual(
                    (second[1] - first[1]) / 1e6, interval_ms, places=4)

    def curve_arc_length(self, entry, first, second):
        if entry["kind"] == "arc":
            first_angle = math.atan2(first[4] - curve.OFFSET_PX,
                                     first[3] - curve.OFFSET_PX)
            second_angle = math.atan2(second[4] - curve.OFFSET_PX,
                                      second[3] - curve.OFFSET_PX)
            step = (second_angle - first_angle) % (2.0 * math.pi)
            return entry["radius_px"] * step
        x1 = first[3] - curve.OFFSET_PX
        x2 = second[3] - curve.OFFSET_PX
        amplitude = entry["amplitude_px"]
        k = 2.0 * math.pi / entry["wavelength_px"]
        intervals = 64
        step = (x2 - x1) / intervals
        total = 0.0
        for index in range(intervals + 1):
            x = x1 + step * index
            weight = 1.0 if index in (0, intervals) else (4.0 if index % 2 else 2.0)
            slope = amplitude * k * math.cos(k * x)
            total += weight * math.hypot(1.0, slope)
        return total * step / 3.0

    def test_every_stroke_keeps_the_speed_through_approach_curve_and_exit(self):
        _, rows = self.convert()
        strokes = grouped(rows)
        for index, entry in enumerate(curve.catalog()):
            stroke_rows = strokes[index]
            speed = entry["speed_px_per_ms"]
            duration = curve._curve_length(entry) / speed
            curve_end = 50.0 + duration
            for first, second in zip(stroke_rows, stroke_rows[1:]):
                step_ms = second[2] - first[2]
                if first[2] >= 50.0 and second[2] <= curve_end:
                    distance = self.curve_arc_length(entry, first, second)
                else:
                    distance = math.hypot(second[3] - first[3], second[4] - first[4])
                self.assertAlmostEqual(distance / step_ms, speed, delta=0.03)

    def test_the_approach_and_exit_are_straight_lines_of_fifty_ms(self):
        _, rows = self.convert()
        strokes = grouped(rows)
        for index, entry in enumerate(curve.catalog()):
            stroke_rows = strokes[index]
            approach = [row for row in stroke_rows if row[2] <= 50.0]
            self.assertGreaterEqual(len(approach), 3)
            first = approach[0]
            last = approach[-1]
            for row in approach:
                cross = ((last[3] - first[3]) * (row[4] - first[4])
                         - (last[4] - first[4]) * (row[3] - first[3]))
                self.assertLess(abs(cross), 1e-3)
            total_ms = stroke_rows[-1][2]
            duration = curve._curve_length(entry) / entry["speed_px_per_ms"]
            exit_ms = total_ms - 50.0 - duration
            self.assertGreaterEqual(exit_ms, 50.0 - 1e-6)
            curvature_end = 50.0 + duration
            exit_rows = [row for row in stroke_rows if row[2] >= curvature_end]
            self.assertGreaterEqual(len(exit_rows), 3)
            first = exit_rows[0]
            last = exit_rows[-1]
            for row in exit_rows:
                cross = ((last[3] - first[3]) * (row[4] - first[4])
                         - (last[4] - first[4]) * (row[3] - first[3]))
                self.assertLess(abs(cross), 1e-3)

    def test_a_sine_stroke_follows_its_amplitude_and_wavelength(self):
        _, rows = self.convert()
        strokes = grouped(rows)
        for index, entry in enumerate(curve.catalog()):
            if entry["kind"] != "sine":
                continue
            amplitude = entry["amplitude_px"]
            wavelength = entry["wavelength_px"]
            speed = entry["speed_px_per_ms"]
            duration = curve._curve_length(entry) / speed
            curve_rows = [row for row in strokes[index]
                          if 50.0 < row[2] < 50.0 + duration]
            self.assertGreater(len(curve_rows), 10)
            for row in curve_rows:
                x = row[3] - curve.OFFSET_PX
                y = row[4] - curve.OFFSET_PX
                expected = amplitude * math.sin(2.0 * math.pi * x / wavelength)
                self.assertAlmostEqual(y, expected, delta=0.05)
                self.assertGreaterEqual(x, -0.01)
                self.assertLessEqual(x, 3.0 * wavelength + 0.01)
            self.assertGreater(max(row[3] for row in curve_rows)
                               - min(row[3] for row in curve_rows), 2.5 * wavelength)

    def test_an_arc_stroke_covers_three_turns_at_its_radius(self):
        _, rows = self.convert()
        strokes = grouped(rows)
        for index, entry in enumerate(curve.catalog()):
            if entry["kind"] != "arc":
                continue
            radius = entry["radius_px"]
            speed = entry["speed_px_per_ms"]
            duration = curve._curve_length(entry) / speed
            curve_rows = [row for row in strokes[index]
                          if 50.0 < row[2] < 50.0 + duration]
            self.assertGreater(len(curve_rows), 10)
            for row in curve_rows:
                x = row[3] - curve.OFFSET_PX
                y = row[4] - curve.OFFSET_PX
                self.assertAlmostEqual(math.hypot(x, y), radius, delta=0.05)
            angles = [math.atan2(row[4] - curve.OFFSET_PX,
                                 row[3] - curve.OFFSET_PX) for row in curve_rows]
            total = 0.0
            for first, second in zip(angles, angles[1:]):
                total += (second - first) % (2.0 * math.pi)
            self.assertGreater(total, 5.5 * math.pi)
            self.assertLess(total, 6.01 * math.pi)


if __name__ == "__main__":
    unittest.main()
