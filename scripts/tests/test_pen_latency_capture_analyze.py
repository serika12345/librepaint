# SPDX-License-Identifier: GPL-3.0-or-later
"""Contract of scripts/perf/pen-latency/capture_analyze.py.

The capture-based measurement compares LibrePaint across operating systems.
These tests replay the shared trajectory against a simulated display with a
known delay and check that the analysis recovers that delay for the hover
outline and for the ink, independent of the drawing's offset from the
pointer.
"""

import csv
import contextlib
import importlib.util
import io
import json
import os
import sys
import tempfile
import unittest
from unittest import mock

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOLS = os.path.join(ROOT, "scripts", "perf", "pen-latency")
sys.path.insert(0, TOOLS)


def load(name):
    spec = importlib.util.spec_from_file_location(name, os.path.join(TOOLS, name + ".py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


trajectory = load("trajectory")
capture_analyze = load("capture_analyze")
presentation_check = load("presentation_check")

RECT = (100, 100, 1000, 600)
OPTIONS = {"hover_passes": 2, "strokes": 2}
FRAME_NS = 16_666_667
HOVER_OFFSET = 3
INK_OFFSET = 20


def simulate(directory, delay_ns, arrival_delay_ns=1_000_000, options=None):
    options = options or OPTIONS
    samples = list(trajectory.samples(*RECT, options))
    bands = trajectory.bands(RECT[1], RECT[3], trajectory.options(options))
    start = 1_000_000_000
    injected = [(start + int(t * 1e9), phase, band, x, y, pressed) for t, phase, band, x, y, pressed in samples]
    with open(os.path.join(directory, "inject.csv"), "w", newline="") as handle:
        writer = csv.writer(handle)
        writer.writerow(["time_ns", "phase", "band", "x", "y", "pressed"])
        writer.writerows((t, p, b, "%.2f" % x, "%.2f" % y, int(d)) for t, p, b, x, y, d in injected)

    ink = {name: None for name, _, _ in bands}  # rightmost inked x per band
    spans = {name: (int(round(y - half)), int(round(y + half))) for name, y, half in bands}
    rows = []
    index = 0
    frame = start
    end = injected[-1][0] + 500_000_000
    shown = None
    while frame < end:
        # The frame shows the newest input that is at least delay_ns old.
        while index < len(injected) and injected[index][0] <= frame - delay_ns:
            shown = injected[index]
            if shown[5]:
                band = shown[2]
                ink[band] = max(ink[band] or 0, shown[3])
            index += 1
        for name, _, _ in bands:
            xmin = xmax = dense = ""
            if shown is not None and not shown[5] and shown[2] == name:
                center = shown[3] + HOVER_OFFSET
                xmin, xmax = int(round(center - 15)), int(round(center + 15))
            if ink[name] is not None:
                dense = int(round(ink[name] + INK_OFFSET))
                # xmin/xmax span all dark columns of the band, as the capture
                # tools write them; dense_xmin/dense_xmax hold the dense window.
                xmin = 0 if xmin == "" else xmin
                xmax = dense if xmax == "" else max(xmax, dense)
            rows.append((frame, frame + arrival_delay_ns, name, xmin, xmax,
                         "" if dense == "" else dense - 200, dense, spans[name][0], spans[name][1]))
        frame += FRAME_NS
    with open(os.path.join(directory, "capture.csv"), "w", newline="") as handle:
        writer = csv.writer(handle)
        writer.writerow(["frame_ns", "arrival_ns", "band", "xmin", "xmax", "dense_xmin", "dense_xmax", "ymin", "ymax"])
        writer.writerows(rows)


CAPTURE_FIELDS = ["frame_ns", "arrival_ns", "band", "xmin", "xmax",
                  "dense_xmin", "dense_xmax", "ymin", "ymax", "dense_gap"]


def write_csv(path, fields, rows):
    with open(path, "w", newline="") as handle:
        writer = csv.writer(handle)
        writer.writerow(fields)
        writer.writerows(rows)


def sample(frame_ns=0, dense_gap=None, pass_id=0, direction=1, line_end=0.0,
           signed_gap=0.0, kind="ink"):
    """One frame sample in the 12-element shape of frame_samples()."""
    return (kind, frame_ns, frame_ns - 1_000_000, frame_ns, 0.5, 0.0, 0.5,
            signed_gap, dense_gap, pass_id, direction, line_end)


def write_settle_run(directory, settle_densities):
    """One ink pass with controlled line ends after its last injection.

    The calibration offset is 19.5 px (the dwell positions are 0.5 and 200.5
    and the displayed line ends are 20 and 220), so a dense_xmax of 230 is
    10.5 px ahead of the last injected x of 200.
    """
    t_end = 1_116_000_000
    inject = [
        (1_000_000_000, "dwell", "stroke0", 0.5, 300.0, 1),
        (1_010_000_000, "dwell", "stroke0", 0.5, 300.0, 1),
    ]
    inject += [(1_100_000_000 + i * 4_000_000, "move", "stroke0", x, 300.0, 1)
               for i, x in enumerate((0.0, 50.0, 100.0, 150.0, 200.0))]
    inject.append((1_300_000_000, "dwell", "stroke0", 200.5, 300.0, 1))
    write_csv(os.path.join(directory, "inject.csv"),
              ["time_ns", "phase", "band", "x", "y", "pressed"], inject)

    rows = [(1_000_000_000, 1_000_000_000, "stroke0", 0, 220, 0, 20, 310, 320, "")]
    rows += [(1_100_000_000 + i * 4_000_000, 1_100_000_000, "stroke0", 0, dense,
              max(0, dense - 40), dense, 310, 320, "")
             for i, dense in enumerate((20, 70, 120, 170))]
    rows += [(t_end + (i + 1) * 4_000_000, t_end, "stroke0", 0, dense,
              max(0, dense - 40), dense, 310, 320, "")
             for i, dense in enumerate(settle_densities)]
    rows.append((1_300_000_000, 1_300_000_000, "stroke0", 0, 220, 180, 220, 310, 320, ""))
    write_csv(os.path.join(directory, "capture.csv"), CAPTURE_FIELDS, rows)


def write_ahead_run(directory):
    """One ink pass whose displayed line end is ahead of the pen tip.

    The dwell positions are 0.5 and 200.5 with displayed line ends 20 and 220
    (calibration offset 19.5 px). In the move frames the line end is 50 px
    ahead of the injected position, as a prediction line would draw it; no
    Pass.locate crossing exists for these frames at the start and the end.
    """
    inject = [
        (1_000_000_000, "dwell", "stroke0", 0.5, 300.0, 1),
        (1_010_000_000, "dwell", "stroke0", 0.5, 300.0, 1),
    ]
    inject += [(1_100_000_000 + i * 4_000_000, "move", "stroke0", x, 300.0, 1)
               for i, x in enumerate((0.0, 50.0, 100.0, 150.0, 200.0))]
    inject.append((1_300_000_000, "dwell", "stroke0", 200.5, 300.0, 1))
    write_csv(os.path.join(directory, "inject.csv"),
              ["time_ns", "phase", "band", "x", "y", "pressed"], inject)
    rows = [(1_000_000_000, 1_000_000_000, "stroke0", 0, 220, 0, 20, 310, 320, "")]
    rows += [(1_100_000_000 + i * 4_000_000, 1_100_000_000, "stroke0", 0, dense,
              max(0, dense - 40), dense, 310, 320, "")
             for i, dense in enumerate((70, 120, 170, 220, 270))]
    rows.append((1_300_000_000, 1_300_000_000, "stroke0", 0, 220, 180, 220, 310, 320, ""))
    write_csv(os.path.join(directory, "capture.csv"), CAPTURE_FIELDS, rows)


def write_probe(directory, intervals_ns):
    """Write Qt tablet moves with the given gaps; frequency is 10 MHz."""
    with open(os.path.join(directory, "probe.csv"), "w") as handle:
        handle.write("# frequency=10000000\n")
        handle.write("time,event,x,y,extra,thread\n")
        time = 1_000_000_000
        for gap in intervals_ns:
            handle.write("%d,qt_tablet_move,0.00,0.00,0,1\n" % time)
            time += gap // 100  # the probe clock is 10 MHz


def write_frame_swaps(directory, interval_ns=FRAME_NS):
    """Append frame_swapped events over the injected span (probe clock 10 MHz)."""
    with open(os.path.join(directory, "inject.csv")) as handle:
        times = [int(row["time_ns"]) for row in csv.DictReader(handle)]
    begin, end = min(times), max(times)
    path = os.path.join(directory, "probe.csv")
    if not os.path.exists(path):
        with open(path, "w") as handle:
            handle.write("# frequency=10000000\n")
            handle.write("time,event,x,y,extra,thread\n")
    with open(path, "a") as handle:
        time = begin
        while time <= end:
            handle.write("%d,frame_swapped,0.00,0.00,0,1\n" % (time // 100))
            time += interval_ns


class HoverStateTest(unittest.TestCase):
    def test_indicators_of_the_two_states_are_recognised(self):
        self.assertEqual(capture_analyze.classify_hover_state(11.2, 3.1)[0], "low")
        self.assertEqual(capture_analyze.classify_hover_state(9.6, 0.8)[0], "high")

    def test_disagreeing_or_between_values_are_unknown(self):
        self.assertEqual(capture_analyze.classify_hover_state(11.2, 0.8)[0], "unknown")
        self.assertEqual(capture_analyze.classify_hover_state(10.5, None)[0], "unknown")

    def test_run_reports_state_and_presentmon(self):
        with tempfile.TemporaryDirectory() as directory:
            simulate(directory, 50_000_000, arrival_delay_ns=11_200_000)
            write_probe(directory, [4_170_000] * 100)
            low = capture_analyze.analyze_run(directory)
        with tempfile.TemporaryDirectory() as directory:
            simulate(directory, 50_000_000, arrival_delay_ns=9_600_000)
            write_probe(directory, [200_000, 8_150_000] * 50)
            high = capture_analyze.analyze_run(directory)
        self.assertEqual(low["state"]["label"], "low")
        self.assertEqual(high["state"]["label"], "high")
        self.assertFalse(low["presentmon"]["present"])
        with tempfile.TemporaryDirectory() as directory:
            simulate(directory, 50_000_000)
            open(os.path.join(directory, "presentmon.csv"), "w").close()
            self.assertTrue(capture_analyze.analyze_run(directory)["presentmon"]["present"])

    def test_a_presentmon_log_covering_only_the_start_is_partial(self):
        with tempfile.TemporaryDirectory() as directory:
            simulate(directory, 50_000_000)
            write_probe(directory, [4_170_000] * 100)
            with open(os.path.join(directory, "presentmon.csv"), "w") as handle:
                handle.write("Application,TimeInQPC\n")
                handle.write("LibrePaint.exe,10000000\n")
                handle.write("LibrePaint.exe,10010000\n")
            result = capture_analyze.analyze_run(directory)
        self.assertEqual(result["presentmon"]["status"], "partial")
        self.assertLess(result["presentmon"]["coverage"], 0.05)


class ForegroundStateTest(unittest.TestCase):
    def analyze(self, meta_lines, swap_interval_ns=FRAME_NS):
        with tempfile.TemporaryDirectory() as directory:
            simulate(directory, 50_000_000)
            if meta_lines is not None:
                with open(os.path.join(directory, "meta.txt"), "w") as handle:
                    handle.write("\n".join(meta_lines) + "\n")
            if swap_interval_ns:
                write_frame_swaps(directory, swap_interval_ns)
            return capture_analyze.analyze_run(directory)

    def test_a_run_whose_app_was_not_in_front_and_stopped_presenting_is_excluded(self):
        result = self.analyze(["app_foreground_capture=False"], swap_interval_ns=50_000_000)
        self.assertEqual(result["foreground"], {"known": True, "foreground": False})
        self.assertLess(result["presentation"]["ratio"], 0.5)
        self.assertIn("presented at 33% of the display rate", result["excluded"])

    def test_a_covered_window_that_still_presents_at_the_display_rate_stays(self):
        # 2026-11-10 14:42: a shell surface held the focus in every run while
        # the application stayed visible and presented at the display rate.
        result = self.analyze(["app_foreground_capture=False"])
        self.assertGreater(result["presentation"]["ratio"], 0.9)
        self.assertIsNone(result["excluded"])

    def test_a_foreground_run_stays_usable(self):
        result = self.analyze(["app_foreground_capture=True"], swap_interval_ns=None)
        self.assertEqual(result["foreground"], {"known": True, "foreground": True})
        self.assertIsNone(result["excluded"])

    def test_a_run_without_the_line_stays_usable(self):
        result = self.analyze(None, swap_interval_ns=None)
        self.assertEqual(result["foreground"], {"known": False, "foreground": None})
        self.assertIsNone(result["excluded"])

    def test_a_not_foreground_run_without_a_probe_is_excluded(self):
        result = self.analyze(["app_foreground_capture=False"], swap_interval_ns=None)
        self.assertEqual(result["excluded"], "app not foreground")

    def test_the_foreground_at_inject_start_is_read_from_the_meta(self):
        # PenInject records the window in front right before the first sample,
        # after one retry. It separates "in front when the capture began" from
        # "still in front when the input began".
        result = self.analyze([
            "app_foreground_capture=True",
            "foreground_inject_start=pid=1788 name=LibrePaint visible=True "
            "same_window=True app=False retried=True",
        ], swap_interval_ns=None)
        self.assertEqual(result["foreground_inject"], {
            "known": True, "foreground": False, "retried": True,
            "pid": "1788", "name": "LibrePaint",
        })

    def test_a_run_without_the_inject_line_reports_unknown(self):
        result = self.analyze(["app_foreground_capture=True"], swap_interval_ns=None)
        self.assertEqual(result["foreground_inject"],
                         {"known": False, "foreground": None, "retried": None})

    def test_the_summary_shows_the_inject_foreground(self):
        with tempfile.TemporaryDirectory() as directory:
            simulate(directory, 50_000_000)
            with open(os.path.join(directory, "meta.txt"), "w") as handle:
                handle.write("app_foreground_capture=True\n")
                handle.write("foreground_inject_start=pid=1 name=explorer "
                             "visible=True same_window=False app=False retried=True\n")
            output = io.StringIO()
            with contextlib.redirect_stdout(output):
                capture_analyze.main([directory])
        text = output.getvalue()
        self.assertIn("foreground=ok", text)
        self.assertIn("inject-foreground=not-foreground", text)


class SimulatedDisplayTest(unittest.TestCase):
    def test_recovers_known_delay_for_outline_and_ink(self):
        with tempfile.TemporaryDirectory() as directory:
            simulate(directory, 50_000_000)
            result = capture_analyze.analyze_run(directory)
        # A frame shows an input between 50 ms and 50 ms + one injection step
        # (4.2 ms) old; rounding positions to whole pixels adds up to 1.5 ms at
        # the trajectory speed of 500 px/s, on both the position and the calibration.
        for metric in ("hover.input_to_capture", "ink.input_to_capture"):
            self.assertGreater(result[metric]["n"], 50, metric)
            self.assertGreaterEqual(result[metric]["p05"], 48.5, metric)
            self.assertLessEqual(result[metric]["p95"], 55.5, metric)
            self.assertTrue(49.0 <= result[metric]["p50"] <= 54.5, metric)
        self.assertAlmostEqual(result["calibration"]["hover"]["offset_px"], HOVER_OFFSET, delta=1)
        self.assertAlmostEqual(result["calibration"]["ink"]["offset_px"], INK_OFFSET, delta=1)

    def test_a_line_that_changes_speed_keeps_the_time_mapping(self):
        options = {
            "hover_passes": 0,
            "strokes": 1,
            "speed_profiles": [[
                {"until": 0.5, "speed": 0.3, "label": "move_slow"},
                {"until": 1.0, "speed": 3.0, "label": "move_fast"},
            ]],
        }
        with tempfile.TemporaryDirectory() as directory:
            simulate(directory, 50_000_000, options=options)
            result = capture_analyze.analyze_run(directory)
        groups = result["ink.speed_groups"]
        self.assertGreaterEqual(len(groups), 2)
        self.assertLess(groups[0]["speed_px_ms"], 0.5)
        self.assertGreater(groups[-1]["speed_px_ms"], 2.5)
        for group in groups:
            self.assertGreater(group["n"], 2)
            self.assertGreaterEqual(group["input_to_capture"]["p05"], 48.5)
            self.assertLessEqual(group["input_to_capture"]["p95"], 55.5)
            # The pointer travelled its speed times the delay while the
            # display showed the older position.
            self.assertAlmostEqual(group["pen_tip_to_edge_px"]["p50"],
                                   group["input_to_capture"]["p50"] * group["speed_px_ms"], delta=1.0)
        for group in result["l2p.speed_groups"]:
            # The direct pen tip to line end distance uses the frame time,
            # so it also equals the speed times the display delay.
            self.assertAlmostEqual(group["l2p_signed_gap_px"]["p50"],
                                   group["speed_px_ms"] * 50.0, delta=2.0)
            self.assertAlmostEqual(group["l2p_signed_gap_ms"]["p50"],
                                   50.0, delta=1.0)
        changes = result["ink.speed_change"]
        self.assertEqual(len(changes), 1)
        self.assertLess(changes[0]["before_speed_px_ms"], 0.5)
        self.assertGreater(changes[0]["after_speed_px_ms"], 2.5)
        self.assertGreaterEqual(changes[0]["max_latency_ms"], 48.5)
        self.assertGreaterEqual(changes[0]["steady_latency_ms"], 48.5)
        self.assertIsNotNone(changes[0]["settle_ms"])
        self.assertLessEqual(changes[0]["settle_ms"], 50.0)
        # The distance just after the change belongs to the fast interval.
        self.assertGreater(changes[0]["l2p_signed_gap_px"]["n"], 2)
        self.assertAlmostEqual(changes[0]["l2p_signed_gap_px"]["p50"], 150.0, delta=2.0)
        self.assertAlmostEqual(changes[0]["l2p_signed_gap_ms"]["p50"], 50.0, delta=1.0)
        self.assertAlmostEqual(changes[0]["l2p_speed_change_overshoot_px"], 0.0)


class DisplayGapTest(unittest.TestCase):
    """Pen tip to displayed line end distance from synthetic frames and input.

    A constant 0.5 px/ms stroke shown 50 ms late leaves the line end 25 px
    behind the pen tip (50 ms of travel). The capture analysis and analyze.py
    both report that known distance, in pixels and in milliseconds.
    """

    def test_a_known_distance_appears_in_both_analyzers(self):
        with tempfile.TemporaryDirectory() as directory:
            simulate(directory, 50_000_000)
            result = capture_analyze.analyze_run(directory)
            # analyze.py needs the probe clock to read the time_ns injection.
            write_probe(directory, [4_170_000] * 10)
            run_result = load("analyze").Run(directory).analyze()
        for entry in (result, run_result):
            self.assertAlmostEqual(entry["l2p.signed_gap_px"]["p50"], 25.0, delta=0.5)
            self.assertAlmostEqual(entry["l2p.signed_gap_px"]["p95"], 25.5, delta=0.5)
            self.assertAlmostEqual(entry["l2p.signed_gap_ms"]["p50"], 50.0, delta=0.5)
            self.assertEqual(entry["l2p.overshoot_px"]["p50"], 0.0)
        group = result["l2p.speed_groups"][0]
        self.assertAlmostEqual(group["speed_px_ms"], 0.5, delta=0.05)
        self.assertAlmostEqual(group["l2p_signed_gap_px"]["p50"], 25.0, delta=0.5)
        self.assertAlmostEqual(group["l2p_signed_gap_ms"]["p50"], 50.0, delta=0.5)


class CollapsedIntervalTest(unittest.TestCase):
    """A short injected interval does not become a speed of its own.

    The injector can send two samples 0.2 ms apart when it catches up after a
    scheduling delay while the positions still advance one step. The 2026-11-11
    08:47 run showed one ink frame at 18.14 px/ms in a 0.9 px/ms trajectory
    for that reason. The speed then comes from the nearest normal pair, so the
    frame stays in the trajectory's speed group and the milliseconds distance
    keeps the same divisor as the rest of the line.
    """

    def test_a_collapsed_interval_stays_in_the_trajectory_speed_group(self):
        with tempfile.TemporaryDirectory() as directory:
            simulate(directory, 50_000_000)
            path = os.path.join(directory, "inject.csv")
            with open(path, newline="") as handle:
                rows = list(csv.DictReader(handle))
                fields = list(rows[0].keys())
            target = None
            for index in range(20, len(rows) - 20):
                row, previous = rows[index], rows[index - 1]
                if (row["phase"].startswith("move") and row["pressed"] == "1"
                        and previous["phase"].startswith("move") and previous["pressed"] == "1"
                        and row["band"] == previous["band"]):
                    target = index
                    break
            self.assertIsNotNone(target)
            rows[target]["time_ns"] = str(int(rows[target - 1]["time_ns"]) + 200_000)
            with open(path, "w", newline="") as handle:
                writer = csv.DictWriter(handle, fieldnames=fields)
                writer.writeheader()
                writer.writerows(rows)
            result = capture_analyze.analyze_run(directory)
        speeds = [group["speed_px_ms"] for group in result["ink.speed_groups"]]
        self.assertEqual(len(speeds), 1, speeds)
        self.assertAlmostEqual(speeds[0], 0.5, delta=0.1)
        for group in result["l2p.speed_groups"]:
            self.assertLess(group["speed_px_ms"], 1.0)
            self.assertAlmostEqual(group["l2p_signed_gap_ms"]["p50"], 50.0, delta=1.0)


class DenseGapColumnTest(unittest.TestCase):
    def test_read_capture_reads_dense_gap_and_accepts_rows_without_it(self):
        rows = [
            (100, 1, "ink", 10, 20, 10, 20, 5, 6, "0"),
            (200, 2, "ink", 10, 20, 10, 20, 5, 6, "7"),
            (300, 3, "ink", 10, 20, 10, 20, 5, 6, ""),
        ]
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "capture.csv")
            write_csv(path, CAPTURE_FIELDS, rows)
            frames = capture_analyze.read_capture(path)
        self.assertEqual(frames[100]["ink"]["dense_gap"], 0)
        self.assertEqual(frames[200]["ink"]["dense_gap"], 7)
        self.assertIsNone(frames[300]["ink"]["dense_gap"])

        old = [(400, 4, "ink", 10, 20, 10, 20, 5, 6),
               (500, 5, "ink", 10, 20, 10, 20, 5, 6)]
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "capture.csv")
            write_csv(path, CAPTURE_FIELDS[:9], old)
            frames = capture_analyze.read_capture(path)
        self.assertIsNone(frames[400]["ink"]["dense_gap"])
        self.assertIsNone(frames[500]["ink"]["dense_gap"])

    def test_frame_samples_have_twelve_fields_and_keep_the_existing_values(self):
        with tempfile.TemporaryDirectory() as directory:
            simulate(directory, 50_000_000)
            _, _, _, samples = capture_analyze.frame_samples(directory)
            result = capture_analyze.analyze_run(directory)
        self.assertTrue(samples)
        for entry in samples:
            self.assertEqual(len(entry), 12)
        ink = [entry for entry in samples if entry[0] == "ink"]
        self.assertTrue(ink)
        for entry in ink:
            self.assertIsNone(entry[8])  # simulate() writes the old 9 columns
            self.assertIsInstance(entry[9], int)
            self.assertIn(entry[10], (1, -1))
            self.assertIsNotNone(entry[11])
        self.assertAlmostEqual(result["l2p.signed_gap_px"]["p50"], 25.0, delta=0.5)
        self.assertAlmostEqual(result["l2p.signed_gap_ms"]["p50"], 50.0, delta=0.5)


class CaptureExcludeTest(unittest.TestCase):
    """Screen rectangles whose pixels stay out of the detection and the calibration.

    simulate() writes the band's y span with every detection, so a rectangle
    can name the pixels of one band. The trajectory in RECT=(100, 100, 1000,
    600) (x, y, width, height) has its hover band at y 136..244, stroke0 at
    256..364 and stroke1 at 556..664.
    """

    def test_without_a_rectangle_every_value_is_unchanged(self):
        with tempfile.TemporaryDirectory() as directory:
            simulate(directory, 50_000_000)
            plain = capture_analyze.analyze_run(directory)
            empty = capture_analyze.analyze_run(directory, ())
        self.assertEqual(plain, empty)
        self.assertNotIn("capture_exclude", plain)

    def test_a_rectangle_that_meets_no_detection_changes_nothing(self):
        with tempfile.TemporaryDirectory() as directory:
            simulate(directory, 50_000_000)
            plain = capture_analyze.analyze_run(directory)
            far = capture_analyze.analyze_run(directory, [(5000, 5000, 5100, 5100)])
            result = capture_analyze.excluded_detections(directory, [(5000, 5000, 5100, 5100)])
        self.assertEqual(far.pop("capture_exclude")["detections"], result)
        self.assertEqual(plain, far)
        self.assertEqual(result["ink"]["dropped"], 0)
        self.assertGreater(result["ink"]["total"], 0)

    def test_a_rectangle_over_a_band_drops_that_bands_detections(self):
        with tempfile.TemporaryDirectory() as directory:
            simulate(directory, 50_000_000)
            plain = capture_analyze.analyze_run(directory)
            rect = (100, 256, 1000, 364)  # the stroke0 band, all x
            result = capture_analyze.analyze_run(directory, [rect])
            counts = capture_analyze.excluded_detections(directory, [rect])
        self.assertGreater(counts["ink"]["dropped"], 0)
        self.assertEqual(counts["hover"]["dropped"], 0)
        self.assertGreater(counts["ink"]["total"], counts["ink"]["dropped"])
        # stroke0 no longer sets the ink calibration; stroke1 still does.
        self.assertLess(result["calibration"]["ink"]["n"], plain["calibration"]["ink"]["n"])
        self.assertGreater(result["calibration"]["ink"]["n"], 0)
        self.assertEqual(result["capture_exclude"]["rects"], [list(rect)])

    def test_a_band_keeps_the_ink_outside_the_rectangle(self):
        with tempfile.TemporaryDirectory() as directory:
            simulate(directory, 50_000_000)
            plain = capture_analyze.analyze_run(directory)
            rect = (500, 256, 600, 364)  # the middle of the stroke0 band
            result = capture_analyze.analyze_run(directory, [rect])
        plain_band = plain["ink_coverage"]["stroke0"]
        band = result["ink_coverage"]["stroke0"]
        self.assertEqual(band["seen_px"], plain_band["seen_px"] - 100)
        self.assertLess(band["ratio"], plain_band["ratio"])
        self.assertGreater(band["ratio"], capture_analyze.INK_MISSING_RATIO)
        self.assertFalse(band["excluded"])
        self.assertNotIn("stroke0", result["ink_missing"])
        self.assertEqual(result["ink_excluded"], [])

    def test_a_band_fully_inside_a_rectangle_is_not_missing(self):
        with tempfile.TemporaryDirectory() as directory:
            simulate(directory, 50_000_000)
            rect = (0, 256, 2000, 364)  # all of the stroke0 band
            result = capture_analyze.analyze_run(directory, [rect])
        self.assertTrue(result["ink_coverage"]["stroke0"]["excluded"])
        self.assertEqual(result["ink_excluded"], ["stroke0"])
        self.assertNotIn("stroke0", result["ink_missing"])
        self.assertIsNone(result["excluded"])

    def test_the_cli_takes_repeated_rectangles(self):
        with tempfile.TemporaryDirectory() as directory:
            simulate(directory, 50_000_000)
            path = os.path.join(directory, "result.json")
            with contextlib.redirect_stdout(io.StringIO()):
                capture_analyze.main(["--json", path, "--exclude", "100,256,1000,364",
                                      "--exclude", "100,136,1000,244", directory])
            with open(path) as handle:
                result = json.load(handle)["runs"][os.path.basename(directory)]
        self.assertEqual(result["capture_exclude"]["rects"],
                         [[100, 256, 1000, 364], [100, 136, 1000, 244]])
        self.assertGreater(result["capture_exclude"]["detections"]["hover"]["dropped"], 0)

    def test_a_detection_whose_tip_lies_outside_the_rectangle_stays(self):
        # The band's dark pixels reach into the rectangle, but the analysis
        # reads the right edge of the dense columns, and that edge is to its
        # right. The panel hides the middle of the band only.
        rows = [
            (100, 110, "stroke0", 0, 500, 200, 500, 256, 364, ""),
            (100, 110, "hover", 335, 365, "", "", 136, 244, ""),
        ]
        rect = (300, 256, 500, 364)
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "capture.csv")
            write_csv(path, CAPTURE_FIELDS, rows)
            frames = capture_analyze.read_capture(path, [rect])
            counts = capture_analyze.excluded_detections(directory, [rect])
        self.assertIn("stroke0", frames[100])
        # The hover row's centre is inside the x range, and its rows are above
        # the rectangle, so its tip cannot be inside it either.
        self.assertIn("hover", frames[100])
        self.assertEqual(counts["ink"], {"dropped": 0, "total": 1})
        self.assertEqual(counts["hover"], {"dropped": 0, "total": 1})

    def test_a_detection_whose_tip_lies_inside_the_rectangle_is_dropped(self):
        rows = [(100, 110, "stroke0", 0, 500, 300, 350, 256, 364, "")]
        rect = (300, 256, 500, 364)
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "capture.csv")
            write_csv(path, CAPTURE_FIELDS, rows)
            frames = capture_analyze.read_capture(path, [rect])
            counts = capture_analyze.excluded_detections(directory, [rect])
        self.assertEqual(frames, {})
        self.assertEqual(counts["ink"], {"dropped": 1, "total": 1})


