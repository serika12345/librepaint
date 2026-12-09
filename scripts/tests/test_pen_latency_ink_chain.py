#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Contract of the frame-pull chain analysis in ink_chain.py.

A small synthetic run fixes the arithmetic: the vertical-blank grid, the
pull that produces the first steady dirty, an unanswered pull, the captured
display of a frame, the hover span, and the stationary start of a stroke.
"""

import importlib.util
import os
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOLS = os.path.join(ROOT, "scripts", "perf", "pen-latency")
SPEC = importlib.util.spec_from_file_location("pen_latency_ink_chain",
                                              os.path.join(TOOLS, "ink_chain.py"))
ink_chain = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(ink_chain)

FREQUENCY = 10_000_000
PERIOD = 166_781
BEGIN = 5 * PERIOD + 3_000
TARGET1 = 8 * PERIOD
TARGET2 = TARGET1 + PERIOD
TARGET3 = TARGET2 + PERIOD


def ticks(nanoseconds):
    return nanoseconds * FREQUENCY // 1_000_000_000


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
        for frame in frames:
            handle.write("%d,0,stroke0,,,,,,\n" % (frame * 100))


def write_presents(path, presents):
    with open(path, "w", encoding="ascii") as handle:
        handle.write("TimeInQPC,MsUntilDisplayed,MsRenderPresentLatency,"
                     "PresentMode,MsGPUTime,MsGPUBusy,MsGPULatency,MsGPUWait\n")
        for present, until in presents:
            handle.write("%d,%s,2.00,Composed: Copy with GPU GDI,3.50,3.20,2.00,0.10\n"
                         % (present, until))


def write_inject(path, samples):
    with open(path, "w", encoding="ascii") as handle:
        handle.write("time_ns,phase,band,x,y,pressed\n")
        for time, phase, band, x, y, pressed in samples:
            handle.write("%d,%s,%s,%.2f,%.2f,%d\n"
                         % (time * 100, phase, band, x, y, pressed))


def synthetic_run(directory):
    rows = []
    for index in range(40):
        rows.append((index * PERIOD, "dwm_timing", 0.0, 0.0, index, 1))
        rows.append((index * PERIOD + 20_000, "pacer_arm", 0.0, 0.0, 0, 1))
    rows.append((BEGIN, "stroke_begin", 0.0, 0.0, 0, 1))
    rows.append((BEGIN + 1_000, "stroke_paint", 0.0, 0.0, 0, 1))
    rows.append((TARGET3, "stroke_paint", 0.0, 0.0, 0, 1))
    rows.append((BEGIN + 2_000, "stroke_dab", 0.0, 0.0, 0, 2))

    # The pull that produces the first steady dirty.
    pull1 = TARGET1 - 100_000
    dirty1 = pull1 + 1_400
    projection1 = dirty1 + 2_100
    issue1 = projection1 + 3_300
    begin1 = issue1 + 2_600
    end1 = begin1 + 3_800
    swap1 = end1 + 2_500
    rows.append((pull1, "pacer_pull", 10_000.0, 1_100.0, 1_200, 1))
    rows.append((dirty1, "stroke_dirty_issued", 0.0, 0.0, 0, 2))
    rows.append((dirty1 + 700, "canvas_cache_updated", 0.0, 0.0, 0, 2))
    rows.append((projection1 - 500, "projection_pickup", 0.0, 0.0, 0, 1))
    rows.append((projection1, "projection_update", 0.0, 0.0, 2, 1))
    # A second pickup between the two issued frames.
    rows.append((projection1 + 40_000, "projection_update", 0.0, 0.0, 2, 1))
    rows.append((projection1 + 40_100, "projection_pickup", 0.0, 0.0, 1, 1))
    rows.append((issue1, "pacer_issue",
                 float(TARGET1 - issue1) / 10.0, 0.0, 1, 1))
    rows.append((begin1, "paintgl_begin", 0.0, 0.0, 0, 1))
    rows.append((end1, "paintgl_end", 0.0, 0.0, 0, 1))
    rows.append((swap1, "frame_swapped", 0.0, 0.0, 0, 1))

    # A pull with no dirty before the next pull.
    pull2 = TARGET2 - 100_000
    rows.append((pull2, "pacer_pull", 10_000.0, 1_100.0, 1_200, 1))
    rows.append((pull2 + 500, "stroke_dab", 0.0, 0.0, 0, 2))

    # The next pull produces the last steady dirty.
    pull3 = TARGET3 - 100_000
    dirty3 = pull3 + 1_400
    projection3 = dirty3 + 2_100
    issue3 = projection3 + 3_300
    begin3 = issue3 + 2_600
    end3 = begin3 + 3_800
    swap3 = end3 + 2_500
    rows.append((pull3, "pacer_pull", 10_000.0, 1_100.0, 1_200, 1))
    rows.append((dirty3, "stroke_dirty_issued", 0.0, 0.0, 0, 2))
    rows.append((projection3, "projection_update", 0.0, 0.0, 0, 1))
    rows.append((issue3, "pacer_issue",
                 float(TARGET3 - issue3) / 10.0, 0.0, 1, 1))
    rows.append((begin3, "paintgl_begin", 0.0, 0.0, 0, 1))
    rows.append((end3, "paintgl_end", 0.0, 0.0, 0, 1))
    rows.append((swap3, "frame_swapped", 0.0, 0.0, 0, 1))

    # One hover frame after the last stroke point.
    hover_begin = 1_700_000
    hover_end = hover_begin + 3_000
    hover_swap = hover_end + 2_500
    rows.append((hover_begin, "paintgl_begin", 0.0, 0.0, 0, 1))
    rows.append((hover_end, "paintgl_end", 0.0, 0.0, 0, 1))
    rows.append((hover_swap, "frame_swapped", 0.0, 0.0, 0, 1))

    write_probe(os.path.join(directory, "probe.csv"), rows)
    write_capture(os.path.join(directory, "capture.csv"),
                  [TARGET1 + 17_500, TARGET3 + 17_500, hover_swap + 17_500])
    write_presents(os.path.join(directory, "presentmon.csv"),
                   [(swap1 - 600, "30.0"), (swap3 - 600, "30.0"),
                    (hover_swap - 600, "30.0")])
    write_inject(os.path.join(directory, "inject.csv"), [
        (BEGIN - 3_000, "dwell", "stroke0", 100.0, 100.0, 1),
        (BEGIN + 10_000, "dwell", "stroke0", 100.0, 100.0, 1),
        (BEGIN + 20_000, "move", "stroke0", 100.0, 100.0, 1),
    ])


class InkChainTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        synthetic_run(self.directory.name)
        self.run = ink_chain.analyze_run(self.directory.name)

    def tearDown(self):
        self.directory.cleanup()

    def test_vsync_grid(self):
        frequency, events = ink_chain.load_probe(
            os.path.join(self.directory.name, "probe.csv"))
        grid = ink_chain.fit_vsync_grid(events["dwm_timing"])
        self.assertEqual(frequency, FREQUENCY)
        self.assertAlmostEqual(grid[0], 0.0, places=3)
        self.assertAlmostEqual(grid[1], PERIOD, delta=1.0)

    def test_chain_links_and_display(self):
        chains = self.run["chains"]
        self.assertEqual(len(chains), 2)
        first = chains[0]
        self.assertAlmostEqual(first["pull_dirty"], 0.14, places=2)
        self.assertAlmostEqual(first["dirty_projection"], 0.21, places=2)
        self.assertAlmostEqual(first["issue_begin"], 0.26, places=2)
        self.assertEqual(first["display_index"], first["target_index"])
        self.assertFalse(first["late"])
        self.assertEqual(first["pickup_extra"], 0)
        self.assertAlmostEqual(first["pickup_lag"], 0.05, places=2)
        self.assertAlmostEqual(first["dirty_cache"], 0.07, places=2)
        self.assertAlmostEqual(first["cache_projection"], 0.14, places=2)
        self.assertFalse(first["update_after_target_issue"])
        second = chains[1]
        self.assertEqual(second["display_index"], second["target_index"])

    def test_uploads_per_issued_frame(self):
        self.assertEqual(self.run["issue_uploads"], [2])

    def test_unanswered_pull(self):
        self.assertEqual(len(self.run["unanswered"]), 1)
        counts, details = ink_chain.classify_unanswered(self.run)
        self.assertEqual(counts["no new dab since the last update"], 1)
        self.assertEqual(details[0]["new_dabs"], 0)

    def test_hover_and_start(self):
        self.assertEqual(len(self.run["hover"]), 1)
        self.assertAlmostEqual(self.run["hover"][0]["begin_end"], 0.30, places=2)
        start = self.run["starts"][0]
        self.assertTrue(start["stationary"])
        self.assertAlmostEqual(start["press"], 0.30, places=2)
        self.assertAlmostEqual(start["move"], 2.00, places=2)
        self.assertEqual(start["pulls"], 1)

    def test_present_difference_is_positive(self):
        self.assertEqual(len(self.run["present_difference_ms"]), 2)
        self.assertTrue(all(value > 0.0 for value in self.run["present_difference_ms"]))

    def test_present_gpu_completion(self):
        first = self.run["chains"][0]
        self.assertEqual(first["present_mode"], "Composed: Copy with GPU GDI")
        self.assertAlmostEqual(first["swap_gpu"], 1.94, places=2)
        self.assertAlmostEqual(first["gpu_target"], 6.49, places=2)
        self.assertAlmostEqual(first["swap_target"], 8.43, places=2)
        self.assertAlmostEqual(first["present_gpu_time"], 3.50, places=2)
        self.assertAlmostEqual(first["present_display_target"], 21.51, places=2)


if __name__ == "__main__":
    unittest.main()
