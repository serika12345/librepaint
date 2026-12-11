# SPDX-License-Identifier: GPL-3.0-or-later
"""Contract of scripts/perf/ipad-pen/ipad_breakdown.py.

The iPad breakdown maps the probe clock of the iPad through the flash
calibration of the Mac clock. On iOS the probe records the same uptime as
UITouch.timestamp, so a probe mark is already on the iOS clock. These tests
replay a synthetic run with known interval times and check that the six ink
intervals come back unchanged, that a missing mark is reported as unrecorded,
that a probe mark is calibrated without a shift, and that a run without the
OpenGL canvas exits with status 1.
"""

import importlib.util
import io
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
BASE_MAC_NS = 5_000_000_000_000
FRAME_NS = 20_000_000
DISPLAY_NS = 38_000_000


def write_clock(directory):
    for name, time_s in (("clock-before.json", 900.0), ("clock-after.json", 1100.0)):
        with open(os.path.join(directory, name), "w", encoding="utf-8") as handle:
            json.dump({"offset_ns": OFFSET_NS, "ipad_time_s": time_s,
                       "pairs": 12, "spread_ms": 0.1}, handle)


def write_probe(directory, offsets):
    """Write chain marks at fixed offsets from each frame's input time.

    The probe records the iOS uptime, so a mark's probe time is the Mac time
    minus the calibration offset. A sample row is recorded at its receipt
    offset and carries its touch timestamp in extra, so the touch precedes the
    receipt by the dispatch delay.
    """
    rows = []
    count = 20
    receipt_delta = offsets["ios_pencil_receipt"]
    for index in range(count):
        input_ns = BASE_MAC_NS + index * FRAME_NS
        for name, delta in offsets.items():
            if name == "ios_pencil_receipt":
                continue
            if name == "ios_pencil_sample":
                probe_ns = input_ns + receipt_delta - OFFSET_NS
                extra_us = (input_ns + delta - OFFSET_NS) // 1000
            else:
                probe_ns = input_ns + delta - OFFSET_NS
                extra_us = 0
            rows.append((probe_ns, name, extra_us))
    rows.sort()
    with open(os.path.join(directory, "probe.csv"), "w", encoding="utf-8") as handle:
        handle.write("# frequency=1000000000\n")
        handle.write("time,event,x,y,extra,thread\n")
        for time, name, extra in rows:
            handle.write("%d,%s,0.00,0.00,%d,1\n" % (time, name, extra))


def add_backend_rows(directory, backend=None, failures=0):
    """Append the canvas_backend mark and opengl_shader_failure rows."""
    rows = []
    if backend is not None:
        rows.append((BASE_MAC_NS, "canvas_backend", backend))
    for index in range(failures):
        rows.append((BASE_MAC_NS + 1000 * (index + 1),
                     "opengl_shader_failure", 1.0))
    with open(os.path.join(directory, "probe.csv"), "a",
              encoding="utf-8") as handle:
        for time, name, x in rows:
            handle.write("%d,%s,%.2f,0.00,0,1\n" % (time, name, x))


def samples(count=20):
    result = []
    for index in range(count):
        input_ns = BASE_MAC_NS + index * FRAME_NS
        result.append(("ink", input_ns + DISPLAY_NS, input_ns, 0, 0, 0, 0, 0, None, 0, 1, 0))
    return result


def breakdown(offsets, frame_times=None, exclude_frames=None):
    directory = tempfile.mkdtemp()
    write_clock(directory)
    write_probe(directory, offsets)
    with mock.patch.object(ipad_breakdown.capture_analyze, "frame_samples",
                           return_value=(frame_times, None, None, samples())):
        return ipad_breakdown.run_breakdown(directory, exclude_frames)


FULL_OFFSETS = {
    "ios_pencil_sample": 2_000_000,
    "ios_pencil_receipt": 6_000_000,
    "qt_tablet_move": 7_000_000,
    "stroke_paint": 8_000_000,
    "projection_update": 9_500_000,
    "frame_swapped": 16_000_000,
}

# The fine marks in the order the probe records them: the projection upload
# takes the canvas context and creates its fence before the canvas update is
# issued, and the paint ends before the swap.
FINE_OFFSETS = dict(
    FULL_OFFSETS,
    gl_make_current=9_600_000,
    gpu_sync_create=9_700_000,
    canvas_update_issued=9_800_000,
    canvas_paint_event=9_900_000,
    paintgl_begin=10_000_000,
    paintgl_end=12_000_000,
    canvas_about_to_compose=12_500_000,
)


