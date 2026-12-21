/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_TOUCH_GESTURE_TYPE_H
#define KIS_TOUCH_GESTURE_TYPE_H

enum class KisTouchGestureType {
    Unsupported,
    Tap,
    Drag,
    Hold,
    Scrub,
    SwipeDown
};

#endif
