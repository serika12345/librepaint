#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Unit tests for scripts/perf/android-predict/lag_over_stroke.py."""

import json
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ANDROID_PREDICT = os.path.normpath(os.path.join(HERE, "..", "perf", "android-predict"))
sys.path.insert(0, ANDROID_PREDICT)
import lag_over_stroke  # noqa: E402

MS = 1_000_000
BASE = 2_000_000_000_000
PANEL = """\
displayDevice 0:
  layerStackSpace=ProjectionSpace{bounds=Rect(0, 0, 1000, 2000)}
  displaySpace=ProjectionSpace{bounds=Rect(0, 0, 1000, 2000)}
composer layer:
  transform (ROT_0):
   1.000 0.000 0.000
   0.000 1.000 0.000
"""


def write_rows(directory, rows):
    with open(os.path.join(directory, "meta.txt"), "w", encoding="utf-8") as handle:
        handle.write("display=1000x2000\ncondition=on\nwarmup=0\n")
    with open(os.path.join(directory, "surfaceflinger-during.txt"), "w", encoding="utf-8") as handle:
        handle.write(PANEL)
    rows = sorted(rows, key=lambda row: row[0])
    with open(os.path.join(directory, "latency.csv"), "w", encoding="utf-8") as handle:
        handle.write("# frequency=1000000000\n")
        handle.write("time,event,x,y,extra,thread\n")
        for time, event, x, y, extra in rows:
            handle.write("%d,%s,%.2f,%.2f,%d,1\n" % (time, event, x, y, extra))


def write_run(directory, frames=600, normal_present=False):
    rows = []
    start = BASE + 100 * MS
    end = start + 6_000 * MS
    rows.append((start, "stroke_begin", 0, 0, 0))
    rows.append((end + 5 * MS, "qt_event", 4, 0, 0))
    period = 8_333_333
    vsync = BASE - 50 * MS
    for index in range(800):
        rows.append((vsync + index * period, "android_vsync",
                     float(vsync + index * period), 0, 0))
    for index in range(frames):
        mark = start + 10 * MS + index * 10 * MS
        elapsed_ms = index * 10
        latency_ns = int((5.0 + 0.002 * elapsed_ms) * MS)
        kernel = mark - latency_ns
        drawn_kernel = kernel - 5 * MS
        rows.append((kernel + 100_000, "android_ink_input", 50, 1000, kernel))
        rows.append((mark - 3 * MS, "projection_update", 0, 0, 0))
        rows.append((mark - 1 * MS, "paintgl_begin", 0, 0, 0))
        rows.append((mark - 4 * MS, "stroke_drawn", 50, 1000, drawn_kernel))
        if normal_present:
            swap = mark + 1 * MS
            present_ns = swap + 2 * MS
            frame_id = index + 1
            rows.append((mark, "android_contact_frame", 100, 1000, kernel))
            rows.append((swap, "frame_swapped", 0, 0, 0))
            rows.append((swap + 100_000, "android_frame_id", frame_id, 0, 0))
            rows.append((present_ns + 1 * MS, "android_present",
                         frame_id, present_ns, present_ns - MS))
        else:
            rows.append((mark, "android_front_buffer_finish", 100, 1000, kernel))
    rows.append((end, "android_ink_input", 50, 1000, end - 5 * MS))
    write_rows(directory, rows)


class LagOverStrokeTest(unittest.TestCase):
    def test_reports_bins_slope_window_medians_and_last_update(self):
        with tempfile.TemporaryDirectory() as directory:
            write_run(directory)
            run = lag_over_stroke.load_run(directory)
            panel = lag_over_stroke.load_panel(run, None)
            self.assertFalse(panel.get("fallback"))
            result = lag_over_stroke.report(run, panel)
            self.assertEqual(len(result["strokes"]), 1)
            stroke = result["strokes"][0]
            self.assertGreater(stroke["n"], 500)
            self.assertEqual([entry["second"] for entry in stroke["bins"]],
                             list(range(6)))
            self.assertGreater(stroke["slope_ms_per_s"], 1.0)
            self.assertIsNotNone(stroke["first2_median_ms"])
            self.assertIsNotNone(stroke["last2_median_ms"])
            self.assertGreater(stroke["last2_minus_first2_ms"], 5.0)
            self.assertIsNotNone(stroke["last_input_to_last_update_ms"])

    def test_reports_drawn_point_metric_alongside_andlag1(self):
        with tempfile.TemporaryDirectory() as directory:
            write_run(directory)
            run = lag_over_stroke.load_run(directory)
            panel = lag_over_stroke.load_panel(run, None)
            result = lag_over_stroke.report(run, panel)
            self.assertEqual(result["normal_present_row"], "android_present")
            old = result["strokes"][0]
            drawn = result["drawn_strokes"][0]
            self.assertGreater(drawn["n"], 500)
            self.assertIsNotNone(drawn["first2_median_ms"])
            self.assertIsNotNone(drawn["last2_median_ms"])
            self.assertAlmostEqual(
                drawn["first2_median_ms"] - old["first2_median_ms"], 5.0,
                delta=1.0)
            self.assertGreater(drawn["slope_ms_per_s"], 1.0)

    def test_normal_present_path_uses_android_present_row(self):
        with tempfile.TemporaryDirectory() as directory:
            write_run(directory, normal_present=True)
            run = lag_over_stroke.load_run(directory)
            panel = lag_over_stroke.load_panel(run, None)
            result = lag_over_stroke.report(run, panel)
            self.assertEqual(result["normal_present_row"], "android_present")
            self.assertEqual(len(result["strokes"]), 1)
            self.assertGreater(result["strokes"][0]["n"], 500)
            self.assertGreater(result["drawn_strokes"][0]["n"], 500)
            self.assertAlmostEqual(
                result["drawn_strokes"][0]["first2_median_ms"]
                - result["strokes"][0]["first2_median_ms"], 5.0, delta=1.0)

    def test_cli_writes_json(self):
        with tempfile.TemporaryDirectory() as directory:
            write_run(directory)
            output = os.path.join(directory, "out.json")
            completed = subprocess.run(
                [sys.executable,
                 os.path.join(ANDROID_PREDICT, "lag_over_stroke.py"),
                 directory, "--json", output],
                check=True, capture_output=True, text=True)
            self.assertIn("stroke 1:", completed.stdout)
            self.assertIn("stroke 1 drawn:", completed.stdout)
            with open(output, encoding="utf-8") as handle:
                result = json.load(handle)
            self.assertEqual(result["strokes"][0]["stroke"], 1)
            self.assertEqual(result["drawn_strokes"][0]["stroke"], 1)

    def test_slope_handles_undefined_input(self):
        self.assertIsNone(lag_over_stroke.slope([1.0], [2.0]))
        self.assertIsNone(lag_over_stroke.slope([1.0, 1.0], [2.0, 3.0]))
        self.assertAlmostEqual(lag_over_stroke.slope([0.0, 1.0, 2.0],
                                                     [1.0, 3.0, 5.0]), 2.0)


if __name__ == "__main__":
    unittest.main()