class PredictionMetricTest(unittest.TestCase):
    def test_hole_px_is_the_dense_gap_distribution(self):
        samples = [sample(frame_ns=(i + 1) * 10, dense_gap=gap, line_end=100.0 + 10 * i)
                   for i, gap in enumerate((0, 0, 30))]
        result = capture_analyze.l2p_summary(samples)
        self.assertEqual(result["l2p.hole_px"]["n"], 3)
        self.assertEqual(result["l2p.hole_px"]["p50"], 0)
        self.assertEqual(result["l2p.hole_px"]["p95"], 30)

    def test_retract_px_is_the_backward_movement_of_the_line_end(self):
        forward = [sample(frame_ns=(i + 1) * 100, line_end=x)
                   for i, x in enumerate((100.0, 110.0, 105.0, 120.0))]
        result = capture_analyze.l2p_summary(forward)
        self.assertEqual(result["l2p.retract_px"]["n"], 3)
        self.assertEqual(result["l2p.retract_px"]["p50"], 0)
        self.assertEqual(result["l2p.retract_px"]["p95"], 5)

        backward = [sample(frame_ns=(i + 1) * 100, direction=-1, line_end=x)
                    for i, x in enumerate((200.0, 190.0, 195.0, 180.0))]
        result = capture_analyze.l2p_summary(backward)
        self.assertEqual(result["l2p.retract_px"]["n"], 3)
        self.assertEqual(result["l2p.retract_px"]["p50"], 0)
        self.assertEqual(result["l2p.retract_px"]["p95"], 5)

    def test_overshoot_is_measured_for_frames_ahead_of_the_pen_tip(self):
        with tempfile.TemporaryDirectory() as directory:
            write_ahead_run(directory)
            result = capture_analyze.analyze_run(directory)
        self.assertEqual(result["l2p.overshoot_px"]["n"], 5)
        self.assertAlmostEqual(result["l2p.overshoot_px"]["p50"], 50.5, delta=0.6)
        self.assertEqual(result["l2p.residual_px"]["p50"], 0.0)
        self.assertLess(result["l2p.signed_gap_px"]["p50"], -50.0)

    def test_settle_ms_waits_for_the_line_end_to_be_within_one_pixel(self):
        with tempfile.TemporaryDirectory() as directory:
            write_settle_run(directory, (230, 223, 220))
            result = capture_analyze.analyze_run(directory)
        self.assertEqual(result["l2p.settle_ms"]["n"], 1)
        self.assertEqual(result["l2p.settle_ms"]["p50"], 12.0)
        self.assertEqual(result["l2p.stop_overshoot_px"]["n"], 1)
        self.assertAlmostEqual(result["l2p.stop_overshoot_px"]["p50"], 10.5, delta=0.1)

    def test_settle_ms_is_the_first_qualifying_frame(self):
        with tempfile.TemporaryDirectory() as directory:
            write_settle_run(directory, (220, 223, 230))
            result = capture_analyze.analyze_run(directory)
        self.assertEqual(result["l2p.settle_ms"]["p50"], 4.0)

    def test_a_pass_that_does_not_settle_within_100_ms_is_not_counted(self):
        with tempfile.TemporaryDirectory() as directory:
            write_settle_run(directory, (260, 260, 260))
            result = capture_analyze.analyze_run(directory)
        self.assertNotIn("l2p.settle_ms", result)

    def test_an_old_capture_without_dense_gap_has_no_hole_px(self):
        with tempfile.TemporaryDirectory() as directory:
            simulate(directory, 50_000_000)
            result = capture_analyze.analyze_run(directory)
        self.assertNotIn("l2p.hole_px", result)
        self.assertIn("l2p.signed_gap_px", result)


