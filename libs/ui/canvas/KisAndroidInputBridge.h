/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef KIS_ANDROID_INPUT_BRIDGE_H
#define KIS_ANDROID_INPUT_BRIDGE_H

#include <QtGlobal>

class QWidget;

/**
 * Deliver Android stylus hover to the Qt canvas.
 *
 * Qt 6.12's Android view turns a real-pen hover into a mouse move only after
 * the pointer has moved more than 5 px, so the tablet hover path never runs;
 * a synthetic stylus whose generic motion event carries an empty source
 * produces no Qt event at all. The
 * bridge registers a QtAndroidPrivate generic motion listener and sends the
 * hover to the canvas as a QTabletEvent TabletMove. A mouse event would be
 * suppressed by the input manager while the stylus is in proximity, so the
 * tablet hover path is the one that reaches the tool.
 *
 * This is the production path for stylus hover on Android, not a measurement
 * switch. The event source and tool type decide whether an event is a stylus
 * hover; the latency probe only adds the android_hover_input mark that
 * records the kernel event time.
 *
 * Each hover goes to the canvas under the pointer in the active window. When
 * no canvas contains the point, or the canvas that received the last hover
 * has been closed, the listener returns false so Qt handles the event with
 * its own path. A hover exit from proximity sends TabletLeaveProximity to
 * that canvas, as the desktop path does.
 *
 * The forwarded hover uses Qt's QPointingDevice of the same Android input
 * device as the ink events. The unique id and the pointer type must match the
 * ink event. Android reports MotionEvent.TOOL_TYPE_STYLUS = 2 and
 * TOOL_TYPE_ERASER = 4; Qt's Java layer maps them to the legacy QTabletEvent
 * pointer values 1 and 3, and the C++ plugin casts that int to
 * QPointingDevice::PointerType. The hover uses the same values rather than Qt
 * 6's PointerType::Pen (4). A different pointer type is a different
 * KoInputDevice; the input manager then switches the canvas to a second
 * device between hover and contact, and Krita treats the first press on a new
 * device as a tool switch and ends that stroke.
 */
namespace KisAndroidInputBridge
{
namespace Detail
{
// android.view.MotionEvent constants.
constexpr int ToolTypeMouse = 3;
constexpr int ToolTypeStylus = 2;
constexpr int ToolTypeEraser = 4;
constexpr int SourceStylus = 0x00004002;

/// True when a generic motion event is a stylus hover.
///
/// The synthetic uinput stylus reports tool type MOUSE with an empty source on
/// its generic motion events while its InputDevice carries SOURCE_STYLUS, so
/// that combination is accepted only when the device is a stylus by those
/// source bits. A real mouse on a stylus-capable device keeps its mouse
/// source and stays on Qt's mouse path, and a touch event is never a hover.
constexpr bool isStylusHover(int toolType, int source, int deviceSources)
{
    const bool stylusTool = toolType == ToolTypeStylus || toolType == ToolTypeEraser;
    const bool stylusSource = (source & SourceStylus) == SourceStylus;
    const bool syntheticStylus = toolType == ToolTypeMouse && source == 0
        && (deviceSources & SourceStylus) == SourceStylus;
    return stylusTool || stylusSource || syntheticStylus;
}

/// The QPointingDevice::PointerType that the Android tablet path uses for a
/// tool. Qt's Java layer maps MotionEvent.TOOL_TYPE_STYLUS = 2 and
/// TOOL_TYPE_ERASER = 4 to the legacy QTabletEvent pointer values 1 and 3,
/// and the C++ plugin casts that int to QPointingDevice::PointerType.
constexpr int pointerTypeForTool(int toolType)
{
    return toolType == ToolTypeEraser ? 3 : 1;
}
}

/// Adds the canvas of one view. Call on the GUI thread.
void install(QWidget *canvasWidget);
}

#endif // KIS_ANDROID_INPUT_BRIDGE_H
