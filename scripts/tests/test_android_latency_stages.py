#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Unit tests for the ink stage split of scripts/perf/android-predict/analyze_latency.py."""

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


def paced_rows():
    """One contact frame with every mark of the pacer path."""
    kernel = 100 * MS
    delivery = 106 * MS
    job = 107 * MS
    pull = 112 * MS
    update = 113 * MS
    begin = 114 * MS
    paint_end = 115 * MS
    compose = 115 * MS + 10_000
    swap = 115 * MS + 500_000
    latch = 120 * MS
    present = 130 * MS
    requested = 115 * MS + 200_000
    return [
        (95 * MS, "stroke_begin", 0, 0, 7),
        (delivery, "android_ink_input", 0, 0, kernel),
        (job, "stroke_paint", 0, 0, 0),
        (pull, "pacer_pull", 0, 0, 0),
        (update, "projection_update", 0, 0, 2),
        (update, "projection_pickup", 0, 0, 1),
        (begin, "paintgl_begin", 0, 0, 0),
        (paint_end, "paintgl_end", 0, 0, 0),
        (compose, "canvas_about_to_compose", 0, 0, 1),
        (swap, "frame_swapped", 0, 0, 0),
        (swap + 10_000, "android_frame_id", 7, 0, 0),
        (swap, "android_render_complete", 7, swap + 200_000, 0),
        (swap, "android_requested_present", 7, requested, 0),
        (131 * MS, "android_present", 7, present, latch),
        (131 * MS, "android_compose_start", 7, latch + 250_000, 0),
        (140 * MS, "qt_event", 4, 0, 0),
    ]


def plain_rows():
    """The same frame without the pacer marks."""
    return [row for row in paced_rows()
            if row[1] not in ("pacer_pull", "projection_pickup")]


def java_receive_rows():
    """The paced frame with the Activity's delivery of the ink event."""
    kernel = 100 * MS
    rows = []
    for row in paced_rows():
        if row[1] == "android_ink_input":
            rows.append((104 * MS, "android_java_receive", 0, 0, kernel))
        rows.append(row)
    return rows


def meta(pacing):
    return {"condition": "off", "warmup": "0",
            "env.LIBREPAINT_FRAME_PACING": pacing}


class StageSplitTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.paced = os.path.join(self.temp.name, "run-pace")
        self.plain = os.path.join(self.temp.name, "run-plain")
        self.java = os.path.join(self.temp.name, "run-java")
        write_run(self.paced, paced_rows(), meta("1"))
        write_run(self.plain, plain_rows(), meta("0"))
        write_run(self.java, java_receive_rows(), meta("1"))

    def tearDown(self):
        self.temp.cleanup()

    def samples(self, directory):
        return analyze_latency.stage_samples(
            analyze_latency.load_run(directory))

    def test_stages_add_up_to_input_to_present(self):
        sample = self.samples(self.paced)[0]
        stages = sample["stages"]
        self.assertAlmostEqual(
            sum(stages[name] for name in analyze_latency.INK_STAGES),
            30.0, places=3)
        self.assertAlmostEqual(stages["input_to_delivery"], 6.0, places=3)
        self.assertAlmostEqual(stages["delivery_to_stroke"], 1.0, places=3)
        self.assertAlmostEqual(stages["stroke_to_projection"], 6.0, places=3)
        self.assertAlmostEqual(stages["projection_to_paint"], 1.0, places=3)
        self.assertAlmostEqual(stages["paint_to_paint_end"], 1.0, places=3)
        self.assertAlmostEqual(stages["paint_end_to_compose"], 0.01, places=3)
        self.assertAlmostEqual(stages["compose_to_swap"], 0.49, places=3)
        self.assertAlmostEqual(stages["swap_to_latch"], 4.5, places=3)
        self.assertAlmostEqual(stages["latch_to_present"], 10.0, places=3)

    def test_paced_frame_splits_at_pickup_and_pull(self):
        stages = self.samples(self.paced)[0]["stages"]
        self.assertAlmostEqual(stages["projection_to_pickup"], 0.0, places=3)
        self.assertAlmostEqual(stages["pickup_to_paint"], 1.0, places=3)
        self.assertAlmostEqual(stages["stroke_to_pull"], 5.0, places=3)
        self.assertAlmostEqual(stages["pull_to_projection"], 1.0, places=3)

    def test_java_receive_splits_input_to_delivery(self):
        # The Activity delivery at 104 ms splits the 6 ms kernel to input
        # manager interval into 4 ms and 2 ms.
        stages = self.samples(self.java)[0]["stages"]
        self.assertNotIn("input_to_delivery", stages)
        self.assertAlmostEqual(stages["input_to_java"], 4.0, places=3)
        self.assertAlmostEqual(stages["java_to_delivery"], 2.0, places=3)
        self.assertAlmostEqual(
            sum(stages[name] for name in
                analyze_latency.INK_STAGES + analyze_latency.JAVA_STAGES
                if name in stages),
            30.0, places=3)

    def test_plain_frame_has_no_pacer_sub_splits(self):
        stages = self.samples(self.plain)[0]["stages"]
        for name in analyze_latency.PACED_STAGES + analyze_latency.PULL_STAGES:
            self.assertNotIn(name, stages)

    def test_deadline_offsets_are_relative_to_requested_present(self):
        sample = self.samples(self.paced)[0]
        offsets = sample["deadline_offsets"]
        self.assertAlmostEqual(offsets["paint_end_to_requested_present"],
                               -0.2, places=3)
        self.assertAlmostEqual(offsets["compose_to_requested_present"],
                               -0.19, places=3)
        self.assertAlmostEqual(offsets["swap_to_requested_present"],
                               0.3, places=3)
        self.assertAlmostEqual(sample["deadline_past_ms"], 0.3, places=3)

    def test_groups_report_period_shares(self):
        runs = [analyze_latency.load_run(self.paced),
                analyze_latency.load_run(self.plain)]
        groups = analyze_latency.stages_by_group(
            runs, "LIBREPAINT_FRAME_PACING")
        self.assertEqual(sorted(groups), ["0", "1"])
        self.assertEqual(groups["1"]["runs"], 1)
        stat = groups["1"]["stages"]["latch_to_present"]
        share = analyze_latency.period_share(stat)
        self.assertAlmostEqual(share[0], 10.0 / analyze_latency.DISPLAY_PERIOD_MS,
                               places=3)


if __name__ == "__main__":
    unittest.main()