def write_prediction_probe(directory):
    """prediction_update and prediction_clear rows on the 10 MHz probe clock."""
    with open(os.path.join(directory, "probe.csv"), "w") as handle:
        handle.write("# frequency=10000000\n")
        handle.write("time,event,x,y,extra,thread\n")
        handle.write("1000000000,prediction_update,0.00,0.00,0,1\n")
        handle.write("1000200000,prediction_clear,0.00,0.00,1,1\n")
        handle.write("1000500000,prediction_update,0.00,0.00,0,1\n")
        handle.write("1000580000,prediction_clear,0.00,0.00,4,1\n")


STOP_FRAME_NS = 4_000_000


def write_stop_run(directory, aheads, dwell_x=0.0):
    """One ink pass that stops, with the given line-end overshoots after T_end.

    The injection runs from x=0 to x=200 at 2.0 px/ms. The dwell pointer sits
    at dwell_x and at 200 + dwell_x, so the ink's calibration offset is
    20 - dwell_x px and a frame's displayed line end is 200 + 20 - dwell_x +
    ahead. The frames after T_end come every STOP_FRAME_NS.
    """
    count, step_px, interval_ns = 101, 2.0, 1_000_000
    first_ns = 1_100_000_000
    t_end = first_ns + (count - 1) * interval_ns
    last_x = (count - 1) * step_px
    offset = 20.0 - dwell_x
    inject = [
        (1_000_000_000, "dwell", "stroke0", dwell_x, 300.0, 1),
        (1_010_000_000, "dwell", "stroke0", dwell_x, 300.0, 1),
    ]
    inject += [(first_ns + i * interval_ns, "move", "stroke0", i * step_px, 300.0, 1)
               for i in range(count)]
    inject.append((1_500_000_000, "dwell", "stroke0", last_x + dwell_x, 300.0, 1))
    write_csv(os.path.join(directory, "inject.csv"),
              ["time_ns", "phase", "band", "x", "y", "pressed"], inject)
    rows = [(1_000_000_000, 1_000_000_000, "stroke0", 0, 20, 0, 20, 310, 320, "")]
    rows += [(t_end + (i + 1) * STOP_FRAME_NS, t_end, "stroke0", 0,
              int(round(last_x + offset + ahead)), max(0, int(round(last_x + offset + ahead)) - 40),
              int(round(last_x + offset + ahead)), 310, 320, "")
             for i, ahead in enumerate(aheads)]
    rows.append((1_500_000_000, 1_500_000_000, "stroke0", 0, 220, 180, 220, 310, 320, ""))
    write_csv(os.path.join(directory, "capture.csv"), CAPTURE_FIELDS, rows)


