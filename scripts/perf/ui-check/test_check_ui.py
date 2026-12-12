#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the two capture layouts check_ui.py judges.

The Linux runner captures the whole screen and records global rectangles, so
the overlay rectangles are scaled into the image. The Windows runner captures
only the main window's client area and records "_image" rectangles in image
pixels. These tests pin both paths: an existing screen capture must give the
same result with the window-capture fields present, and the window capture
must compare its own rectangles. The last test pins the difference rule: a
stroke that crosses a component's rectangle must not pass as the component.
"""

import json
import math
import os
import struct
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import check_ui


def write_rows_png(path, width, height, rows):
    raw = b"".join(b"\x00" + bytes(row) for row in rows)

    def chunk(kind, data):
        return (struct.pack(">I", len(data)) + kind + data +
                struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF))

    with open(path, "wb") as stream:
        stream.write(b"\x89PNG\r\n\x1a\n" +
                     chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)) +
                     chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def write_png(path, width, height, marks):
    """Write a white RGB image with filled rectangles at marks.

    A mark is (x0, y0, x1, y1) for black or (x0, y0, x1, y1, rgb) for a color.
    """
    rows = [bytearray(b"\xff" * (width * 3)) for _ in range(height)]
    for mark in marks:
        x0, y0, x1, y1 = mark[:4]
        color = bytes(mark[4]) if len(mark) > 4 else b"\x00\x00\x00"
        for y in range(max(y0, 0), min(y1, height)):
            for x in range(max(x0, 0), min(x1, width)):
                rows[y][x * 3:x * 3 + 3] = color
    write_rows_png(path, width, height, rows)


def write_rounded_png(path, width, height, rect, radius, color=(0, 0, 0)):
    """Write a white RGB image with a rounded, filled rectangle."""
    x0, y0, x1, y1 = rect
    rows = [bytearray(b"\xff" * (width * 3)) for _ in range(height)]
    for y in range(max(y0, 0), min(y1, height)):
        distance = min(y - y0, y1 - 1 - y)
        inset = 0
        if distance < radius:
            inset = radius - int(math.sqrt(radius * radius -
                                            (radius - distance - 1) ** 2))
        for x in range(max(x0 + inset, 0), min(x1 - inset, width)):
            rows[y][x * 3:x * 3 + 3] = bytes(color)
    write_rows_png(path, width, height, rows)


def component_states(palette, selection):
    return [
        {"state": "start", "platform": "wayland", "main": [0, 0, 200, 200],
         "visible": True, "screen": [0, 0, 200, 200]},
        {"state": "palette", "platform": "wayland",
         "overlays": [{"rect": palette}]},
        {"state": "selection_bar", "platform": "wayland",
         "overlays": [{"rect": selection}]},
    ]


def result(results, name):
    return next(ok for check, ok, _detail in results if check == name)


def states(platform, window, screen, palette, selection, popup):
    start = {"state": "start", "platform": platform, "main": screen, "visible": True,
             "screen": screen}
    if window:
        start["image"] = screen[:2]
        start["capture"] = "window"
    return [
        start,
        {"state": "tablet_result", "platform": platform, "events": 20, "pressed": 10,
         "pressure": [0.1, 1.0], "x_tilt": [-30, 30], "y_tilt": [0, 0],
         "receivers": {"KisOpenGLCanvas2": 20}},
        {"state": "popup", "platform": platform, "button": popup[:2] + [20, 20],
         "popups": [{"rect": [popup[0], popup[1] + 20, 30, 30]}]},
        {"state": "docker", "platform": platform, "found": True, "floating": True,
         "visible": True, "rect": [0, 0, 10, 10]},
        {"state": "window", "platform": platform, "count": 2, "visible": [True, True]},
        {"state": "palette", "platform": platform, "found": True, "visible": True,
         "rect": palette, "rect_image": palette},
        {"state": "selection_bar", "platform": platform, "visible": True,
         "button": selection, "button_image": selection},
        {"state": "done", "platform": platform},
    ]


class CaptureLayoutTest(unittest.TestCase):
    def test_window_capture_samples_image_rectangles(self):
        palette, selection, popup = [100, 100, 50, 50], [200, 150, 40, 40], [10, 10, 30, 30]
        entries = states("windows", True, [0, 0, 400, 300], palette, selection, popup)
        with tempfile.TemporaryDirectory() as root:
            write_png(os.path.join(root, "docker.png"), 400, 300, [(110, 90, 113, 160)])
            write_png(os.path.join(root, "popup.png"), 400, 300,
                      [(110, 90, 113, 160), (10, 30, 40, 60)])
            write_png(os.path.join(root, "palette.png"), 400, 300,
                      [(110, 90, 113, 160), (100, 100, 150, 150)])
            write_png(os.path.join(root, "selection_bar.png"), 400, 300,
                      [(110, 90, 113, 160), (200, 150, 240, 190)])
            samples = check_ui.collect_samples(root, entries)
            results = check_ui.judge(entries, "windows", samples)
        self.assertTrue(result(results, "popup"))
        self.assertTrue(result(results, "palette"))
        self.assertTrue(result(results, "selection bar"))

    def test_screen_capture_ignores_window_rectangles(self):
        self.assertFalse(check_ui.window_capture({"state": "start", "screen": [0, 0, 800, 600]}))
        palette, selection, popup = [200, 200, 50, 50], [300, 250, 40, 40], [110, 110, 30, 30]
        entries = states("wayland", False, [0, 0, 800, 600], palette, selection, popup)
        for entry in entries:
            if entry["state"] in ("palette", "selection_bar"):
                entry["rect_image"] = [0, 0, 1, 1]
                entry["button_image"] = [0, 0, 1, 1]
        with tempfile.TemporaryDirectory() as root:
            write_png(os.path.join(root, "docker.png"), 800, 600, [(210, 190, 213, 260)])
            write_png(os.path.join(root, "popup.png"), 800, 600,
                      [(210, 190, 213, 260), (110, 130, 140, 160)])
            write_png(os.path.join(root, "palette.png"), 800, 600,
                      [(210, 190, 213, 260), (200, 200, 250, 250)])
            write_png(os.path.join(root, "selection_bar.png"), 800, 600,
                      [(210, 190, 213, 260), (300, 250, 340, 290)])
            samples = check_ui.collect_samples(root, entries)
            results = check_ui.judge(entries, "wayland", samples)
        self.assertTrue(result(results, "popup"))
        self.assertTrue(result(results, "palette"))
        self.assertTrue(result(results, "selection bar"))

    def test_a_stroke_inside_the_rectangle_is_not_the_palette(self):
        palette, selection, popup = [100, 100, 50, 50], [200, 150, 40, 40], [10, 10, 30, 30]
        entries = states("windows", True, [0, 0, 400, 300], palette, selection, popup)
        with tempfile.TemporaryDirectory() as root:
            stroke = (110, 90, 113, 160)
            write_png(os.path.join(root, "docker.png"), 400, 300, [stroke])
            write_png(os.path.join(root, "popup.png"), 400, 300, [stroke, (10, 30, 40, 60)])
            write_png(os.path.join(root, "palette.png"), 400, 300, [stroke])
            write_png(os.path.join(root, "selection_bar.png"), 400, 300,
                      [stroke, (200, 150, 240, 190)])
            samples = check_ui.collect_samples(root, entries)
            results = check_ui.judge(entries, "windows", samples)
        self.assertFalse(result(results, "palette"))
        self.assertTrue(result(results, "selection bar"))
        self.assertLess(samples["palette"]["fraction"], check_ui.MIN_OVERLAY_DIFFERENCE)
        self.assertLess(samples["palette"]["span"][0], check_ui.MIN_OVERLAY_SPAN)

    def test_screen_capture_adds_the_window_origin(self):
        palette, selection, popup = [100, 100, 50, 50], [200, 150, 40, 40], [10, 10, 30, 30]
        entries = states("wayland", False, [0, 0, 800, 600], palette, selection, popup)
        origin = (320, 146)
        with tempfile.TemporaryDirectory() as root:
            with open(os.path.join(root, "start.client.json"), "w") as stream:
                json.dump({"origin": list(origin), "size": [400, 300]}, stream)
            write_png(os.path.join(root, "docker.png"), 800, 600, [])
            write_png(os.path.join(root, "popup.png"), 800, 600,
                      [(popup[0] + origin[0], popup[1] + 20 + origin[1],
                        popup[0] + origin[0] + 30, popup[1] + 20 + origin[1] + 30)])
            write_png(os.path.join(root, "palette.png"), 800, 600,
                      [(palette[0] + origin[0], palette[1] + origin[1],
                        palette[0] + origin[0] + palette[2], palette[1] + origin[1] + palette[3])])
            write_png(os.path.join(root, "selection_bar.png"), 800, 600,
                      [(selection[0] + origin[0], selection[1] + origin[1],
                        selection[0] + origin[0] + selection[2], selection[1] + origin[1] + selection[3])])
            samples = check_ui.collect_samples(root, entries)
            results = check_ui.judge(entries, "wayland", samples)
        self.assertTrue(result(results, "popup"))
        self.assertTrue(result(results, "palette"))
        self.assertTrue(result(results, "selection bar"))

    def test_a_recorded_overlap_fails_the_run(self):
        entries = states("wayland", False, [0, 0, 100, 100], [0, 0, 10, 10],
                         [0, 0, 10, 10], [0, 0, 10, 10])
        for entry in entries:
            if entry["state"] == "selection_bar":
                entry["overlaps"] = [{"class": "QWidget", "object": "", "rect": [1, 1, 5, 5]}]
        results = check_ui.judge(entries, "wayland", {})
        self.assertFalse(result(results, "overlaps"))

    def test_a_bar_background_without_a_button_picture_fails_the_comparison(self):
        rect = [10, 10, 30, 30]
        entries = [{"state": "palette", "overlays": []},
                   {"state": "selection_bar",
                    "overlays": [{"controls": [{"class": "QAbstractButton", "object": "select-all",
                                                "rect": rect}]}]}]
        with tempfile.TemporaryDirectory() as root_a, tempfile.TemporaryDirectory() as root_b:
            write_png(os.path.join(root_a, "palette.png"), 100, 100, [])
            write_png(os.path.join(root_b, "palette.png"), 100, 100, [])
            # Only the bar background: the button rectangle is filled.
            write_png(os.path.join(root_a, "selection_bar.png"), 100, 100,
                      [(10, 10, 40, 40)])
            # The bar background and the button picture.
            write_png(os.path.join(root_b, "selection_bar.png"), 100, 100,
                      [(10, 10, 40, 40), (18, 18, 32, 32, (255, 255, 255))])
            results = check_ui.compare_controls(root_a, entries, root_b, entries)
        self.assertIn(False, [ok for _name, ok, _detail in results])

    def test_identical_controls_pass_the_comparison(self):
        rect = [10, 10, 30, 30]
        entries = [{"state": "palette", "overlays": []},
                   {"state": "selection_bar",
                    "overlays": [{"controls": [{"class": "QAbstractButton", "object": "select-all",
                                                "rect": rect}]}]}]
        with tempfile.TemporaryDirectory() as root_a, tempfile.TemporaryDirectory() as root_b:
            for root in (root_a, root_b):
                write_png(os.path.join(root, "palette.png"), 100, 100, [])
                write_png(os.path.join(root, "selection_bar.png"), 100, 100,
                          [(10, 10, 40, 40), (18, 18, 32, 32, (255, 255, 255))])
            results = check_ui.compare_controls(root_a, entries, root_b, entries)
        self.assertNotIn(False, [ok for _name, ok, _detail in results])

    def test_screen_capture_origin_does_not_hide_an_absent_component(self):
        palette, selection, popup = [100, 100, 50, 50], [200, 150, 40, 40], [10, 10, 30, 30]
        entries = states("wayland", False, [0, 0, 800, 600], palette, selection, popup)
        origin = (320, 146)
        with tempfile.TemporaryDirectory() as root:
            with open(os.path.join(root, "start.client.json"), "w") as stream:
                json.dump({"origin": list(origin), "size": [400, 300]}, stream)
            write_png(os.path.join(root, "docker.png"), 800, 600, [])
            write_png(os.path.join(root, "popup.png"), 800, 600,
                      [(popup[0] + origin[0], popup[1] + 20 + origin[1],
                        popup[0] + origin[0] + 30, popup[1] + 20 + origin[1] + 30)])
            write_png(os.path.join(root, "palette.png"), 800, 600, [])
            write_png(os.path.join(root, "selection_bar.png"), 800, 600,
                      [(selection[0] + origin[0], selection[1] + origin[1],
                        selection[0] + origin[0] + selection[2], selection[1] + origin[1] + selection[3])])
            samples = check_ui.collect_samples(root, entries)
            results = check_ui.judge(entries, "wayland", samples)
        self.assertFalse(result(results, "palette"))
        self.assertTrue(result(results, "selection bar"))

    def test_a_bar_without_rounded_corners_fails_the_component_comparison(self):
        palette, selection = [20, 20, 30, 30], [110, 110, 80, 80]
        entries = component_states(palette, selection)
        with tempfile.TemporaryDirectory() as before, tempfile.TemporaryDirectory() as after:
            for root in (before, after):
                write_png(os.path.join(root, "palette.png"), 200, 200,
                          [(20, 20, 50, 50)])
            # The bar keeps its rounded corners before the change.
            write_rounded_png(os.path.join(before, "selection_bar.png"), 200, 200,
                              (110, 110, 190, 190), 10)
            # The changed bar paints square corners over the whole rectangle.
            write_png(os.path.join(after, "selection_bar.png"), 200, 200,
                      [(110, 110, 190, 190)])
            results = check_ui.compare_components(before, entries, after, entries)
        self.assertFalse(result(results, "component selection_bar"))

    def test_a_palette_under_the_docker_fails_the_component_comparison(self):
        palette, selection = [20, 20, 30, 30], [110, 110, 80, 80]
        entries = component_states(palette, selection)
        with tempfile.TemporaryDirectory() as before, tempfile.TemporaryDirectory() as after:
            write_png(os.path.join(before, "palette.png"), 200, 200,
                      [(20, 20, 50, 50)])
            # A floating docker covers the changed palette.
            write_png(os.path.join(after, "palette.png"), 200, 200,
                      [(20, 20, 50, 50, (100, 100, 100))])
            for root in (before, after):
                write_png(os.path.join(root, "selection_bar.png"), 200, 200,
                          [(110, 110, 190, 190)])
            results = check_ui.compare_components(before, entries, after, entries)
        self.assertFalse(result(results, "component palette"))


if __name__ == "__main__":
    unittest.main()
