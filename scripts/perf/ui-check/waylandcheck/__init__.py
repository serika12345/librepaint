# SPDX-License-Identifier: GPL-3.0-or-later
"""Records how windows, popups and floating dockers appear on the Qt platform in use.

run-ui-check.sh installs this plugin into a fresh data directory and enables
it. After the main window shows, the plugin goes through the states below and
appends one JSON line per state to $LIBREPAINT_UI_CHECK_OUT. Each state is
held for HOLD_MS so the runner can capture the screen while it is shown; the
runner reads the "ready" line of a state, captures, and the plugin moves on.

States: start (main window), tablet (the runner draws one stroke with
virtual_tablet.py), tablet_result (the tablet events the application
received: count, pressure, tilt ranges and receiving widget classes),
popup (brush preset chooser), docker (Layers docker floating), window (a
second main window), palette (popup palette over the canvas), selection_bar
(selection actions panel over a rectangular selection), done.

run-ui-check-windows.ps1 captures only the main window's client area and sets
LIBREPAINT_UI_CHECK_CAPTURE=window. The start state then records the image
size and the palette and selection bar rectangles in image pixels ("rect_image"
and "button_image"), which check_ui.py samples without a screen scale.
"""

import json
import os
import time

from krita import Extension, Krita, Selection

try:
    from PyQt6.QtCore import QEvent, QObject, QPoint, QPointF, QRect, QTimer, Qt
    from PyQt6.QtGui import QGuiApplication, QMouseEvent
    from PyQt6.QtWidgets import (QAbstractButton, QApplication, QComboBox, QLineEdit,
                                 QSlider, QSpinBox, QWidget)
except ImportError:  # PyQt5 builds
    from PyQt5.QtCore import QEvent, QObject, QPoint, QPointF, QRect, QTimer, Qt
    from PyQt5.QtGui import QGuiApplication, QMouseEvent
    from PyQt5.QtWidgets import (QAbstractButton, QApplication, QComboBox, QLineEdit,
                                 QSlider, QSpinBox, QWidget)

START_MS = 6000
HOLD_MS = 12000


def rect(widget):
    """The widget's rectangle in Qt's global coordinates, or None."""
    if widget is None:
        return None
    top_left = widget.mapToGlobal(widget.rect().topLeft())
    return [top_left.x(), top_left.y(), widget.width(), widget.height()]


def is_interactive(widget):
    return isinstance(widget, (QAbstractButton, QSlider, QSpinBox, QComboBox, QLineEdit))


def global_rect(widget):
    return rect(widget)


def visible(widget):
    return widget is not None and widget.isVisible()


def visible_popups():
    popups = []
    for widget in QApplication.topLevelWidgets():
        flags = widget.windowFlags()
        if widget.isVisible() and (flags & Qt.WindowType.Popup) == Qt.WindowType.Popup:
            popups.append({"class": type(widget).__name__, "object": widget.objectName(), "rect": rect(widget)})
    return popups


def find_widget(root, class_name):
    """Return the first widget of the given C++ class below root, or None."""
    if root is None:
        return None
    for widget in [root] + root.findChildren(QWidget):
        if widget.metaObject().className() == class_name:
            return widget
    return None


class TabletRecorder(QObject):
    """Keeps the pressure, tilt and receiving widget of every tablet event."""

    TYPES = (QEvent.Type.TabletPress, QEvent.Type.TabletMove, QEvent.Type.TabletRelease)

    def __init__(self):
        super().__init__()
        self.events = []
        self.receivers = {}

    def eventFilter(self, watched, event):
        if event.type() in self.TYPES and len(self.events) < 20000:
            self.events.append((int(event.type()), event.pressure(), event.xTilt(), event.yTilt()))
            name = watched.metaObject().className() if hasattr(watched, "metaObject") else type(watched).__name__
            self.receivers[name] = self.receivers.get(name, 0) + 1
        return False

    def summary(self):
        pressed = [entry for entry in self.events if entry[1] > 0]
        values = lambda index: [entry[index] for entry in pressed]
        span = lambda items: [min(items), max(items)] if items else None
        return {"events": len(self.events), "pressed": len(pressed),
                "pressure": span(values(1)), "x_tilt": span(values(2)), "y_tilt": span(values(3)),
                "receivers": self.receivers}