class StopMetricTest(unittest.TestCase):
    """The metrics of the frames after the last injection of an ink pass."""

    def test_the_line_end_retracts_after_its_peak(self):
        with tempfile.TemporaryDirectory() as directory:
            write_stop_run(directory, (10.5, 3.5, 0.5, 0.5), dwell_x=0.5)
            result = capture_analyze.analyze_run(directory)
        self.assertEqual(result["l2p.stop_retract_px"]["n"], 1)
        self.assertAlmostEqual(result["l2p.stop_retract_px"]["p50"], 7.0, delta=0.01)
        self.assertEqual(result["l2p.stop_settle_ms"]["n"], 1)
        self.assertAlmostEqual(result["l2p.stop_settle_ms"]["p50"], 3 * STOP_FRAME_NS / 1e6, delta=0.01)

    def test_the_overshoot_is_the_peak_over_the_end_speed(self):
        with tempfile.TemporaryDirectory() as directory:
            write_stop_run(directory, (10.0, 0.0))
            result = capture_analyze.analyze_run(directory)
        self.assertAlmostEqual(result["l2p.stop_overshoot_ms"]["p50"], 5.0, delta=0.01)
        self.assertAlmostEqual(result["l2p.pass_speed_px_ms"]["p50"], 2.0, delta=0.01)

    def test_a_pass_that_stays_ahead_is_counted_as_unsettled(self):
        with tempfile.TemporaryDirectory() as directory:
            write_stop_run(directory, (10.0, 5.0, 5.0))
            result = capture_analyze.analyze_run(directory)
        self.assertEqual(result["l2p.stop_unsettled"], {"n": 1, "of": 1})
        self.assertNotIn("l2p.stop_settle_ms", result)

    def test_stale_predictions_and_clear_reasons_come_from_the_probe(self):
        with tempfile.TemporaryDirectory() as directory:
            write_stop_run(directory, (10.0, 0.0))
            write_prediction_probe(directory)
            result = capture_analyze.analyze_run(directory)
        self.assertEqual(result["l2p.stale_prediction_ms"]["n"], 2)
        self.assertAlmostEqual(result["l2p.stale_prediction_ms"]["p50"], 14.0, delta=0.01)
        self.assertEqual(result["l2p.prediction_clear_reason"], {"1": 1, "4": 1})

    def test_a_run_without_probe_has_no_probe_keys(self):
        with tempfile.TemporaryDirectory() as directory:
            write_stop_run(directory, (10.0, 0.0))
            result = capture_analyze.analyze_run(directory)
        self.assertNotIn("l2p.stale_prediction_ms", result)
        self.assertNotIn("l2p.prediction_clear_reason", result)


