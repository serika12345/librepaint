#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Unit tests for scripts/perf/android-predict/frontbuf_analyze.py."""

import contextlib
import io
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ANDROID_PREDICT = os.path.normpath(os.path.join(HERE, "..", "perf", "android-predict"))
sys.path.insert(0, ANDROID_PREDICT)
import frontbuf_analyze  # noqa: E402

MS = 1_000_000


def write_run(directory, rows, logcat=""):
    os.makedirs(directory, exist_ok=True)
    with open(os.path.join(directory, "latency.csv"), "w", encoding="utf-8") as handle:
        handle.write("# frequency=1000000000\n")
        handle.write("time,event,x,y,extra,thread\n")
        for row in rows:
            handle.write("%d,%s,%.2f,%.2f,%d,1\n" % row)
    if logcat:
        with open(os.path.join(directory, "logcat.txt"), "w", encoding="utf-8") as handle:
            handle.write(logcat)


def frame_rows(first_ms, count, period_ms, lead_us=1000):
    """Pacer marks whose target vertical blanks form a frame grid."""
    rows = []
    for index in range(count):
        start = first_ms + index * period_ms
        # pacer_arm: y = microseconds from the mark to the target blank.
        rows.append((start * MS, "pacer_arm", 0, lead_us, 0))
    return rows


def events_from_rows(rows):
    events = {}
    for row in rows:
        events.setdefault(row[1], []).append((row[0], row[2], row[3], row[4]))
    for series in events.values():
        series.sort()
    return events


class FrontbufAnalyzeTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()

    def tearDown(self):
        self.temp.cleanup()

    def test_estimatesTheFirstScanoutAfterTheWrite(self):
        # One full scan from the top: the row at 25 % leaves at frame + 2.5 ms.
        self.assertEqual(
            frontbuf_analyze.estimate_display_time_ns(
                12 * MS, 0.25, 1 * MS, 10 * MS),
            int(13.5 * MS))
        # A write exactly at the row's scanout keeps the same frame.
        self.assertEqual(
            frontbuf_analyze.estimate_display_time_ns(
                3.5 * MS, 0.25, 1 * MS, 10 * MS),
            int(3.5 * MS))
        # A write after this row advanced past it waits for the next frame.
        self.assertEqual(
            frontbuf_analyze.estimate_display_time_ns(
                3.6 * MS, 0.25, 1 * MS, 10 * MS),
            int(13.5 * MS))

    def test_estimateNeedsAPeriod(self):
        self.assertIsNone(
            frontbuf_analyze.estimate_display_time_ns(12 * MS, 0.25, 1 * MS, 0))

    def test_periodComesFromThePlausibleFrameGaps(self):
        vblank = [1 * MS, 11 * MS, 21 * MS, 21 * MS + 500 * MS, 531 * MS]
        # The 500 ms gap is a stopped pacer, not a frame period.
        self.assertEqual(frontbuf_analyze.display_period_ns(vblank), 10 * MS)
        self.assertEqual(frontbuf_analyze.display_period_ns([]), 0)

    def test_frameTimesComeFromBothPacerMarks(self):
        events = events_from_rows([
            (0, "pacer_arm", 0, 1000, 0),
            (10 * MS, "pacer_issue", 1000, 0, 0),
            (20 * MS, "pacer_arm", 0, 2000, 0),
        ])
        self.assertEqual(frontbuf_analyze.vblank_times(events),
                         [1 * MS, 11 * MS, 22 * MS])

    def test_inputSamplesUseTheKernelTimeOfTheNearestInput(self):
        events = events_from_rows(frame_rows(0, 6, 10) + [
            (9 * MS, "android_ink_input", 0, 0, 9 * MS),
            (20 * MS, "android_ink_input", 0, 0, 19 * MS),
            (12 * MS, "front_write_done", 100, 250, 0),
            (21 * MS, "front_write_begin", 100, 250, 0),
            (21 * MS, "front_write_done", 100, 250, 0),
            (1080, "android_egl_surface", 1080, 1000, 0),
        ])
        writes, displays, unmatched = frontbuf_analyze.input_and_display_samples(events)
        # input 9 ms -> write 12 ms, display 1 + 10 + 2.5 = 13.5 ms;
        # input 19 ms -> write 21 ms, display 1 + 20 + 2.5 = 23.5 ms.
        self.assertEqual(writes, [3.0, 2.0])
        self.assertEqual(displays, [4.5, 4.5])
        self.assertEqual(unmatched, 0)

    def test_aWriteBeforeTheInputMarkMatchesItToo(self):
        events = events_from_rows(frame_rows(0, 6, 10) + [
            (10 * MS, "front_write_done", 100, 250, 0),
            (11 * MS, "android_ink_input", 0, 0, 9 * MS),
            (1080, "android_egl_surface", 1080, 1000, 0),
        ])
        writes, displays, unmatched = frontbuf_analyze.input_and_display_samples(events)
        self.assertEqual(writes, [1.0])
        self.assertEqual(displays, [4.5])
        self.assertEqual(unmatched, 0)

    def test_aWriteWithoutAnInputIsCounted(self):
        events = events_from_rows(frame_rows(0, 6, 10) + [
            (12 * MS, "front_write_done", 100, 250, 0),
            (100 * MS, "android_ink_input", 0, 0, 90 * MS),
            (1080, "android_egl_surface", 1080, 1000, 0),
        ])
        writes, displays, unmatched = frontbuf_analyze.input_and_display_samples(events)
        self.assertEqual(writes, [])
        self.assertEqual(displays, [])
        self.assertEqual(unmatched, 1)

    def test_bufferHeightComesFromThePrototypeMark(self):
        events = events_from_rows([
            (0, "front_buffer_size", 1000, 500, 0),
            (0, "android_egl_surface", 1000, 1000, 0),
        ])
        self.assertEqual(frontbuf_analyze.front_buffer_height(events), 500)
        events = events_from_rows([(0, "android_egl_surface", 1000, 1000, 0)])
        self.assertEqual(frontbuf_analyze.front_buffer_height(events), 1000)
        self.assertEqual(frontbuf_analyze.front_buffer_height({}), 0)

    def test_reportsTheAllocationLineAndTheNormalInkPath(self):
        run_dir = os.path.join(self.temp.name, "run-01")
        rows = frame_rows(0, 6, 10) + [
            (11 * MS, "android_ink_input", 0, 0, 9 * MS),
            (12 * MS, "front_write_done", 100, 250, 0),
            (1080, "android_egl_surface", 1080, 1000, 0),
        ]
        logcat = ("I librepaint: Front buffer layer: alloc=ok usage=0x100000810 "
                  "api=34\n")
        write_run(run_dir, rows, logcat)

        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            self.assertEqual(frontbuf_analyze.main([run_dir]), 0)
        text = output.getvalue()
        self.assertIn("Front buffer layer: alloc=ok usage=0x100000810 api=34", text)
        self.assertIn("input to write:     p05=   3.0", text)
        self.assertIn("input to display:   p05=   4.5", text)
        self.assertIn("normal ink display: n=0", text)

    def test_poolsTheRuns(self):
        first = os.path.join(self.temp.name, "run-01")
        second = os.path.join(self.temp.name, "run-02")
        for run_dir in (first, second):
            write_run(run_dir, frame_rows(0, 6, 10) + [
                (11 * MS, "android_ink_input", 0, 0, 9 * MS),
                (12 * MS, "front_write_done", 100, 250, 0),
                (1080, "android_egl_surface", 1080, 1000, 0),
            ])
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            self.assertEqual(frontbuf_analyze.main([first, second]), 0)
        self.assertIn("== pooled 2 runs", output.getvalue())


if __name__ == "__main__":
    unittest.main()
