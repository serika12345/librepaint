#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Contract of the per-input stage analysis in input_stages.py.

A synthetic run with one moving ink point fixes the arithmetic: the
calibrated crossing frame, the app arrival, the deadline pull and its target,
the frame draw start and swap, the present call, and the captured display
change.
"""

import importlib.util
import os
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOLS = os.path.join(ROOT, "scripts", "perf", "pen-latency")
sys.path.insert(0, TOOLS)
SPEC = importlib.util.spec_from_file_location(
    "pen_latency_input_stages", os.path.join(TOOLS, "input_stages.py"))
input_stages = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(input_stages)

FREQUENCY = 10_000_000


def ticks(milliseconds):
    return int(milliseconds * FREQUENCY / 1000.0)


def write_probe(path, rows):
    with open(path, "w", encoding="ascii") as handle:
        handle.write("# frequency=%d\n" % FREQUENCY)
        handle.write("time,event,x,y,extra,thread\n")
        for row in sorted(rows):
            handle.write("%d,%s,%.2f,%.2f,%d,%d\n" % row)


def write_capture(path, frames):
    with open(path, "w", encoding="ascii") as handle:
        handle.write("frame_ns,arrival_ns,band,xmin,xmax,dense_xmin,dense_xmax,"
                     "ymin,ymax\n")
        for time, position in frames:
            handle.write("%d,0,stroke0,%d,%d,%d,%d,100,100\n"
                         % (int(time * 1e6), position, position, position, position))


def write_inject(path, samples):
    with open(path, "w", encoding="ascii") as handle:
        handle.write("time_ns,phase,band,x,y,pressed\n")
        for time, phase, position in samples:
            handle.write("%d,%s,stroke0,%.2f,100.0,1\n"
                         % (int(time * 1e6), phase, position))


def write_presents(path, present, until):
    with open(path, "w", encoding="ascii") as handle:
        handle.write("TimeInQPC,MsUntilDisplayed\n")
        handle.write("%d,%s\n" % (ticks(present), until))


def synthetic_run(directory):
    # Dwells with the same drawn position calibrate the displayed line end.
    write_inject(os.path.join(directory, "inject.csv"), [
        (0.0, "dwell", 100), (4.0, "dwell", 100),
        (6.0, "move", 110),
        (8.0, "dwell", 110), (12.0, "dwell", 110),
    ])
    write_capture(os.path.join(directory, "capture.csv"), [
        (3.0, 100), (11.0, 110),
    ])
    write_probe(os.path.join(directory, "probe.csv"), [
        (ticks(2.0), "dwm_timing", 0.0, 0.0, 1, 1),
        (ticks(6.5), "native_pointer", 110.0, 100.0, 0, 1),
        (ticks(8.0), "pacer_pull", 5000.0, 0.0, 0, 1),
        (ticks(8.5), "paintgl_begin", 0.0, 0.0, 0, 1),
        (ticks(9.5), "paintgl_end", 0.0, 0.0, 0, 1),
        (ticks(10.0), "frame_swapped", 0.0, 0.0, 0, 1),
    ])
    write_presents(os.path.join(directory, "presentmon.csv"), 9.95, 19.0)


class InputStagesTest(unittest.TestCase):
    def test_synthetic_stages(self):
        with tempfile.TemporaryDirectory() as directory:
            synthetic_run(directory)
            result = input_stages.run_stages(directory)
        stages = result["stages"]
        self.assertEqual(result["points"], 1)
        self.assertEqual(result["unmatched"], 0)
        self.assertEqual(result["no_arrival"], 0)
        self.assertEqual(result["no_frame"], 0)
        self.assertAlmostEqual(stages["inj_arrival"]["p50"], 0.5)
        self.assertAlmostEqual(stages["arrival_begin"]["p50"], 2.0)
        self.assertAlmostEqual(stages["arrival_pull"]["p50"], 1.5)
        self.assertAlmostEqual(stages["pull_target"]["p50"], 5.0)
        self.assertAlmostEqual(stages["begin_swap"]["p50"], 1.5)
        self.assertAlmostEqual(stages["swap_display"]["p50"], 1.0)
        self.assertAlmostEqual(stages["present_display"]["p50"], 1.05)
        self.assertAlmostEqual(stages["arrival_display"]["p50"], 4.5)
        self.assertAlmostEqual(stages["total"]["p50"], 5.0)
        self.assertAlmostEqual(result["present_gap"]["p50"], 17.95)

    def test_frame_for_skips_a_stale_paint(self):
        begins = [1_000_000, 19_500_000]
        ends = [2_000_000, 20_000_000]
        swaps = [3_000_000, 22_000_000]
        frame = input_stages.frame_for(20_500_000, begins, ends, swaps, 16_678_000)
        self.assertEqual(frame, (19_500_000, 22_000_000))
        self.assertIsNone(
            input_stages.frame_for(60_000_000, begins, ends, swaps, 16_678_000))


if __name__ == "__main__":
    unittest.main()
