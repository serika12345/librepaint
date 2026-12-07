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
 * Qt 6.12's Android view does not turn a stylus hover into a Qt event. A
 * stylus hover arrives as a generic motion event; the bridge registers a
 * QtAndroidPrivate generic motion listener and sends the hover to the canvas
 * as a QTabletEvent TabletMove. A mouse event would be suppressed by the
 * input manager while the stylus is in proximity, so the tablet hover path is
 * the one that reaches the tool.
 *
 * This is the production path for stylus hover on Android, not a measurement
 * switch. The event source and tool type decide whether an event is a stylus
 * hover; the latency probe only adds the android_hover_input mark that
 * records the kernel event time.
 *
 * The forwarded hover uses Qt's QPointingDevice of the same Android input
 * device as the ink events. The unique id and the pointer type must match the
 * ink event: Qt's Android tablet path passes the raw MotionEvent tool type
 * (1 for a stylus, 3 for an eraser) as QPointingDevice::PointerType, so the
 * hover uses those values rather than PointerType::Pen. A different pointer
 * type is a different KoInputDevice; the input manager then switches the
 * canvas to a second device between hover and contact, and Krita treats the
 * first press on a new device as a tool switch and ends that stroke.
 */
namespace KisAndroidInputBridge
{
/// Installs the bridge for the window of @p canvasWidget. Call on the GUI thread.
void install(QWidget *canvasWidget);
}

#endif // KIS_ANDROID_INPUT_BRIDGE_H
