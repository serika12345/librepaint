/*
 * SPDX-FileCopyrightText: 2026 Krita contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_IOS_CAPTURE_HEARTBEAT_H
#define KIS_IOS_CAPTURE_HEARTBEAT_H

/*
 * With LIBREPAINT_CAPTURE_HEARTBEAT=1, changes the colour of a square of 2 %
 * of the window short side in the top-right corner on every display frame.
 * The square is a view above the Qt view, so the canvas path stays unchanged.
 * Measurements use it to show whether the screen capture sends a frame when
 * only a small part of the screen changes.
 */
void installKisIOSCaptureHeartbeat(void *nativeView);

#endif
