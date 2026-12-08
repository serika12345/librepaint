#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Unit tests for scripts/perf/android-predict/classify_ink_delays.py."""

import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ANDROID_PREDICT = os.path.normpath(os.path.join(HERE, "..", "perf", "android-predict"))
sys.path.insert(0, ANDROID_PREDICT)
import analyze_latency  # noqa: E402
import classify_ink_delays  # noqa: E402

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


def stroke_rows(frames=10, projection_frames=6, first_kernel_ms=100):
    """One stroke; frames after projection_frames have no projection update."""
    rows = [(first_kernel_ms * MS - 5 * MS, "stroke_begin", 0, 0, 7)]
    for index in range(frames):
        kernel = first_kernel_ms + index * 10
        delivery = kernel + 5
        swap = kernel + 10
        present = kernel + 30
        latch = swap + 0.5
        rows += [
            (delivery * MS, "android_ink_input", 0, 0, kernel * MS),
            ((kernel + 6) * MS, "stroke_paint", 0, 0, 0),
        ]
        if index < projection_frames:
            rows.append(((kernel + 7) * MS, "projection_update", 0, 0, 0))
        rows += [
            ((kernel + 8) * MS, "paintgl_begin", 0, 0, 0),
            ((kernel + 9) * MS, "paintgl_end", 0, 0, 0),
            (swap * MS, "frame_swapped", 0, 0, 0),
            (swap * MS + 10_000, "android_frame_id", 40 + index, 0, 0),
            (present * MS, "android_present", 40 + index, present * MS,
             latch * MS),
            (present * MS, "android_compose_start", 40 + index,
             (latch + 0.25) * MS, 0),
            (swap * MS, "android_requested_present", 40 + index, swap * MS, 0),
            (swap * MS, "android_render_complete", 40 + index, swap * MS, 0),
            ((kernel + 11) * MS, "stroke_dab", 0, 0, 0),
        ]
    rows.append(((first_kernel_ms + frames * 10) * MS, "qt_event", 4, 0, 0))
    rows.sort(key=lambda row: row[0])
    return rows


def meta():
    return {"condition": "off", "warmup": "0", "display": "1752x2800",
            "env.LIBREPAINT_FRAME_PACING": "1"}


class SectionValuesTest(unittest.TestCase):
    def test_sections_add_up_to_input_to_present(self):
        values = {
            "input_to_delivery": 6.0,
            "delivery_to_stroke": 1.0,
            "stroke_to_projection": 2.0,
            "projection_to_paint": 50.0,
            "paint_to_swap": 3.0,
            "swap_to_latch": 10.0,
            "latch_to_present": 12.0,
            "input_to_present": 84.0,
        }
        sections = classify_ink_delays.section_values(values)
        self.assertEqual(sections["projection"], 52.0)
        self.assertEqual(sections["draw"], 3.0)
        self.assertAlmostEqual(sum(sections.values()), 84.0)

    def test_missing_link_returns_none(self):
        self.assertIsNone(classify_ink_delays.section_values(
            {"input_to_delivery": 1.0, "input_to_present": 1.0}))


class PositionTest(unittest.TestCase):
    def test_first_frame_and_first_dab_are_distinct(self):
        with tempfile.TemporaryDirectory() as temp:
            run_dir = os.path.join(temp, "run-01")
            write_run(run_dir, stroke_rows(), meta())
            run = analyze_latency.load_run(run_dir)
            samples, _ = analyze_latency.ink_frame_samples(run)
            labels = classify_ink_delays.position_labels(run, samples)
        self.assertEqual(labels[0], "stroke_start")
        self.assertEqual(labels[1], "brush_first")
        self.assertEqual(labels[2], "middle")


class ClassifyRunTest(unittest.TestCase):
    def test_late_frames_are_projection_middle_and_isolated(self):
        with tempfile.TemporaryDirectory() as temp:
            run_dir = os.path.join(temp, "run-01")
            write_run(run_dir, stroke_rows(), meta())
            result = classify_ink_delays.classify_run(
                analyze_latency.load_run(run_dir), 0.60)
        self.assertEqual(result["samples"], 10)
        self.assertGreater(result["threshold"], 38.0)
        self.assertEqual(len(result["outliers"]), 3)
        for entry in result["outliers"]:
            self.assertEqual(entry["dominant"], "projection")
            self.assertEqual(entry["position"], "middle")
            self.assertFalse(entry["queued"])
            self.assertAlmostEqual(entry["paint_input_to_present"], 30.0)

    def test_projection_activity_records_the_stop(self):
        with tempfile.TemporaryDirectory() as temp:
            run_dir = os.path.join(temp, "run-01")
            write_run(run_dir, stroke_rows(), meta())
            result = classify_ink_delays.classify_run(
                analyze_latency.load_run(run_dir), 0.60)
        stroke = result["strokes"][0]
        self.assertEqual(stroke["projections"], 6)
        self.assertAlmostEqual(stroke["last_projection_ms"], 62.0)
        self.assertAlmostEqual(stroke["last_paint_ms"], 101.0)
        self.assertEqual(stroke["slow"], 3)


if __name__ == "__main__":
    unittest.main()