class PresentationCheckTest(unittest.TestCase):
    def test_check_reads_the_capture_frames_and_reports_the_presented_delay(self):
        # presentation_check consumes capture_analyze.frame_samples, whose
        # tuple gained the pointer speed. A simulated run with a reference
        # log keeps that contract observable.
        with tempfile.TemporaryDirectory() as directory:
            simulate(directory, 30_000_000)
            injected = capture_analyze.read_inject(os.path.join(directory, "inject.csv"))
            with open(os.path.join(directory, "reference.log"), "w") as handle:
                for index, (time_ns, *_rest) in enumerate(injected, start=1):
                    shown = time_ns + 12_000_000
                    handle.write("input,%d,0,0\n" % time_ns)
                    handle.write("commit,%d,%d,%d\n" % (time_ns, index, time_ns))
                    handle.write("presented,%d,%d,16666667,7\n" % (index, shown))
            output = io.StringIO()
            with contextlib.redirect_stdout(output):
                presentation_check.check(directory)
        text = output.getvalue()
        self.assertIn("presented=", text)
        self.assertRegex(text, r"inject_to_presented\s+p05=.*p50=\s*12\.0")


def narrow_stroke_widths(directory, width):
    """Rewrite the captured stroke bands so each spans only width pixels."""
    path = os.path.join(directory, "capture.csv")
    with open(path) as handle:
        reader = csv.DictReader(handle)
        fields = reader.fieldnames
        rows = list(reader)
    for row in rows:
        if row["xmin"] != "" and row["band"].startswith("stroke"):
            row["xmin"] = "0"
            row["xmax"] = str(width - 1)
            row["dense_xmax"] = "0"
    write_csv(path, fields, [[row[field] for field in fields] for row in rows])


