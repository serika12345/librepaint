# SPDX-License-Identifier: GPL-3.0-or-later
"""Contract of scripts/perf/ipad-pen/ipad_breakdown.py.

The iPad breakdown maps the probe clock of the iPad through the iOS uptime
that ios_pencil_sample rows carry and the flash calibration of the Mac clock.
These tests replay a synthetic run with known interval times and check that the
six ink intervals come back unchanged, that a missing mark is reported as
unrecorded, and that the clock shift uses the row with the smallest dispatch
delay.
"""

import importlib.util
import json
import os
import tempfile
import unittest
from unittest import mock

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
IPAD = os.path.join(ROOT, "scripts", "perf", "ipad-pen")


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


ipad_breakdown = load("ipad_breakdown", os.path.join(IPAD, "ipad_breakdown.py"))

OFFSET_NS = 2_000_000_000_000
# iOS time minus probe time. The probe clock counts the device's sleep, so it
# is ahead of the iOS uptime.
PROBE_SHIFT_NS = -500_000_000_000
BASE_MAC_NS = 5_000_000_000_000
FRAME_NS = 20_000_000
DISPLAY_NS = 38_000_000


def write_clock(directory):
    for name, time_s in (("clock-before.json", 900.0), ("clock-after.json", 1100.0)):
        with open(os.path.join(directory, name), "w", encoding="utf-8") as handle:
            json.dump({"offset_ns": OFFSET_NS, "ipad_time_s": time_s,
                       "pairs": 12, "spread_ms": 0.1}, handle)


def write_probe(directory, offsets):
    """Write chain marks at fixed offsets from each frame's input time."""
    rows = []
    count = 20
    for index in range(count):
        input_ns = BASE_MAC_NS + index * FRAME_NS
        for name, delta in offsets.items():
            mac_ns = input_ns + delta
            if name == "ios_pencil_sample":
                extra_us = (mac_ns - OFFSET_NS) // 1000
                ios_ns = extra_us * 1000
                probe_ns = ios_ns - PROBE_SHIFT_NS
            else:
                probe_ns = mac_ns - OFFSET_NS - PROBE_SHIFT_NS
            rows.append((probe_ns, name, extra_us if name == "ios_pencil_sample" else 0))
    rows.sort()
    with open(os.path.join(directory, "probe.csv"), "w", encoding="utf-8") as handle:
        handle.write("# frequency=1000000000\n")
        handle.write("time,event,x,y,extra,thread\n")
        for time, name, extra in rows:
            handle.write("%d,%s,0.00,0.00,%d,1\n" % (time, name, extra))


def samples(count=20):
    result = []
    for index in range(count):
        input_ns = BASE_MAC_NS + index * FRAME_NS
        result.append(("ink", input_ns + DISPLAY_NS, input_ns, 0, 0, 0, 0, 0, None, 0, 1, 0))
    return result


def breakdown(offsets):
    directory = tempfile.mkdtemp()
    write_clock(directory)
    write_probe(directory, offsets)
    with mock.patch.object(ipad_breakdown.capture_analyze, "frame_samples",
                           return_value=(None, None, None, samples())):
        return ipad_breakdown.run_breakdown(directory)


FULL_OFFSETS = {
    "ios_pencil_sample": 2_000_000,
    "qt_tablet_move": 7_000_000,
    "stroke_paint": 8_000_000,
    "projection_update": 9_500_000,
    "frame_swapped": 16_000_000,
}


