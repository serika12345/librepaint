#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Contract of the interval breakdown in ink_breakdown.py.

Synthetic probe marks fix the arithmetic of one displayed ink and one hover
frame, the unrecorded projection_update of the immediate canvas, and the
median of per-run interval medians.
"""

import importlib.util
import os
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOLS = os.path.join(ROOT, "scripts", "perf", "pen-latency")
sys.path.insert(0, TOOLS)
SPEC = importlib.util.spec_from_file_location("pen_latency_ink_breakdown",
                                              os.path.join(TOOLS, "ink_breakdown.py"))
ink_breakdown = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(ink_breakdown)

FREQUENCY = 1_000_000_000
INPUT_NS = 1_000_000
DISPLAY_NS = 11_000_000


def mark(ms, extra=0):
    return (int(ms * FREQUENCY / 1000), 0.0, 0.0, extra)


def events_for(ink=True):
    return {
        "qt_mouse_move": [mark(2, 1 if ink else 0)],
        "stroke_paint": [mark(3)],
        "projection_update": [mark(5)],
        "outline_request": [mark(3)],
        "paintgl_begin": [mark(6)],
        "frame_swapped": [mark(7)],
    }


class FrameIntervalsTest(unittest.TestCase):
    def test_ink_chain_splits_every_interval(self):
        values = ink_breakdown.frame_intervals(events_for(), FREQUENCY, "ink",
                                               INPUT_NS, DISPLAY_NS)
        self.assertAlmostEqual(values["input_to_qt_mouse_move"], 1.0)
        self.assertAlmostEqual(values["qt_mouse_move_to_stroke_paint"], 1.0)
        self.assertAlmostEqual(values["stroke_paint_to_projection_update"], 2.0)
        self.assertAlmostEqual(values["projection_update_to_paintgl_begin"], 1.0)
        self.assertAlmostEqual(values["paintgl_begin_to_frame_swapped"], 1.0)
        self.assertAlmostEqual(values["frame_swapped_to_display"], 4.0)

    def test_missing_projection_keeps_the_later_intervals(self):
        events = events_for()
        del events["projection_update"]
        values = ink_breakdown.frame_intervals(events, FREQUENCY, "ink",
                                               INPUT_NS, DISPLAY_NS)
        self.assertIsNone(values["stroke_paint_to_projection_update"])
        self.assertIsNone(values["projection_update_to_paintgl_begin"])
        self.assertAlmostEqual(values["paintgl_begin_to_frame_swapped"], 1.0)
        self.assertAlmostEqual(values["frame_swapped_to_display"], 4.0)

    def test_hover_uses_the_outline_request(self):
        values = ink_breakdown.frame_intervals(events_for(ink=False), FREQUENCY, "hover",
                                               INPUT_NS, DISPLAY_NS)
        self.assertAlmostEqual(values["input_to_qt_mouse_move"], 1.0)
        self.assertAlmostEqual(values["qt_mouse_move_to_outline_request"], 1.0)
        self.assertAlmostEqual(values["outline_request_to_paintgl_begin"], 3.0)
        self.assertAlmostEqual(values["frame_swapped_to_display"], 4.0)
        self.assertNotIn("qt_mouse_move_to_stroke_paint", values)

    def test_hover_ignores_a_pressed_move(self):
        events = events_for()
        values = ink_breakdown.frame_intervals(events, FREQUENCY, "hover",
                                               INPUT_NS, DISPLAY_NS)
        self.assertEqual(values, {})


class SummaryTest(unittest.TestCase):
    def test_interval_median_ignores_an_unrecorded_run(self):
        def run(hover):
            return {
                "name": "run",
                "metrics": {"hover.input_to_capture": {}, "ink.input_to_capture": {}},
                "intervals": {"hover": {}, "ink": {"input_to_qt_mouse_move": {
                    "n": 1, "median_ms": hover}}},
            }
        summary = ink_breakdown.summarize([run(10.0), run(20.0), run(None)])
        entry = summary["intervals"]["ink"]["input_to_qt_mouse_move"]
        self.assertEqual(entry["per_run_ms"], [10.0, 20.0, None])
        self.assertAlmostEqual(entry["median_ms"], 15.0)
        self.assertEqual(entry["n"], 2)


if __name__ == "__main__":
    unittest.main()
