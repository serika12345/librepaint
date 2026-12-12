# SPDX-License-Identifier: GPL-3.0-or-later
"""Contract of the commit selection in scripts/perf/ipad-pen/ipad_reference.py.

The capture gives, for each frame, the time the pen was at the displayed
position. The breakdown pairs that input with the first frame commit after the
application recorded the input on the probe. These tests replay a synthetic run
and check that a commit between the touch and its record is not chosen, that a
repeat of the touch does not move its record later, that a frame whose commit
falls after the display is left out, and that an input between two touches is
paired with the earlier one.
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


ipad_reference = load("ipad_reference", os.path.join(IPAD, "ipad_reference.py"))

MS = 1_000_000
BASE_NS = 1_000_000_000


def write_clock(directory):
    for name, time_s in (("clock-before.json", 900.0), ("clock-after.json", 1100.0)):
        with open(os.path.join(directory, name), "w", encoding="utf-8") as handle:
            json.dump({"offset_ns": 0, "ipad_time_s": time_s,
                       "pairs": 12, "spread_ms": 0.1}, handle)


def write_probe(directory, rows):
    """Write (time_ns, event, extra_us) rows sorted by time."""
    with open(os.path.join(directory, "probe.csv"), "w", encoding="utf-8") as handle:
        handle.write("# frequency=1000000000\n")
        handle.write("time,event,x,y,extra,thread\n")
        for time_ns, event, extra_us in sorted(rows):
            handle.write("%d,%s,0.00,0.00,%d,1\n" % (time_ns, event, extra_us))


def touch_extra_us(time_ns):
    return time_ns // 1000


def sample(input_ns, display_ns):
    return ("ink", display_ns, input_ns, 0, 0, 0, 0, 0, None, 0, 1, 0)


def breakdown(rows, samples):
    directory = tempfile.mkdtemp()
    write_clock(directory)
    write_probe(directory, rows)
    with mock.patch.object(ipad_reference.capture_analyze, "frame_samples",
                           return_value=([], None, None, samples)):
        return ipad_reference.run_breakdown(directory)


def touch_row(time_ns, input_ns):
    return (time_ns, "ios_pencil_sample", touch_extra_us(input_ns))


class CommitAfterRecordTest(unittest.TestCase):
    def test_commit_between_the_touch_and_its_record_is_not_chosen(self):
        input_ns = BASE_NS
        rows = [
            touch_row(BASE_NS + 20 * MS, input_ns),
            (BASE_NS + 10 * MS, "ref_commit", 0),
            (BASE_NS + 25 * MS, "ref_commit", 0),
        ]
        run = breakdown(rows, [sample(input_ns, BASE_NS + 40 * MS)])
        self.assertEqual(run["metrics"]["input_to_commit"]["median_ms"], 25.0)
        self.assertEqual(run["metrics"]["commit_to_display"]["median_ms"], 15.0)

    def test_a_repeat_of_the_touch_keeps_the_first_record(self):
        input_ns = BASE_NS
        rows = [
            touch_row(BASE_NS + 20 * MS, input_ns),
            touch_row(BASE_NS + 41 * MS, input_ns),
            (BASE_NS + 23 * MS, "ref_commit", 0),
            (BASE_NS + 50 * MS, "ref_commit", 0),
        ]
        run = breakdown(rows, [sample(input_ns, BASE_NS + 60 * MS)])
        self.assertEqual(run["metrics"]["input_to_commit"]["median_ms"], 23.0)

    def test_a_commit_at_the_record_time_is_not_after_it(self):
        input_ns = BASE_NS
        rows = [
            touch_row(BASE_NS + 20 * MS, input_ns),
            (BASE_NS + 20 * MS, "ref_commit", 0),
            (BASE_NS + 25 * MS, "ref_commit", 0),
        ]
        run = breakdown(rows, [sample(input_ns, BASE_NS + 40 * MS)])
        self.assertEqual(run["metrics"]["input_to_commit"]["median_ms"], 25.0)

    def test_a_commit_after_the_display_leaves_the_intervals_out(self):
        input_ns = BASE_NS
        rows = [
            touch_row(BASE_NS + 20 * MS, input_ns),
            (BASE_NS + 30 * MS, "ref_commit", 0),
        ]
        run = breakdown(rows, [sample(input_ns, BASE_NS + 28 * MS)])
        self.assertEqual(run["metrics"]["input_to_display"]["n"], 1)
        self.assertEqual(run["metrics"]["input_to_commit"]["n"], 0)
        self.assertEqual(run["metrics"]["commit_to_display"]["n"], 0)

    def test_an_input_between_two_touches_uses_the_earlier_one(self):
        first = BASE_NS
        second = BASE_NS + 4 * MS
        rows = [
            touch_row(BASE_NS + 20 * MS, first),
            touch_row(BASE_NS + 24 * MS, second),
            (BASE_NS + 23 * MS, "ref_commit", 0),
            (BASE_NS + 27 * MS, "ref_commit", 0),
        ]
        run = breakdown(rows, [sample(BASE_NS + 35 * MS // 10, BASE_NS + 40 * MS)])
        self.assertEqual(run["metrics"]["input_to_commit"]["median_ms"], 19.5)


class ModeNameTest(unittest.TestCase):
    def test_the_low_latency_modes_have_names(self):
        self.assertEqual(ipad_reference.mode_name(4), "metal-lowlatency")
        self.assertEqual(ipad_reference.mode_name(5), "metal-immediate-present")

    def test_an_unknown_code_keeps_its_number(self):
        self.assertEqual(ipad_reference.mode_name(9), "9")


if __name__ == "__main__":
    unittest.main()
