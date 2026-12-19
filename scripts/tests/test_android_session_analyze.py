#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Unit tests for scripts/perf/android-predict/session_analyze.py."""

import json
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ANDROID_PREDICT = os.path.normpath(os.path.join(HERE, "..", "perf", "android-predict"))
sys.path.insert(0, ANDROID_PREDICT)
sys.path.insert(0, HERE)
import session_analyze  # noqa: E402
from test_android_lag_over_stroke import write_run  # noqa: E402

BASE = 2_000_000_000_000
START_NS = BASE + 100_000_000


def write_getevent(path, start_us, seconds=6.0):
    lines = [
        "add device 4: /dev/input/event5",
        '  name:     "sec_e-pen"',
        "add device 13: /dev/input/event12",
        '  name:     "LibrePaint Test Stylus"',
    ]
    frames = int(round(seconds * 100))
    for index in range(frames + 1):
        time_us = start_us + index * 10000
        stamp = "[ %d.%06d]" % (time_us // 1_000_000, time_us % 1_000_000)
        raw_x = 1000 + index * 17
        raw_y = 10000
        if index == 0:
            lines.append(stamp + " /dev/input/event5: EV_KEY"
                         "       BTN_DIGI             DOWN")
            lines.append(stamp + " /dev/input/event5: EV_SW"
                         "        SW_PEN_INSERTED      00000001")
        lines.append(stamp + " /dev/input/event5: EV_ABS"
                     "       ABS_X                %08x" % raw_x)
        lines.append(stamp + " /dev/input/event5: EV_ABS"
                     "       ABS_Y                %08x" % raw_y)
        lines.append(stamp + " /dev/input/event5: EV_ABS"
                     "       ABS_PRESSURE         000003e8")
        lines.append(stamp + " /dev/input/event5: EV_ABS"
                     "       ABS_TILT_X           %08x" % (10 & 0xffffffff))
        lines.append(stamp + " /dev/input/event5: EV_ABS"
                     "       ABS_TILT_Y           %08x" % (-20 & 0xffffffff))
        if index == 0:
            lines.append(stamp + " /dev/input/event5: EV_KEY"
                         "       BTN_TOUCH            DOWN")
        if index == frames:
            lines.append(stamp + " /dev/input/event5: EV_KEY"
                         "       BTN_TOUCH            UP")
            lines.append(stamp + " /dev/input/event5: EV_KEY"
                         "       BTN_DIGI             UP")
        lines.append(stamp + " /dev/input/event5: EV_SYN"
                     "       SYN_REPORT           00000000")
    with open(path, "w", encoding="utf-8") as handle:
        handle.write("\n".join(lines) + "\n")


class SessionAnalyzeTest(unittest.TestCase):
    def test_pen_bins_line_up_with_latency_bins(self):
        with tempfile.TemporaryDirectory() as directory:
            write_run(directory)
            write_getevent(os.path.join(directory, "getevent.txt"),
                           START_NS // 1000)
            result = session_analyze.analyze_session(directory)
            self.assertEqual(result["pen"]["matched_strokes"], 1)
            self.assertEqual(result["pen"]["strokes"], 1)
            stroke = result["strokes"][0]
            drawn = result["drawn_strokes"][0]
            self.assertEqual([entry["second"] for entry in stroke["pen_bins"]],
                             list(range(6)))
            self.assertEqual(stroke["pen_bins"], drawn["pen_bins"])
            for entry in stroke["pen_bins"]:
                self.assertGreater(entry["n"], 0)
                self.assertAlmostEqual(entry["pressure"], 1000.0)
                self.assertAlmostEqual(entry["tilt_x"], 10.0)
                self.assertAlmostEqual(entry["tilt_y"], -20.0)
                self.assertAlmostEqual(entry["speed_px_per_ms"], 0.10,
                                       delta=0.02)

    def test_report_prints_latency_and_pen_values_together(self):
        with tempfile.TemporaryDirectory() as directory:
            write_run(directory)
            write_getevent(os.path.join(directory, "getevent.txt"),
                           START_NS // 1000)
            result = session_analyze.analyze_session(directory)
            import contextlib
            import io
            output = io.StringIO()
            with contextlib.redirect_stdout(output):
                session_analyze.print_report(result)
            text = output.getvalue()
            self.assertIn("stroke 1 drawn:", text)
            self.assertIn("pen_n speed_px_per_ms pressure tilt_x tilt_y", text)
            header = [line for line in text.splitlines()
                      if "pen_n speed_px_per_ms" in line]
            self.assertEqual(len(header), 1)

    def test_speed_uses_register_from_plan_axes(self):
        with tempfile.TemporaryDirectory() as directory:
            write_run(directory)
            write_getevent(os.path.join(directory, "getevent.txt"),
                           START_NS // 1000)
            register = {
                "id": "1",
                "command": "register",
                "name": "LibrePaint Test Stylus",
                "abs_info": [
                    {"code": "0x0",
                     "info": {"minimum": "0", "maximum": "1752"}},
                    {"code": "0x1",
                     "info": {"minimum": "0", "maximum": "2800"}},
                ],
            }
            plan = os.path.join(directory, "plan.json")
            with open(plan, "w", encoding="utf-8") as handle:
                handle.write(json.dumps(register) + "\n")
            result = session_analyze.analyze_session(
                directory, register_from=plan)
            self.assertEqual(result["pen"]["register_from"], plan)
            entry = result["strokes"][0]["pen_bins"][0]
            self.assertAlmostEqual(entry["speed_px_per_ms"], 0.9703, delta=0.02)

    def test_cli_analyze_accepts_register_from(self):
        with tempfile.TemporaryDirectory() as directory:
            write_run(directory)
            write_getevent(os.path.join(directory, "getevent.txt"),
                           START_NS // 1000)
            register = {
                "id": "1",
                "command": "register",
                "name": "LibrePaint Test Stylus",
                "abs_info": [
                    {"code": "0x0",
                     "info": {"minimum": "0", "maximum": "1752"}},
                    {"code": "0x1",
                     "info": {"minimum": "0", "maximum": "2800"}},
                ],
            }
            plan = os.path.join(directory, "plan.json")
            with open(plan, "w", encoding="utf-8") as handle:
                handle.write(json.dumps(register) + "\n")
            output = os.path.join(directory, "out.json")
            completed = subprocess.run(
                [sys.executable,
                 os.path.join(ANDROID_PREDICT, "session_analyze.py"),
                 directory, "--register-from", plan, "--json", output],
                check=True, capture_output=True, text=True)
            self.assertIn("register_from=" + plan, completed.stdout)
            with open(output, encoding="utf-8") as handle:
                data = json.load(handle)
            entry = data["strokes"][0]["pen_bins"][0]
            self.assertAlmostEqual(entry["speed_px_per_ms"], 0.9703, delta=0.02)

    def test_analyze_without_getevent_keeps_latency(self):
        with tempfile.TemporaryDirectory() as directory:
            write_run(directory)
            result = session_analyze.analyze_session(directory)
            self.assertEqual(result["pen"]["matched_strokes"], 0)
            self.assertEqual(result["strokes"][0]["pen_bins"], [])
            self.assertGreater(result["drawn_strokes"][0]["n"], 500)

    def test_app_state_reads_preset_and_marks_unknown_items(self):
        with tempfile.TemporaryDirectory() as directory:
            with open(os.path.join(directory, "kritarc.txt"), "w",
                      encoding="utf-8") as handle:
                handle.write("LastPreset_5=c) Pencil-5 Tilted\n"
                             "Default=1\n\n[Section]\nLastPreset_99=other\n")
            with open(os.path.join(directory, "canvas.png"), "wb") as handle:
                handle.write(b"\x89PNG\r\n\x1a\n"
                             b"\x00\x00\x00\rIHDR"
                             + (2048).to_bytes(4, "big")
                             + (1536).to_bytes(4, "big"))
            state = session_analyze.app_state(
                directory, pen_device_id="5", preset="c) Pencil-5 Tilted")
            self.assertEqual(state["brush_preset"], "c) Pencil-5 Tilted")
            self.assertEqual(state["document_size"], "2048x1536")
            self.assertEqual(state["brush_size"], "読めない")
            self.assertEqual(state["zoom"], "読めない")
            output = os.path.join(directory, "app-state.txt")
            session_analyze.write_app_state(output, state)
            with open(output, encoding="utf-8") as handle:
                text = handle.read()
            self.assertIn("brush_preset=c) Pencil-5 Tilted", text)
            self.assertIn("brush_size=読めない", text)
            self.assertIn("zoom=読めない", text)

    def test_cli_analyze_writes_json(self):
        with tempfile.TemporaryDirectory() as directory:
            write_run(directory)
            write_getevent(os.path.join(directory, "getevent.txt"),
                           START_NS // 1000)
            output = os.path.join(directory, "out.json")
            completed = subprocess.run(
                [sys.executable,
                 os.path.join(ANDROID_PREDICT, "session_analyze.py"),
                 directory, "--json", output],
                check=True, capture_output=True, text=True)
            self.assertIn("matched_strokes=1/1", completed.stdout)
            self.assertTrue(os.path.exists(output))


if __name__ == "__main__":
    unittest.main()
