#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Contract of the interval breakdown in ink_breakdown.py.

Synthetic probe marks fix the arithmetic of one displayed ink and one hover
frame, the six intervals of the Linux mark order, the steps that split
stroke_paint -> projection_update, the presentation cycles of a Wayland reply,
and the median of per-run interval medians.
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


def present_events(request_ns=6_000_000, commit_ns=7_000_000, reply_ns=40_000_000,
                   sequence=12_345, refresh_ns=16_000_000):
    return {
        "present_request": [(request_ns, 1.0, 0.0, 0)],
        "frame_swapped": [(commit_ns, 0.0, 0.0, 0)],
        "present_sequence": [(reply_ns, 1.0, 0.0, sequence)],
        "present_refresh": [(reply_ns, 1.0, 0.0, refresh_ns)],
        "present_feedback": [(reply_ns, 1.0, 0.0, reply_ns)],
    }


class FrameIntervalsTest(unittest.TestCase):
    def test_linux_mark_order_records_all_six_intervals(self):
        events = events_for()
        events["projection_update"] = [(int(5_000_000), 0.0, 0.0, 1)]
        values = ink_breakdown.frame_intervals(events, FREQUENCY, "ink",
                                               INPUT_NS, DISPLAY_NS)
        self.assertEqual(len(values), 6)
        self.assertTrue(all(value is not None for value in values.values()))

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

    def test_breakdown_splits_the_stroke_interval(self):
        events = events_for()
        events.update({
            "stroke_job_start": [mark(3.5)],
            "stroke_job_end": [mark(4.0)],
            "projection_merge_start": [mark(4.2)],
            "projection_merge_end": [mark(4.5)],
            "canvas_update_signal": [mark(4.7)],
        })
        values = ink_breakdown.frame_intervals(events, FREQUENCY, "ink",
                                               INPUT_NS, DISPLAY_NS)
        self.assertAlmostEqual(values["stroke_paint_to_stroke_job_start"], 0.5)
        self.assertAlmostEqual(values["stroke_job_start_to_stroke_job_end"], 0.5)
        self.assertAlmostEqual(values["stroke_job_end_to_projection_merge_start"], 0.2)
        self.assertAlmostEqual(values["projection_merge_start_to_projection_merge_end"], 0.3)
        self.assertAlmostEqual(values["projection_merge_end_to_canvas_update_signal"], 0.2)
        self.assertAlmostEqual(values["canvas_update_signal_to_projection_update"], 0.3)
        self.assertAlmostEqual(values["stroke_paint_to_projection_update"], 2.0)

    def test_breakdown_splits_the_update_queue_wait(self):
        events = events_for()
        events.update({
            "stroke_job_start": [mark(3.5)],
            "update_enqueue": [mark(3.6)],
            "projection_merge_queued": [mark(3.65)],
            "stroke_job_end": [mark(3.7)],
            "projection_merge_enter": [mark(4.15)],
            "projection_merge_start": [mark(4.2)],
        })
        values = ink_breakdown.frame_intervals(events, FREQUENCY, "ink",
                                               INPUT_NS, DISPLAY_NS)
        self.assertAlmostEqual(values["stroke_job_start_to_update_enqueue"], 0.1)
        self.assertAlmostEqual(values["update_enqueue_to_projection_merge_queued"], 0.05)
        self.assertAlmostEqual(values["projection_merge_queued_to_stroke_job_end"], 0.05)
        self.assertAlmostEqual(values["stroke_job_end_to_projection_merge_enter"], 0.45)
        self.assertAlmostEqual(values["projection_merge_enter_to_projection_merge_start"], 0.05)

    def test_repeated_scheduler_marks_stay_out_of_the_chain(self):
        events = events_for()
        events.update({
            "stroke_job_start": [mark(3.5)],
            "stroke_job_end": [mark(4.0)],
            "projection_merge_start": [mark(4.2)],
            "update_hold": [mark(4.1)],
            "update_deferred": [mark(4.1)],
        })
        values = ink_breakdown.frame_intervals(events, FREQUENCY, "ink",
                                               INPUT_NS, DISPLAY_NS)
        keys = ink_breakdown.interval_keys("ink", "qt_mouse_move")
        self.assertNotIn("update_hold", " ".join(keys))
        self.assertNotIn("update_deferred", " ".join(keys))
        self.assertAlmostEqual(values["stroke_job_end_to_projection_merge_start"], 0.2)

    def test_breakdown_spans_a_missing_merge_mark(self):
        events = events_for()
        events.update({
            "stroke_job_start": [mark(3.5)],
            "stroke_job_end": [mark(4.0)],
            "canvas_update_signal": [mark(4.7)],
        })
        values = ink_breakdown.frame_intervals(events, FREQUENCY, "ink",
                                               INPUT_NS, DISPLAY_NS)
        self.assertAlmostEqual(values["stroke_job_end_to_canvas_update_signal"], 0.7)
        self.assertNotIn("projection_merge_start_to_projection_merge_end", values)
        self.assertAlmostEqual(values["canvas_update_signal_to_projection_update"], 0.3)

    def test_breakdown_ignores_marks_after_the_projection_update(self):
        events = events_for()
        events.update({
            "stroke_job_start": [mark(3.5)],
            "stroke_job_end": [mark(4.0)],
            "projection_merge_start": [mark(6.0)],
            "canvas_update_signal": [mark(4.7)],
        })
        values = ink_breakdown.frame_intervals(events, FREQUENCY, "ink",
                                               INPUT_NS, DISPLAY_NS)
        self.assertNotIn("projection_merge_start_to_projection_merge_end", values)
        self.assertAlmostEqual(values["stroke_job_end_to_canvas_update_signal"], 0.7)

    def test_interval_keys_hold_the_breakdown_only_for_ink(self):
        ink_keys = ink_breakdown.interval_keys("ink", "qt_mouse_move")
        hover_keys = ink_breakdown.interval_keys("hover", "qt_mouse_move")
        total = ink_keys.index("stroke_paint_to_projection_update")
        self.assertEqual(ink_keys[total + 1], "stroke_paint_to_stroke_job_start")
        self.assertIn("canvas_update_signal_to_projection_update", ink_keys)
        self.assertNotIn("stroke_paint_to_stroke_job_start", hover_keys)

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


