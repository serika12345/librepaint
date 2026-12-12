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

    def test_alternate_order_reverses_halfway(self):
        indexes = [plan.alternate_index(slot, 20, True)
                   for slot in range(1, 22)]
        self.assertEqual(indexes[0], 0)
        self.assertEqual(indexes[1:11], [0, 1, 0, 1, 0, 1, 0, 1, 0, 1])
        self.assertEqual(indexes[11:21], [1, 0, 1, 0, 1, 0, 1, 0, 1, 0])

        steady = [plan.alternate_index(slot, 20, False)
                  for slot in range(1, 22)]
        self.assertEqual(steady[1:], [slot % 2 for slot in range(20)])

    def test_three_value_order_shifts_each_cycle(self):
        indexes = [plan.alternate_index(slot, 30, False, 3)
                   for slot in range(1, 32)]
        self.assertEqual(indexes[0], 0)
        self.assertEqual(indexes[1:10], [0, 1, 2, 1, 2, 0, 2, 0, 1])
        self.assertEqual([indexes[1 + cycle * 3:4 + cycle * 3]
                          for cycle in range(3)],
                         [[0, 1, 2], [1, 2, 0], [2, 0, 1]])
        measured = indexes[1:]
        self.assertEqual([measured.count(value) for value in range(3)],
                         [10, 10, 10])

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
        self.assertEqual(output.getvalue(), "21\noff 0 0\n")
        self.assertEqual(plan.main(["plan.py", "stop", "4"]), 0)
        self.assertEqual(plan.main(["plan.py", "stop", "3"]), 1)
        self.assertEqual(plan.main(["plan.py", "complete", "both", "10", "10", "10"]), 0)
        self.assertEqual(plan.main(["plan.py", "complete", "both", "10", "10", "9"]), 1)


if __name__ == "__main__":
    unittest.main()