class FrameIntervalsTest(unittest.TestCase):
    def setUp(self):
        self.series = {
            "ios_pencil_sample": [102_000_000],
            "ios_pencil_receipt": [103_000_000],
            "qt_tablet_move": [107_000_000],
            "stroke_paint": [108_000_000],
            "projection_update": [109_500_000],
            "frame_swapped": [116_000_000],
        }

    def test_seven_intervals_are_measured(self):
        values = ipad_breakdown.frame_intervals(
            self.series, ipad_breakdown.INK_CHAIN, 100_000_000, 138_000_000)
        expected = {
            "input_to_ios_pencil_sample": 2.0,
            "ios_pencil_sample_to_ios_pencil_receipt": 1.0,
            "ios_pencil_receipt_to_qt_tablet_move": 4.0,
            "qt_tablet_move_to_stroke_paint": 1.0,
            "stroke_paint_to_projection_update": 1.5,
            "projection_update_to_frame_swapped": 6.5,
            "frame_swapped_to_display": 22.0,
        }
        self.assertEqual(values, expected)

    def test_receipt_comes_from_the_same_row_as_the_touch(self):
        # The second row is recorded before the first one's receipt. A search
        # for the first receipt after the touch would pick 104 ms.
        series = dict(self.series,
                      ios_pencil_sample=[100_000_000, 102_000_000],
                      ios_pencil_receipt=[116_000_000, 104_000_000],
                      qt_tablet_move=[117_000_000])
        values = ipad_breakdown.frame_intervals(
            series, ipad_breakdown.INK_CHAIN, 100_000_000, 138_000_000)
        self.assertEqual(values["ios_pencil_sample_to_ios_pencil_receipt"],
                         16.0)
        self.assertEqual(values["ios_pencil_receipt_to_qt_tablet_move"], 1.0)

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
        self.assertIsNone(values["ios_pencil_receipt_to_qt_tablet_move"])
        self.assertEqual(values["ios_pencil_sample_to_ios_pencil_receipt"], 1.0)

    def test_hover_chain_passes_through_outline_request(self):
        values = ipad_breakdown.frame_intervals(
            {"ios_pencil_sample": [102_000_000],
             "ios_pencil_receipt": [103_000_000],
             "qt_tablet_move": [107_000_000],
             "outline_request": [108_000_000], "frame_swapped": [116_000_000]},
            ipad_breakdown.HOVER_CHAIN, 100_000_000, 138_000_000)
        self.assertEqual(values["qt_tablet_move_to_outline_request"], 1.0)
        self.assertEqual(values["frame_swapped_to_display"], 22.0)


class ClockTest(unittest.TestCase):
    def test_offset_is_interpolated_between_the_two_calibrations(self):
        calibration = (1000.0, OFFSET_NS, 1000.0)
        self.assertEqual(ipad_breakdown.offset_at(calibration, 1050.0),
                         OFFSET_NS + 50_000)

    def test_probe_time_is_calibrated_as_ios_time(self):
        calibration = (900.0, OFFSET_NS, 0.0)
        events = {"qt_tablet_move": [(1_000_000_000, 0.0, 0.0, 0)]}
        series = ipad_breakdown.mark_series(events, calibration)
        self.assertEqual(series["qt_tablet_move"],
                         [1_000_000_000 + OFFSET_NS])

    def test_sample_time_comes_from_its_extra_column(self):
        calibration = (900.0, OFFSET_NS, 0.0)
        events = {"ios_pencil_sample": [(1_000_000_000, 0.0, 0.0, 999_000)]}
        series = ipad_breakdown.mark_series(events, calibration)
        self.assertEqual(series["ios_pencil_sample"],
                         [999_000_000 + OFFSET_NS])

    def test_no_calibration_means_no_series(self):
        events = {"qt_tablet_move": [(1_000_000_000, 0.0, 0.0, 0)]}
        self.assertEqual(ipad_breakdown.mark_series(events, None), {})

    def test_calibration_reads_both_points(self):
        directory = tempfile.mkdtemp()
        write_clock(directory)
        calibration = ipad_breakdown.load_calibration(directory)
        self.assertEqual(calibration, (900.0, OFFSET_NS, 0.0))