class InkCoverageTest(unittest.TestCase):
    def test_a_captured_stroke_keeps_the_run(self):
        with tempfile.TemporaryDirectory() as directory:
            simulate(directory, 50_000_000)
            result = capture_analyze.analyze_run(directory)
        self.assertTrue(result["ink_coverage"])
        self.assertEqual(result["ink_missing"], [])
        self.assertIsNone(result["excluded"])

    def test_an_outline_only_capture_is_marked_and_excluded(self):
        with tempfile.TemporaryDirectory() as directory:
            simulate(directory, 50_000_000)
            narrow_stroke_widths(directory, 30)
            result = capture_analyze.analyze_run(directory)
        self.assertIn("stroke0", result["ink_missing"])
        self.assertLess(result["ink_coverage"]["stroke0"]["ratio"], 0.5)
        self.assertEqual(result["excluded"],
                         "ink missing in " + ", ".join(result["ink_missing"]))


class InkCalibrationTest(unittest.TestCase):
    def test_agreeing_dwells_keep_the_run(self):
        with tempfile.TemporaryDirectory() as directory:
            simulate(directory, 50_000_000)
            result = capture_analyze.analyze_run(directory)
        self.assertFalse(result["ink_calibration_disagrees"])
        self.assertIsNone(result["excluded"])
        self.assertEqual(result["calibration"]["ink"]["skipped_dwells"], 0)
        self.assertGreater(result["calibration"]["ink"]["n"], 0)

    def test_a_line_end_left_ahead_of_the_still_pen_excludes_the_run(self):
        # A predicted segment left on screen while the pen is still puts the
        # line end of that dwell ahead of the pen (Windows, 2026-12-02).
        original = capture_analyze.dwell_offsets
        shifted = []

        def one_dwell_ahead(pass_, frames, frame_times):
            offsets, skipped = original(pass_, frames, frame_times)
            if pass_.kind == "ink" and offsets and not shifted:
                shifted.append(True)
                offsets[0] += 50
            return offsets, skipped

        with tempfile.TemporaryDirectory() as directory:
            simulate(directory, 50_000_000)
            with mock.patch.object(capture_analyze, "dwell_offsets", one_dwell_ahead):
                result = capture_analyze.analyze_run(directory)
        self.assertTrue(result["ink_calibration_disagrees"])
        self.assertEqual(result["excluded"], "ink dwell offsets disagree by 50 px")


