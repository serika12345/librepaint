# SPDX-License-Identifier: GPL-3.0-or-later
"""Contract of scripts/perf/ui-check/check_ui.py."""

import importlib.util
import os
import shutil
import struct
import tempfile
import unittest
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SPEC = importlib.util.spec_from_file_location("check_ui", os.path.join(ROOT, "scripts", "perf", "ui-check", "check_ui.py"))
check_ui = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(check_ui)

MAIN = [0, 0, 100, 100]
SCREEN = [0, 0, 100, 100]
PALETTE = [40, 40, 20, 20]
BUTTON = [60, 20, 10, 10]


def states(popups=None, platform="wayland", pressure=None, receivers=None,
           palette_visible=True, selection_visible=True):
    return [
        {"state": "start", "platform": platform, "main": MAIN, "visible": True, "screen": SCREEN},
        {"state": "tablet", "platform": platform},
        {"state": "tablet_result", "platform": platform, "events": 600, "pressed": 300,
         "pressure": [0.1, 1.0] if pressure is None else pressure, "x_tilt": [-30, 30], "y_tilt": [15, 15],
         "receivers": {"KisOpenGLCanvas2": 600} if receivers is None else receivers},
        {"state": "popup", "platform": platform, "button": [391, 21, 32, 32],
         "popups": [{"rect": [391, 53, 452, 552]}] if popups is None else popups},
        {"state": "docker", "platform": platform, "found": True, "floating": True, "visible": True,
         "rect": [1268, 212, 262, 216]},
        {"state": "window", "platform": platform, "count": 2, "visible": [True, True]},
        {"state": "palette", "platform": platform, "found": True, "visible": palette_visible, "rect": PALETTE},
        {"state": "selection_bar", "platform": platform, "visible": selection_visible, "button": BUTTON},
        {"state": "done", "platform": platform},
    ]


def failed(results):
    return [name for name, ok, _ in results if not ok]


def write_png(path, marks):
    """Write a 100x100 white RGB PNG with the given {(x, y): (r, g, b)} marks."""
    rows = []
    for y in range(100):
        row = bytearray([255, 255, 255] * 100)
        for (x, mark_y), color in marks.items():
            if mark_y == y:
                row[x * 3:x * 3 + 3] = bytes(color)
        rows.append(b"\0" + bytes(row))

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)

    with open(path, "wb") as stream:
        stream.write(b"\x89PNG\r\n\x1a\n")
        stream.write(chunk(b"IHDR", struct.pack(">IIBBBBB", 100, 100, 8, 2, 0, 0, 0)))
        stream.write(chunk(b"IDAT", zlib.compress(b"".join(rows), 6)))
        stream.write(chunk(b"IEND", b""))


class CheckUiTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.mkdtemp()

    def tearDown(self):
        shutil.rmtree(self.directory)

    def samples(self, palette=(200, 30, 30), selection=(30, 30, 200), mark_selection=True):
        path = os.path.join(self.directory, "screenshot.png")
        marks = {(45, y): palette for y in range(45, 66)}
        marks[(50, 55)] = palette
        if mark_selection:
            marks.update({(65, y): selection for y in range(50, 61)})
        write_png(path, marks)
        image = check_ui.read_png(path)
        start = {"screen": SCREEN}
        return {"palette": check_ui.sample(image, PALETTE, MAIN, start, 0.25),
                "selection_bar": check_ui.sample(image, BUTTON, MAIN, start, 0.5)}

    def test_a_complete_wayland_run_passes(self):
        self.assertEqual(failed(check_ui.judge(states(), "wayland", self.samples())), [])

    def test_a_pen_without_pressure_fails(self):
        self.assertEqual(failed(check_ui.judge(states(pressure=[1.0, 1.0]), "wayland", self.samples())),
                         ["pen pressure"])

    def test_a_session_without_a_pen_device_skips_only_the_pen_checks(self):
        results = check_ui.judge(states(pressure=[1.0, 1.0]), "wayland", self.samples(), pen=False)
        self.assertEqual(failed(results), [])
        names = [name for name, _, _ in results]
        self.assertNotIn("pen pressure", names)
        self.assertNotIn("canvas input", names)
        self.assertIn("popup", names)

    def test_a_popup_that_did_not_open_fails(self):
        self.assertEqual(failed(check_ui.judge(states(popups=[]), "wayland", self.samples())), ["popup"])

    def test_a_popup_away_from_its_button_fails(self):
        self.assertEqual(failed(check_ui.judge(states(popups=[{"rect": [0, 0, 452, 552]}]), "wayland",
                                               self.samples())), ["popup"])

    def test_a_run_on_another_platform_fails(self):
        self.assertIn("platform", failed(check_ui.judge(states(platform="xcb"), "wayland", self.samples())))

    def test_an_unfinished_run_fails(self):
        self.assertIn("finished", failed(check_ui.judge(states()[:-1], "wayland", self.samples())))

    def test_tablet_events_outside_the_canvas_widget_fail(self):
        self.assertEqual(failed(check_ui.judge(states(receivers={"QWidget": 600}), "wayland", self.samples())),
                         ["canvas input"])

    def test_a_palette_without_a_screenshot_fails(self):
        self.assertEqual(failed(check_ui.judge(states(), "wayland", self.samples())), [])
        samples = self.samples()
        del samples["palette"]
        self.assertEqual(failed(check_ui.judge(states(), "wayland", samples)), ["palette"])

    def test_a_palette_that_shows_the_canvas_fails(self):
        self.assertEqual(failed(check_ui.judge(states(), "wayland",
                                               self.samples(palette=(255, 255, 255)))), ["palette"])

    def test_a_hidden_selection_bar_fails(self):
        self.assertEqual(failed(check_ui.judge(states(selection_visible=False), "wayland", self.samples())),
                         ["selection bar"])

    def test_a_selection_button_that_shows_the_canvas_fails(self):
        self.assertEqual(failed(check_ui.judge(states(), "wayland", self.samples(mark_selection=False))),
                         ["selection bar"])


if __name__ == "__main__":
    unittest.main()