class PresentationTest(unittest.TestCase):
    def test_cycles_count_the_refresh_periods_from_the_commit(self):
        _, replies = ink_breakdown.presentation_records(present_events())
        order = ink_breakdown.presentation_index(replies)
        shown = ink_breakdown.presentation_of_frame(order, replies, 40_000_000, 1_000_000)
        self.assertEqual(shown["sequence"], 12_345)
        self.assertEqual(shown["cycles"], 3)

    def test_frame_without_a_reply_is_not_recorded(self):
        _, replies = ink_breakdown.presentation_records(
            {"present_request": [(6_000_000, 1.0, 0.0, 0)]})
        order = ink_breakdown.presentation_index(replies)
        self.assertIsNone(ink_breakdown.presentation_of_frame(order, replies, 40_000_000, 1_000_000))

    def test_frame_beyond_the_match_limit_is_not_recorded(self):
        _, replies = ink_breakdown.presentation_records(present_events())
        order = ink_breakdown.presentation_index(replies)
        self.assertIsNone(ink_breakdown.presentation_of_frame(order, replies, 50_000_000, 1_000_000))

    def test_sequence_steps_follow_display_order(self):
        steps = ink_breakdown.sequence_steps([(1, 100), (3, 101), (2, 100)])
        self.assertEqual(steps, {0: 1, 1: 1})

    def test_report_lists_the_cycle_distribution_of_both_kinds(self):
        summary = ink_breakdown.summarize([
            {"name": "a", "metrics": {"hover.input_to_capture": {}, "ink.input_to_capture": {}},
             "intervals": {"hover": {}, "ink": {}},
             "presentation": {"hover": {"cycles": {1: 2}, "sequence_steps": {1: 1},
                                        "frames": 2, "missing": 0},
                              "ink": {"cycles": {2: 3}, "sequence_steps": {2: 2},
                                      "frames": 3, "missing": 1}}},
        ])
        report = "\n".join(ink_breakdown.presentation_report(summary["presentation"]))
        self.assertIn("presentation cycles", report)
        self.assertIn("presentation sequence steps", report)
        self.assertIn("%12d %8d %8d" % (2, 0, 3), report)
        self.assertIn("%12s %8d %8d" % ("frames", 2, 3), report)


class SummaryTest(unittest.TestCase):
    def test_interval_median_ignores_an_unrecorded_run(self):
        def run(hover):
            return {
                "name": "run",
                "metrics": {"hover.input_to_capture": {}, "ink.input_to_capture": {}},
                "intervals": {"hover": {}, "ink": {"input_to_qt_mouse_move": {
                    "n": 1, "median_ms": hover, "p95_ms": hover}}},
            }
        summary = ink_breakdown.summarize([run(10.0), run(20.0), run(None)])
        entry = summary["intervals"]["ink"]["input_to_qt_mouse_move"]
        self.assertEqual(entry["per_run_ms"], [10.0, 20.0, None])
        self.assertAlmostEqual(entry["median_ms"], 15.0)
        self.assertEqual(entry["n"], 2)

    def test_interval_p95_is_the_median_of_the_per_run_p95(self):
        def run(p95):
            return {
                "name": "run",
                "metrics": {"hover.input_to_capture": {}, "ink.input_to_capture": {}},
                "intervals": {"hover": {}, "ink": {"input_to_qt_mouse_move": {
                    "n": 1, "median_ms": 1.0, "p95_ms": p95}}},
            }
        summary = ink_breakdown.summarize([run(10.0), run(20.0), run(60.0)])
        entry = summary["intervals"]["ink"]["input_to_qt_mouse_move"]
        self.assertEqual(entry["per_run_p95_ms"], [10.0, 20.0, 60.0])
        self.assertAlmostEqual(entry["p95_ms"], 20.0)


if __name__ == "__main__":
    unittest.main()
