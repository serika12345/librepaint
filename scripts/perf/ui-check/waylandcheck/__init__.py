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
(selection actions panel over a rectangular selection), bar_hidden (the same
selection with the bar hidden, so the canvas under the bar is visible),
bar_shown, done.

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
    from PyQt6.QtGui import QContextMenuEvent, QGuiApplication, QMouseEvent
    from PyQt6.QtWidgets import (QAbstractButton, QApplication, QComboBox, QLabel,
                                 QLineEdit, QMenu, QSlider, QSpinBox, QWidget)
except ImportError:  # PyQt5 builds
    from PyQt5.QtCore import QEvent, QObject, QPoint, QPointF, QRect, QTimer, Qt
    from PyQt5.QtGui import QContextMenuEvent, QGuiApplication, QMouseEvent
    from PyQt5.QtWidgets import (QAbstractButton, QApplication, QComboBox, QLabel,
                                 QLineEdit, QMenu, QSlider, QSpinBox, QWidget)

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


def zoom_widget(main):
    """The status bar zoom input, or None before the window is built."""
    if main is None:
        return None
    for widget in main.findChildren(QWidget):
        if widget.metaObject().className() == "KoZoomWidget":
            return widget
    return None


def zoom_text(main):
    """The zoom percentage in the status bar, or None before a document loads."""
    widget = zoom_widget(main)
    if widget is None:
        return None
    for label in widget.findChildren(QLabel):
        text = label.text().strip()
        if text.endswith("%"):
            return text
    for combo in widget.findChildren(QComboBox):
        text = combo.currentText().strip()
        if text.endswith("%"):
            return text
    return None


def find_widget(root, class_name):
    """Return the first widget of the given C++ class below root, or None.

    An overlay in the tool-window mode owns its parts, and the popup palette
    is a window of its own, so a widget that is not below root is searched for
    among all widgets of the application. A visible widget comes first: a
    hidden copy can belong to a second main window that the check hides.
    """
    if root is not None:
        for widget in [root] + root.findChildren(QWidget):
            if widget.metaObject().className() == class_name:
                return widget
    candidates = [widget for widget in QApplication.allWidgets()
                  if widget.metaObject().className() == class_name]
    for widget in candidates:
        if widget.isVisible():
            return widget
    return candidates[0] if candidates else None


def overlay_widgets(main):
    """Every canvas overlay widget, including the ones that are own windows.

    A NativeChild overlay is a native child window rather than a top-level
    widget, so the search covers every widget Qt knows about.
    """
    found = {}
    candidates = list(QApplication.allWidgets()) + list(QApplication.topLevelWidgets())
    if main is not None:
        candidates += [main] + main.findChildren(QWidget)
    for widget in candidates:
        if widget.property("librepaintCanvasOverlay"):
            found[id(widget)] = widget
    return list(found.values())


def find_overlay_part(main, name):
    """Find an overlay or a named part below any overlay of the main window."""
    for overlay in overlay_widgets(main):
        if overlay.objectName() == name:
            return overlay
        part = overlay.findChild(QWidget, name)
        if part is not None:
            return part
    if main is not None:
        return main.findChild(QWidget, name)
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


def window_info(widget):
    """The overlay window's platform state, for the resize record."""
    window = widget.windowHandle() if widget is not None else None
    if window is None:
        return None
    parent = window.parent()
    mask = window.mask().boundingRect()
    return {"visible": window.isVisible(),
            "pos": [window.position().x(), window.position().y()],
            "size": [window.width(), window.height()],
            "surface": window.surfaceType().value,
            "mask": [mask.x(), mask.y(), mask.width(), mask.height()],
            "parent": None if parent is None else {
                "pos": [parent.position().x(), parent.position().y()],
                "size": [parent.width(), parent.height()]}}


