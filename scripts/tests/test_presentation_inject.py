# SPDX-License-Identifier: GPL-3.0-or-later
"""Contract of the LibrePaint ink matching in scripts/perf/pen-latency/presentation_inject.py.

The event time of stroke_dirty_issued counts from the stroke's start, which runs
several milliseconds after the press arrives. Counting it from the press
selected the injected row before the painted one and made the ink latency one
input interval longer (2026-12-02).
"""

import importlib.util
import os
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "scripts", "perf", "ui-check"))
SPEC = importlib.util.spec_from_file_location(
    "presentation_inject", os.path.join(ROOT, "scripts", "perf", "pen-latency", "presentation_inject.py"))
pi = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(pi)

MS = 1_000_000


class InkMatchTest(unittest.TestCase):
    def test_the_dirty_row_selects_the_move_handled_at_its_event_time(self):
        # Injected ink rows every 4 ms from 100 ms; each arrives 0.5 ms later.
        rows = [((100 + 4 * i) * MS, "ink", "ink0", 10.0 + i, 20.0, True) for i in range(6)]
        probe = [(105 * MS, "stroke_begin", 0.0, 0.0, 7)]
        probe += [(int((100.5 + 4 * i) * MS), "qt_tablet_move", 0.0, 0.0, 0) for i in range(6)]
        # The stroke paints the row injected at 112 ms (handled at 112.5 ms,
        # 7 ms after stroke_begin) when the next move arrives.
        probe += [(int(117 * MS), "stroke_dirty_issued", 13.0, 20.0, 7),
                  (int(118 * MS), "projection_update", 0.0, 0.0, 0)]
        probe.sort()
        shown = pi.ink_shown(rows, probe)
        self.assertEqual([(when, k) for when, k, _ in shown], [(118 * MS, 3)])

    def test_a_dirty_row_without_a_move_near_its_event_time_is_left_out(self):
        rows = [(100 * MS, "ink", "ink0", 10.0, 20.0, True)]
        probe = [(105 * MS, "stroke_begin", 0.0, 0.0, 7),
                 (int(100.5 * MS), "qt_tablet_move", 0.0, 0.0, 0),
                 (130 * MS, "stroke_dirty_issued", 10.0, 20.0, 20),
                 (131 * MS, "projection_update", 0.0, 0.0, 0)]
        probe.sort()
        self.assertEqual(pi.ink_shown(rows, probe), [])


if __name__ == "__main__":
    unittest.main()