class FrameIntervalsTest(unittest.TestCase):
    def setUp(self):
        self.series = {
            "ios_pencil_sample": [102_000_000],
            "qt_tablet_move": [107_000_000],
            "stroke_paint": [108_000_000],
            "projection_update": [109_500_000],
            "frame_swapped": [116_000_000],
        }

    def test_six_intervals_are_measured(self):
        values = ipad_breakdown.frame_intervals(
            self.series, ipad_breakdown.INK_CHAIN, 100_000_000, 138_000_000)
        expected = {
            "input_to_ios_pencil_sample": 2.0,
            "ios_pencil_sample_to_qt_tablet_move": 5.0,
            "qt_tablet_move_to_stroke_paint": 1.0,
            "stroke_paint_to_projection_update": 1.5,
            "projection_update_to_frame_swapped": 6.5,
            "frame_swapped_to_display": 22.0,
        }
        self.assertEqual(values, expected)

    def test_missing_mark_leaves_its_intervals_unrecorded(self):
        del self.series["stroke_paint"]
        values = ipad_breakdown.frame_intervals(
            self.series, ipad_breakdown.INK_CHAIN, 100_000_000, 138_000_000)
        self.assertIsNone(values["qt_tablet_move_to_stroke_paint"])
        self.assertIsNone(values["stroke_paint_to_projection_update"])
        self.assertEqual(values["projection_update_to_frame_swapped"], 6.5)

    def test_mark_after_the_display_is_not_used(self):
        self.series["projection_update"] = [140_000_000]
        values = ipad_breakdown.frame_intervals(
            self.series, ipad_breakdown.INK_CHAIN, 100_000_000, 138_000_000)
        self.assertIsNone(values["projection_update_to_frame_swapped"])
        self.assertEqual(values["frame_swapped_to_display"], 22.0)

    def test_mark_farther_than_the_limit_is_skipped(self):
        self.series["qt_tablet_move"] = [400_000_000]
        values = ipad_breakdown.frame_intervals(
            self.series, ipad_breakdown.INK_CHAIN, 100_000_000, 500_000_000)
        self.assertIsNone(values["ios_pencil_sample_to_qt_tablet_move"])

    def test_hover_chain_passes_through_outline_request(self):
        values = ipad_breakdown.frame_intervals(
            {"ios_pencil_sample": [102_000_000], "qt_tablet_move": [107_000_000],
             "outline_request": [108_000_000], "frame_swapped": [116_000_000]},
            ipad_breakdown.HOVER_CHAIN, 100_000_000, 138_000_000)
        self.assertEqual(values["qt_tablet_move_to_outline_request"], 1.0)
        self.assertEqual(values["frame_swapped_to_display"], 22.0)


class ClockTest(unittest.TestCase):
    def test_offset_is_interpolated_between_the_two_calibrations(self):
        calibration = (1000.0, OFFSET_NS, 1000.0)
        self.assertEqual(ipad_breakdown.offset_at(calibration, 1050.0),
                         OFFSET_NS + 50_000)

    def test_shift_takes_the_row_with_the_smallest_delay(self):
        # The same touch timestamp is marked later in the second row, so the
        # first row has the smaller dispatch delay.
        events = {"ios_pencil_sample": [
            (1_000_000_000, 0.0, 0.0, 1_500_004),
            (1_000_040_000, 0.0, 0.0, 1_500_004),
        ]}
        self.assertEqual(ipad_breakdown.probe_shift(events), 500_004_000)

    def test_no_samples_means_no_shift(self):
        self.assertIsNone(ipad_breakdown.probe_shift({}))

    def test_calibration_reads_both_points(self):
        directory = tempfile.mkdtemp()
        write_clock(directory)
        calibration = ipad_breakdown.load_calibration(directory)
        self.assertEqual(calibration, (900.0, OFFSET_NS, 0.0))


class SyntheticRunTest(unittest.TestCase):
    def test_run_measures_the_six_intervals(self):
        run = breakdown(FULL_OFFSETS)
        values = run["intervals"]["ink"]
        expected = {
            "input_to_ios_pencil_sample": 2.0,
            "ios_pencil_sample_to_qt_tablet_move": 5.0,
            "qt_tablet_move_to_stroke_paint": 1.0,
            "stroke_paint_to_projection_update": 1.5,
            "projection_update_to_frame_swapped": 6.5,
            "frame_swapped_to_display": 22.0,
        }
        for key, value in expected.items():
            self.assertAlmostEqual(values[key]["median_ms"], value, places=3,
                                   msg=key)
            self.assertEqual(values[key]["n"], 20)
        self.assertAlmostEqual(run["clock"]["probe_shift_ms"],
                               PROBE_SHIFT_NS / 1e6, places=3)

    def test_run_without_stroke_paint_reports_unrecorded(self):
        offsets = dict(FULL_OFFSETS)
        del offsets["stroke_paint"]
        run = breakdown(offsets)
        values = run["intervals"]["ink"]
        self.assertIsNone(values["qt_tablet_move_to_stroke_paint"]["median_ms"])
        self.assertIsNone(values["stroke_paint_to_projection_update"]["median_ms"])
        self.assertAlmostEqual(
            values["projection_update_to_frame_swapped"]["median_ms"], 6.5, places=3)
        report = ipad_breakdown.format_report(ipad_breakdown.summarize([run]))
        self.assertIn("記録なし", report)


if __name__ == "__main__":
    unittest.main()