class WaylandCheck(Extension):
    def __init__(self, parent):
        super().__init__(parent)
        self.out = os.environ.get("LIBREPAINT_UI_CHECK_OUT")
        self.capture = os.environ.get("LIBREPAINT_UI_CHECK_CAPTURE", "")
        full_steps = [self.start, self.tablet, self.tablet_result, self.popup, self.docker, self.window,
                      self.palette, self.rotation, self.rotation_result, self.selection_bar,
                      self.bar_hidden, self.bar_shown,
                      self.interactions,
                      self.drag_press, self.drag_1, self.drag_2, self.drag_3, self.drag_release,
                      self.background, self.background_result,
                      self.resize, self.resize_hidden, self.resize_show,
                      self.menu_ready, self.menu_result,
                      self.input_canvas_setup, self.input_canvas_result,
                      self.input_docker_setup, self.input_docker_result,
                      self.input_titlebar_setup, self.input_titlebar_result,
                      self.input_outside_setup, self.input_outside_result,
                      self.input_switch_setup, self.input_switch_result,
                      self.input_esc_setup, self.input_esc_result,
                      self.input_brushkey_setup, self.input_brushkey_result,
                      self.input_close_pen_setup, self.input_close_pen_result,
                      self.input_brush_setup, self.input_brush_result,
                      self.input_panel_setup, self.input_panel_result,
                      self.done]
        # A named sequence runs the start state, the named states in the given
        # order and the done state, so a check can be split into short runs
        # that each start a fresh application.
        names = [name.strip() for name in
                 os.environ.get("LIBREPAINT_UI_CHECK_STATES", "").split(",")
                 if name.strip()]
        if names:
            by_name = {step.__name__: step for step in full_steps}
            self.steps = [self.start] + [by_name[name] for name in names] + [self.done]
        else:
            self.steps = full_steps
        self.recorder = TabletRecorder()
        self.drag_start = None
        self.drag_bar_before = None
        self.background_bar_before = None
        self.menu_point = None
        self.brush_before = None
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
        # The window is maximized after the document loads, and a horizontal
        # scrollbar changes the viewport height, so fit the view at the final
        # size. The scrollbars are hidden by the check configuration, which
        # keeps the viewport and the fitted zoom the same in both builds. Wait
        # for the document first: a fit before it is ready keeps the zoom of
        # the previous viewport size.
        main = self.main_window()
        deadline = time.time() + 30
        while time.time() < deadline and (self.canvas_widget(main) is None or
                                          Krita.instance().activeDocument() is None):
            self.pump(200)
        zoom_before = zoom_text(main)
        fit = Krita.instance().action("zoom_to_fit")
        if fit is not None:
            fit.trigger()
            self.pump(500)
        zoom_after = zoom_text(main)
        canvas = self.canvas_widget(main)
        screen = QGuiApplication.primaryScreen().availableGeometry()
        main_rect = rect(main)
        image = None
        if self.capture == "window" and main is not None:
            image = self.image_size(main)
            main_rect = [0, 0, image[0], image[1]]
        self.write("start", main=main_rect, image=image, capture="window" if image else "",
                   visible=bool(main and main.isVisible()),
                   maximized=bool(main and main.isMaximized()),
                   screen=[screen.x(), screen.y(), screen.width(), screen.height()],
                   canvas=rect(canvas), zoom_before=zoom_before, zoom_after=zoom_after)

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

    def rect_in_image_window(self, rectangle):
        """A global rectangle in the window capture's pixels."""
        main = self.main_window()
        if rectangle is None or main is None:
            return None
        ratio = main.devicePixelRatio()
        origin = main.mapToGlobal(QPoint(0, 0))
        return [int(round((rectangle[0] - origin.x()) * ratio)),
                int(round((rectangle[1] - origin.y()) * ratio)),
                int(round(rectangle[2] * ratio)), int(round(rectangle[3] * ratio))]

    def screen_point(self, widget, point=None):
        """A widget point in the physical screen pixels SendInput takes."""
        main = self.main_window()
        ratio = main.devicePixelRatio() if main is not None else 1.0
        if point is None:
            point = widget.rect().center()
        global_point = widget.mapToGlobal(point)
        return [int(round(global_point.x() * ratio)), int(round(global_point.y() * ratio))]

    def image_point(self, widget, point):
        """A widget point in the window capture's pixels."""
        main = self.main_window()
        if widget is None or main is None:
            return None
        ratio = main.devicePixelRatio()
        origin = main.mapToGlobal(QPoint(0, 0))
        global_point = widget.mapToGlobal(point)
        return [int(round((global_point.x() - origin.x()) * ratio)),
                int(round((global_point.y() - origin.y()) * ratio))]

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
        popups = visible_popups()
        for popup in popups:
            popup["rect_image"] = self.rect_in_image_window(popup["rect"])
        self.write("popup", button=rect(button), popups=popups)

    def docker(self):
        for popup in QApplication.topLevelWidgets():
            if popup.isVisible() and (popup.windowFlags() & Qt.WindowType.Popup) == Qt.WindowType.Popup:
                popup.hide()
        dockers = [dock for dock in Krita.instance().activeWindow().dockers() if dock.objectName() == "KisLayerBox"]
        dock = dockers[0] if dockers else None
        if dock is not None:
            dock.setFloating(True)
        # The floating window is mapped on a later pass of the event loop, so
        # the state is written once the docker reports itself visible.
        for _ in range(15):
            if dock is None or dock.isVisible():
                break
            self.pump(200)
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
        """The overlay parts and every visible interactive widget inside them.

        Every rectangle carries its place in the window capture's pixels as
        well, because a tool-window overlay records screen coordinates while
        the capture holds only the main window's client area.
        """
        overlays = []
        for overlay in overlay_widgets(main):
            if not overlay.isVisible():
                continue
            controls = []
            for widget in overlay.findChildren(QWidget):
                if not widget.isVisible() or widget.isWindow() or not is_interactive(widget):
                    continue
                controls.append({"class": type(widget).__name__,
                                 "object": widget.objectName(),
                                 "rect": global_rect(widget),
                                 "rect_image": self.rect_in_image(widget)})
            controls.sort(key=lambda item: (item["rect"][1], item["rect"][0],
                                            item["class"], item["object"]))
            overlays.append({"class": type(overlay).__name__,
                             "object": overlay.objectName(),
                             "rect": global_rect(overlay),
                             "rect_image": self.rect_in_image(overlay),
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
        overlays = overlay_widgets(main)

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

    def palette_point(self, main):
        """Where the palette is opened: the canvas corner away from the bar."""
        canvas = self.canvas_widget(main) if main is not None else None
        return self.screen_point(canvas, QPoint(24, 24)) if canvas is not None else None

    def palette(self):
        self.hide_extra_windows()
        main = self.first_window()
        palette, canvas = self.ensure_palette(main)
        main = self.first_window()
        self.write("palette", found=palette is not None,
                   visible=bool(palette and palette.isVisible()), rect=rect(palette),
                   is_window=bool(palette and palette.isWindow()),
                   has_parent=bool(palette and palette.parentWidget()),
                   rect_image=self.rect_in_image(palette),
                   overlays=self.overlay_record(main) if main is not None else [],
                   overlaps=self.stray_overlaps(main) if main is not None else None)

    def ensure_palette(self, main):
        """The popup palette and the canvas it belongs to, opening it if hidden.

        The canvas comes from the window's canvas widget, so the check does not
        depend on the palette's parent to find it.
        """
        canvas = self.canvas_widget(main) if main is not None else None
        palette = find_widget(main, "KisPopupPalette")
        if palette is not None and not palette.isVisible() and canvas is not None:
            # Showing the widget directly avoids the input path that does not
            # reach the native child canvas. The corner leaves the opposite
            # corner free for the operation clicks.
            palette.adjustSize()
            palette.move(24, 130)
            palette.show()
            palette.raise_()
            self.pump(300)
        return palette, canvas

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
        bar = find_overlay_part(main, "selection-actions-overlay") if main is not None else None
        handle_widget = find_overlay_part(main, "selection-actions-handle") if main is not None else None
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
        handle_point = handle_widget.mapToGlobal(handle_widget.rect().center())
        mask = window.mask() if window is not None else None
        mask_bounds = mask.boundingRect() if mask is not None else None
        window_pos = window.position() if window is not None else None
        self.write("interactions", found=True,
                   container_parent_is_canvas=bool(parent_window is not None and
                                                   canvas_window is not None and
                                                   parent_window is canvas_window),
                   container_parent_parent_is_canvas=bool(parent_window is not None and
                                                          canvas_window is not None and
                                                          parent_window.parent() is canvas_window),
                   container_alpha=alpha,
                   container_surface=surface_type,
                   container_native=bar.testAttribute(Qt.WidgetAttribute.WA_NativeWindow),
                   container_translucent=bar.testAttribute(Qt.WidgetAttribute.WA_TranslucentBackground),
                   container_no_system=bar.testAttribute(Qt.WidgetAttribute.WA_NoSystemBackground),
                   grab_margin=[margin.red(), margin.green(), margin.blue(), margin.alpha()],
                   background_before=background_before, background_after=background_after,
                   background_moved=background_before != background_after,
                   bar=rect(bar),
                   handle=[handle_point.x(), handle_point.y()],
                   container_pos=[window_pos.x(), window_pos.y()] if window_pos is not None else None,
                   container_mask=([mask_bounds.x(), mask_bounds.y(),
                                    mask_bounds.width(), mask_bounds.height()]
                                   if mask_bounds is not None else None),
                   palette_inside=palette_inside, palette_rect=palette_rect,
                   canvas_rect=rect(canvas))

    def selection_bar(self):
        # A floating docker can stay the active window. Activate the main
        # window so every later capture locates the main window as the active
        # one and the client origin stays the main window's. The comparison
        # images keep the docker floating, so the canvas layout is unchanged.
        window = Krita.instance().activeWindow()
        if window is None and Krita.instance().windows():
            window = Krita.instance().windows()[0]
        if window is not None:
            window.qwindow().activateWindow()
            window.qwindow().raise_()
            self.pump(300)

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
        buttons = []
        for overlay in overlay_widgets(main):
            buttons += [widget for widget in overlay.findChildren(QWidget)
                        if widget.objectName() == "select-all" and widget.isVisible()]
        button = buttons[0] if buttons else None
        self.write("selection_bar", button=rect(button), visible=bool(button and button.isVisible()),
                   buttons=len(buttons), button_image=self.rect_in_image(button),
                   overlays=self.overlay_record(main) if main is not None else [],
                   overlaps=self.stray_overlaps(main) if main is not None else None)

    def bar_hidden(self):
        # The canvas under the bar at the bar's own rectangle, so a pixel of
        # the bar's outline can be told apart from the canvas it covers.
        main = self.first_window()
        bar = find_overlay_part(main, "selection-actions-overlay") if main is not None else None
        canvas = self.canvas_widget(main) if main is not None else None
        if bar is None:
            self.write("bar_hidden", found=False)
            return
        self.bar_hidden_rect = rect(bar)
        bar.hide()
        self.pump(500)
        self.write("bar_hidden", found=True, bar=self.bar_hidden_rect,
                   canvas=rect(canvas) if canvas is not None else None,
                   overlays=self.overlay_record(main) if main is not None else [])

    def bar_shown(self):
        main = self.first_window()
        bar = find_overlay_part(main, "selection-actions-overlay") if main is not None else None
        if bar is None:
            self.write("bar_shown", found=False)
            return
        bar.show()
        self.pump(500)
        self.write("bar_shown", found=True, bar=rect(bar),
                   same=rect(bar) == getattr(self, "bar_hidden_rect", None))

    def input_ready(self, name, main, action, point=None, open_palette=True, **values):
        """Writes a setup state that records where the runner sends real input.

        The palette is opened first, so every operation starts from the state
        the check compares: the popup palette over the canvas.
        """
        palette = find_widget(main, "KisPopupPalette")
        if open_palette:
            palette, _ = self.ensure_palette(main)
        elif palette is not None:
            palette.hide()
            self.pump(200)
            palette = find_widget(main, "KisPopupPalette")
        values.update({"action": action, "point": point,
                       "palette": bool(palette and palette.isVisible())})
        self.write(name + "_setup", **values)


    def free_canvas_points(self, main, canvas):
        """Two points on the canvas that no popup, bar or docker covers."""
        cr = rect(canvas)
        obstacles = []
        for widget in (find_widget(main, "KisPopupPalette"),
                       find_overlay_part(main, "selection-actions-overlay")):
            if widget is not None and widget.isVisible():
                r = rect(widget)
                if r:
                    obstacles.append((r[0], r[1], r[0] + r[2], r[1] + r[3]))
        window = Krita.instance().activeWindow()
        if window is not None:
            for dock in window.dockers():
                if dock.objectName() == "KisLayerBox" and dock.isVisible():
                    r = rect(dock)
                    if r:
                        obstacles.append((r[0], r[1], r[0] + r[2], r[1] + r[3]))
        y = cr[1] + 30
        candidates = (cr[0] + cr[2] - 120, cr[0] + 20, cr[0] + cr[2] * 0.5)
        for x in candidates:
            if not any(x0 - 10 <= x <= x1 + 10 and y0 - 10 <= y <= y1 + 10
                       for x0, y0, x1, y1 in obstacles):
                return (QPoint(int(x - cr[0]), int(y - cr[1])),
                        QPoint(int(x + 80 - cr[0]), int(y - cr[1])))
        return QPoint(20, 20), QPoint(100, 20)

    def input_result(self, name, main, drag=False, **values):
        palette = find_widget(main, "KisPopupPalette")
        canvas = self.canvas_widget(main)
        points = None
        image_rect = None
        if drag and canvas is not None:
            # A mouse drag in the free lower-middle area draws the line that
            # shows the canvas still takes input. It stays away from the
            # palette in the corner and from the bar in the bottom centre.
            first, second = self.free_canvas_points(main, canvas)
            points = [self.screen_point(canvas, first), self.screen_point(canvas, second)]
            a, b = self.image_point(canvas, first), self.image_point(canvas, second)
            if a is not None and b is not None:
                image_rect = [min(a[0], b[0]) - 6, min(a[1], b[1]) - 6,
                              abs(b[0] - a[0]) + 12, abs(b[1] - a[1]) + 12]
        values.update({"palette": bool(palette and palette.isVisible()),
                       "point": self.palette_point(main),
                       "drag": points, "drag_image": image_rect})
        self.write(name + "_result", **values)

    def input_canvas_setup(self):
        main = self.first_window()
        canvas = self.canvas_widget(main)
        point = None
        if canvas is not None:
            point = self.screen_point(canvas, self.free_canvas_points(main, canvas)[0])
        self.input_ready("input_canvas", main, "left_click", point)

    def input_canvas_result(self):
        self.input_result("input_canvas", self.first_window(), drag=True)

    def input_docker_setup(self):
        main = self.first_window()
        dock = None
        if main is not None:
            dockers = [dock for dock in Krita.instance().activeWindow().dockers()
                       if dock.objectName() == "KisLayerBox"]
            dock = dockers[0] if dockers else None
        point = self.screen_point(dock) if dock is not None else None
        self.input_ready("input_docker", main, "left_click", point, found=dock is not None)

    def input_docker_result(self):
        self.input_result("input_docker", self.first_window(), drag=True)

    def input_titlebar_setup(self):
        main = self.first_window()
        point = None
        if main is not None:
            point = self.screen_point(main, QPoint(main.width() // 2, -12))
        self.input_ready("input_titlebar", main, "left_click", point)

    def input_titlebar_result(self):
        self.input_result("input_titlebar", self.first_window(), drag=True)

    def input_outside_setup(self):
        main = self.first_window()
        canvas = self.canvas_widget(main)
        point = None
        if canvas is not None:
            point = self.screen_point(canvas, self.free_canvas_points(main, canvas)[0])
        self.input_ready("input_outside", main, "right_click", point)

    def input_outside_result(self):
        self.input_result("input_outside", self.first_window(), drag=True)

    def input_switch_setup(self):
        self.input_ready("input_switch", self.first_window(), "switch_app")

    def input_switch_result(self):
        self.input_result("input_switch", self.first_window(), drag=True)

    def input_esc_setup(self):
        self.input_ready("input_esc", self.first_window(), "esc_pen")

    def input_esc_result(self):
        self.input_result("input_esc", self.first_window())

    def input_brushkey_setup(self):
        self.input_ready("input_brushkey", self.first_window(), "key", key=0x42)

    def input_brushkey_result(self):
        self.input_result("input_brushkey", self.first_window(), drag=True)

    def input_close_pen_setup(self):
        # Escape closes the palette and the pen goes right after the close,
        # so this is the pen input the check needs after a closed palette.
        self.input_ready("input_close_pen", self.first_window(), "esc_pen")

    def input_close_pen_result(self):
        self.input_result("input_close_pen", self.first_window())

    def active_preset(self):
        window = Krita.instance().activeWindow()
        views = window.views() if window is not None else []
        preset = views[0].currentBrushPreset() if views else None
        return preset.name() if preset is not None else None

    def input_brush_setup(self):
        main = self.first_window()
        palette, _ = self.ensure_palette(main)
        points = []
        if palette is not None and main is not None:
            ratio = main.devicePixelRatio()
            top_left = palette.mapToGlobal(QPoint(0, 0))
            side = palette.width()
            cx = top_left.x() + side / 2.0
            cy = top_left.y() + side / 2.0
            # The favorite brushes sit on a ring around the colour selector.
            # Four points on its upper half avoid the rotation knob at the top.
            for dx, dy in ((-0.205, -0.281), (0.205, -0.281),
                           (0.281, -0.205), (-0.281, -0.205)):
                points.append([int(round((cx + dx * side) * ratio)),
                               int(round((cy + dy * side) * ratio))])
        self.brush_before = self.active_preset()
        self.input_ready("input_brush", main, "brush_slots", None,
                         points=points, preset_before=self.brush_before)

    def input_brush_result(self):
        after = self.active_preset()
        self.input_result("input_brush", self.first_window(),
                          preset_after=after,
                          changed=bool(after is not None and after != self.brush_before))

    def selection_present(self):
        document = Krita.instance().activeDocument()
        if document is None:
            return None
        return document.selection() is not None

    def input_panel_setup(self):
        main = self.first_window()
        document = Krita.instance().activeDocument()
        if document is None and Krita.instance().documents():
            document = Krita.instance().documents()[0]
        if document is not None:
            width, height = document.width(), document.height()
            selection = Selection()
            selection.select(width // 4, height // 4, width // 2, height // 2, 255)
            document.setSelection(selection)
        self.pump(1200)
        button = find_overlay_part(main, "select-clear") if main is not None else None
        point = self.screen_point(button) if button is not None else None
        self.input_ready("input_panel", main, "left_click", point,
                         open_palette=False, found=button is not None,
                         has_selection_before=self.selection_present())

    def input_panel_result(self):
        self.input_result("input_panel", self.first_window(),
                          has_selection_after=self.selection_present())

    def drag_press(self):
        main = self.first_window()
        bar = find_overlay_part(main, "selection-actions-overlay") if main is not None else None
        handle = find_overlay_part(main, "selection-actions-handle") if main is not None else None
        if bar is None or handle is None:
            self.write("drag_press", found=False)
            return
        self.drag_bar_before = rect(bar)
        self.drag_start = handle.mapToGlobal(handle.rect().center())
        self.mouse_global(handle, QEvent.Type.MouseButtonPress, self.drag_start,
                          Qt.MouseButton.LeftButton, Qt.MouseButton.LeftButton)
        self.pump(100)
        self.write("drag_press", found=True, bar=rect(bar),
                   handle=[self.drag_start.x(), self.drag_start.y()],
                   expected=self.drag_bar_before)

    def drag_step(self, state, step):
        main = self.first_window()
        bar = find_overlay_part(main, "selection-actions-overlay") if main is not None else None
        handle = find_overlay_part(main, "selection-actions-handle") if main is not None else None
        if bar is None or handle is None or self.drag_start is None:
            self.write(state, found=False)
            return
        self.mouse_global(handle, QEvent.Type.MouseMove,
                          self.drag_start + QPoint(step, 0),
                          Qt.MouseButton.NoButton, Qt.MouseButton.LeftButton)
        self.pump(200)
        self.write(state, found=True, bar=rect(bar),
                   expected=[self.drag_bar_before[0] + step, self.drag_bar_before[1]],
                   overlays=self.overlay_record(main))

    def drag_1(self):
        self.drag_step("drag_1", 5)

    def drag_2(self):
        self.drag_step("drag_2", 10)

    def drag_3(self):
        self.drag_step("drag_3", 15)

    def drag_release(self):
        main = self.first_window()
        bar = find_overlay_part(main, "selection-actions-overlay") if main is not None else None
        handle = find_overlay_part(main, "selection-actions-handle") if main is not None else None
        if bar is None or handle is None or self.drag_start is None:
            self.write("drag_release", found=False)
            return
        self.mouse_global(handle, QEvent.Type.MouseButtonRelease,
                          self.drag_start + QPoint(15, 0),
                          Qt.MouseButton.LeftButton, Qt.MouseButton.NoButton)
        self.pump(200)
        after = rect(bar)
        before = self.drag_bar_before
        self.write("drag_release", found=True, bar=after,
                   drag_before=before, drag_after=after,
                   drag_delta=[after[0] - before[0], after[1] - before[1]],
                   drag_expected=[15, 0])
        self.drag_start = None

    def background(self):
        main = self.first_window()
        bar = find_overlay_part(main, "selection-actions-overlay") if main is not None else None
        canvas = self.canvas_widget(main) if main is not None else None
        if bar is None or canvas is None:
            self.write("background", found=False)
            return
        point = bar.mapToGlobal(QPoint(2, bar.height() // 2))
        self.background_bar_before = rect(bar)
        self.background_click = [point.x(), point.y()]
        self.write("background", found=True, click=self.background_click,
                   bar=rect(bar), canvas=rect(canvas))

    def background_result(self):
        self.pump(600)
        main = self.first_window()
        bar = find_overlay_part(main, "selection-actions-overlay") if main is not None else None
        canvas = self.canvas_widget(main) if main is not None else None
        if bar is None:
            self.write("background_result", found=False)
            return
        self.write("background_result", found=True,
                   canvas=rect(canvas) if canvas is not None else None,
                   click=getattr(self, "background_click", None),
                   bar=rect(bar), bar_before=self.background_bar_before,
                   bar_info=window_info(bar),
                   moved=rect(bar) != self.background_bar_before)

    def resize(self):
        main = self.first_window()
        bar = find_overlay_part(main, "selection-actions-overlay") if main is not None else None
        canvas = self.canvas_widget(main) if main is not None else None
        if main is None or bar is None or canvas is None:
            self.write("resize", found=False)
            return
        canvas_before = rect(canvas)
        bar_before = rect(bar)
        # Hiding the dockers changes the canvas size while the main window
        # stays where the compositor put it, so the capture keeps the start
        # origin and the band has to follow the new canvas rectangle.
        toggle = Krita.instance().action("view_toggledockers")
        if toggle is not None:
            toggle.trigger()
        self.pump(1000)
        self.write("resize", found=True,
                   canvas_before=canvas_before, canvas=rect(canvas),
                   bar_before=bar_before, bar=rect(bar),
                   bar_info=window_info(bar),
                   overlays=self.overlay_record(main))

    def resize_hidden(self):
        main = self.first_window()
        bar = find_overlay_part(main, "selection-actions-overlay") if main is not None else None
        canvas = self.canvas_widget(main) if main is not None else None
        if bar is None or canvas is None:
            self.write("resize_hidden", found=False)
            return
        bar.hide()
        self.pump(300)
        self.write("resize_hidden", found=True, canvas=rect(canvas), bar=rect(bar))

    def resize_show(self):
        main = self.first_window()
        bar = find_overlay_part(main, "selection-actions-overlay") if main is not None else None
        canvas = self.canvas_widget(main) if main is not None else None
        if bar is None or canvas is None:
            self.write("resize_show", found=False)
            return
        bar.show()
        self.pump(300)
        self.write("resize_show", found=True, canvas=rect(canvas), bar=rect(bar),
                   bar_info=window_info(bar))

    def menu_ready(self):
        main = self.first_window()
        bar = find_overlay_part(main, "selection-actions-overlay") if main is not None else None
        button = None
        if bar is not None:
            for child in bar.findChildren(QWidget):
                if isinstance(child, QAbstractButton) and child.isVisible():
                    button = child
                    break
        if button is None:
            self.write("menu_ready", found=False)
            return
        point = button.mapToGlobal(button.rect().center())
        self.menu_point = [point.x(), point.y()]
        self.menu_rect = None
        self.write("menu_ready", found=True, click=self.menu_point,
                   bar=rect(bar), button=rect(button))

        # A popup opened from a real right click needs the compositor to keep
        # the surface; the check drives the same context-menu path with a
        # QContextMenuEvent at the button centre and closes the menu after the
        # position has been recorded.
        def close_menu():
            menus = [widget for widget in QApplication.topLevelWidgets()
                     if isinstance(widget, QMenu) and widget.isVisible()]
            if menus:
                self.menu_rect = rect(menus[0])
            for menu in menus:
                menu.close()

        QTimer.singleShot(600, close_menu)
        local = button.rect().center()
        QApplication.sendEvent(button, QContextMenuEvent(
            QContextMenuEvent.Reason.Mouse, local, point))

    def menu_result(self):
        self.pump(300)
        main = self.first_window()
        palette = find_widget(main, "KisPopupPalette")
        self.write("menu_result", found=True, opened=bool(self.menu_rect),
                   click=self.menu_point, menu=self.menu_rect,
                   palette=bool(palette and palette.isVisible()),
                   point=self.palette_point(main))

    def done(self):
        for action in self.restore_actions:
            action.trigger()
        self.write("done")


Krita.instance().addExtension(WaylandCheck(Krita.instance()))
