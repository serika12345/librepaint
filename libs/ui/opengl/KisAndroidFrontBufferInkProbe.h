/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_ANDROID_FRONT_BUFFER_INK_PROBE_H
#define KIS_ANDROID_FRONT_BUFFER_INK_PROBE_H

#include <QPoint>
#include <QSize>

/**
 * Checks the Android contact front buffer for missing ink.
 *
 * It runs only with LIBREPAINT_ANDROID_FRONT_BUFFER_PROBE=1. The app reads its
 * own canvas SurfaceView with PixelCopy: the colour at points of the drawn
 * trajectory must stay the same while the stroke paints, the colour at the
 * same points must still be there after the release, and the points away from
 * the first contact must match the canvas read before the switch.
 *
 * All calls run on the GUI thread. The probe records only latency marks, so
 * the checks appear in the latency log of a measurement build.
 */
namespace KisAndroidFrontBufferInkProbe
{
/// Tells the probe the canvas surface size in device pixels. A new size
/// clears the samples of the previous surface.
void prepare(const QSize &surfaceDeviceSize);

/// Runs before the contact frame changes the buffer or paints. contact is
/// true while a brush line touches the canvas. posDevice is the newest contact
/// input in the canvas surface's device pixels.
void beginFrame(const QPoint &posDevice, bool hasInput, bool contact);

/// Runs after the frame was drawn into the window. frontActive is true when
/// this frame drew into the single front buffer.
void endFrame(const QPoint &posDevice, bool hasInput, bool contact,
              bool frontActive);

/// Reads the PixelCopy results that have arrived and records the marks.
void poll();
}

#endif // KIS_ANDROID_FRONT_BUFFER_INK_PROBE_H
