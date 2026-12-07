#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Write the uinput stylus recording for the Android latency measurement.

The recording uses the hover passes and ink strokes of
scripts/perf/scenarios/pen-light.json (scripts/perf/pen-latency/trajectory.py)
and maps its normalised rectangle onto the canvas area of the portrait input
range of the tablet. The display is rotated, so the mapped screen x is
``Y_max - raw_y`` and the mapped screen y is ``raw_x``; the script keeps the
trajectory inside the canvas for either orientation by using the same safe
fraction of the input range as scripts/perf/android-predict/check.sh uses for
its strokes.

Usage:
  scenario.py --display 1752x2800 --out strokes.json [--scenario PATH]
"""

import argparse
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PEN_LATENCY = os.path.normpath(os.path.join(HERE, "..", "pen-latency"))
sys.path.insert(0, PEN_LATENCY)
import trajectory  # noqa: E402

DEFAULT_SCENARIO = os.path.normpath(
    os.path.join(HERE, "..", "scenarios", "pen-light.json"))

# Fraction of the raw input range used by the trajectory. The canvas occupies
# the central part of the portrait input range after the display rotation:
# raw X is the screen y range and raw Y is the reversed screen x range. These
# bounds keep the hover row and the stroke rows inside the document area and
# away from the toolbox and the dockers.
RAW_X_LOW = 0.13
RAW_X_HIGH = 0.92
RAW_Y_LOW = 0.25
RAW_Y_HIGH = 0.90


def parse_display(text):
    width, height = (int(value) for value in text.lower().split("x"))
    return width, height


def raw_point(x, y, raw_width, raw_height):
    """Map normalised trajectory coordinates to the uinput absolute range."""
    x_min = RAW_X_LOW * raw_width
    x_max = RAW_X_HIGH * raw_width
    y_min = RAW_Y_LOW * raw_height
    y_max = RAW_Y_HIGH * raw_height
    # screen x grows with the trajectory x; the raw y axis is reversed.
    raw_x = x_min + y * (x_max - x_min)
    raw_y = y_max - x * (y_max - y_min)
    return int(round(raw_x)), int(round(raw_y))


def write_scenario(options, display, out_path):
    raw_width, raw_height = display
    samples = list(trajectory.samples(0.0, 0.0, 1.0, 1.0, options))

    register = {
        "id": "1",
        "command": "register",
        "name": "LibrePaint Test Stylus",
        "vid": "0x18d2",
        "pid": "0x2c43",
        "bus": "usb",
        "configuration": [
            {"type": "UI_SET_EVBIT", "data": ["0x1", "0x3", "0x0"]},
            # BTN_TOUCH, BTN_TOOL_PEN, BTN_STYLUS
            {"type": "UI_SET_KEYBIT", "data": ["0x14a", "0x140", "0x14b"]},
            # ABS_X, ABS_Y, ABS_PRESSURE
            {"type": "UI_SET_ABSBIT", "data": ["0x0", "0x1", "0x18"]},
            {"type": "UI_SET_PROPBIT", "data": ["0x1"]},
        ],
        "abs_info": [
            {"code": "0x0", "info": {"value": "0", "minimum": "0",
                                     "maximum": str(raw_width), "fuzz": "0",
                                     "flat": "0", "resolution": "0"}},
            {"code": "0x1", "info": {"value": "0", "minimum": "0",
                                     "maximum": str(raw_height - 1), "fuzz": "0",
                                     "flat": "0", "resolution": "0"}},
            {"code": "0x18", "info": {"value": "0", "minimum": "0",
                                      "maximum": "255", "fuzz": "0",
                                      "flat": "0", "resolution": "0"}},
        ],
    }

    lines = [json.dumps(register)]

    def command(fields):
        lines.append(json.dumps({key: str(value) if not isinstance(value, list)
                                 else [str(item) for item in value]
                                 for key, value in fields.items()}))

    def inject(events):
        command({"command": "inject", "id": "1", "events": events})

    def delay(milliseconds):
        if milliseconds > 0:
            command({"command": "delay", "id": "1", "duration": int(milliseconds)})

    def press_events(raw_x, raw_y, pressed):
        return ["0x1", "0x140", "1",
                "0x3", "0x0", str(raw_x),
                "0x3", "0x1", str(raw_y),
                "0x3", "0x18", "128" if pressed else "0",
                "0x1", "0x14a", "1" if pressed else "0",
                "0x0", "0x0", "0"]

    def move_events(raw_x, raw_y, pressed):
        return ["0x3", "0x0", str(raw_x),
                "0x3", "0x1", str(raw_y),
                "0x3", "0x18", "128" if pressed else "0",
                "0x1", "0x14a", "1" if pressed else "0",
                "0x0", "0x0", "0"]

    delay(1000)
    previous_ms = 0
    previous_pressed = False
    for index, (time_s, _phase, _band, x, y, pressed) in enumerate(samples):
        raw_x, raw_y = raw_point(x, y, raw_width, raw_height)
        now_ms = int(round(time_s * 1000.0))
        delay(now_ms - previous_ms)
        previous_ms = now_ms
        if index == 0:
            inject(press_events(raw_x, raw_y, pressed))
        else:
            inject(move_events(raw_x, raw_y, pressed))
        previous_pressed = pressed

    if previous_pressed:
        inject(["0x1", "0x14a", "0", "0x1", "0x140", "0", "0x0", "0x0", "0"])
    else:
        inject(["0x1", "0x140", "0", "0x0", "0x0", "0"])
    delay(500)

    with open(out_path, "w", encoding="utf-8") as handle:
        handle.write("\n".join(lines) + "\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--display", required=True,
                        help="physical display size as WIDTHxHEIGHT, e.g. 1752x2800")
    parser.add_argument("--out", required=True)
    parser.add_argument("--scenario", default=DEFAULT_SCENARIO)
    args = parser.parse_args()

    with open(args.scenario, encoding="utf-8") as handle:
        scenario = json.load(handle)
    options = scenario.get("trajectory") or {}
    write_scenario(options, parse_display(args.display), args.out)


if __name__ == "__main__":
    main()