INK_DELAY_NS = 6_000_000
INK_SHIFT_PX = 20.0


def write_ink_input_run(directory, per_input, last_frame_ns=None):
    """One pressed stroke whose display lags the input by 6 ms.

    The displayed line end is 20 px ahead of the injected x, so every dwell
    gives the same calibration offset. With per_input the capture holds one
    frame per injected sample, at the injection plus the delay. Otherwise the
    capture frames come every 10 ms and show the newest sample that is at
    least the delay old.
    """
    band = "stroke0"
    inject = [(980_000_000, "dwell", 0.0), (990_000_000, "dwell", 0.0)]
    inject += [(1_000_000_000 + 4_000_000 * i, "move", 10.0 * (i + 1)) for i in range(10)]
    inject += [(1_040_000_000, "dwell", 100.0), (1_050_000_000, "dwell", 100.0)]
    rows = [(t, phase, band, x, 300.0, 1) for t, phase, x in inject]
    write_csv(os.path.join(directory, "inject.csv"),
              ["time_ns", "phase", "band", "x", "y", "pressed"], rows)

    shown = []
    if per_input:
        shown = [(t + INK_DELAY_NS, x) for t, _phase, x in inject]
    else:
        frame = 900_000_000
        while frame <= 1_100_000_000:
            newest = [entry for entry in inject if entry[0] <= frame - INK_DELAY_NS]
            if newest:
                shown.append((frame, newest[-1][2]))
            frame += 10_000_000
    if last_frame_ns is not None:
        shown = [entry for entry in shown if entry[0] <= last_frame_ns]
    captured = []
    for frame_ns, x in shown:
        dense = int(round(x + INK_SHIFT_PX))
        captured.append((frame_ns, frame_ns + 1_000_000, band, 0, dense + 200,
                         dense - 200, dense, "", ""))
    write_csv(os.path.join(directory, "capture.csv"), CAPTURE_FIELDS, captured)


