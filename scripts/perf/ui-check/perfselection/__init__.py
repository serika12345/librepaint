# SPDX-License-Identifier: GPL-3.0-or-later
"""Creates the selection for the pen-latency selection runs.

The pen-latency runner installs this plugin next to the waylandcheck plugin and
enables it in kritarc. It does nothing unless LIBREPAINT_PERF_SELECTION is
"1". It then waits for the document the runner opens and, after the trigger
file named by LIBREPAINT_PERF_SELECTION_TRIGGER appears, selects a rectangle
from a quarter of the document to three quarters with the same call the
waylandcheck plugin uses (document.setSelection). The brush tool stays active.

The panel check needs an image before and one after the selection, so the
runner writes the trigger after its before image. The selection rectangle and
the document size are written as JSON to LIBREPAINT_PERF_SELECTION_OUT, and
the selection actions panel is switched on if the configuration has it off.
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


class PerfSelection(Extension):
    def __init__(self, parent):
        super().__init__(parent)
        self.out = os.environ.get("LIBREPAINT_PERF_SELECTION_OUT")
        self.trigger = os.environ.get("LIBREPAINT_PERF_SELECTION_TRIGGER")
        self.deadline = time.time() + DEADLINE_SECONDS
        self.done = False

    def setup(self):
        if os.environ.get("LIBREPAINT_PERF_SELECTION") != "1":
            return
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
        selection = Selection()
        selection.select(width // 4, height // 4, width // 2, height // 2, 255)
        document.setSelection(selection)
        # The panel is drawn only while its action is checked. The runner
        # restores kritarc after the run, so switching it on here lasts for
        # the run.
        action = Krita.instance().action("enable_sap")
        if action is not None and not action.isChecked():
            action.trigger()
        self.write(document, width, height)
        self.done = True
        self.timer.stop()

    def write(self, document, width, height):
        if not self.out:
            return
        bounds = None
        current = document.selection()
        if current is not None:
            try:
                rectangle = current.boundingRect()
                bounds = [rectangle.x(), rectangle.y(), rectangle.width(), rectangle.height()]
            except Exception:  # a build without boundingRect still writes the selection flag
                bounds = None
        values = {"time": time.time(), "width": width, "height": height,
                  "selection": bounds, "has_selection": current is not None}
        with open(self.out, "w") as stream:
            json.dump(values, stream)


Krita.instance().addExtension(PerfSelection(Krita.instance()))
