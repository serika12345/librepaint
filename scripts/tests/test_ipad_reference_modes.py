# SPDX-License-Identifier: GPL-3.0-or-later
"""Contract of the drawing modes in scripts/perf/ipad-pen/reference/PenReference.swift.

run-ipad.sh compiles the Swift source into the probe application, so the
launch names, the ref_mode codes and the iOS 18 availability guard have to
agree with what ipad_reference.py reads from the probe. These checks read the
source because the file builds only into the device application.
"""

import os
import re
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SOURCE = os.path.join(ROOT, "scripts", "perf", "ipad-pen", "reference", "PenReference.swift")


def read_source():
    with open(SOURCE, encoding="utf-8") as handle:
        return handle.read()


def enum_block(text):
    return text[text.index("enum ReferenceMode"):text.index("// A gesture recognizer")]


def launch_names(text):
    names = {}
    for line in enum_block(text).splitlines():
        match = re.match(r'    case (\w+)(?: = "([a-z-]+)")?\s*$', line)
        if match:
            names[match.group(1)] = match.group(2)
    return names


def probe_codes(text):
    return {name: int(code)
            for name, code in re.findall(r'case \.(\w+): return (\d+)', enum_block(text))}


class ReferenceModeTest(unittest.TestCase):
    def test_every_mode_has_a_launch_name_and_a_probe_code(self):
        text = read_source()
        names = launch_names(text)
        codes = probe_codes(text)
        self.assertEqual(set(names), set(codes))
        self.assertEqual(sorted(codes.values()), list(range(len(codes))))

    def test_the_low_latency_modes_are_launch_names(self):
        names = launch_names(read_source())
        self.assertEqual(names["metalLowlatency"], "metal-lowlatency")
        self.assertEqual(names["metalImmediatePresent"], "metal-immediate-present")

    def test_the_low_latency_modes_have_the_codes_the_analyzer_names(self):
        codes = probe_codes(read_source())
        self.assertEqual(codes["metalLowlatency"], 4)
        self.assertEqual(codes["metalImmediatePresent"], 5)
        self.assertEqual(codes["pencilkit"], 3)

    def test_the_link_requests_are_guarded_by_ios_18(self):
        text = read_source()
        setup = text[text.index("private func installUpdateLink"):text.index("private func flushPending")]
        self.assertIn("if #available(iOS 18", setup)
        self.assertIn("wantsLowLatencyEventDispatch = true", setup)
        self.assertIn("wantsImmediatePresentation = mode == .metalImmediatePresent", setup)
        self.assertIn("isEnabled = true", setup)
        self.assertIn("afterLowLatencyEventDispatch", setup)
        self.assertIn("presentLowLatency", text)
        self.assertIn("group.wait", text)

    def test_the_link_records_what_the_system_granted(self):
        text = read_source()
        setup = text[text.index("private func installUpdateLink"):text.index("private func flushPending")]
        self.assertIn("isLowLatencyEventDispatchConfirmed", setup)
        self.assertIn("isImmediatePresentationExpected", setup)
        self.assertIn("recordsPresentedTime = true", setup)
        self.assertIn("presentedTime", text)

    def test_an_update_without_the_low_latency_group_still_presents(self):
        text = read_source()
        setup = text[text.index("private func installUpdateLink"):text.index("private func flushPending")]
        self.assertIn("addAction(to: .afterUpdateComplete)", setup)


if __name__ == "__main__":
    unittest.main()