class DwellIntervalTest(unittest.TestCase):
    """The calibration reads only frames delivered inside a still dwell."""

    BAND = "stroke0"

    def pass_(self):
        before = [(1_000_000_000, "dwell", self.BAND, 100.0, 300.0, True),
                  (1_010_000_000, "dwell", self.BAND, 100.0, 300.0, True)]
        move = [(1_020_000_000, "move", self.BAND, 150.0, 300.0, True)]
        after = [(1_100_000_000, "dwell", self.BAND, 200.0, 300.0, True),
                 (1_110_000_000, "dwell", self.BAND, 200.0, 300.0, True)]
        return capture_analyze.Pass(self.BAND, "ink", before, move, after)

    @staticmethod
    def detection(dense_xmax):
        return {"xmin": 0, "xmax": dense_xmax, "dense_xmax": dense_xmax,
                "dense_gap": None, "arrival": 0, "ymin": 256, "ymax": 364}

    def test_a_frame_before_the_dwell_gives_no_offset(self):
        # A frame from the middle of the move would pair the moving line end
        # with the still pointer position.
        frames = {1_050_000_000: {self.BAND: self.detection(115)}}
        offsets, skipped = capture_analyze.dwell_offsets(
            self.pass_(), frames, sorted(frames))
        self.assertEqual(offsets, [])
        self.assertEqual(skipped, 2)

    def test_a_frame_inside_the_dwell_gives_the_offset(self):
        frames = {1_105_000_000: {self.BAND: self.detection(215)}}
        offsets, skipped = capture_analyze.dwell_offsets(
            self.pass_(), frames, sorted(frames))
        self.assertEqual(offsets, [15.0])
        self.assertEqual(skipped, 1)

    def test_a_dwell_ends_with_its_last_frame(self):
        # The last frame of the dwell shows the outline only, so the dwell has
        # no ink to calibrate with; an earlier frame of the same dwell that
        # still showed the moving line end does not stand in for it.
        frames = {1_101_000_000: {self.BAND: self.detection(215)},
                  1_105_000_000: {self.BAND: self.detection(None)}}
        offsets, skipped = capture_analyze.dwell_offsets(
            self.pass_(), frames, sorted(frames))
        self.assertEqual(offsets, [])
        self.assertEqual(skipped, 2)

    def test_the_calibration_counts_the_skipped_dwells(self):
        with tempfile.TemporaryDirectory() as directory:
            write_ink_input_run(directory, per_input=False, last_frame_ns=1_039_000_000)
            result = capture_analyze.analyze_run(directory)
        self.assertEqual(result["calibration"]["ink"]["skipped_dwells"], 1)
        self.assertGreater(result["calibration"]["ink"]["n"], 0)


class AllInkInputTest(unittest.TestCase):
    def test_a_once_per_frame_display_counts_every_input(self):
        with tempfile.TemporaryDirectory() as directory:
            write_ink_input_run(directory, per_input=False)
            result = capture_analyze.analyze_run(directory)
        stat = result["ink.all_input_to_capture"]
        self.assertEqual(stat["n"], 10)
        self.assertEqual(stat["unmatched"], 0)
        self.assertGreaterEqual(stat["p50"], 6.0)
        self.assertLessEqual(stat["p95"], 14.5)
        self.assertGreater(stat["n"], result["ink.input_to_capture"]["n"])

    def test_a_display_for_every_input_counts_the_same_wait(self):
        with tempfile.TemporaryDirectory() as directory:
            write_ink_input_run(directory, per_input=True)
            result = capture_analyze.analyze_run(directory)
        stat = result["ink.all_input_to_capture"]
        self.assertEqual(stat["n"], 10)
        self.assertEqual(stat["unmatched"], 0)
        self.assertAlmostEqual(stat["p50"], INK_DELAY_NS / 1e6, places=6)
        self.assertAlmostEqual(stat["p95"], INK_DELAY_NS / 1e6, places=6)
        self.assertAlmostEqual(stat["p99"], INK_DELAY_NS / 1e6, places=6)

    def test_points_that_are_never_displayed_are_counted_as_unmatched(self):
        with tempfile.TemporaryDirectory() as directory:
            write_ink_input_run(directory, per_input=False, last_frame_ns=1_020_000_000)
            result = capture_analyze.analyze_run(directory)
        stat = result["ink.all_input_to_capture"]
        self.assertEqual(stat["n"] + stat["unmatched"], 10)
        # The frames stop before the closing dwell, so the offset comes from
        # the opening dwell alone and the last captured frames fall short of
        # six injected positions.
        self.assertEqual(stat["unmatched"], 6)

    def test_each_record_carries_the_frame_that_first_shows_the_input(self):
        with tempfile.TemporaryDirectory() as directory:
            write_ink_input_run(directory, per_input=True)
            records, unmatched = capture_analyze.all_input_records(directory)
        self.assertEqual(unmatched, 0)
        self.assertEqual(len(records), 10)
        for value, frame_ns in records:
            self.assertAlmostEqual(value, INK_DELAY_NS / 1e6, places=6)
            self.assertEqual((frame_ns - INK_DELAY_NS) % 4_000_000, 0)


class CaptureDropTest(unittest.TestCase):
    def test_frames_after_a_long_interval_are_marked(self):
        with tempfile.TemporaryDirectory() as directory:
            capture = os.path.join(directory, "capture")
            os.makedirs(capture)
            start = 1_000_000_000
            times = [start,
                     start + 16_674_000,
                     start + 16_674_000 + 16_674_000,
                     start + 33_348_000 + 25_012_000,
                     start + 33_348_000 + 25_012_000 + 16_674_000]
            with open(os.path.join(capture, "frames.csv"), "w",
                      encoding="utf-8") as handle:
                handle.write("frame_ns,arrival_ns,width,height,luma\n")
                for time in times + [times[2]]:
                    handle.write("%d,0,1,1,255.0\n" % time)
            marked = capture_analyze.capture_drop_frames(directory, 25_011_000)
            self.assertEqual(marked, {times[3]})
            self.assertEqual(capture_analyze.capture_frame_times(directory), times)

    def test_an_interval_at_the_threshold_is_not_marked(self):
        with tempfile.TemporaryDirectory() as directory:
            capture = os.path.join(directory, "capture")
            os.makedirs(capture)
            start = 1_000_000_000
            times = [start, start + 25_011_000]
            with open(os.path.join(capture, "frames.csv"), "w",
                      encoding="utf-8") as handle:
                handle.write("frame_ns,arrival_ns,width,height,luma\n")
                for time in times:
                    handle.write("%d,0,1,1,255.0\n" % time)
            self.assertEqual(capture_analyze.capture_drop_frames(
                directory, 25_011_000), set())


if __name__ == "__main__":
    unittest.main()
