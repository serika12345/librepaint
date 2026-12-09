#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Unit tests for scripts/perf/android-predict/plan.py."""

import contextlib
import io
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ANDROID_PREDICT = os.path.normpath(os.path.join(HERE, "..", "perf", "android-predict"))
sys.path.insert(0, ANDROID_PREDICT)
import plan  # noqa: E402


class LatencyPlanTest(unittest.TestCase):
    def test_slot_count_keeps_one_warmup(self):
        self.assertEqual(plan.expected_slots("both", 10), 21)
        self.assertEqual(plan.expected_slots("on", 10), 11)
        self.assertEqual(plan.expected_slots("off", 10), 11)

    def test_measured_slots_alternate_off_and_on(self):
        assignments = [plan.slot_assignment(slot, "both")
                       for slot in range(1, 8)]
        self.assertEqual(assignments[0], ("on", 1, 1))
        self.assertEqual([entry[0] for entry in assignments[1:]],
                         ["off", "on", "off", "on", "off", "on"])
        self.assertTrue(all(entry[2] == 0 for entry in assignments[1:]))

    def test_single_condition_has_one_warmup_slot(self):
        self.assertEqual(plan.slot_assignment(1, "on"), ("on", 1, 1))
        self.assertEqual(plan.slot_assignment(2, "on"), ("on", 1, 0))
        self.assertEqual(plan.slot_assignment(1, "off"), ("off", 0, 1))
        self.assertEqual(plan.slot_assignment(2, "off"), ("off", 0, 0))

    def test_target_order_reverses_after_half(self):
        order = [plan.target_index(slot, 2, 10, True) for slot in range(1, 22)]
        self.assertEqual(order[0], 0)
        self.assertEqual(order[1:11], [1, 0, 1, 0, 1, 0, 1, 0, 1, 0])
        self.assertEqual(order[11:], [0, 1, 0, 1, 0, 1, 0, 1, 0, 1])
        forward = [plan.target_index(slot, 2, 10, False) for slot in range(1, 22)]
        self.assertEqual(forward[1:], [1, 0] * 10)
        single = [plan.target_index(slot, 2, 1, True) for slot in range(1, 4)]
        self.assertEqual(single, [0, 1, 0])

    def test_stop_after_more_than_three_failures(self):
        self.assertFalse(plan.should_stop(0))
        self.assertFalse(plan.should_stop(3))
        self.assertTrue(plan.should_stop(4))

    def test_complete_needs_the_requested_runs_per_condition(self):
        self.assertTrue(plan.complete("both", 10, 10, 10))
        self.assertFalse(plan.complete("both", 10, 10, 9))
        self.assertTrue(plan.complete("on", 10, 10, 0))
        self.assertFalse(plan.complete("on", 10, 9, 0))
        self.assertTrue(plan.complete("off", 10, 0, 10))
        self.assertFalse(plan.complete("off", 10, 0, 9))

    def test_command_line_contract(self):
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            self.assertEqual(plan.main(["plan.py", "slots", "both", "10"]), 0)
            self.assertEqual(plan.main(["plan.py", "slot", "2", "both"]), 0)
            self.assertEqual(plan.main(["plan.py", "target", "2", "2", "10", "1"]), 0)
        self.assertEqual(output.getvalue(), "21\noff 0 0\n1\n")
        self.assertEqual(plan.main(["plan.py", "stop", "4"]), 0)
        self.assertEqual(plan.main(["plan.py", "stop", "3"]), 1)
        self.assertEqual(plan.main(["plan.py", "complete", "both", "10", "10", "10"]), 0)
        self.assertEqual(plan.main(["plan.py", "complete", "both", "10", "10", "9"]), 1)


if __name__ == "__main__":
    unittest.main()
