#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Unit tests for scripts/perf/android-predict/getevent_to_plan.py."""

import copy
import json
import os
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ANDROID_PREDICT = os.path.normpath(os.path.join(HERE, "..", "perf", "android-predict"))
sys.path.insert(0, ANDROID_PREDICT)
import getevent_to_plan  # noqa: E402

RECORDING = """\
add device 4: /dev/input/event5
  name:     "sec_e-pen"
add device 13: /dev/input/event12
  name:     "LibrePaint Test Stylus"
[ 2000.100000] /dev/input/event12: EV_KEY       BTN_TOUCH            DOWN
[ 2000.100000] /dev/input/event5: EV_KEY       BTN_DIGI             DOWN
[ 2000.100000] /dev/input/event5: EV_SW        SW_PEN_INSERTED      00000001
[ 2000.100000] /dev/input/event5: EV_ABS       ABS_X                00001000
[ 2000.100000] /dev/input/event5: EV_ABS       ABS_Y                00002000
[ 2000.100000] /dev/input/event5: EV_ABS       ABS_TILT_X           fffffff6
[ 2000.100000] /dev/input/event5: EV_ABS       ABS_TILT_Y           00000014
[ 2000.100000] /dev/input/event5: EV_KEY       BTN_TOUCH            DOWN
[ 2000.100000] /dev/input/event5: EV_SYN       SYN_REPORT           00000000
[ 2000.104200] /dev/input/event5: EV_ABS       ABS_X                00001010
[ 2000.104200] /dev/input/event5: EV_ABS       ABS_TILT_X           fffffffd
[ 2000.104200] /dev/input/event5: EV_SYN       SYN_REPORT           00000000
[ 2000.108300] /dev/input/event5: EV_ABS       ABS_Y                00002010
[ 2000.108300] /dev/input/event5: EV_SYN       SYN_REPORT           00000000
[ 2000.112500] /dev/input/event5: EV_KEY       BTN_TOUCH            UP
[ 2000.112500] /dev/input/event5: EV_KEY       BTN_DIGI             UP
[ 2000.112500] /dev/input/event5: EV_SYN       SYN_REPORT           00000000
"""


def event_triples(command):
    events = command["events"]
    return [(int(events[index], 16), int(events[index + 1], 16),
             int(events[index + 2]))
            for index in range(0, len(events), 3)]