class FineIntervalTest(unittest.TestCase):
    def test_projection_update_is_split_in_recorded_order(self):
        run = breakdown(FINE_OFFSETS)
        expected = {
            "projection_update_to_gl_make_current": 0.1,
            "gl_make_current_to_gpu_sync_create": 0.1,
            "gpu_sync_create_to_canvas_update_issued": 0.1,
            "canvas_update_issued_to_canvas_paint_event": 0.1,
            "canvas_paint_event_to_paintgl_begin": 0.1,
            "paintgl_begin_to_paintgl_end": 2.0,
            "paintgl_end_to_canvas_about_to_compose": 0.5,
            "canvas_about_to_compose_to_frame_swapped": 3.5,
        }
        for key, value in expected.items():
            self.assertAlmostEqual(run["fine"][key]["median_ms"], value,
                                   places=3, msg=key)
            self.assertEqual(run["fine"][key]["n"], 20, msg=key)

    def test_canvas_about_to_compose_splits_the_swap(self):
        run = breakdown(FINE_OFFSETS)
        fine = run["fine"]
        self.assertAlmostEqual(
            fine["paintgl_end_to_canvas_about_to_compose"]["median_ms"],
            0.5, places=3)
        self.assertAlmostEqual(
            fine["canvas_about_to_compose_to_frame_swapped"]["median_ms"],
            3.5, places=3)
        self.assertEqual(
            fine["paintgl_end_to_canvas_about_to_compose"]["n"], 20)
        self.assertEqual(
            fine["canvas_about_to_compose_to_frame_swapped"]["n"], 20)

    def test_missing_canvas_paint_event_leaves_its_intervals_unrecorded(self):
        offsets = dict(FINE_OFFSETS)
        del offsets["canvas_paint_event"]
        run = breakdown(offsets)
        fine = run["fine"]
        self.assertIsNone(
            fine["canvas_update_issued_to_canvas_paint_event"]["median_ms"])
        self.assertIsNone(fine["canvas_paint_event_to_paintgl_begin"]["median_ms"])
        self.assertAlmostEqual(fine["paintgl_begin_to_paintgl_end"]["median_ms"],
                               2.0, places=3)

    def test_mark_after_frame_swapped_is_not_used(self):
        offsets = dict(FINE_OFFSETS, gl_make_current=17_000_000)
        run = breakdown(offsets)
        self.assertIsNone(
            run["fine"]["projection_update_to_gl_make_current"]["median_ms"])


