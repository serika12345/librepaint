#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Decide the slots, alternation and stop state of the Android latency runs.

scripts/perf/android-predict/latency.sh calls this script for every decision
instead of keeping the arithmetic in bash, so the re-run, alternation and stop
logic can be tested without a device.

Usage:
  plan.py slots CONDITIONS RUNS
  plan.py slot SLOT CONDITIONS
  plan.py alternate SLOT RUNS REVERSE_HALF
  plan.py stop FAILURES
  plan.py complete CONDITIONS RUNS GOOD_ON GOOD_OFF

- slots prints the number of slots to run. Both conditions use one warm-up
  slot and then RUNS measured slots per condition.
- slot prints "CONDITION PREDICTION WARMUP" for one slot. With both
  conditions the measured slots alternate off/on after the warm-up, so a
  guarded re-run keeps the same slot and the same condition.
- alternate prints the 0/1 index of the value that --alternate uses in one
  slot. The warm-up uses the first value; the measured slots alternate in
  slot order. REVERSE_HALF=1 flips the order after the first half of the
  measured slots, so the second half measures the second value first.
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


def alternate_index(slot, runs, reverse_half):
    """Return the 0/1 index of the alternate value of a 1-based slot."""
    if slot <= 1:
        return 0
    measured = slot - 2
    index = measured % 2
    if reverse_half and measured >= runs // 2:
        index = 1 - index
    return index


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
    if command == "alternate" and len(argv) == 5:
        print(alternate_index(int(argv[2]), int(argv[3]), int(argv[4]) != 0))
        return 0
    if command == "stop" and len(argv) == 3:
        return 0 if should_stop(int(argv[2])) else 1
    if command == "complete" and len(argv) == 6:
        return 0 if complete(argv[2], int(argv[3]), int(argv[4]), int(argv[5])) else 1
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