class GeteventToPlanTest(unittest.TestCase):
    def test_extracts_only_the_named_device(self):
        events = getevent_to_plan.extract_device_events(RECORDING, "sec_e-pen")
        self.assertEqual(len(events), 16)
        self.assertTrue(all(event.type_code != 0x1 or event.code != 0x14a
                            or event.value in (0, 1) for event in events))
        self.assertTrue(any(event.type_code == 0x5 for event in events))

    def test_device_can_be_selected_by_path_and_signature(self):
        events = getevent_to_plan.extract_device_events(
            RECORDING, "/dev/input/event12")
        self.assertEqual(len(events), 1)
        self.assertEqual(events[0].code, 0x14a)
        other = getevent_to_plan.extract_device_events(
            RECORDING, "LibrePaint Test Stylus")
        self.assertEqual(other[0].value, 1)

    def test_missing_device_is_an_error(self):
        with self.assertRaises(ValueError):
            getevent_to_plan.extract_device_events(RECORDING, "other-pen")

    def test_register_matches_the_pen_axes_ranges_and_types(self):
        lines = getevent_to_plan.build_plan(
            getevent_to_plan.group_events(
                getevent_to_plan.extract_device_events(RECORDING, "sec_e-pen")))
        register = json.loads(lines[0])
        self.assertEqual(register["command"], "register")
        configuration = {entry["type"]: entry["data"]
                         for entry in register["configuration"]}
        self.assertEqual(configuration["UI_SET_EVBIT"],
                         ["0x1", "0x3", "0x0"])
        self.assertEqual(configuration["UI_SET_ABSBIT"],
                         ["0x0", "0x1", "0x18", "0x19", "0x1a", "0x1b"])
        self.assertNotIn("UI_SET_SWBIT", configuration)
        # The replay device is a touch screen like sec_e-pen through its idc.
        self.assertEqual(configuration["UI_SET_PROPBIT"], ["0x1"])
        self.assertIn("0x140", configuration["UI_SET_KEYBIT"])
        self.assertIn("0x14a", configuration["UI_SET_KEYBIT"])
        axes = {entry["code"]: entry["info"]
                for entry in register["abs_info"]}
        self.assertEqual(axes["0x0"]["maximum"], "16714")
        self.assertEqual(axes["0x0"]["fuzz"], "4")
        self.assertEqual(axes["0x1"]["maximum"], "26712")
        self.assertEqual(axes["0x18"]["maximum"], "4095")
        self.assertEqual(axes["0x1a"]["minimum"], "-63")
        self.assertEqual(axes["0x1b"]["maximum"], "63")

    def test_plan_keeps_event_order_intervals_and_signed_values(self):
        lines = getevent_to_plan.build_plan(
            getevent_to_plan.group_events(
                getevent_to_plan.extract_device_events(RECORDING, "sec_e-pen")))
        commands = [json.loads(line) for line in lines]
        self.assertEqual(commands[1]["command"], "delay")
        self.assertEqual(commands[1]["duration"], "1000")
        injects = [command for command in commands
                   if command["command"] == "inject"]
        self.assertEqual(len(injects), 4)
        first = event_triples(injects[0])
        self.assertEqual(first[0], (0x1, 0x140, 1))
        # SW_PEN_INSERTED is not declared by the replay device and is dropped.
        self.assertNotIn((0x5, 0xf, 1), first)
        self.assertEqual(first[1], (0x3, 0x0, 0x1000))
        self.assertIn((0x3, 0x1a, -10), first)
        self.assertEqual(first[-1], (0x0, 0x0, 0))
        second = event_triples(injects[1])
        self.assertIn((0x3, 0x1a, -3), second)
        delays = [int(command["duration"]) for command in commands
                  if command["command"] == "delay"]
        self.assertEqual(delays, [1000, 4, 4, 5, 500])
        self.assertEqual(commands[-1]["command"], "delay")
        self.assertEqual(commands[-1]["duration"], "500")

    def test_syn_dropped_is_an_error(self):
        text = ("add device 1: /dev/input/event5\n"
                "  name:     \"sec_e-pen\"\n"
                "[ 1.000000] /dev/input/event5: EV_SYN SYN_DROPPED 00000000\n")
        events = getevent_to_plan.extract_device_events(text, "sec_e-pen")
        with self.assertRaises(ValueError):
            getevent_to_plan.group_events(events)

    def test_unknown_human_code_is_an_error(self):
        text = ("[ 1.000000] /dev/input/event5: EV_ABS NOT_A_CODE 00000001\n")
        with self.assertRaises(ValueError):
            getevent_to_plan.extract_device_events(text, "sec_e-pen")

    def test_compare_plans_normalizes_unchanged_events_and_delays(self):
        original = [
            getevent_to_plan.PEN_REGISTER,
            {"command": "delay", "id": "1", "duration": "1000"},
            {"command": "inject", "id": "1", "events": [
                "0x1", "0x140", "1", "0x3", "0x0", "100", "0x3", "0x18",
                "0", "0x0", "0x0", "0"]},
            {"command": "delay", "id": "1", "duration": "4"},
            {"command": "inject", "id": "1", "events": [
                "0x3", "0x0", "100", "0x3", "0x18", "0",
                "0x0", "0x0", "0"]},
            {"command": "delay", "id": "1", "duration": "4"},
            {"command": "inject", "id": "1", "events": [
                "0x3", "0x0", "110", "0x0", "0x0", "0"]},
            {"command": "delay", "id": "1", "duration": "500"},
        ]
        converted = [
            getevent_to_plan.PEN_REGISTER,
            {"command": "delay", "id": "1", "duration": "1000"},
            {"command": "inject", "id": "1", "events": [
                "0x1", "0x140", "1", "0x3", "0x0", "100",
                "0x0", "0x0", "0"]},
            {"command": "delay", "id": "1", "duration": "7"},
            {"command": "inject", "id": "1", "events": [
                "0x3", "0x0", "110", "0x0", "0x0", "0"]},
            {"command": "delay", "id": "1", "duration": "500"},
        ]
        result = getevent_to_plan.compare_plans(original, converted)
        self.assertTrue(result["event_match"])
        self.assertEqual(result["original_frames"], 2)
        self.assertEqual(result["converted_frames"], 2)
        self.assertEqual(result["max_frame_time_difference_ms"], 1)
        self.assertEqual(result["max_interval_difference_ms"], 1)
        self.assertEqual(result["mean_interval_difference_ms"], 1)

    def test_register_from_plan_copies_axes_ranges_and_events(self):
        register = copy.deepcopy(getevent_to_plan.PEN_REGISTER)
        register["name"] = "LibrePaint Test Stylus"
        for entry in register["abs_info"]:
            if entry["code"] == "0x0":
                entry["info"]["maximum"] = "1752"
            elif entry["code"] == "0x1":
                entry["info"]["maximum"] = "2800"
        lines = getevent_to_plan.build_plan(
            getevent_to_plan.group_events(
                getevent_to_plan.extract_device_events(RECORDING, "sec_e-pen")),
            register=register)
        self.assertEqual(json.loads(lines[0]), register)
        self.assertEqual(getevent_to_plan.axes_from_register(register)[0x0],
                         (0, 1752))
        self.assertEqual(getevent_to_plan.axes_from_register(register)[0x1],
                         (0, 2800))

    def test_plan_without_register_is_an_error(self):
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "plan.json")
            with open(path, "w", encoding="utf-8") as handle:
                handle.write(json.dumps(
                    {"command": "delay", "id": "1", "duration": "10"}) + "\n")
            with self.assertRaises(ValueError):
                getevent_to_plan.register_from_plan(path)

    def test_cli_register_from_plan_writes_its_register(self):
        with tempfile.TemporaryDirectory() as directory:
            recording = os.path.join(directory, "getevent.txt")
            with open(recording, "w", encoding="utf-8") as handle:
                handle.write(RECORDING)
            register = copy.deepcopy(getevent_to_plan.PEN_REGISTER)
            register["name"] = "LibrePaint Test Stylus"
            for entry in register["abs_info"]:
                if entry["code"] == "0x0":
                    entry["info"]["maximum"] = "1752"
                elif entry["code"] == "0x1":
                    entry["info"]["maximum"] = "2800"
            original = os.path.join(directory, "original.json")
            with open(original, "w", encoding="utf-8") as handle:
                handle.write(json.dumps(register) + "\n")
            output = os.path.join(directory, "plan.json")
            completed = subprocess.run(
                [sys.executable,
                 os.path.join(ANDROID_PREDICT, "getevent_to_plan.py"),
                 recording, "--out", output, "--register-from", original],
                check=True, capture_output=True, text=True)
            self.assertIn("frames=4", completed.stdout)
            with open(output, encoding="utf-8") as handle:
                self.assertEqual(json.loads(handle.readline()), register)

    def test_match_latency_keeps_only_drawn_strokes_with_proximity(self):
        recording = (
            "add device 4: /dev/input/event5\n"
            "  name:     \"sec_e-pen\"\n"
            "[ 1.000000] /dev/input/event5: EV_KEY BTN_DIGI DOWN\n"
            "[ 1.000000] /dev/input/event5: EV_SYN SYN_REPORT 00000000\n"
            "[ 1.100000] /dev/input/event5: EV_ABS ABS_X 00000100\n"
            "[ 1.100000] /dev/input/event5: EV_KEY BTN_TOUCH DOWN\n"
            "[ 1.100000] /dev/input/event5: EV_SYN SYN_REPORT 00000000\n"
            "[ 1.200000] /dev/input/event5: EV_KEY BTN_TOUCH UP\n"
            "[ 1.200000] /dev/input/event5: EV_SYN SYN_REPORT 00000000\n"
            "[ 1.300000] /dev/input/event5: EV_KEY BTN_DIGI UP\n"
            "[ 1.300000] /dev/input/event5: EV_SYN SYN_REPORT 00000000\n"
            "[ 2.000000] /dev/input/event5: EV_KEY BTN_DIGI DOWN\n"
            "[ 2.000000] /dev/input/event5: EV_SYN SYN_REPORT 00000000\n"
            "[ 2.050000] /dev/input/event5: EV_KEY BTN_TOUCH DOWN\n"
            "[ 2.050000] /dev/input/event5: EV_SYN SYN_REPORT 00000000\n"
            "[ 2.080000] /dev/input/event5: EV_KEY BTN_TOUCH UP\n"
            "[ 2.080000] /dev/input/event5: EV_SYN SYN_REPORT 00000000\n"
            "[ 2.100000] /dev/input/event5: EV_KEY BTN_DIGI UP\n"
            "[ 2.100000] /dev/input/event5: EV_SYN SYN_REPORT 00000000\n"
            "[ 3.000000] /dev/input/event5: EV_KEY BTN_DIGI DOWN\n"
            "[ 3.000000] /dev/input/event5: EV_SYN SYN_REPORT 00000000\n"
            "[ 3.100000] /dev/input/event5: EV_ABS ABS_X 00000200\n"
            "[ 3.100000] /dev/input/event5: EV_KEY BTN_TOUCH DOWN\n"
            "[ 3.100000] /dev/input/event5: EV_SYN SYN_REPORT 00000000\n"
            "[ 3.200000] /dev/input/event5: EV_KEY BTN_TOUCH UP\n"
            "[ 3.200000] /dev/input/event5: EV_SYN SYN_REPORT 00000000\n"
            "[ 3.300000] /dev/input/event5: EV_KEY BTN_DIGI UP\n"
            "[ 3.300000] /dev/input/event5: EV_SYN SYN_REPORT 00000000\n"
        )
        groups = getevent_to_plan.group_events(
            getevent_to_plan.extract_device_events(recording, "sec_e-pen"))
        self.assertEqual(len(groups), 12)
        selected, summary = getevent_to_plan.select_latency_strokes(
            groups, [1_100_000_000, 3_100_000_000])
        self.assertEqual(summary["matched_strokes"], 2)
        self.assertEqual(summary["excluded_touches"], 1)
        self.assertEqual(summary["contact_intervals"], 3)
        self.assertEqual(len(selected), 8)
        plan = getevent_to_plan.build_plan(selected)
        touches = [command for command in map(json.loads, plan)
                   if command.get("command") == "inject"
                   and any(command["events"][index:index + 3]
                           == ["0x1", "0x14a", "1"]
                           for index in range(0, len(command["events"]), 3))]
        self.assertEqual(len(touches), 2)

    def test_latency_stroke_starts_reads_probe_clock_marks(self):
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "latency.csv")
            with open(path, "w", encoding="utf-8") as handle:
                handle.write("# frequency=1000000000\n")
                handle.write("time,event,x,y,extra,thread\n")
                handle.write("100,stroke_begin,0.00,0.00,0,1\n")
                handle.write("200,qt_event,4.00,0.00,0,1\n")
                handle.write("300,stroke_begin,0.00,0.00,0,1\n")
            self.assertEqual(
                getevent_to_plan.latency_stroke_starts(path), [100, 300])

    def test_cli_writes_plan_and_compare_output(self):
        with tempfile.TemporaryDirectory() as directory:
            recording = os.path.join(directory, "getevent.txt")
            with open(recording, "w", encoding="utf-8") as handle:
                handle.write(RECORDING)
            output = os.path.join(directory, "plan.json")
            original = os.path.join(directory, "original.json")
            with open(original, "w", encoding="utf-8") as handle:
                handle.write("\n".join(
                    json.dumps(command) for command in [
                        getevent_to_plan.PEN_REGISTER,
                        {"command": "delay", "id": "1", "duration": "1000"},
                        {"command": "inject", "id": "1", "events": [
                            "0x1", "0x140", "1",
                            "0x3", "0x0", "4096", "0x3", "0x1", "8192",
                            "0x3", "0x1a", "-10", "0x3", "0x1b", "20",
                            "0x1", "0x14a", "1", "0x0", "0x0", "0"]},
                        {"command": "delay", "id": "1", "duration": "4"},
                        {"command": "inject", "id": "1", "events": [
                            "0x3", "0x0", "4112", "0x3", "0x1a", "-3",
                            "0x0", "0x0", "0"]},
                        {"command": "delay", "id": "1", "duration": "4"},
                        {"command": "inject", "id": "1", "events": [
                            "0x3", "0x1", "8208", "0x0", "0x0", "0"]},
                        {"command": "delay", "id": "1", "duration": "5"},
                        {"command": "inject", "id": "1", "events": [
                            "0x1", "0x14a", "0", "0x1", "0x140", "0",
                            "0x0", "0x0", "0"]},
                        {"command": "delay", "id": "1", "duration": "500"},
                    ]) + "\n")
            completed = subprocess.run(
                [sys.executable,
                 os.path.join(ANDROID_PREDICT, "getevent_to_plan.py"),
                 recording, "--out", output, "--compare", original],
                check=True, capture_output=True, text=True)
            self.assertIn("frames=4", completed.stdout)
            self.assertIn("event_match=yes", completed.stdout)
            with open(output, encoding="utf-8") as handle:
                self.assertEqual(json.loads(handle.readline())["command"],
                                 "register")


if __name__ == "__main__":
    unittest.main()
