#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Decide the slots, alternation and stop state of the Android latency runs.

scripts/perf/android-predict/latency.sh calls this script for every decision
instead of keeping the arithmetic in bash, so the re-run, alternation and stop
logic can be tested without a device.

Usage:
  plan.py slots CONDITIONS RUNS
  plan.py slot SLOT CONDITIONS
  plan.py alternate SLOT BALANCED
  plan.py stop FAILURES
  plan.py complete CONDITIONS RUNS GOOD_ON GOOD_OFF

- slots prints the number of slots to run. Both conditions use one warm-up
  slot and then RUNS measured slots per condition.
- slot prints "CONDITION PREDICTION WARMUP" for one slot. With both
  conditions the measured slots alternate off/on after the warm-up, so a
  guarded re-run keeps the same slot and the same condition.
- alternate prints the 0-based alternate value index of a slot. BALANCED is
  1 to swap the order of every second measured pair.
- stop exits 0 when the number of failed runs is more than 3.
- complete exits 0 when each requested condition has RUNS guarded runs.
"""

import sys

MAX_FAILURES = 3


def expected_slots(conditions, runs):
    if conditions == "both":
        return 2 * runs + 1
    return runs + 1


def slot_assignment(slot, conditions):
    """Return (condition, prediction, warmup) of a 1-based slot."""
    if conditions == "both":
        if slot == 1:
            return "on", 1, 1
        if slot % 2 == 0:
            return "off", 0, 0
        return "on", 1, 0
    if conditions == "on":
        return "on", 1, 1 if slot == 1 else 0
    return "off", 0, 1 if slot == 1 else 0


def alternate_index(slot, balanced):
    """Return the 0-based alternate value index of a 1-based slot.

    The warm-up slot uses the first value. Without balancing, consecutive
    measured slots cycle through the values. With balancing, pairs of
    consecutive measured slots swap their order every pair, so half of the
    pairs start with each value.
    """
    if slot <= 1:
        return 0
    measured = slot - 2
    if not balanced:
        return measured % 2
    pair = measured // 2
    position = measured % 2
    return position if pair % 2 == 0 else 1 - position


def should_stop(failures):
    return failures > MAX_FAILURES


def complete(conditions, runs, good_on, good_off):
    if conditions == "both":
        return good_on >= runs and good_off >= runs
    if conditions == "on":
        return good_on >= runs
    return good_off >= runs


def main(argv):
    if len(argv) < 3:
        return 2
    command = argv[1]
    if command == "slots" and len(argv) == 4:
        print(expected_slots(argv[2], int(argv[3])))
        return 0
    if command == "slot" and len(argv) == 4:
        condition, prediction, warmup = slot_assignment(int(argv[2]), argv[3])
        print("%s %d %d" % (condition, prediction, warmup))
        return 0
    if command == "alternate" and len(argv) == 4:
        print(alternate_index(int(argv[2]), argv[3] == "1"))
        return 0
    if command == "stop" and len(argv) == 3:
        return 0 if should_stop(int(argv[2])) else 1
    if command == "complete" and len(argv) == 6:
        return 0 if complete(argv[2], int(argv[3]), int(argv[4]), int(argv[5])) else 1
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
