#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Judge the states.jsonl of run-ui-check.sh.

Checks, for the expected Qt platform:
- start: the main window is visible.
- tablet_result: the virtual pen's stroke arrived as tablet events with
  pressure from at most 0.3 to at least 0.8 and x tilt from at most -20 to at
  least +20 degrees (virtual_tablet.py sends 0.1 to 1.0 and -30 to +30). The
  events also reached the canvas widget, so the stroke still travels through
  the canvas input path.
- popup: the brush preset popup is visible, its top-left corner is at the
  bottom-left corner of its button within TOLERANCE_PX.
- docker: the Layers docker is found, floating and visible.
- window: two main windows exist and both are visible.
- palette: the popup palette is visible, and the screenshot pixel at the
  centre of its ring differs from the canvas background sampled next to it.
- selection_bar: the selection actions panel's button is visible, and the
  screenshot pixel at the button differs from the canvas background.
--no-pen skips the pen and canvas input checks for a session that has no pen
device (KWin's virtual output). Prints one line per check and exits 1 when one
fails. The screenshots next to states.jsonl show the compositor's placement,
which Qt's coordinates cannot show on Wayland.

A capture of the application window alone, as run-ui-check-windows.ps1
records, marks the start state with "capture": "window" and its image size.
The palette and selection bar rectangles then come from their "_image" fields
in image pixels, and no screen-to-image scale is applied.
"""

import argparse
import json
import os
import struct
import sys
import zlib

TOLERANCE_PX = 4
PIXEL_DIFFERENCE = 16
MIN_OVERLAY_RUN = 8
SEARCH_MARGIN_PX = 90
CANVAS_RECEIVERS = ("KisOpenGLCanvas2", "KisOpenGLChildWindowCanvas", "KisQPainterCanvas")


def read_png(path):
    """Return (width, height, channels, rows) of an 8-bit RGB or RGBA PNG."""
    with open(path, "rb") as stream:
        data = stream.read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("%s is not a PNG" % path)
    offset, chunks = 8, []
    width = height = color = None
    while offset < len(data):
        length = struct.unpack(">I", data[offset:offset + 4])[0]
        kind = data[offset + 4:offset + 8]
        body = data[offset + 8:offset + 8 + length]
        offset += length + 12
        if kind == b"IHDR":
            width, height, depth, color, _, _, interlace = struct.unpack(">IIBBBBB", body)
            if depth != 8 or color not in (2, 6) or interlace:
                raise ValueError("%s is not an 8-bit, non-interlaced RGB or RGBA PNG" % path)
        elif kind == b"IDAT":
            chunks.append(body)
        elif kind == b"IEND":
            break
    channels = 3 if color == 2 else 4
    raw = zlib.decompress(b"".join(chunks))
    stride = width * channels
    rows, previous, position = [], bytearray(stride), 0
    for _ in range(height):
        filter_type = raw[position]
        position += 1
        row = bytearray(raw[position:position + stride])
        position += stride
        if filter_type == 1:
            for index in range(channels, stride):
                row[index] = (row[index] + row[index - channels]) & 0xFF
        elif filter_type == 2:
            for index in range(stride):
                row[index] = (row[index] + previous[index]) & 0xFF
        elif filter_type == 3:
            for index in range(stride):
                left = row[index - channels] if index >= channels else 0
                row[index] = (row[index] + ((left + previous[index]) >> 1)) & 0xFF
        elif filter_type == 4:
            for index in range(stride):
                left = row[index - channels] if index >= channels else 0
                up = previous[index]
                upleft = previous[index - channels] if index >= channels else 0
                estimate = left + up - upleft
                distances = (abs(estimate - left), abs(estimate - up), abs(estimate - upleft))
                predictor = left if distances[0] <= distances[1] and distances[0] <= distances[2] else (
                    up if distances[1] <= distances[2] else upleft)
                row[index] = (row[index] + predictor) & 0xFF
        elif filter_type != 0:
            raise ValueError("%s uses PNG filter %d" % (path, filter_type))
        rows.append(row)
        previous = row
    return width, height, channels, rows


def pixel(image, x, y):
    width, height, channels, rows = image
    x = min(max(int(round(x)), 0), width - 1)
    y = min(max(int(round(y)), 0), height - 1)
    return tuple(rows[y][x * channels:x * channels + 3])


def screenshot_scale(image, start):
    screen = start.get("screen")
    if screen and screen[2]:
        return image[0] / float(screen[2])
    return 1.0


def window_capture(start):
    """True when the screenshot contains only the application window.

    run-ui-check-windows.ps1 captures the main window's client area, so the
    overlay rectangles in "_image" fields are already in image pixels.
    """
    return start.get("capture") == "window" and bool(start.get("image"))


def sample(image, overlay, main, start, probe=0.5, scale=None):
    """Sample the overlay centre and the canvas background beside it.

    A Wayland client does not know where the compositor placed its window, so
    the recorded global coordinates are relative to the client area. Search the
    probe column around the recorded rectangle for the longest run of pixels
    that differ from the canvas background and take its centre, so the capture
    is sampled where the compositor drew the overlay.

    scale overrides the image-to-screen ratio for a capture of the window
    alone, whose rectangles are already in image pixels.
    """
    if scale is None:
        scale = screenshot_scale(image, start)
    background = None
    overlay_rect = [overlay[0] * scale, overlay[1] * scale, overlay[2] * scale, overlay[3] * scale]
    for x_fraction, y_fraction in ((0.25, 0.30), (0.75, 0.30), (0.25, 0.70), (0.75, 0.70)):
        x = (main[0] + main[2] * x_fraction) * scale
        y = (main[1] + main[3] * y_fraction) * scale
        inside = (overlay_rect[0] <= x <= overlay_rect[0] + overlay_rect[2] and
                  overlay_rect[1] <= y <= overlay_rect[1] + overlay_rect[3])
        if not inside:
            background = pixel(image, x, y)
            break
    probe_x = int(round((overlay[0] + overlay[2] * probe) * scale))
    top = int(round(overlay[1] * scale)) - SEARCH_MARGIN_PX
    bottom = int(round((overlay[1] + overlay[3]) * scale)) + SEARCH_MARGIN_PX
    runs, first = [], None
    for y in range(max(top, 0), min(bottom, image[1] - 1) + 1):
        if differs(pixel(image, probe_x, y), background):
            if first is None:
                first = y
        elif first is not None:
            runs.append((first, y - 1))
            first = None
    if first is not None:
        runs.append((first, min(bottom, image[1] - 1)))
    run = max(runs, key=lambda item: item[1] - item[0]) if runs else None
    if run is not None and run[1] - run[0] + 1 >= MIN_OVERLAY_RUN:
        centre = pixel(image, (overlay[0] + overlay[2] / 2.0) * scale, (run[0] + run[1]) // 2)
    else:
        run = None
        centre = pixel(image, (overlay[0] + overlay[2] / 2.0) * scale,
                       (overlay[1] + overlay[3] / 2.0) * scale)
    return {"center": centre, "background": background, "run": run}


def differs(first, second):
    return first is not None and second is not None and max(
        abs(a - b) for a, b in zip(first, second)) > PIXEL_DIFFERENCE


def judge(states, platform, samples=None, pen=True):
    """Return [(check, ok, detail)]."""
    by_state = {entry["state"]: entry for entry in states}
    samples = samples or {}
    results = []

    def add(name, ok, detail):
        results.append((name, bool(ok), detail))

    platforms = sorted({entry.get("platform") for entry in states})
    add("platform", platforms == [platform], "recorded %s" % ",".join(map(str, platforms)))
    for name in ("start", "tablet", "tablet_result", "popup", "docker", "window",
                 "palette", "selection_bar"):
        if "error" in by_state.get(name, {}):
            add(name, False, by_state[name]["error"])
    start = by_state.get("start", {})
    window = window_capture(start)
    add("main window", start.get("visible"), "rect %s" % start.get("main"))
    tablet = by_state.get("tablet_result", {})
    pressure, tilt = tablet.get("pressure"), tablet.get("x_tilt")
    if pen:
        add("pen pressure", pressure and pressure[0] <= 0.3 and pressure[1] >= 0.8,
            "%s events, %s pressed, pressure %s" % (tablet.get("events"), tablet.get("pressed"), pressure))
        add("pen tilt", tilt and tilt[0] <= -20 and tilt[1] >= 20, "x tilt %s, y tilt %s" % (tilt, tablet.get("y_tilt")))
        receivers = tablet.get("receivers") or {}
        canvas_events = sum(count for name, count in receivers.items() if name in CANVAS_RECEIVERS)
        add("canvas input", canvas_events > 0, "canvas events %s, receivers %s" % (canvas_events, receivers))
    popup = by_state.get("popup", {})
    button = popup.get("button")
    popups = popup.get("popups") or []
    placed = False
    if button and popups:
        x, y = popups[0]["rect"][:2]
        placed = abs(x - button[0]) <= TOLERANCE_PX and abs(y - (button[1] + button[3])) <= TOLERANCE_PX
    add("popup", placed, "button %s, popups %s" % (button, [entry["rect"] for entry in popups]))
    docker = by_state.get("docker", {})
    add("floating docker", docker.get("found") and docker.get("floating") and docker.get("visible"),
        "rect %s" % docker.get("rect"))
    window = by_state.get("window", {})
    add("second window", window.get("count") == 2 and all(window.get("visible") or [False]),
        "visible %s" % window.get("visible"))
    for state_name, rect_key, label in (("palette", "rect", "palette"),
                                        ("selection_bar", "button", "selection bar")):
        state = by_state.get(state_name, {})
        overlay = state.get(rect_key + "_image" if window else rect_key)
        sampled = samples.get(state_name) or {}
        centre, background = sampled.get("center"), sampled.get("background")
        visible = state.get("visible")
        add(label, overlay is not None and visible and differs(centre, background),
            "rect %s, visible %s, centre %s, background %s, run %s" % (
                overlay, visible, centre, background, sampled.get("run")))
    add("finished", "done" in by_state, "")
    return results


def collect_samples(root, states):
    """Read the state screenshots next to states.jsonl and sample their pixels."""
    start = next((entry for entry in states if entry["state"] == "start"), {})
    main = start.get("main")
    window = window_capture(start)
    samples = {}
    if not main:
        return samples
    for state_name, rect_key, probe in (("palette", "rect", 0.25), ("selection_bar", "button", 0.5)):
        path = os.path.join(root, state_name + ".png")
        state = next((entry for entry in states if entry["state"] == state_name), {})
        overlay = state.get(rect_key + "_image" if window else rect_key)
        if overlay is None or not os.path.exists(path):
            continue
        samples[state_name] = sample(read_png(path), overlay, main, start, probe,
                                     scale=1.0 if window else None)
    return samples


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("states")
    parser.add_argument("--platform", required=True, help="expected Qt platform name, e.g. wayland or xcb")
    parser.add_argument("--no-pen", action="store_true", help="skip the pen checks, for a session without a pen device")
    args = parser.parse_args(argv)
    with open(args.states) as stream:
        states = [json.loads(line) for line in stream if line.strip()]
    samples = collect_samples(os.path.dirname(os.path.abspath(args.states)), states)
    results = judge(states, args.platform, samples, pen=not args.no_pen)
    for name, ok, detail in results:
        print("%s %s %s" % ("ok  " if ok else "FAIL", name, detail))
    return 0 if all(ok for _, ok, _ in results) else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
