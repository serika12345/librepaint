# SPDX-License-Identifier: GPL-3.0-or-later
"""Creates the selection for the pen-latency selection runs.

The pen-latency runner installs this plugin next to the waylandcheck plugin and
enables it in kritarc. It does nothing unless LIBREPAINT_PERF_SELECTION is
"1". It then waits for the document the runner opens and, after the trigger
file named by LIBREPAINT_PERF_SELECTION_TRIGGER appears, selects a rectangle at
a corner of the canvas with the same call the waylandcheck plugin uses
(document.setSelection). The brush tool stays active.

The rectangle stays out of the area the trajectory draws in, so that the
selection outline does not enter the capture bands and the capture tool keeps
detecting the whole white canvas. The corners are tried from the bottom right
in the order the trajectory leaves free.

The panel check needs an image before and one after the selection, so the
runner writes the trigger after its before image. The selection rectangle and
the document size are written as JSON to LIBREPAINT_PERF_SELECTION_OUT, and
the selection actions panel is switched on if the configuration has it off.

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
# canvas: left, top, right, bottom. The selection avoids this rectangle.
TRAJECTORY_BOUNDS = (0.1, 0.15, 0.9, 0.85)
CORNER_SIZE = 0.08


def corner_selection(width, height):
    """Return (x, y, width, height) at the first corner outside the strokes.

    The bottom right is tried first, then the bottom left, the top right and
    the top left. None means every corner overlaps the trajectory bounds.
    """
    w = max(1, int(round(width * CORNER_SIZE)))
    h = max(1, int(round(height * CORNER_SIZE)))
    corners = (
        (width - w, height - h),
        (0, height - h),
        (width - w, 0),
        (0, 0),
    )
    left, top, right, bottom = TRAJECTORY_BOUNDS
    for x, y in corners:
        x0, y0 = x / width, y / height
        x1, y1 = (x + w) / width, (y + h) / height
        if x1 <= left or x0 >= right or y1 <= top or y0 >= bottom:
            return x, y, w, h
    return None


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
        rectangle = corner_selection(width, height)
        if rectangle is None:
            self.write_error("no free corner for the selection")
            self.done = True
            self.timer.stop()
            return
        x, y, w, h = rectangle
        selection = Selection()
        selection.select(x, y, w, h, 255)
        document.setSelection(selection)
        # The panel is drawn only while its action is checked. The runner
        # restores kritarc after the run, so switching it on here lasts for
        # the run.
        action = Krita.instance().action("enable_sap")
        if action is not None and not action.isChecked():
            action.trigger()
        self.write(document, width, height, rectangle)
        self.done = True
        self.timer.stop()

    def write_error(self, message):
        if not self.out:
            return
        with open(self.out, "w") as stream:
            json.dump({"error": message}, stream)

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
                  "corner": list(rectangle), "selection": bounds,
                  "has_selection": current is not None}
        with open(self.out, "w") as stream:
            json.dump(values, stream)


Krita.instance().addExtension(PerfSelection(Krita.instance()))
