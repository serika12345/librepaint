#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Unit tests for scripts/perf/android-predict/scenario.py."""

import json
import os
import struct
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ANDROID_PREDICT = os.path.normpath(os.path.join(HERE, "..", "perf", "android-predict"))
sys.path.insert(0, ANDROID_PREDICT)
import scenario  # noqa: E402

DISPLAY = (1752, 2800)
DOCUMENT = (2048, 1536)
SCROLL = (140.0, 1042.0)
SCALE = 1060.0 / DOCUMENT[0]
OPTIONS = {
    "strokes": 6,
    "hover_passes": 1,
    "speed": 0.5,
    "dwell": 0.1,
    "rate": 240.0,
    "margin": 0.1,
}


def read_recording(path):
    presses = []
    with open(path, encoding="utf-8") as handle:
        for line in handle:
            entry = json.loads(line)
            if entry.get("command") != "inject":
                continue
            events = entry["events"]
            point = {}
            for index in range(0, len(events) - 2, 3):
                kind, code, value = events[index:index + 3]
                if kind != "0x3":
                    continue
                if code == "0x0":
                    point["x"] = int(value)
                elif code == "0x1":
                    point["y"] = int(value)
                elif code == "0x18":
                    point["pressed"] = value != "0"
            if "x" in point and "y" in point:
                presses.append(point)
    return presses


class ScenarioTest(unittest.TestCase):
    def write_document(self, options=OPTIONS):
        handle = tempfile.TemporaryDirectory()
        self.addCleanup(handle.cleanup)
        path = os.path.join(handle.name, "strokes.json")
        scenario.write_scenario(options, DISPLAY, DOCUMENT, SCALE, SCROLL, path)
        return read_recording(path)

    def to_document(self, point):
        return ((point["x"] - SCROLL[0]) / SCALE,
                (point["y"] - SCROLL[1]) / SCALE)

    def test_all_points_stay_inside_the_document_margin(self):
        width, height = DOCUMENT
        for point in self.write_document():
            x, y = self.to_document(point)
            self.assertGreaterEqual(x, 0.05 * width - 1)
            self.assertLessEqual(x, 0.95 * width + 1)
            self.assertGreaterEqual(y, 0.05 * height - 1)
            self.assertLessEqual(y, 0.95 * height + 1)

    def test_six_strokes_are_spread_across_the_document_width(self):
        presses = self.write_document()
        columns = sorted({point["x"] for point in presses if point["pressed"]})
        self.assertEqual(len(columns), 6)
        gaps = [right - left for left, right in zip(columns, columns[1:])]
        self.assertTrue(all(abs(gap - gaps[0]) <= 2 for gap in gaps))

    def test_hover_stays_inside_the_document(self):
        width, height = DOCUMENT
        for point in self.write_document():
            if point["pressed"]:
                continue
            x, y = self.to_document(point)
            self.assertTrue(0 <= x <= width)
            self.assertTrue(0 <= y <= height)

    def test_a_point_outside_the_document_is_rejected(self):
        with self.assertRaises(ValueError):
            scenario.validate_points((0.0, 0.0, 100.0, 100.0), [(50.0, 150.0)])

    def test_a_stroke_index_must_exist(self):
        rect = scenario.document_rect(DOCUMENT, SCALE, SCROLL)
        with self.assertRaises(ValueError):
            scenario.plan_point(rect, "stroke6", 0.5, 0.5, 6)

    def test_long_fast_curve_has_three_closed_fast_strokes_and_gaps(self):
        options = {
            "strokes": 3,
            "shape": "ellipse",
            "speed_px_per_ms": 1.5,
            "stroke_seconds": 10.5,
            "gap_seconds": 5.5,
            "rate": 240.0,
            "margin": 0.1,
        }
        rect = scenario.document_rect(DOCUMENT, SCALE, SCROLL)
        samples = scenario.curve_samples(options, rect)
        strokes = {}
        for time_s, band, x, y, pressed in samples:
            strokes.setdefault(band, []).append((time_s, x, y, pressed))
        self.assertEqual(sorted(strokes), ["stroke0", "stroke1", "stroke2"])
        self.assertFalse(strokes["stroke0"][0][3])
        self.assertTrue(strokes["stroke0"][-1][3] is False)
        previous_release = None
        for band in sorted(strokes):
            entries = strokes[band]
            pressed = [entry for entry in entries if entry[3]]
            after_press = entries[entries.index(pressed[-1]) + 1:]
            released = [entry for entry in after_press if not entry[3]]
            self.assertEqual(len(released), 1)
            duration = pressed[-1][0] - pressed[0][0]
            self.assertGreaterEqual(duration, 10.0)
            if previous_release is not None:
                self.assertGreaterEqual(pressed[0][0] - previous_release, 5.0)
            previous_release = released[0][0]
            distances = []
            for (t0, x0, y0, _), (t1, x1, y1, _) in zip(pressed, pressed[1:]):
                distances.append(((x1 - x0) ** 2 + (y1 - y0) ** 2) ** 0.5
                                 / ((t1 - t0) * 1000.0))
            self.assertAlmostEqual(sum(distances) / len(distances), 1.5, delta=0.01)
            for _time, x, y, _pressed in entries:
                self.assertTrue(scenario.contains(rect, (x, y)))

    def test_figure8_curve_stays_inside_the_document(self):
        options = {
            "strokes": 3,
            "shape": "figure8",
            "speed_px_per_ms": 1.5,
            "stroke_seconds": 10.0,
            "gap_seconds": 5.0,
            "rate": 240.0,
        }
        rect = scenario.document_rect(DOCUMENT, SCALE, SCROLL)
        samples = scenario.curve_samples(options, rect)
        for _time, _band, x, y, _pressed in samples:
            self.assertTrue(scenario.contains(rect, (x, y)))

    def test_scale_and_scroll_come_from_a_raw_screenshot(self):
        width, height = 200, 100
        pixels = bytearray([0, 0, 0, 255] * (width * height))
        for y in range(10, 50):
            for x in range(20, 80):
                offset = (y * width + x) * 4
                pixels[offset:offset + 4] = b"\xff\xff\xff\xff"
        raw = struct.pack("<III", width, height, 1) + pixels
        handle = tempfile.TemporaryDirectory()
        self.addCleanup(handle.cleanup)
        path = os.path.join(handle.name, "screen.raw")
        with open(path, "wb") as output:
            output.write(raw)

        loaded_width, loaded_height, loaded = scenario.load_raw_screenshot(path)
        self.assertEqual((loaded_width, loaded_height), (width, height))
        rect = scenario.find_document_rect(loaded_width, loaded_height, loaded)
        self.assertEqual(rect, (20, 10, 60, 40))
        scale, scroll = scenario.scale_and_scroll(rect, (120, 80))
        self.assertAlmostEqual(scale, 0.5)
        self.assertEqual(scroll, (20, 10))


if __name__ == "__main__":
    unittest.main()
