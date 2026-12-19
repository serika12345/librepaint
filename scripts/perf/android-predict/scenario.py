#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Write the uinput stylus recording for the Android latency measurement.

The recording uses the hover passes and ink strokes of
scripts/perf/scenarios/pen-light.json (scripts/perf/pen-latency/trajectory.py).

The document rectangle on the display comes from a raw screenshot taken after
the document opens: the largest white rectangle is the blank canvas. Its width
divided by the document width is the display magnification, and its top-left
corner is the scroll position. The trajectory is mapped into that rectangle
with a margin of 5 % of the document width and height. The six strokes are
placed side by side across the document width, and the plan fails when a point
leaves the document rectangle.

Usage:
  scenario.py --display 1752x2800 --screenshot screen.raw --out strokes.json
  scenario.py --display 1752x2800 --view-scale 0.258 --scroll 280,813 \
      --out strokes.json [--scenario PATH]
"""

import argparse
import json
import math
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PEN_LATENCY = os.path.normpath(os.path.join(HERE, "..", "pen-latency"))
sys.path.insert(0, PEN_LATENCY)
import trajectory  # noqa: E402

DEFAULT_SCENARIO = os.path.normpath(
    os.path.join(HERE, "..", "scenarios", "pen-light.json"))

DEFAULT_DOCUMENT = (2048, 1536)
DOCUMENT_MARGIN = 0.05
WHITE_MIN = 240
MIN_RUN_FRACTION = 0.25
MAX_SCALE_MISMATCH = 0.02


def parse_size(text):
    width, height = (int(value) for value in text.lower().split("x"))
    return width, height


def parse_scroll(text):
    x, y = (float(value) for value in text.split(","))
    return x, y


def document_rect(document, view_scale, scroll):
    """Return the document rectangle in display coordinates."""
    if view_scale <= 0:
        raise ValueError("the view scale must be positive: %s" % view_scale)
    width, height = document
    return (scroll[0], scroll[1], width * view_scale, height * view_scale)


def inset_rect(rect, fraction):
    dx = rect[2] * fraction
    dy = rect[3] * fraction
    return (rect[0] + dx, rect[1] + dy, rect[2] - 2 * dx, rect[3] - 2 * dy)


def plan_point(rect, band, x, y, stroke_count, margin=DOCUMENT_MARGIN):
    """Map one normalised trajectory point into the document rectangle.

    The trajectory x is the long axis of a stroke and becomes the display y.
    The trajectory y is the row and becomes the display x. A stroke row uses
    the centre of its column, so the requested number of strokes spread over
    the usable width with equal spacing. The hover pass keeps its own row.
    """
    usable = inset_rect(rect, margin)
    if band.startswith("stroke"):
        index = int(band[len("stroke"):])
        if not 0 <= index < stroke_count:
            raise ValueError("stroke index %d is outside %d strokes"
                             % (index, stroke_count))
        px = usable[0] + (index + 0.5) * usable[2] / stroke_count
    else:
        px = usable[0] + y * usable[2]
    py = usable[1] + x * usable[3]
    return px, py


def contains(rect, point):
    return (rect[0] <= point[0] <= rect[0] + rect[2]
            and rect[1] <= point[1] <= rect[1] + rect[3])


def validate_points(rect, points):
    for point in points:
        if not contains(rect, point):
            raise ValueError(
                "the plan point (%.1f, %.1f) is outside the document rectangle "
                "(%.1f, %.1f, %.1f, %.1f)" % (point + rect))


def load_raw_screenshot(path):
    with open(path, "rb") as handle:
        data = handle.read()
    if len(data) < 16:
        raise ValueError("the screenshot is too short: %s" % path)
    width, height, _format = struct.unpack_from("<III", data, 0)
    size = width * height * 4
    if size > len(data):
        raise ValueError("the screenshot is not 4-byte RGBA: %s" % path)
    return width, height, data[len(data) - size:]


def find_document_rect(width, height, pixels, min_run_fraction=MIN_RUN_FRACTION):
    """Return the bounding box of the largest white area in a raw screenshot."""
    minimum = max(1, int(width * min_run_fraction))
    left = top = right = bottom = None
    for y in range(height):
        row = y * width * 4
        run_start = None
        best_start = 0
        best_length = 0
        for x in range(width):
            offset = row + x * 4
            white = (pixels[offset] >= WHITE_MIN
                     and pixels[offset + 1] >= WHITE_MIN
                     and pixels[offset + 2] >= WHITE_MIN)
            if white:
                if run_start is None:
                    run_start = x
            elif run_start is not None:
                length = x - run_start
                if length > best_length:
                    best_length = length
                    best_start = run_start
                run_start = None
        if run_start is not None:
            length = width - run_start
            if length > best_length:
                best_length = length
                best_start = run_start
        if best_length < minimum:
            continue
        if top is None:
            left, top, right, bottom = best_start, y, best_start, y
        left = min(left, best_start)
        right = max(right, best_start + best_length - 1)
        bottom = y
    if top is None:
        raise ValueError("no white document rectangle in the screenshot")
    return (left, top, right - left + 1, bottom - top + 1)


def scale_and_scroll(rect, document):
    """Return the view scale and scroll position of a detected document."""
    scale_x = rect[2] / float(document[0])
    scale_y = rect[3] / float(document[1])
    if abs(scale_x - scale_y) > MAX_SCALE_MISMATCH * max(scale_x, scale_y):
        raise ValueError(
            "the screenshot rectangle %.1fx%.1f does not match the document "
            "aspect ratio %.1fx%.1f" % (rect[2], rect[3], document[0], document[1]))
    return (scale_x + scale_y) / 2.0, (rect[0], rect[1])


def _closed_curve_points(shape, a, b, count=4096):
    points = []
    for index in range(count):
        theta = 2.0 * math.pi * index / count
        if shape == "figure8":
            # Lemniscate of Gerono: a closed smooth figure eight.
            points.append((a * math.sin(theta),
                           b * math.sin(theta) * math.cos(theta)))
        else:
            points.append((a * math.cos(theta), b * math.sin(theta)))
    return points


def _curve_arc_table(points):
    lengths = [0.0]
    for (x0, y0), (x1, y1) in zip(points, points[1:] + points[:1]):
        lengths.append(lengths[-1] + math.hypot(x1 - x0, y1 - y0))
    return lengths


def _point_at_arc(points, lengths, distance):
    total = lengths[-1]
    if total <= 0.0:
        return points[0]
    distance = distance % total
    low, high = 0, len(points)
    while low + 1 < high:
        middle = (low + high) // 2
        if lengths[middle] <= distance:
            low = middle
        else:
            high = middle
    start, end = points[low % len(points)], points[(low + 1) % len(points)]
    span = lengths[low + 1] - lengths[low]
    fraction = 0.0 if span <= 0.0 else (distance - lengths[low]) / span
    return (start[0] + (end[0] - start[0]) * fraction,
            start[1] + (end[1] - start[1]) * fraction)


def curve_samples(options, rect):
    """Return (time_s, stroke_index, px, py, pressed) for closed curve strokes.

    Each stroke runs at a constant speed in display pixels along an ellipse
    or figure eight inside the usable document rectangle, then releases the
    pen for the requested gap before the next stroke.
    """
    shape = options.get("shape", "ellipse")
    if shape not in ("ellipse", "figure8"):
        raise ValueError("unknown curve shape: %s" % shape)
    rate = float(options.get("rate", 240.0))
    if rate <= 0.0:
        raise ValueError("the sample rate must be positive")
    speed = float(options.get("speed_px_per_ms", 1.5))
    if speed <= 0.0:
        raise ValueError("the curve speed must be positive")
    stroke_seconds = float(options.get("stroke_seconds", 10.5))
    if stroke_seconds < 10.0:
        raise ValueError("stroke_seconds must be at least 10")
    gap_seconds = float(options.get("gap_seconds", 5.5))
    if gap_seconds < 5.0:
        raise ValueError("gap_seconds must be at least 5")
    stroke_count = int(options.get("strokes", 3))
    if stroke_count < 1:
        raise ValueError("strokes must be positive")
    usable = inset_rect(rect, DOCUMENT_MARGIN)
    step = 1.0 / rate
    placed = []
    time_s = 0.0
    speed_px_s = speed * 1000.0
    for index in range(stroke_count):
        band_height = usable[3] / stroke_count
        center_x = usable[0] + usable[2] / 2.0
        center_y = usable[1] + (index + 0.5) * band_height
        a = usable[2] * 0.48
        b = band_height * 0.40
        points = _closed_curve_points(shape, a, b)
        lengths = _curve_arc_table(points)
        total = lengths[-1]
        if index == 0:
            # Hover along the first part of the curve before the pen touches
            # down, so the app switches to the stylus device and reads its
            # LastPreset key before the first stroke begins.
            lead_samples = int(round(0.25 * rate))
            for sample in range(lead_samples):
                offset = (speed_px_s * sample * step) % total
                x, y = _point_at_arc(points, lengths, offset)
                placed.append((time_s + sample * step, "stroke%d" % index,
                               center_x + x, center_y + y, False))
            time_s += lead_samples * step
        sample_count = int(round(stroke_seconds * rate))
        for sample in range(sample_count + 1):
            offset = (speed_px_s * sample * step) % total
            x, y = _point_at_arc(points, lengths, offset)
            placed.append((time_s + sample * step, "stroke%d" % index,
                           center_x + x, center_y + y, True))
        end_time = time_s + sample_count * step
        last_x, last_y = placed[-1][2], placed[-1][3]
        end_x = last_x
        end_y = last_y
        placed.append((end_time + step, "stroke%d" % index,
                       end_x, end_y, False))
        time_s = end_time + step + gap_seconds
    return placed


def write_scenario(options, display, document, view_scale, scroll, out_path):
    raw_width, raw_height = display
    rect = document_rect(document, view_scale, scroll)
    stroke_count = int(options["strokes"])
    if options.get("shape"):
        placed = curve_samples(options, rect)
    else:
        samples = list(trajectory.samples(0.0, 0.0, 1.0, 1.0, options))

        placed = []
        for time_s, _phase, band, x, y, pressed in samples:
            px, py = plan_point(rect, band, x, y, stroke_count)
            placed.append((time_s, band, px, py, pressed))

    validate_points(rect, [(px, py) for _time, _band, px, py, _pressed in placed])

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
    for index, (time_s, _band, px, py, pressed) in enumerate(placed):
        raw_x = int(round(px))
        raw_y = int(round(py))
        if not (0 <= raw_x <= raw_width and 0 <= raw_y <= raw_height - 1):
            raise ValueError("the plan point (%d, %d) is outside the display"
                             % (raw_x, raw_y))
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
    parser.add_argument("--document", default="%dx%d" % DEFAULT_DOCUMENT,
                        help="document size as WIDTHxHEIGHT")
    parser.add_argument("--screenshot",
                        help="raw screencap of the opened blank document")
    parser.add_argument("--view-scale", type=float,
                        help="display pixels per document pixel")
    parser.add_argument("--scroll", help="document top-left in display pixels as X,Y")
    parser.add_argument("--out", required=True)
    parser.add_argument("--scenario", default=DEFAULT_SCENARIO)
    args = parser.parse_args()

    display = parse_size(args.display)
    document = parse_size(args.document)
    if args.screenshot:
        width, height, pixels = load_raw_screenshot(args.screenshot)
        if (width, height) != display:
            parser.error("the screenshot is %dx%d, the display is %dx%d"
                         % (width, height, display[0], display[1]))
        rect = find_document_rect(width, height, pixels)
        view_scale, scroll = scale_and_scroll(rect, document)
    elif args.view_scale is not None and args.scroll:
        view_scale = args.view_scale
        scroll = parse_scroll(args.scroll)
    else:
        parser.error("give --screenshot, or both --view-scale and --scroll")

    with open(args.scenario, encoding="utf-8") as handle:
        scenario = json.load(handle)
    options = scenario.get("trajectory") or {}
    try:
        write_scenario(options, display, document, view_scale, scroll, args.out)
    except ValueError as error:
        raise SystemExit("error: %s" % error)


if __name__ == "__main__":
    main()
