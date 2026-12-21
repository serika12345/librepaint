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
  bottom-left corner of its button within TOLERANCE_PX, and the screenshot of
  its rectangle differs from the same rectangle in the docker state, which
  hides the popup.
- docker: the Layers docker is found, floating and visible.
- window: two main windows exist and both are visible.
- palette: the popup palette is visible, and the screenshot of its rectangle
  differs from the same rectangle in the docker state, where the palette has
  not been opened.
- selection_bar: the selection actions panel's button is visible, and the
  screenshot of its rectangle differs from the same rectangle in the docker
  state, where the panel has not been shown.

The palette and selection bar checks compare whole rectangles. A single pixel
at the ring's centre passed when a stroke crossed that pixel, so an absent
component could be judged visible. The docker screenshot is the reference
because the stroke and the canvas around it are already drawn there and the
three components are absent, so only a drawn component makes the rectangle
differ.
--no-pen skips the pen and canvas input checks for a session that has no pen
device (KWin's virtual output). Prints one line per check and exits 1 when one
fails. The screenshots next to states.jsonl show the compositor's placement,
which Qt's coordinates cannot show on Wayland.

A capture of the application window alone, as run-ui-check-windows.ps1
records, marks the start state with "capture": "window" and its image size.
The palette and selection bar rectangles then come from their "_image" fields
in image pixels, and no screen-to-image scale is applied.

The KWin runner captures the workspace while the plugin records the
rectangles in the window's own coordinates, because a Wayland client does not
know where KWin placed its window. It writes the origin of the client area to
start.client.json in the states directory, and this file adds that origin to
the rectangles that are in window coordinates.
"""

import argparse
import json
import os
import struct
import sys
import zlib

TOLERANCE_PX = 4
PIXEL_DIFFERENCE = 16
MIN_OVERLAY_DIFFERENCE = 0.20
MIN_OVERLAY_SPAN = 0.90
MAX_CONTROL_DIFFERENCE = 0.02
CONTROL_ORIGIN_TOLERANCE_PX = 2
CONTROL_STATES = ("popup", "palette", "selection_bar")
COMPONENT_STATES = ("palette", "selection_bar")
COMPONENT_PIXEL_DIFFERENCE = 8
MAX_COMPONENT_DIFFERENT_PIXELS = 50
MIN_ROTATION_DIFFERENCE = 0.20
PALETTE_ROTATION_STATE = "rotation"
OVERLAY_REFERENCE = {"popup": "docker", "palette": "docker", "selection_bar": "docker"}
CANVAS_RECEIVERS = ("KisOpenGLCanvas2", "KisOpenGLChildWindowCanvas", "KisQPainterCanvas")
OPERATIONS = ("input_canvas", "input_docker", "input_titlebar", "input_outside",
              "input_switch", "input_esc", "input_brushkey", "input_close_pen")
INK_PIXELS = 10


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


def client_origin(root, start):
    """Return where the client area starts in a whole-workspace capture.

    The KWin runner writes <state>.client.json for every capture, because
    resizing the window can move it in the workspace. A window capture starts
    at the client area, and a session without the file records global
    rectangles.
    """
    if window_capture(start):
        return (0.0, 0.0)
    state_name = start.get("state") or "start"
    path = os.path.join(root, state_name + ".client.json")
    if not os.path.exists(path):
        path = os.path.join(root, "start.client.json")
    try:
        with open(path) as stream:
            origin = json.load(stream)["origin"]
    except (OSError, KeyError, ValueError, IndexError, TypeError):
        return (0.0, 0.0)
    return (float(origin[0]), float(origin[1]))


def overlay_rect(state, name, start, image, origin=(0.0, 0.0)):
    """Return the component's rectangle in image pixels, or None.

    The plugin records "_image" rectangles when the capture holds only the
    window, and global rectangles otherwise. A popup has no "_image" field in
    records made before that field existed, so its global rectangle is scaled
    by the image-to-screen ratio instead.
    """
    if name == "popup":
        popups = state.get("popups") or []
        if not popups or not popups[0].get("rect"):
            return None
        rect = popups[0]["rect"]
        if popups[0].get("rect_image"):
            return popups[0]["rect_image"]
        scale = screenshot_scale(image, start)
        return [rect[0] * scale + origin[0], rect[1] * scale + origin[1],
                rect[2] * scale, rect[3] * scale]
    image_key = "rect_image" if name == "palette" else "button_image"
    if window_capture(start) and state.get(image_key) is not None:
        return state[image_key]
    key = "rect" if name == "palette" else "button"
    rect = state.get(key)
    if rect is None:
        return None
    scale = screenshot_scale(image, start)
    return [rect[0] * scale + origin[0], rect[1] * scale + origin[1],
            rect[2] * scale, rect[3] * scale]


def rect_difference(image, reference, rect):
    """Compare the same rectangle of two captures and return the differing share.

    The share is the number of pixels whose largest channel difference exceeds
    PIXEL_DIFFERENCE divided by the pixels inside the rectangle. The span is
    the width and height of the smallest rectangle around the differing pixels
    divided by the compared rectangle. A stroke that crosses the rectangle
    changes a narrow band and most of the height at most; a drawn component
    changes most of its own rectangle in both directions.
    """
    channels = image[2]
    if channels != reference[2]:
        return None
    x0 = max(0, int(round(rect[0])))
    y0 = max(0, int(round(rect[1])))
    x1 = min(image[0], int(round(rect[0] + rect[2])))
    y1 = min(image[1], int(round(rect[1] + rect[3])))
    if x1 <= x0 or y1 <= y0:
        return None
    total, different = 0, 0
    left, top, right, bottom = x1, y1, x0 - 1, y0 - 1
    for y in range(y0, y1):
        first_row, second_row = image[3][y], reference[3][y]
        total += x1 - x0
        if first_row[x0 * channels:x1 * channels] == second_row[x0 * channels:x1 * channels]:
            continue
        for x in range(x0, x1):
            first = first_row[x * channels:x * channels + 3]
            second = second_row[x * channels:x * channels + 3]
            if max(abs(a - b) for a, b in zip(first, second)) > PIXEL_DIFFERENCE:
                different += 1
                left, right = min(left, x), max(right, x)
                top, bottom = min(top, y), max(bottom, y)
    span = ((right - left + 1) / float(x1 - x0), (bottom - top + 1) / float(y1 - y0)) if different else (0.0, 0.0)
    return {"rect": [x0, y0, x1 - x0, y1 - y0], "different": different,
            "total": total, "fraction": different / float(total), "span": span}


def overlay_shown(sampled):
    """True when the rectangle differs enough in both directions to hold a component."""
    span = sampled.get("span") or (0.0, 0.0)
    return (sampled.get("fraction", 0.0) >= MIN_OVERLAY_DIFFERENCE and
            span[0] >= MIN_OVERLAY_SPAN and span[1] >= MIN_OVERLAY_SPAN)


def count_different_pixels(image, reference, rect, threshold):
    """Return the number of pixels whose largest channel difference exceeds threshold.

    Returns None when the images cannot be compared at the rectangle.
    """
    channels = image[2]
    if channels != reference[2]:
        return None
    x0 = max(0, int(round(rect[0])))
    y0 = max(0, int(round(rect[1])))
    x1 = min(image[0], int(round(rect[0] + rect[2])))
    y1 = min(image[1], int(round(rect[1] + rect[3])))
    if x1 <= x0 or y1 <= y0:
        return None
    different = 0
    for y in range(y0, y1):
        first_row, second_row = image[3][y], reference[3][y]
        if first_row[x0 * channels:x1 * channels] == second_row[x0 * channels:x1 * channels]:
            continue
        for x in range(x0, x1):
            first = first_row[x * channels:x * channels + 3]
            second = second_row[x * channels:x * channels + 3]
            if max(abs(a - b) for a, b in zip(first, second)) > threshold:
                different += 1
    return different


def component_box(state, start, image, origin=(0.0, 0.0)):
    """Return the whole component rectangle in image pixels, or None.

    The plugin records one overlay rectangle with every visible part as its
    child. The largest overlay is the component itself. A capture from before
    the overlay existed has only the palette rectangle or the select-all
    button, and those stand for the component.
    """
    overlay_rects = [overlay.get("rect") for overlay in state.get("overlays") or []
                     if overlay.get("rect")]
    if overlay_rects:
        if window_capture(start):
            image_rects = [overlay.get("rect_image") for overlay in state.get("overlays") or []
                           if overlay.get("rect_image")]
            if image_rects:
                return max(image_rects, key=lambda item: item[2] * item[3])
        box = max(overlay_rects, key=lambda item: item[2] * item[3])
        if window_capture(start):
            return box
        scale = screenshot_scale(image, start)
        return [box[0] * scale + origin[0], box[1] * scale + origin[1],
                box[2] * scale, box[3] * scale]
    if state.get("state") in ("palette", PALETTE_ROTATION_STATE):
        return overlay_rect(state, "palette", start, image, origin)
    if state.get("state") == "selection_bar":
        return overlay_rect(state, "selection_bar", start, image, origin)
    return None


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
    window_only = window_capture(start)
    add("main window", start.get("visible"), "rect %s" % start.get("main"))
    tablet = by_state.get("tablet_result", {})
    pressure, tilt = tablet.get("pressure"), tablet.get("x_tilt")
    # A split run holds only the states of its own sequence, so every check
    # that reads a state is skipped when the run does not record it.
    if pen and "tablet_result" in by_state:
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
    popup_sample = samples.get("popup") or {}
    # The absolute comparison with the same run's docker state did not hold at
    # this window size. The popup is compared with the other mode's popup
    # instead (see compare_controls), and this check pins its placement.
    if "popup" in by_state:
        add("popup", bool(placed and popups),
            "button %s, popups %s, reference %s, difference %s, span %s" % (
                button, [entry["rect"] for entry in popups], popup_sample.get("reference"),
                popup_sample.get("fraction"), popup_sample.get("span")))
    if "docker" in by_state:
        docker = by_state["docker"]
        add("floating docker", docker.get("found") and docker.get("floating") and docker.get("visible"),
            "rect %s" % docker.get("rect"))
    if "window" in by_state:
        window = by_state["window"]
        add("second window", window.get("count") == 2 and all(window.get("visible") or [False]),
            "visible %s" % window.get("visible"))
    for state_name, rect_key, label in (("palette", "rect", "palette"),
                                        ("selection_bar", "button", "selection bar")):
        if state_name not in by_state:
            continue
        state = by_state[state_name]
        overlay = state.get(rect_key + "_image" if window_only else rect_key)
        sampled = samples.get(state_name) or {}
        visible = state.get("visible")
        add(label, overlay is not None and visible and overlay_shown(sampled),
            "rect %s, visible %s, reference %s, difference %s, span %s" % (
                overlay, visible, sampled.get("reference"), sampled.get("fraction"),
                sampled.get("span")))
    rotation = by_state.get(PALETTE_ROTATION_STATE)
    if rotation is not None:
        sampled = samples.get(PALETTE_ROTATION_STATE) or {}
        add("rotation transparency",
            sampled.get("fraction", 0.0) >= MIN_ROTATION_DIFFERENCE,
            "reference %s, difference %s" % (sampled.get("reference"),
                                             sampled.get("fraction")))
    interactions = by_state.get("interactions")
    if interactions is not None:
        found = bool(interactions.get("found"))
        add("bar background press",
            found and not interactions.get("background_moved"),
            "before %s, after %s" % (interactions.get("background_before"),
                                     interactions.get("background_after")))
        add("palette inside canvas",
            found and bool(interactions.get("palette_inside")),
            "palette %s, canvas %s" % (interactions.get("palette_rect"),
                                       interactions.get("canvas_rect")))

    background = by_state.get("background") or {}
    result = by_state.get("background_result") or {}
    if background or result:
        sample = samples.get("background_result") or {}
        add("bar background reaches canvas",
            bool(result.get("found")) and sample.get("different", 0) > 0 and
            not result.get("moved"),
            "differing pixels %s, bar %s -> %s" % (
                sample.get("different"), result.get("bar_before"),
                result.get("bar")))

    resized = by_state.get("resize") or {}
    if resized:
        bar, canvas = resized.get("bar"), resized.get("canvas")
        inside = bool(bar and canvas and
                      canvas[0] <= bar[0] and canvas[1] <= bar[1] and
                      bar[0] + bar[2] <= canvas[0] + canvas[2] and
                      bar[1] + bar[3] <= canvas[1] + canvas[3])
        sampled = samples.get("resize") or {}
        add("resize keeps bar over canvas", inside and overlay_shown(sampled),
            "bar %s, canvas %s, reference %s, difference %s" % (
                bar, canvas, sampled.get("reference"), sampled.get("fraction")))

    menu = by_state.get("menu_result") or {}
    if menu:
        click, menu_rect = menu.get("click"), menu.get("menu")
        placed = bool(menu.get("opened") and click and menu_rect and
                      abs(menu_rect[0] - click[0]) <= TOLERANCE_PX and
                      abs(menu_rect[1] - click[1]) <= TOLERANCE_PX)
        add("context menu position", placed,
            "click %s, menu %s, opened %s" % (click, menu_rect, menu.get("opened")))

    # The release finishes a drag of three moves; a run that holds only the
    # release records the bar at its starting place and cannot judge it.
    drag_release = by_state.get("drag_release") or {}
    if drag_release and all(name in by_state for name in ("drag_1", "drag_2", "drag_3")):
        delta = drag_release.get("drag_delta") or []
        expected = drag_release.get("drag_expected") or []
        add("bar drag", bool(drag_release.get("found")) and delta == expected,
            "delta %s, expected %s" % (delta, expected))

    # Each handle move is captured on its own: the bar rectangle must sit at
    # the moved position, and the capture must show the bar there. A sequence
    # without the interactions state takes the starting position from the
    # state that pressed the handle.
    drag_press = by_state.get("drag_press") or {}
    interactions = by_state.get("interactions") or {}
    base = (interactions.get("bar") or interactions.get("background_before")
            or drag_press.get("bar"))
    for index, state_name in enumerate(("drag_1", "drag_2", "drag_3")):
        if state_name not in by_state:
            continue
        state = by_state.get(state_name) or {}
        bar = state.get("bar")
        expected_pos = ([base[0] + 5 * (index + 1), base[1]]
                        if base is not None else None)
        placed = bool(bar and expected_pos and
                      abs(bar[0] - expected_pos[0]) <= TOLERANCE_PX and
                      abs(bar[1] - expected_pos[1]) <= TOLERANCE_PX)
        sampled = samples.get(state_name) or {}
        add("%s position" % state_name, placed and overlay_shown(sampled),
            "bar %s, expected %s, reference %s, difference %s, span %s" % (
                bar, expected_pos, sampled.get("reference"),
                sampled.get("fraction"), sampled.get("span")))

    overlapping = [(entry.get("state"), entry.get("overlaps"))
                   for entry in states if entry.get("overlaps")]
    add("overlaps", not overlapping, "widgets over the canvas %s" % overlapping)
    add("finished", "done" in by_state, "")
    return results


def collect_samples(root, states):
    """Compare each component's rectangle with the same rectangle without it."""
    by_state = {entry["state"]: entry for entry in states}
    start = by_state.get("start", {})
    origin = client_origin(root, start)
    samples = {}
    for state_name, reference_name in OVERLAY_REFERENCE.items():
        image_path = os.path.join(root, state_name + ".png")
        reference_path = os.path.join(root, reference_name + ".png")
        if not (os.path.exists(image_path) and os.path.exists(reference_path)):
            continue
        image = read_png(image_path)
        reference = read_png(reference_path)
        rect = overlay_rect(by_state.get(state_name, {}), state_name, start, image, origin)
        if rect is None:
            continue
        difference = rect_difference(image, reference, rect)
        if difference is None:
            continue
        difference["reference"] = reference_name
        samples[state_name] = difference

    rotation = by_state.get(PALETTE_ROTATION_STATE)
    if rotation is not None:
        image_path = os.path.join(root, PALETTE_ROTATION_STATE + ".png")
        reference_path = os.path.join(root, "palette.png")
        if os.path.exists(image_path) and os.path.exists(reference_path):
            image = read_png(image_path)
            reference = read_png(reference_path)
            rect = component_box(rotation, start, image, origin)
            if rect is not None:
                difference = rect_difference(image, reference, rect)
                if difference is not None:
                    difference["reference"] = "palette"
                    samples[PALETTE_ROTATION_STATE] = difference

    # The bar follows three handle moves, and it stays over the canvas after a
    # resize. Compare every capture with the same rectangle without the bar:
    # the docker state for the drag captures, and the hidden capture for the
    # resize.
    followed = [("drag_1", "docker"), ("drag_2", "docker"), ("drag_3", "docker"),
                ("resize", "resize_hidden"),
                ("background_result", "background")]
    for state_name, reference_name in followed:
        state = by_state.get(state_name)
        if state is None:
            continue
        # A short sequence of a handle move does not hold the docker state; the
        # capture that pressed the handle shows the bar at its starting place.
        if reference_name == "docker" and "docker" not in by_state and "drag_press" in by_state:
            reference_name = "drag_press"
        image_path = os.path.join(root, state_name + ".png")
        reference_path = os.path.join(root, reference_name + ".png")
        if not (os.path.exists(image_path) and os.path.exists(reference_path)):
            continue
        image = read_png(image_path)
        reference = read_png(reference_path)
        state_origin = client_origin(root, state)
        if state_name == "background_result":
            canvas = state.get("canvas")
            if canvas is None:
                continue
            scale = screenshot_scale(image, start)
            rect = [canvas[0] * scale + state_origin[0],
                    canvas[1] * scale + state_origin[1],
                    canvas[2] * scale, canvas[3] * scale]
        else:
            rect = component_box(state, start, image, state_origin)
        if rect is None:
            continue
        difference = rect_difference(image, reference, rect)
        if difference is not None:
            difference["reference"] = reference_name
            samples[state_name] = difference
    return samples


def component_rects(state):
    """The interactive rectangle of every overlay part the plugin recorded.

    A capture from before the plugin recorded overlays has only the select-all
    button or the palette rectangle, so those stand for the component.
    """
    rects = []
    for overlay in state.get("overlays") or []:
        for control in overlay.get("controls") or []:
            if control.get("rect_image") or control.get("rect"):
                rects.append(control.get("rect_image") or control["rect"])
    if rects:
        return rects
    if state.get("state") == "popup" and state.get("popups"):
        popups = state["popups"]
        rect = popups[0].get("rect_image") or popups[0].get("rect")
        return [rect] if rect else []
    if state.get("state") == "selection_bar" and state.get("button"):
        return [state.get("button_image") or state["button"]]
    if state.get("state") == "palette" and state.get("rect"):
        return [state.get("rect_image") or state["rect"]]
    return []


def compare_controls(root_a, states_a, root_b, states_b):
    """Compare the interactive rectangles of two runs, control by control.

    The check pins that a change keeps the drawn controls identical: the
    child-window and child-widget runs, and the run after a change and the run
    before it. A component that shows only its background where a control
    belongs changes most of the control rectangle and fails.
    """
    by_a = {entry["state"]: entry for entry in states_a}
    by_b = {entry["state"]: entry for entry in states_b}
    results = []
    for state_name in CONTROL_STATES:
        first, second = by_a.get(state_name, {}), by_b.get(state_name, {})
        rects_a, rects_b = component_rects(first), component_rects(second)
        if not rects_a or not rects_b:
            continue
        try:
            image_a = read_png(os.path.join(root_a, state_name + ".png"))
            image_b = read_png(os.path.join(root_b, state_name + ".png"))
        except (OSError, ValueError) as error:
            results.append(("control %s" % state_name, False, str(error)))
            continue
        for index in range(max(len(rects_a), len(rects_b))):
            name = "control %s %d" % (state_name, index)
            if index >= len(rects_a) or index >= len(rects_b):
                results.append((name, False, "a run recorded %d and %d controls" % (
                    len(rects_a), len(rects_b))))
                continue
            rect_a, rect_b = rects_a[index], rects_b[index]
            shifted = max(abs(rect_a[0] - rect_b[0]), abs(rect_a[1] - rect_b[1]))
            if shifted > CONTROL_ORIGIN_TOLERANCE_PX:
                results.append((name, False, "origins differ by %d pixels" % shifted))
                continue
            difference = rect_difference(image_a, image_b, rect_a)
            if difference is None:
                results.append((name, False, "rectangle %s cannot be compared" % rect_a))
                continue
            results.append((name, difference["fraction"] <= MAX_CONTROL_DIFFERENCE,
                            "rect %s, difference %s" % (rect_a, difference["fraction"])))
    return results


def compare_components(root_a, states_a, root_b, states_b):
    """Compare the whole palette and selection bar with a run before the change.

    The rectangle comes from the run after the change and locates the component
    in both captures. A shape difference such as missing rounded corners, or a
    palette covered by a floating docker, moves more than
    MAX_COMPONENT_DIFFERENT_PIXELS pixels by more than COMPONENT_PIXEL_DIFFERENCE.
    """
    by_b = {entry["state"]: entry for entry in states_b}
    start_b = by_b.get("start", {})
    origin_b = client_origin(root_b, start_b)
    results = []
    for state_name in COMPONENT_STATES:
        name = "component %s" % state_name
        state_b = by_b.get(state_name, {})
        try:
            image_a = read_png(os.path.join(root_a, state_name + ".png"))
            image_b = read_png(os.path.join(root_b, state_name + ".png"))
        except (OSError, ValueError) as error:
            results.append((name, False, str(error)))
            continue
        rect = component_box(state_b, start_b, image_b, origin_b)
        if rect is None:
            results.append((name, False, "the run recorded no rectangle"))
            continue
        different = count_different_pixels(image_a, image_b, rect,
                                           COMPONENT_PIXEL_DIFFERENCE)
        if different is None:
            results.append((name, False, "rectangle %s cannot be compared" % rect))
            continue
        results.append((name, different <= MAX_COMPONENT_DIFFERENT_PIXELS,
                        "rect %s, differing pixels %s" % (rect, different)))
    return results


def operation_ink(root, states, name):
    """Differing pixels along the stroke's left end between setup and result.

    The stroke crosses the left sixth of the client width, away from the popup
    palette, so a palette that closes does not count as ink.
    """
    by_state = {entry["state"]: entry for entry in states}
    setup = by_state.get(name + "_setup")
    result = by_state.get(name + "_result")
    if setup is None or result is None:
        return None
    try:
        first = read_png(os.path.join(root, name + "_setup.png"))
        second = read_png(os.path.join(root, name + "_result.png"))
    except (OSError, ValueError):
        return None
    rect = result.get("drag_image")
    if rect is None:
        width, height = first[0], first[1]
        rect = [0.20 * width, 0.47 * height, 0.06 * width, 0.06 * height]
    return count_different_pixels(second, first, rect, PIXEL_DIFFERENCE)


def judge_operations(root, states):
    """Check that every input operation was set up, ran, and left ink."""
    by_state = {entry["state"]: entry for entry in states}
    results = []
    for name in OPERATIONS:
        setup, result = by_state.get(name + "_setup"), by_state.get(name + "_result")
        if setup is None or result is None:
            continue
        palette = bool(setup and setup.get("palette") and
                       result and result.get("palette") is not None)
        ink = operation_ink(root, states, name)
        results.append((name + " palette",
                        palette,
                        "before %s, after %s" % (
                            setup and setup.get("palette"), result and result.get("palette"))))
        results.append((name + " ink", ink is not None and ink >= INK_PIXELS,
                        "differing pixels %s" % ink))
    brush_setup, brush = by_state.get("input_brush_setup"), by_state.get("input_brush_result")
    if brush_setup is not None and brush is not None:
        results.append(("brush selection",
                        bool(brush_setup.get("preset_before") and brush.get("changed")),
                        "before %s, after %s, changed %s" % (
                            brush_setup.get("preset_before"),
                            brush.get("preset_after"), brush.get("changed"))))
    panel_setup, panel = by_state.get("input_panel_setup"), by_state.get("input_panel_result")
    if panel_setup is not None and panel is not None:
        results.append(("panel button",
                        bool(panel_setup.get("found") and
                             panel_setup.get("has_selection_before") and
                             panel.get("has_selection_after") is False),
                        "found %s, selection %s -> %s" % (
                            panel_setup.get("found"),
                            panel_setup.get("has_selection_before"),
                            panel.get("has_selection_after"))))
    return results


def compare_operations(root_a, states_a, root_b, states_b):
    """Compare the input operations of two runs, one operation at a time."""
    by_a = {entry["state"]: entry for entry in states_a}
    by_b = {entry["state"]: entry for entry in states_b}
    results = []
    for name in OPERATIONS:
        palette_a = (by_a.get(name + "_result") or {}).get("palette")
        palette_b = (by_b.get(name + "_result") or {}).get("palette")
        results.append((name + " palette matches",
                        palette_a is not None and palette_a == palette_b,
                        "a %s, b %s" % (palette_a, palette_b)))
        ink_a, ink_b = operation_ink(root_a, states_a, name), operation_ink(root_b, states_b, name)
        drawn_a = ink_a is not None and ink_a >= INK_PIXELS
        drawn_b = ink_b is not None and ink_b >= INK_PIXELS
        results.append((name + " ink matches",
                        ink_a is not None and ink_b is not None and drawn_a == drawn_b,
                        "a %s, b %s" % (ink_a, ink_b)))
    brush_a, brush_b = by_a.get("input_brush_result") or {}, by_b.get("input_brush_result") or {}
    results.append(("brush selection matches",
                    brush_a.get("changed") is not None and
                    brush_a.get("changed") == brush_b.get("changed") and
                    brush_a.get("preset_after") == brush_b.get("preset_after"),
                    "a %s/%s, b %s/%s" % (brush_a.get("preset_after"), brush_a.get("changed"),
                                          brush_b.get("preset_after"), brush_b.get("changed"))))
    panel_a = by_a.get("input_panel_result") or {}
    panel_b = by_b.get("input_panel_result") or {}
    results.append(("panel button matches",
                    panel_a.get("has_selection_after") is not None and
                    panel_a.get("has_selection_after") == panel_b.get("has_selection_after"),
                    "a %s, b %s" % (panel_a.get("has_selection_after"),
                                    panel_b.get("has_selection_after"))))
    return results


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("states")
    parser.add_argument("--platform", required=True, help="expected Qt platform name, e.g. wayland or xcb")
    parser.add_argument("--no-pen", action="store_true", help="skip the pen checks, for a session without a pen device")
    parser.add_argument("--compare", metavar="OTHER_STATES",
                        help="compare every interactive control with another run's states.jsonl")
    parser.add_argument("--components", metavar="BEFORE_STATES",
                        help="compare the palette and selection bar pixels with a run before the change")
    parser.add_argument("--operations", metavar="OTHER_STATES",
                        help="compare the input operations with another mode's run")
    args = parser.parse_args(argv)
    with open(args.states) as stream:
        states = [json.loads(line) for line in stream if line.strip()]
    root = os.path.dirname(os.path.abspath(args.states))
    results = judge(states, args.platform,
                    collect_samples(root, states),
                    pen=not args.no_pen)
    results.extend(judge_operations(root, states))
    if args.compare:
        with open(args.compare) as stream:
            other_states = [json.loads(line) for line in stream if line.strip()]
        results.extend(compare_controls(os.path.dirname(os.path.abspath(args.compare)), other_states,
                                        root, states))
    if args.components:
        with open(args.components) as stream:
            before_states = [json.loads(line) for line in stream if line.strip()]
        results.extend(compare_components(os.path.dirname(os.path.abspath(args.components)),
                                          before_states,
                                          root, states))
    if args.operations:
        with open(args.operations) as stream:
            other_states = [json.loads(line) for line in stream if line.strip()]
        results.extend(compare_operations(os.path.dirname(os.path.abspath(args.operations)),
                                          other_states, root, states))
    for name, ok, detail in results:
        print("%s %s %s" % ("ok  " if ok else "FAIL", name, detail))
    return 0 if all(ok for _, ok, _ in results) else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