class WaylandCheck(Extension):
    def __init__(self, parent):
        super().__init__(parent)
        self.out = os.environ.get("LIBREPAINT_UI_CHECK_OUT")
        self.capture = os.environ.get("LIBREPAINT_UI_CHECK_CAPTURE", "")
        self.steps = [self.start, self.tablet, self.tablet_result, self.popup, self.docker, self.window,
                      self.palette, self.rotation, self.rotation_result, self.selection_bar,
                      self.interactions, self.done]
        self.recorder = TabletRecorder()
        self.restore_actions = []

    def setup(self):
        if self.out:
            QTimer.singleShot(START_MS, self.next)

    def createActions(self, window):
        pass

    def write(self, state, **values):
        values.update({"state": state, "time": time.time(),
                       "platform": QGuiApplication.platformName()})
        with open(self.out, "a") as stream:
            stream.write(json.dumps(values) + "\n")

    def next(self):
        if self.steps:
            step = self.steps.pop(0)
            try:
                step()
            except Exception as error:  # record and go on, so one failure shows the others
                self.write(step.__name__, error=repr(error))
            QTimer.singleShot(HOLD_MS, self.next)

    def main_window(self):
        window = Krita.instance().activeWindow()
        return window.qwindow() if window else None

    def first_window(self):
        windows = Krita.instance().windows()
        return windows[0].qwindow() if windows else None

    def pump(self, milliseconds):
        deadline = time.time() + milliseconds / 1000.0
        while time.time() < deadline:
            QApplication.processEvents()
            time.sleep(0.02)

    def hide_extra_windows(self):
        # The window state opens a second main window. Hide it so the palette
        # and the selection bar act on the canvas of the first window.
        for window in Krita.instance().windows()[1:]:
            window.qwindow().hide()
        QApplication.processEvents()

    def start(self):
        main = self.main_window()
        screen = QGuiApplication.primaryScreen().availableGeometry()
        main_rect = rect(main)
        image = None
        if self.capture == "window" and main is not None:
            image = self.image_size(main)
            main_rect = [0, 0, image[0], image[1]]
        self.write("start", main=main_rect, image=image, capture="window" if image else "",
                   visible=bool(main and main.isVisible()),
                   maximized=bool(main and main.isMaximized()),
                   screen=[screen.x(), screen.y(), screen.width(), screen.height()])

    def image_size(self, main):
        ratio = main.devicePixelRatio()
        return [int(round(main.width() * ratio)), int(round(main.height() * ratio))]

    def rect_in_image(self, widget):
        """The widget's rectangle in the window capture's pixels."""
        main = self.main_window()
        if widget is None or main is None:
            return None
        ratio = main.devicePixelRatio()
        origin = main.mapToGlobal(QPoint(0, 0))
        top_left = widget.mapToGlobal(widget.rect().topLeft())
        return [int(round((top_left.x() - origin.x()) * ratio)),
                int(round((top_left.y() - origin.y()) * ratio)),
                int(round(widget.width() * ratio)), int(round(widget.height() * ratio))]

    def tablet(self):
        # A filter on the application sees every tablet event; an event a
        # widget ignores reaches its parent and is counted again, so the count
        # shows that events arrive, not how many the device sent.
        QApplication.instance().installEventFilter(self.recorder)
        self.write("tablet")

    def tablet_result(self):
        QApplication.instance().removeEventFilter(self.recorder)
        self.write("tablet_result", **self.recorder.summary())

    def popup(self):
        main = self.main_window()
        buttons = [widget for widget in main.findChildren(QWidget)
                   if widget.toolTip() == "Choose brush preset" and widget.isVisible()]
        button = buttons[0] if buttons else None
        if button is not None:
            button.click()
        QApplication.processEvents()
        self.write("popup", button=rect(button), popups=visible_popups())

    def docker(self):
        for popup in QApplication.topLevelWidgets():
            if popup.isVisible() and (popup.windowFlags() & Qt.WindowType.Popup) == Qt.WindowType.Popup:
                popup.hide()
        dockers = [dock for dock in Krita.instance().activeWindow().dockers() if dock.objectName() == "KisLayerBox"]
        dock = dockers[0] if dockers else None
        if dock is not None:
            dock.setFloating(True)
        QApplication.processEvents()
        self.write("docker", found=dock is not None, floating=bool(dock and dock.isFloating()),
                   visible=bool(dock and dock.isVisible()), rect=rect(dock), main=rect(self.main_window()))

    def window(self):
        second = Krita.instance().openWindow()
        second.qwindow().show()
        QApplication.processEvents()
        windows = [w.qwindow() for w in Krita.instance().windows()]
        self.write("window", count=len(windows), visible=[bool(w.isVisible()) for w in windows],
                   rects=[rect(w) for w in windows])

    CANVAS_CLASSES = ("KisOpenGLChildWindowCanvas", "KisOpenGLCanvas2", "KisQPainterCanvas")

    def canvas_widget(self, main):
        for class_name in self.CANVAS_CLASSES:
            widget = find_widget(main, class_name)
            if widget is not None:
                return widget
        return None

    def overlay_record(self, main):
        """The overlay parts and every visible interactive widget inside them."""
        overlays = []
        candidates = [widget for widget in main.findChildren(QWidget)
                      if widget.property("librepaintCanvasOverlay")]
        for overlay in candidates:
            if not overlay.isVisible():
                continue
            controls = []
            for widget in overlay.findChildren(QWidget):
                if not widget.isVisible() or widget.isWindow() or not is_interactive(widget):
                    continue
                controls.append({"class": type(widget).__name__,
                                 "object": widget.objectName(),
                                 "rect": global_rect(widget)})
            controls.sort(key=lambda item: (item["rect"][1], item["rect"][0],
                                            item["class"], item["object"]))
            overlays.append({"class": type(overlay).__name__,
                             "object": overlay.objectName(),
                             "rect": global_rect(overlay),
                             "controls": controls})
        overlays.sort(key=lambda item: (item["rect"][1], item["rect"][0]))
        return overlays

    def stray_overlaps(self, main):
        """Visible widgets over a native canvas surface that are not overlay parts.

        The check runs only when the canvas has a surface container, that is,
        when the canvas draws into a native child window.
        """
        canvas = self.canvas_widget(main)
        surfaces = [widget for widget in main.findChildren(QWidget)
                    if widget.property("librepaintCanvasSurface")]
        if canvas is None or not surfaces:
            return None
        canvas_rect = QRect(canvas.mapToGlobal(QPoint(0, 0)), canvas.size())
        overlays = [widget for widget in main.findChildren(QWidget)
                    if widget.property("librepaintCanvasOverlay")]

        def part_of_overlay(widget):
            # Compare the widgets themselves: a Python wrapper can be recreated
            # between two findChildren() calls, so object ids are not stable.
            return any(widget is overlay or overlay.isAncestorOf(widget)
                       for overlay in overlays)

        result = []
        for widget in canvas.findChildren(QWidget):
            if widget is canvas or widget is canvas.parentWidget():
                continue
            if widget.property("librepaintCanvasSurface") or part_of_overlay(widget):
                continue
            if widget.isWindow() or not widget.isVisible():
                continue
            widget_rect = QRect(widget.mapToGlobal(QPoint(0, 0)), widget.size())
            if widget_rect.intersects(canvas_rect):
                result.append({"class": type(widget).__name__,
                               "object": widget.objectName(),
                               "rect": [widget_rect.x(), widget_rect.y(),
                                        widget_rect.width(), widget_rect.height()]})
        return result

    def mouse(self, widget, kind, point, button, buttons):
        global_point = widget.mapToGlobal(point)
        QApplication.sendEvent(widget, QMouseEvent(
            kind, QPointF(point), QPointF(global_point), button, buttons,
            Qt.KeyboardModifier.NoModifier))

    def mouse_global(self, widget, kind, global_point, button, buttons):
        local_point = widget.mapFromGlobal(global_point)
        QApplication.sendEvent(widget, QMouseEvent(
            kind, QPointF(local_point), QPointF(global_point), button, buttons,
            Qt.KeyboardModifier.NoModifier))

    def open_palette_at(self, canvas, point):
        # The default input profile binds "Show Popup Widget" to the right
        # mouse button. Send that press and release to the canvas so the input
        # manager opens the palette where a user's click does.
        self.mouse(canvas, QEvent.Type.MouseButtonPress, point,
                   Qt.MouseButton.RightButton, Qt.MouseButton.RightButton)
        self.mouse(canvas, QEvent.Type.MouseButtonRelease, point,
                   Qt.MouseButton.RightButton, Qt.MouseButton.NoButton)
        self.pump(500)

    def palette(self):
        self.hide_extra_windows()
        main = self.first_window()
        palette = find_widget(main, "KisPopupPalette")
        canvas = palette.parentWidget() if palette is not None else None
        if canvas is not None:
            self.open_palette_at(canvas, canvas.rect().center())
        main = self.first_window()
        self.write("palette", found=palette is not None,
                   visible=bool(palette and palette.isVisible()), rect=rect(palette),
                   rect_image=self.rect_in_image(palette),
                   overlays=self.overlay_record(main) if main is not None else [],
                   overlaps=self.stray_overlaps(main) if main is not None else None)

    def rotation_point(self, palette):
        # The main area is the first layout item. drawPointOnAngle(0) puts the
        # rotation knob at the top centre, 10 pixels inside that square.
        layout = palette.layout()
        side = palette.width()
        if layout is not None and layout.count():
            side = layout.itemAt(0).sizeHint().width()
        return QPoint(side // 2, 10)

    def rotation(self):
        # A move first updates the over-knob flag, then the press starts the
        # rotation and makes the palette semi-transparent.
        main = self.first_window()
        palette = find_widget(main, "KisPopupPalette")
        if palette is None or not palette.isVisible():
            canvas = self.canvas_widget(main) if main is not None else None
            if canvas is not None:
                self.open_palette_at(canvas, canvas.rect().center())
                palette = find_widget(main, "KisPopupPalette")
        if palette is not None:
            point = self.rotation_point(palette)
            self.mouse(palette, QEvent.Type.MouseMove, point,
                       Qt.MouseButton.NoButton, Qt.MouseButton.NoButton)
            self.mouse(palette, QEvent.Type.MouseButtonPress, point,
                       Qt.MouseButton.LeftButton, Qt.MouseButton.LeftButton)
            self.pump(300)
        self.write("rotation", found=palette is not None,
                   visible=bool(palette and palette.isVisible()), rect=rect(palette),
                   rect_image=self.rect_in_image(palette))

    def rotation_result(self):
        main = self.first_window()
        palette = find_widget(main, "KisPopupPalette")
        if palette is not None:
            point = self.rotation_point(palette)
            self.mouse(palette, QEvent.Type.MouseButtonRelease, point,
                       Qt.MouseButton.LeftButton, Qt.MouseButton.NoButton)
        self.pump(200)
        self.write("rotation_result")

    def interactions(self):
        main = self.first_window()
        bar = main.findChild(QWidget, "selection-actions-overlay") if main is not None else None
        handle_widget = main.findChild(QWidget, "selection-actions-handle") if main is not None else None
        canvas = self.canvas_widget(main) if main is not None else None
        if bar is None or handle_widget is None or canvas is None:
            self.write("interactions", found=False)
            return

        # A press on the bar background leaves the bar where it is. The check
        # keeps the press out of the canvas tool so a stroke cannot run during
        # the capture; the production filter still lets the canvas receive it.
        background_before = rect(bar)
        background_point = QPoint(2, bar.height() // 2)
        no_propagation = bar.testAttribute(Qt.WidgetAttribute.WA_NoMousePropagation)
        bar.setAttribute(Qt.WidgetAttribute.WA_NoMousePropagation, True)
        self.mouse(bar, QEvent.Type.MouseButtonPress, background_point,
                   Qt.MouseButton.LeftButton, Qt.MouseButton.LeftButton)
        self.mouse(bar, QEvent.Type.MouseButtonRelease, background_point,
                   Qt.MouseButton.LeftButton, Qt.MouseButton.NoButton)
        bar.setAttribute(Qt.WidgetAttribute.WA_NoMousePropagation, no_propagation)
        self.pump(200)
        background_after = rect(bar)

        # A press on the handle and three moves move the bar by the total. The
        # global positions stay fixed while the handle itself travels with the
        # bar.
        drag_before = rect(bar)
        drag_start = handle_widget.mapToGlobal(handle_widget.rect().center())
        self.mouse_global(handle_widget, QEvent.Type.MouseButtonPress, drag_start,
                          Qt.MouseButton.LeftButton, Qt.MouseButton.LeftButton)
        for step in (5, 10, 15):
            self.mouse_global(handle_widget, QEvent.Type.MouseMove,
                              drag_start + QPoint(step, 0), Qt.MouseButton.NoButton,
                              Qt.MouseButton.LeftButton)
        self.mouse_global(handle_widget, QEvent.Type.MouseButtonRelease,
                          drag_start + QPoint(15, 0), Qt.MouseButton.LeftButton,
                          Qt.MouseButton.NoButton)
        self.pump(200)
        drag_after = rect(bar)

        # A palette opened at the canvas edge stays inside the canvas. The top
        # edge keeps the click away from the status bar and the bottom corner.
        edge = QPoint(canvas.width() // 2, 10)
        self.open_palette_at(canvas, edge)
        palette = find_widget(main, "KisPopupPalette")
        palette_inside = False
        palette_rect = None
        if palette is not None and palette.isVisible():
            palette_rect = rect(palette)
            canvas_rect = rect(canvas)
            palette_inside = (canvas_rect[0] <= palette_rect[0] and
                              canvas_rect[1] <= palette_rect[1] and
                              palette_rect[0] + palette_rect[2] <= canvas_rect[0] + canvas_rect[2] and
                              palette_rect[1] + palette_rect[3] <= canvas_rect[1] + canvas_rect[3])
            palette.hide()
        window = bar.windowHandle()
        alpha = window.format().alphaBufferSize() if window is not None else None
        surface_type = window.surfaceType().value if window is not None else None
        grab = bar.grab().toImage()
        margin = grab.pixelColor(0, grab.height() // 2)
        parent_window = window.parent() if window is not None else None
        canvas_window = canvas.windowHandle()
        self.write("interactions", found=True,
                   container_parent_is_canvas=bool(parent_window is not None and
                                                   canvas_window is not None and
                                                   parent_window is canvas_window),
                   container_alpha=alpha,
                   container_surface=surface_type,
                   container_native=bar.testAttribute(Qt.WidgetAttribute.WA_NativeWindow),
                   container_translucent=bar.testAttribute(Qt.WidgetAttribute.WA_TranslucentBackground),
                   container_no_system=bar.testAttribute(Qt.WidgetAttribute.WA_NoSystemBackground),
                   grab_margin=[margin.red(), margin.green(), margin.blue(), margin.alpha()],
                   background_before=background_before, background_after=background_after,
                   background_moved=background_before != background_after,
                   drag_before=drag_before, drag_after=drag_after,
                   drag_delta=[drag_after[0] - drag_before[0], drag_after[1] - drag_before[1]],
                   drag_expected=[15, 0],
                   palette_inside=palette_inside, palette_rect=palette_rect,
                   canvas_rect=rect(canvas))

    def selection_bar(self):
        main = self.first_window()
        palette = find_widget(main, "KisPopupPalette")
        if palette is not None:
            palette.hide()
        action = Krita.instance().action("enable_sap")
        if action is not None and not action.isChecked():
            # The action writes the panel's config key; done() puts it back.
            action.trigger()
            self.restore_actions.append(action)
        document = Krita.instance().activeDocument()
        if document is None and Krita.instance().documents():
            document = Krita.instance().documents()[0]
        if document is not None:
            width, height = document.width(), document.height()
            selection = Selection()
            selection.select(width // 4, height // 4, width // 2, height // 2, 255)
            document.setSelection(selection)
        self.pump(1500)
        buttons = [widget for widget in main.findChildren(QWidget)
                   if widget.objectName() == "select-all" and widget.isVisible()]
        button = buttons[0] if buttons else None
        self.write("selection_bar", button=rect(button), visible=bool(button and button.isVisible()),
                   buttons=len(buttons), button_image=self.rect_in_image(button),
                   overlays=self.overlay_record(main) if main is not None else [],
                   overlaps=self.stray_overlaps(main) if main is not None else None)

    def done(self):
        for action in self.restore_actions:
            action.trigger()
        self.write("done")


Krita.instance().addExtension(WaylandCheck(Krita.instance()))
