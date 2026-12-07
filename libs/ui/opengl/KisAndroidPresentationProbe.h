/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef KIS_ANDROID_PRESENTATION_PROBE_H
#define KIS_ANDROID_PRESENTATION_PROBE_H

#include <QSize>
#include <QtGlobal>

/**
 * Records the Android display present time of each swapped canvas frame.
 *
 * The canvas presents through Qt's RHI composition, so the EGL window surface
 * is current when QOpenGLWidget emits frameSwapped(). The probe reads the
 * surface with eglGetCurrentSurface() at that moment, reserves the next frame
 * id with eglGetNextFrameIdANDROID() and later reads
 * EGL_DISPLAY_PRESENT_TIME_ANDROID, EGL_COMPOSITION_LATCH_TIME_ANDROID and
 * EGL_FIRST_COMPOSITION_START_TIME_ANDROID with
 * eglGetFrameTimestampsANDROID().
 *
 * Marks (only when LIBREPAINT_LATENCY_LOG is set):
 * - android_present_available: x = 1 when the extension and a window surface
 *   were found, 0 otherwise;
 * - android_present_clock: extra = the clock id of the present times
 *   (CLOCK_MONOTONIC);
 * - android_egl_surface: x/y = the surface size in physical pixels;
 * - android_frame_id: x = the frame id of the frame just swapped, written
 *   right after the frame_swapped mark of that frame;
 * - android_present: x = frame id, y = display present time in nanoseconds,
 *   extra = composition latch time in nanoseconds;
 * - android_compose_start: x = frame id, y = first composition start time in
 *   nanoseconds;
 * - android_present_missing: x = frame id when the timestamps did not arrive.
 *
 * The present times are CLOCK_MONOTONIC nanoseconds, the clock of the latency
 * probe on Android.
 */
namespace KisAndroidPresentationProbe
{
/// Called when the canvas is about to compose, before the window swap. It
/// reserves the frame id of the frame that is being swapped.
void aboutToCompose();

/// Called right after frame_swapped was marked. Returns the frame id of the
/// frame that was just swapped, or 0 when the id is unknown.
quint64 frameSwapped();
}

#endif // KIS_ANDROID_PRESENTATION_PROBE_H
