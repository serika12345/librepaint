#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Unit tests for scripts/perf/android-predict/analyze_latency.py."""

import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ANDROID_PREDICT = os.path.normpath(os.path.join(HERE, "..", "perf", "android-predict"))
sys.path.insert(0, ANDROID_PREDICT)
import analyze_latency  # noqa: E402

MS = 1_000_000


def write_run(directory, rows, meta):
    os.makedirs(directory, exist_ok=True)
    with open(os.path.join(directory, "latency.csv"), "w", encoding="utf-8") as handle:
        handle.write("# frequency=1000000000\n")
        handle.write("time,event,x,y,extra,thread\n")
        for row in rows:
            handle.write("%d,%s,%.2f,%.2f,%d,1\n" % row)
    with open(os.path.join(directory, "meta.txt"), "w", encoding="utf-8") as handle:
        for key, value in meta.items():
            handle.write("%s=%s\n" % (key, value))


def synthetic_rows():
    rows = []
    # Hover: kernel 90ms, delivery 100ms, outline 102ms, paint 103ms, swap
    # 104ms, present 110ms. The frame id follows the swap mark.
    rows += [
        (100 * MS, "android_hover_input", 0, 0, 90 * MS),
        (101 * MS, "qt_tablet_move", 0, 0, 0),
        (102 * MS, "outline_request", 0, 0, 0),
        (103 * MS, "paintgl_begin", 0, 0, 0),
        (103 * MS + 1 * MS, "paintgl_end", 0, 0, 0),
        (104 * MS, "frame_swapped", 0, 0, 0),
        (104 * MS + 10_000, "android_frame_id", 7, 0, 0),
        (105 * MS, "android_present", 7, 110 * MS, 104 * MS),
        (105 * MS + 1, "android_compose_start", 7, 104 * MS, 0),
    ]
    # Ink: kernel 190ms, delivery 200ms, dab 201ms, projection 202ms,
    # paint 203ms, swap 204ms, present 210ms.
    rows += [
        (200 * MS, "android_ink_input", 0, 0, 190 * MS),
        (201 * MS, "stroke_dab", 0, 0, 0),
        (202 * MS, "projection_update", 0, 0, 0),
        (203 * MS, "paintgl_begin", 0, 0, 0),
        (204 * MS, "frame_swapped", 0, 0, 0),
        (204 * MS + 10_000, "android_frame_id", 8, 0, 0),
        (205 * MS, "android_present", 8, 210 * MS, 204 * MS),
    ]
    # A frame whose timestamps did not arrive.
    rows += [
        (206 * MS, "frame_swapped", 0, 0, 0),
        (206 * MS + 10_000, "android_frame_id", 9, 0, 0),
        (207 * MS, "android_present_missing", 9, 0, 0),
    ]
    return rows


class AnalyzeLatencyTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.run_dir = os.path.join(self.temp.name, "run-01")
        write_run(self.run_dir, synthetic_rows(), {
            "condition": "on", "warmup": "0", "display": "1752x2800"})

    def tearDown(self):
        self.temp.cleanup()

    def test_hover_chain(self):
        result = analyze_latency.collect(analyze_latency.load_run(self.run_dir))
        hover = result["hover"]
        self.assertEqual(hover["input_to_delivery"], [10.0])
        self.assertEqual(hover["delivery_to_outline"], [2.0])
        self.assertEqual(hover["outline_to_paint"], [1.0])
        self.assertEqual(hover["paint_to_swap"], [1.0])
        self.assertEqual(hover["swap_to_present"], [6.0])
        self.assertEqual(hover["input_to_present"], [20.0])

    def test_ink_chain(self):
        result = analyze_latency.collect(analyze_latency.load_run(self.run_dir))
        ink = result["ink"]
        self.assertEqual(ink["input_to_delivery"], [10.0])
        self.assertEqual(ink["delivery_to_dab"], [1.0])
        self.assertEqual(ink["dab_to_projection"], [1.0])
        self.assertEqual(ink["projection_to_paint"], [1.0])
        self.assertEqual(ink["paint_to_swap"], [1.0])
        self.assertEqual(ink["swap_to_present"], [6.0])
        self.assertEqual(ink["input_to_present"], [20.0])

    def test_frames_and_missing(self):
        result = analyze_latency.collect(analyze_latency.load_run(self.run_dir))
        frames = result["frames"]
        self.assertEqual(frames["swaps"], 3)
        self.assertEqual(frames["frame_ids"], 3)
        self.assertEqual(frames["presented"], 2)
        self.assertEqual(frames["missing"], 1)
        self.assertEqual(frames["present_interval_ms"]["p50"], 100.0)

    def test_warmup_excluded(self):
        warm = os.path.join(self.temp.name, "run-00")
        write_run(warm, synthetic_rows(), {"condition": "on", "warmup": "1"})
        results = []
        for directory in (warm, self.run_dir):
            run = analyze_latency.load_run(directory)
            if run["meta"].get("warmup") == "1":
                continue
            results.append(analyze_latency.collect(run))
        self.assertEqual(len(results), 1)
        self.assertEqual(results[0]["name"], "run-01")

    def test_link_stats_pool(self):
        result = analyze_latency.collect(analyze_latency.load_run(self.run_dir))
        stats = analyze_latency.pooled([result, result], "hover",
                                       analyze_latency.HOVER_LINKS)
        self.assertEqual(stats["input_to_delivery"]["n"], 2)
        self.assertEqual(stats["input_to_delivery"]["p50"], 10.0)

    def test_wrong_clock_is_skipped(self):
        rows = synthetic_rows() + [
            (300 * MS, "android_hover_input", 0, 0, 290 * MS),
            (301 * MS, "qt_tablet_move", 0, 0, 0),
            (302 * MS, "outline_request", 0, 0, 0),
            (303 * MS, "paintgl_begin", 0, 0, 0),
            (304 * MS, "frame_swapped", 0, 0, 0),
            (304 * MS + 10_000, "android_frame_id", 10, 0, 0),
            (305 * MS, "android_present", 10, 10 * MS, 304 * MS),
        ]
        directory = os.path.join(self.temp.name, "run-02")
        write_run(directory, rows, {"condition": "on", "warmup": "0"})
        result = analyze_latency.collect(analyze_latency.load_run(directory))
        self.assertEqual(len(result["hover"]["input_to_present"]), 1)
        self.assertEqual(result["hover_unmatched"], 1)


if __name__ == "__main__":
    unittest.main()
