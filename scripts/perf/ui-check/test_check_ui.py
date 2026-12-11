#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the two capture layouts check_ui.py judges.

The Linux runner captures the whole screen and records global rectangles, so
the overlay rectangles are scaled into the image. The Windows runner captures
only the main window's client area and records "_image" rectangles in image
pixels. These tests pin both paths: an existing screen capture must give the
same result with the window-capture fields present, and the window capture
must sample its own rectangles.
"""

import os
import struct
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import check_ui


def write_png(path, width, height, marks):
    """Write a white RGB image with filled black rectangles at marks."""
    rows = [bytearray(b"\xff" * (width * 3)) for _ in range(height)]
    for x0, y0, x1, y1 in marks:
        for y in range(max(y0, 0), min(y1, height)):
            for x in range(max(x0, 0), min(x1, width)):
                rows[y][x * 3:x * 3 + 3] = b"\x00\x00\x00"
    raw = b"".join(b"\x00" + bytes(row) for row in rows)

    def chunk(kind, data):
        return (struct.pack(">I", len(data)) + kind + data +
                struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF))

    with open(path, "wb") as stream:
        stream.write(b"\x89PNG\r\n\x1a\n" +
                     chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)) +
                     chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def result(results, name):
    return next(ok for check, ok, _detail in results if check == name)


class CaptureLayoutTest(unittest.TestCase):
    def test_window_capture_samples_image_rectangles(self):
        states = [
            {"state": "start", "platform": "windows", "main": [0, 0, 400, 300],
             "image": [400, 300], "capture": "window", "visible": True},
            {"state": "palette", "platform": "windows", "rect": [100, 100, 50, 50],
             "rect_image": [100, 100, 50, 50], "visible": True},
            {"state": "selection_bar", "platform": "windows", "button": [200, 150, 40, 40],
             "button_image": [200, 150, 40, 40], "visible": True},
        ]
        with tempfile.TemporaryDirectory() as root:
            write_png(os.path.join(root, "palette.png"), 400, 300, [(100, 100, 150, 120)])
            write_png(os.path.join(root, "selection_bar.png"), 400, 300, [(200, 170, 240, 210)])
            samples = check_ui.collect_samples(root, states)
            results = check_ui.judge(states, "windows", samples)
        self.assertTrue(result(results, "palette"))
        self.assertTrue(result(results, "selection bar"))

    def test_screen_capture_ignores_window_rectangles(self):
        self.assertFalse(check_ui.window_capture({"state": "start", "screen": [0, 0, 800, 600]}))
        states = [
            {"state": "start", "platform": "wayland", "main": [100, 100, 400, 300],
             "screen": [0, 0, 800, 600], "visible": True},
            {"state": "palette", "platform": "wayland", "rect": [200, 200, 50, 50],
             "rect_image": [0, 0, 1, 1], "visible": True},
            {"state": "selection_bar", "platform": "wayland", "button": [300, 250, 40, 40],
             "button_image": [0, 0, 1, 1], "visible": True},
        ]
        with tempfile.TemporaryDirectory() as root:
            write_png(os.path.join(root, "palette.png"), 800, 600, [(200, 200, 250, 220)])
            write_png(os.path.join(root, "selection_bar.png"), 800, 600, [(320, 250, 340, 290)])
            samples = check_ui.collect_samples(root, states)
            results = check_ui.judge(states, "wayland", samples)
        self.assertTrue(result(results, "palette"))
        self.assertTrue(result(results, "selection bar"))


if __name__ == "__main__":
    unittest.main()
