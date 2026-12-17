/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_QUICK_SHAPE_TOUCH_SOURCE_H
#define KIS_QUICK_SHAPE_TOUCH_SOURCE_H

#include <QtGlobal>

#include <functional>

class QObject;
struct KisTouchContact;

/**
 * Receives fingers from the platform while the stylus edits a shape, for
 * the platforms where the touch events of Qt are not enough.
 *
 * Android drops the touches of a window that a stylus is using and delivers
 * them when they land in another window. While active, a transparent window of
 * QuickShapeTouchOverlay.java covers the activity and takes the fingers; the
 * running stylus stream stays with the activity. Android 15 is the first
 * release that keeps both streams.
 *
 * On iOS Qt delivers the fingers without their size, so a passive gesture
 * recognizer reads them from UIKit to tell a palm from a finger.
 *
 * The functions and the handler run on the Qt GUI thread.
 */
namespace KisQuickShapeTouchSource
{
/// Starts to report contacts until stop() or, on Android, until the stylus
/// lifts. \p handler is called for each contact as long as \p receiver
/// exists. Returns false when only Qt reports the fingers.
bool start(QObject *receiver, std::function<void(const KisTouchContact &)> handler);
void stop();

/// False when the platform reports no finger while the stylus touches: Android
/// before release 15. A button switches the finished shape there.
/// LIBREPAINT_QUICK_SHAPE_BUTTON=1 checks the button on other platforms.
bool fingersReachShape();

/// Largest contact of a finger at its touch, in the unit of the contacts that
/// this platform reports.
qreal maxFingerSize();
}

#endif // KIS_QUICK_SHAPE_TOUCH_SOURCE_H
