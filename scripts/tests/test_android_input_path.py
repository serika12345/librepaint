#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Unit tests for scripts/perf/android-predict/input_path.py."""

import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ANDROID_PREDICT = os.path.normpath(os.path.join(HERE, "..", "perf", "android-predict"))
sys.path.insert(0, ANDROID_PREDICT)
import collections  # noqa: E402
import input_path  # noqa: E402

MS = 1_000_000


def events(rows):
    """Build the probe events of one run from (time, event, x, y, extra, thread) rows."""
    result = collections.defaultdict(list)
    for row in rows:
        result[row[1]].append((row[0], float(row[2]), float(row[3]), int(row[4]), int(row[5])))
    for series in result.values():
        series.sort()
    return result


def rows_for(kernel, java, ui, qt, ink, history=2):
    return [
        (java, "android_java_receive", history, 0, kernel, 11),
        (ui, "android_ui_dispatched", 0, 0, kernel, 11),
        (qt, "android_qt_dequeue", 0, 0, kernel, 12),
        (ink, "android_ink_input", 0, 0, kernel, 12),
    ]


class InputPathTest(unittest.TestCase):
    def test_stages_split_one_sample(self):
        rows = rows_for(100 * MS, 101 * MS, 104 * MS, 110 * MS, 111 * MS)
        samples, missing = input_path.collect_samples(events(rows))
        self.assertEqual(missing, 0)
        self.assertEqual(len(samples), 1)
        values = samples[0]["values"]
        self.assertAlmostEqual(values["kernel_to_java"], 1.0)
        self.assertAlmostEqual(values["java_to_ui"], 3.0)
        self.assertAlmostEqual(values["ui_to_qt"], 6.0)
        self.assertAlmostEqual(values["qt_to_ink"], 1.0)
        self.assertAlmostEqual(values["total"], 11.0)

    def test_sample_without_the_new_marks_is_counted_missing(self):
        rows = [
            (101 * MS, "android_java_receive", 0, 0, 100 * MS, 11),
            (111 * MS, "android_ink_input", 0, 0, 100 * MS, 12),
        ]
        samples, missing = input_path.collect_samples(events(rows))
        self.assertEqual(samples, [])
        self.assertEqual(missing, 1)

    def test_groups_use_the_run_p99_and_median(self):
        rows = []
        for index in range(100):
            kernel = (100 + index) * MS
            rows += rows_for(kernel, kernel + MS, kernel + 2 * MS,
                             kernel + 3 * MS, kernel + 4 * MS)
        samples, _missing = input_path.collect_samples(events(rows))
        p99, median, above, middle = input_path.group_samples(samples)
        self.assertAlmostEqual(p99, 4.0)
        self.assertAlmostEqual(median, 4.0)
        self.assertEqual(len(above), 100)
        self.assertEqual(len(middle), 100)

    def test_a_stall_is_read_from_its_end_and_gap(self):
        rows = [
            (200 * MS, "android_qt_stall_begin", 5000.0, 0, 0, 12),
            (205 * MS, "android_qt_stall_end", 5000.0, 0, 0, 12),
        ]
        stalls = input_path.stall_intervals(events(rows))
        self.assertEqual(len(stalls), 1)
        self.assertEqual(stalls[0]["name"], "android_qt_stall")
        self.assertEqual(stalls[0]["thread"], 12)
        self.assertEqual(stalls[0]["begin"], 200 * MS)
        self.assertAlmostEqual(stalls[0]["gap_ms"], 5.0)

    def test_marks_inside_a_stall_keep_the_thread(self):
        rows = [
            (200 * MS, "android_qt_stall_begin", 5000.0, 0, 0, 12),
            (202 * MS, "stroke_paint", 0, 0, 0, 12),
            (203 * MS, "stroke_paint", 0, 0, 0, 12),
            (203 * MS, "paintgl_begin", 0, 0, 0, 11),
            (205 * MS, "android_qt_stall_end", 5000.0, 0, 0, 12),
        ]
        probe = events(rows)
        counts = input_path.marks_inside(probe, 12, 200 * MS, 205 * MS)
        self.assertEqual(dict(counts), {"stroke_paint": 2})


if __name__ == "__main__":
    unittest.main()