class BatchingTest(unittest.TestCase):
    def dispatch(self, probe_ns, ages_us):
        """Rows whose iOS timestamp is the given age before the probe time."""
        return [(probe_ns + index * 1000, 0.0, 0.0,
                 (probe_ns + index * 1000) // 1000 - age)
                for index, age in enumerate(ages_us)]

    def test_samples_per_dispatch_and_move_interval(self):
        first = 1_000_000_000_000
        rows = []
        rows += self.dispatch(first, [1000, 3168])
        rows += self.dispatch(first + 8_400_000, [1000, 3168])
        rows += self.dispatch(first + 16_800_000, [1000, 3168])
        events = {
            "ios_pencil_sample": rows,
            "qt_tablet_move": [(first + 4_000_000, 0.0, 0.0, 0),
                               (first + 12_000_000, 0.0, 0.0, 0),
                               (first + 20_000_000, 0.0, 0.0, 0)],
        }
        stats = ipad_breakdown.batching(events)
        self.assertEqual(stats["ios_pencil_samples_per_dispatch"]["median"], 2)
        self.assertEqual(stats["ios_pencil_samples_per_dispatch"]["n"], 3)
        self.assertAlmostEqual(stats["qt_tablet_move_interval"]["median"], 8.0)
        self.assertAlmostEqual(
            stats["ios_pencil_samples_per_qt_tablet_move"]["median"], 2.0)
        self.assertAlmostEqual(stats["ios_pencil_sample_age"]["median"], 2.084,
                               places=3)
        self.assertEqual(stats["qt_tablet_move_interval_below_4ms"]["n"], 0)
        self.assertEqual(stats["qt_tablet_move_interval_from_4ms"]["n"], 2)

    def test_no_samples_leaves_the_ages_unrecorded(self):
        stats = ipad_breakdown.batching({"qt_tablet_move": []})
        self.assertIsNone(stats["ios_pencil_sample_age"]["median"])


class DisplayTest(unittest.TestCase):
    def test_wait_is_the_time_to_the_next_captured_frame(self):
        # Inputs every 20 ms, swapped 16 ms after each input, captured every
        # 10 ms: the next captured frame is always 4 ms after the swap.
        frame_times = [BASE_MAC_NS + index * 10_000_000 for index in range(120)]
        run = breakdown(FULL_OFFSETS, frame_times=frame_times)
        display = run["display"]
        self.assertAlmostEqual(display["frame_swapped_to_next_capture"]["median_ms"],
                               4.0, places=3)
        self.assertAlmostEqual(display["display_after_next_capture"]["median_ms"],
                               18.0, places=3)
        self.assertAlmostEqual(display["capture_interval"]["median_ms"],
                               10.0, places=3)

    def test_merged_interval_needs_both_marks(self):
        run = breakdown(FULL_OFFSETS)
        self.assertAlmostEqual(
            run["auxiliary"]["qt_tablet_move_to_projection_update"]["median_ms"],
            2.5, places=3)


class AnomalyTest(unittest.TestCase):
    """The exit status names runs that did not use the OpenGL canvas."""

    def run_main(self, backend, failures=0):
        directory = tempfile.mkdtemp()
        write_clock(directory)
        write_probe(directory, FULL_OFFSETS)
        add_backend_rows(directory, backend, failures)
        stderr = io.StringIO()
        with mock.patch.object(ipad_breakdown.capture_analyze, "frame_samples",
                               return_value=(None, None, None, samples())), \
                mock.patch("sys.stdout", new_callable=io.StringIO), \
                mock.patch("sys.stderr", stderr):
            code = ipad_breakdown.main([directory])
        return code, stderr.getvalue()

    def test_both_opengl_canvases_pass(self):
        for backend in ipad_breakdown.OPENGL_CANVAS_BACKENDS:
            code, stderr = self.run_main(backend)
            self.assertEqual(code, 0, msg=backend)
            self.assertEqual(stderr, "", msg=backend)

    def test_qpainter_canvas_fails(self):
        code, stderr = self.run_main(3)
        self.assertEqual(code, 1)
        self.assertIn("canvas_backend=3", stderr)

    def test_missing_canvas_backend_fails(self):
        code, stderr = self.run_main(None)
        self.assertEqual(code, 1)
        self.assertIn("canvas_backend 記録なし", stderr)

    def test_shader_failure_fails_on_the_opengl_canvas(self):
        code, stderr = self.run_main(2, failures=2)
        self.assertEqual(code, 1)
        self.assertIn("opengl_shader_failure 2件", stderr)

    def test_run_keeps_the_backend_and_the_failure_count(self):
        directory = tempfile.mkdtemp()
        write_clock(directory)
        write_probe(directory, FULL_OFFSETS)
        add_backend_rows(directory, 1, failures=1)
        with mock.patch.object(ipad_breakdown.capture_analyze, "frame_samples",
                               return_value=(None, None, None, samples())):
            run = ipad_breakdown.run_breakdown(directory)
        self.assertEqual(run["canvas_backend"], [1])
        self.assertEqual(run["anomaly_counts"], {"opengl_shader_failure": 1})
        report = ipad_breakdown.format_report(ipad_breakdown.summarize([run]))
        self.assertIn("canvas_backend 1 opengl_shader_failure 1", report)


class SyntheticRunTest(unittest.TestCase):
    def test_run_measures_the_seven_intervals(self):
        run = breakdown(FULL_OFFSETS)
        values = run["intervals"]["ink"]
        expected = {
            "input_to_ios_pencil_sample": 2.0,
            "ios_pencil_sample_to_ios_pencil_receipt": 4.0,
            "ios_pencil_receipt_to_qt_tablet_move": 1.0,
            "qt_tablet_move_to_stroke_paint": 1.0,
            "stroke_paint_to_projection_update": 1.5,
            "projection_update_to_frame_swapped": 6.5,
            "frame_swapped_to_display": 22.0,
        }
        for key, value in expected.items():
            self.assertAlmostEqual(values[key]["median_ms"], value, places=3,
                                   msg=key)
            self.assertEqual(values[key]["n"], 20)
        self.assertEqual(run["clock"]["offset_ns"], OFFSET_NS)
        report = ipad_breakdown.format_report(ipad_breakdown.summarize([run]))
        self.assertNotIn("probe shift", report)

    def test_excluded_frames_leave_their_samples_out(self):
        frame = samples()[2][1]
        run = breakdown(FULL_OFFSETS, exclude_frames={frame})
        self.assertEqual(run["metrics"]["ink.input_to_capture"]["n"], 19)
        self.assertEqual(
            run["intervals"]["ink"]["input_to_ios_pencil_sample"]["n"], 19)
        self.assertEqual(
            run["intervals"]["ink"]["frame_swapped_to_display"]["n"], 19)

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


    def test_report_has_the_fine_sample_and_display_sections(self):
        run = breakdown(FINE_OFFSETS)
        report = ipad_breakdown.format_report(ipad_breakdown.summarize([run]))
        self.assertIn("paintgl_end_to_canvas_about_to_compose", report)
        self.assertIn("ios_pencil_samples_per_dispatch", report)
        self.assertIn("frame_swapped_to_next_capture", report)


if __name__ == "__main__":
    unittest.main()
