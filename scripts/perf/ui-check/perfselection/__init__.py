# SPDX-License-Identifier: GPL-3.0-or-later
"""Creates the selection for the pen-latency selection runs.

The pen-latency runner installs this plugin next to the waylandcheck plugin and
enables it in kritarc. It does nothing unless LIBREPAINT_PERF_SELECTION is
"1". It then waits for the document the runner opens and, after the trigger
file named by LIBREPAINT_PERF_SELECTION_TRIGGER appears, selects a rectangle
with the same call the waylandcheck plugin uses (document.setSelection). The
brush tool stays active.

The rectangle covers the area the trajectory draws in, so that strokes inside
the selection paint on the canvas. Its right and bottom edges are the image
corner, so the outline can enter the capture bands. The plugin switches the
selection outline off so that its pixels stay out of the measurements, and it
records the result as "selection_outline_displayed".

The panel check needs an image before and one after the selection, so the
runner writes the trigger after its before image. The selection rectangle and
the document size are written as JSON to LIBREPAINT_PERF_SELECTION_OUT, and
the selection actions panel is switched on if the configuration has it off.
LIBREPAINT_PERF_SELECTION_PANEL=0 switches the panel off instead, for a run
that measures a selection without the panel window, and the state the plugin
leaves is written as "panel_enabled".

A run that leaves the trigger absent keeps the plugin polling for the document
without ever calling document.setSelection, which separates a running plugin
from the selection it would make. The plugin writes LIBREPAINT_PERF_SELECTION_READY
when its setup runs, so such a run can show that the application loaded it.
"""

import json
import os
import time

from krita import Extension, Krita, Selection

try:
    from PyQt6.QtCore import QTimer
except ImportError:  # PyQt5 builds
    from PyQt5.QtCore import QTimer

POLL_MS = 500
DEADLINE_SECONDS = 300

# The stroke and hover positions from scripts/perf/pen-latency/trajectory.py
# (margin 0.1, hover row 0.15, stroke rows 0.35 to 0.85) as fractions of the
# canvas: left, top, right, bottom. The selection contains this rectangle.
TRAJECTORY_BOUNDS = (0.1, 0.15, 0.9, 0.85)
# The rectangle of the selection as fractions of the canvas: left, top, right,
# bottom. The left and top edges stay 5% of the image away from the trajectory
# and the right and bottom edges are the image corner.
SELECTION_BOUNDS = (0.05, 0.10, 1.0, 1.0)


def stroke_selection(width, height):
    """Return (x, y, width, height) from the stroke area to the image corner."""
    left, top, right, bottom = SELECTION_BOUNDS
    x0 = max(1, int(round(width * left)))
    y0 = max(1, int(round(height * top)))
    x1 = min(width, int(round(width * right)))
    y1 = min(height, int(round(height * bottom)))
    tleft, ttop, tright, tbottom = TRAJECTORY_BOUNDS
    assert x0 <= width * tleft and y0 <= height * ttop
    assert x1 >= width * tright and y1 >= height * tbottom
    return x0, y0, x1 - x0, y1 - y0


class PerfSelection(Extension):
    def __init__(self, parent):
        super().__init__(parent)
        self.out = os.environ.get("LIBREPAINT_PERF_SELECTION_OUT")
        self.trigger = os.environ.get("LIBREPAINT_PERF_SELECTION_TRIGGER")
        self.ready = os.environ.get("LIBREPAINT_PERF_SELECTION_READY")
        self.deadline = time.time() + DEADLINE_SECONDS
        self.done = False

    def createActions(self, window):
        # Extension's abstract method; without it startup stops on a script error.
        pass

    def setup(self):
        if os.environ.get("LIBREPAINT_PERF_SELECTION") != "1":
            return
        if self.ready:
            with open(self.ready, "w") as stream:
                json.dump({"time": time.time(), "trigger": self.trigger}, stream)
        self.timer = QTimer()
        self.timer.timeout.connect(self.poll)
        self.timer.start(POLL_MS)

    def active_document(self):
        document = Krita.instance().activeDocument()
        if document is None and Krita.instance().documents():
            document = Krita.instance().documents()[0]
        return document

    def poll(self):
        if self.done:
            return
        if self.trigger and not os.path.exists(self.trigger):
            if time.time() > self.deadline:
                self.timer.stop()
            return
        document = self.active_document()
        if document is None:
            if time.time() > self.deadline:
                self.timer.stop()
            return
        width, height = document.width(), document.height()
        rectangle = stroke_selection(width, height)
        x, y, w, h = rectangle
        selection = Selection()
        selection.select(x, y, w, h, 255)
        document.setSelection(selection)
        # The panel is drawn only while its action is checked. The runner
        # restores kritarc after the run, so the change here lasts for the
        # run. LIBREPAINT_PERF_SELECTION_PANEL=0 keeps the panel away from a
        # run that measures the selection alone.
        action = Krita.instance().action("enable_sap")
        panel_off = os.environ.get("LIBREPAINT_PERF_SELECTION_PANEL") == "0"
        if action is not None:
            if panel_off and action.isChecked():
                action.trigger()
            elif not panel_off and not action.isChecked():
                action.trigger()
        # The selection outline crosses the capture bands, so it stays hidden
        # while the run measures the canvas.
        outline = Krita.instance().action("toggle_display_selection")
        if outline is not None and outline.isChecked():
            outline.trigger()
        self.write(document, width, height, rectangle)
        self.done = True
        self.timer.stop()

    def write(self, document, width, height, rectangle):
        if not self.out:
            return
        bounds = None
        current = document.selection()
        if current is not None:
            try:
                rect = current.boundingRect()
                bounds = [rect.x(), rect.y(), rect.width(), rect.height()]
            except Exception:  # a build without boundingRect still writes the selection flag
                bounds = None
        values = {"time": time.time(), "width": width, "height": height,
                  "rectangle": list(rectangle), "selection": bounds,
                  "has_selection": current is not None,
                  "panel_enabled": self.panel_enabled(),
                  "selection_outline_displayed": self.outline_displayed()}
        with open(self.out, "w") as stream:
            json.dump(values, stream)

    @staticmethod
    def panel_enabled():
        action = Krita.instance().action("enable_sap")
        return bool(action is not None and action.isChecked())

    @staticmethod
    def outline_displayed():
        outline = Krita.instance().action("toggle_display_selection")
        return bool(outline is not None and outline.isChecked())


Krita.instance().addExtension(PerfSelection(Krita.instance()))
