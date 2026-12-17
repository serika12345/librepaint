/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_ANDROID_TOUCH_OVERLAY_H
#define KIS_ANDROID_TOUCH_OVERLAY_H

#include <functional>

class QObject;
struct KisTouchContact;

/**
 * Receives fingers while the stylus touches the canvas on Android.
 *
 * Android drops the touches of a window that a stylus is using and delivers
 * them when they land in another window. While shown, a transparent window of
 * QuickShapeTouchOverlay.java covers the activity and takes the fingers; the
 * running stylus stream stays with the activity. Android 15 is the first
 * release that keeps both streams. The functions do nothing on the other
 * platforms, where Qt delivers such fingers to the canvas.
 *
 * Both functions and the handler run on the Qt GUI thread.
 */
namespace KisAndroidTouchOverlay
{
/// Shows the window until hide() or until the stylus lifts. \p handler is
/// called for each contact as long as \p receiver exists.
void show(QObject *receiver, std::function<void(const KisTouchContact &)> handler);
void hide();
}

#endif // KIS_ANDROID_TOUCH_OVERLAY_H
