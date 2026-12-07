/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef KIS_ANDROID_INPUT_BRIDGE_H
#define KIS_ANDROID_INPUT_BRIDGE_H

class QWidget;

/**
 * Delivers Android stylus hover to the Qt canvas and records its event time.
 *
 * Qt 6.12's Android platform plugin forwards generic motion events to
 * QtInputDelegate, but its view only turns mouse hovers into Qt mouse moves.
 * A stylus hover is delivered to the window as a generic motion event and is
 * not turned into a Qt event, so the canvas never receives it. The bridge is
 * registered as a QtAndroidPrivate generic motion listener; it records the
 * kernel event time (MotionEvent.getEventTimeNanos, CLOCK_MONOTONIC) as
 * android_hover_input and sends the hover to the canvas as a QTabletEvent
 * TabletMove with that same timestamp. A mouse event would be suppressed by
 * the input manager while the stylus is in proximity, so the tablet hover
 * path is the one that reaches the tool.
 *
 * The bridge is installed only when the latency probe is enabled, so a normal
 * session keeps Qt's input handling.
 */
namespace KisAndroidInputBridge
{
/// Installs the bridge for the window of @p canvasWidget. Call on the GUI thread.
void install(QWidget *canvasWidget);
}

#endif // KIS_ANDROID_INPUT_BRIDGE_H
