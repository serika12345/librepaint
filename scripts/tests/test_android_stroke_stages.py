#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Unit tests for scripts/perf/android-predict/stroke_stages.py."""

import json
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ANDROID_PREDICT = os.path.normpath(os.path.join(HERE, "..", "perf", "android-predict"))
sys.path.insert(0, ANDROID_PREDICT)
import stroke_stages  # noqa: E402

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
    with open(os.path.join(directory, "surfaceflinger-during.txt"), "w",
              encoding="utf-8") as handle:
        handle.write(PANEL)
    rows = sorted(rows, key=lambda row: row[0])
    with open(os.path.join(directory, "latency.csv"), "w", encoding="utf-8") as handle:
        handle.write("# frequency=1000000000\n")
        handle.write("time,event,x,y,extra,thread\n")
        for row in rows:
            time, event, x, y, extra = row[:5]
            thread = row[5] if len(row) > 5 else 1
            handle.write("%d,%s,%.2f,%.2f,%d,%d\n" % (
                time, event, x, y, extra, thread))


def write_run(directory, frames=30):
    rows = []
    start = BASE + 100 * MS
    end = start + 1_500 * MS
    rows.append((start, "stroke_begin", 0, 0, 0))
    rows.append((end, "qt_event", 4, 0, 0))
    period = 8_333_333
    vsync = BASE - 50 * MS
    for index in range(800):
        rows.append((vsync + index * period, "android_vsync",
                     float(vsync + index * period), 0, 0))
    for index in range(frames):
        mark = start + 10 * MS + index * 10 * MS
        kernel = mark - 5 * MS
        job_start = kernel + 1 * MS
        drawn_time = job_start + 2 * MS
        job_end = drawn_time + 1 * MS
        rows.append((kernel + 100_000, "android_ink_input", 50, 1000, kernel))
        rows.append((job_start, "stroke_job_start", 0, 0, 0, 2))
        rows.append((drawn_time, "stroke_drawn", 50, 1000, kernel, 2))
        rows.append((job_end, "stroke_job_end", 0, 0, 0, 2))
        rows.append((mark - 3 * MS, "projection_update", 0, 0, 0))
        rows.append((mark - 1 * MS, "paintgl_begin", 0, 0, 0))
        rows.append((mark, "android_front_buffer_finish", 100, 1000, kernel))
    rows.append((end, "android_ink_input", 50, 1000, end - 5 * MS))
    write_rows(directory, rows)


class StrokeStagesTest(unittest.TestCase):
    def test_splits_drawn_point_lag_into_three_stages(self):
        with tempfile.TemporaryDirectory() as directory:
            write_run(directory)
            result = stroke_stages.analyze_run(directory, bin_ms=100)
            self.assertEqual(result["drawn_samples"], 30)
            self.assertEqual(result["missing_job"], 0)
            overall = result["stages"]["overall"]
            self.assertEqual(overall["input_to_takeout_ms"]["n"], 30)
            self.assertAlmostEqual(overall["input_to_takeout_ms"]["p50"], 1.0)
            self.assertAlmostEqual(overall["takeout_to_drawn_ms"]["p50"], 2.0)
            self.assertAlmostEqual(
                overall["total_ms"]["p50"],
                overall["input_to_takeout_ms"]["p50"]
                + overall["takeout_to_drawn_ms"]["p50"]
                + overall["drawn_to_display_ms"]["p50"])
            stroke = result["stages"]["strokes"][0]
            self.assertEqual([entry["bin"] for entry in stroke["bins"]],
                             [0, 1, 2])
            self.assertEqual(sum(entry["n"] for entry in stroke["bins"]), 30)
            for entry in stroke["bins"]:
                self.assertGreater(entry["p95"]["total_ms"],
                                   entry["p50"]["total_ms"])

    def test_counts_inputs_drawn_points_and_job_duration_per_bin(self):
        with tempfile.TemporaryDirectory() as directory:
            write_run(directory)
            result = stroke_stages.analyze_run(directory, bin_ms=100)
            stroke = result["activity"]["strokes"][0]
            self.assertEqual(stroke["inputs"], 30)
            self.assertEqual(stroke["drawn"], 30)
            self.assertEqual([entry["bin"] for entry in stroke["bins"]],
                             [0, 1, 2])
            for entry in stroke["bins"]:
                self.assertEqual(entry["inputs"], 10)
                self.assertEqual(entry["drawn"], 10)
                self.assertAlmostEqual(entry["job_ms_p50"], 3.0)
                self.assertAlmostEqual(entry["job_ms_max"], 3.0)

    def test_cli_writes_json(self):
        with tempfile.TemporaryDirectory() as directory:
            write_run(directory)
            output = os.path.join(directory, "stages.json")
            completed = subprocess.run(
                [sys.executable,
                 os.path.join(ANDROID_PREDICT, "stroke_stages.py"),
                 directory, "--bin-ms", "100", "--json", output],
                check=True, capture_output=True, text=True)
            self.assertIn("overall:", completed.stdout)
            self.assertIn("stroke 1 stages:", completed.stdout)
            with open(output, encoding="utf-8") as handle:
                result = json.load(handle)
            self.assertEqual(result["bin_ms"], 100)
            self.assertEqual(result["stages"]["strokes"][0]["n"], 30)


if __name__ == "__main__":
    unittest.main()
