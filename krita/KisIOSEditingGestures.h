/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_IOS_EDITING_GESTURES_H
#define KIS_IOS_EDITING_GESTURES_H

/// Keeps the three-finger undo, copy and paste gestures of iPadOS away from
/// the view, because the input profiles assign their own three-finger gestures.
void disableKisIOSEditingGestures(void *nativeView);

#endif
