/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef KIS_ANDROID_PRESENTATION_PROBE_H
#define KIS_ANDROID_PRESENTATION_PROBE_H

#include <QtGlobal>

/**
 * Records the Android display present time of each swapped canvas frame.
 *
 * The probe reads the drawing surface with eglGetCurrentSurface() when the
 * canvas has just swapped: the Qt RHI surface for the QOpenGLWidget canvas, or
 * the native child window's own EGL surface for the child window canvas, which
 * is the Android default. It reserves the next frame id with
 * eglGetNextFrameIdANDROID() before the swap and later reads the display
 * present, composition latch, first composition start, requested present,
 * rendering complete (GPU finish), dequeue ready and first composition GPU
 * finish times with eglGetFrameTimestampsANDROID().
 *
 * Marks (only when LIBREPAINT_LATENCY_LOG is set):
 * - android_present_available: x = 1 when the extension and a window surface
 *   were found, 0 otherwise;
 * - android_present_clock: extra = the clock id of the present times
 *   (CLOCK_MONOTONIC);
 * - android_timestamp_support: extra = bit 1 present, bit 2 latch, bit 4
 *   first composition start, bit 8 requested present, bit 16 rendering
 *   complete, bit 32 dequeue ready, bit 64 first composition GPU finish;
 * - android_compositor_timing: x = composite interval in nanoseconds, y =
 *   composite-to-present latency in nanoseconds, extra = composite deadline
 *   in nanoseconds relative to the query;
 * - android_swap_interval: x = the requested interval (-1 when unset),
 *   y = EGL_SWAP_BEHAVIOR of the surface, extra = the eglSwapInterval result;
 * - android_swap_interval_context: x = the value eglQueryContext returns for
 *   EGL_SWAP_INTERVAL_EXT, y = 1 when the query succeeded, extra = EGL error;
 * - android_frame_rate_request: x = the requested rate (LIBREPAINT_ANDROID_FRAME_RATE),
 *   y = 1 when the top-level SurfaceView was found, extra = 1 when
 *   setFrameRate was called;
 * - android_egl_surface: x/y = the surface size in physical pixels;
 * - android_frame_id: x = the frame id of the frame just swapped, written
 *   right after the frame_swapped mark of that frame; extra = the number of
 *   swapped frames whose display present time has not arrived;
 * - android_present: x = frame id, y = display present time in nanoseconds,
 *   extra = composition latch time in nanoseconds;
 * - android_compose_start: x = frame id, y = first composition start time in
 *   nanoseconds;
 * - android_requested_present: x = frame id, y = requested present time in
 *   nanoseconds;
 * - android_render_complete: x = frame id, y = rendering complete (GPU
 *   finish) time in nanoseconds;
 * - android_dequeue_ready: x = frame id, y = dequeue ready time in
 *   nanoseconds;
 * - android_compose_gpu_finished: x = frame id, y = first composition GPU
 *   finish time in nanoseconds;
 * - android_present_missing: x = frame id when the timestamps did not arrive.
 *
 * The present times are CLOCK_MONOTONIC nanoseconds, the clock of the latency
 * probe on Android.
 */
namespace KisAndroidPresentationProbe
{
/// The composition latch state of the frame that was swapped last.
enum class LatchState {
    /// The compositor has latched the frame.
    Latched,
    /// The compositor has not latched the frame yet.
    Pending,
    /// The extension is missing, no surface is tracked, or the query failed.
    Unknown
};

/// Called when the canvas is about to compose, before the window swap. It
/// reserves the frame id of the frame that is being swapped.
void aboutToCompose();

/// Called right after frame_swapped was marked. Returns the frame id of the
/// frame that was just swapped, or 0 when the id is unknown.
quint64 frameSwapped();

/// The number of swapped frames whose display present time has not arrived
/// yet. The value right after frameSwapped() counts the frames waiting for
/// the compositor, including the one just swapped.
int pendingFrameCount();

/// The latch state of the frame that frameSwapped() returned last, read with
/// eglGetFrameTimestampsANDROID without waiting for the latch. Returns
/// Pending while the latch timestamp is EGL_TIMESTAMP_PENDING_ANDROID and
/// Unknown when the probe tracks no surface or the query fails.
LatchState lastSwapLatchState();

/// The composition latch time of one swapped frame, in CLOCK_MONOTONIC
/// nanoseconds.
struct LatchTime {
    quint64 frameId;
    qint64 latchNs;
};

/// The frame id that aboutToCompose() reserved for the frame being composed.
/// It is valid after aboutToCompose() and before frameSwapped(), and 0 when
/// the probe tracks no surface or the extension is unavailable.
quint64 reservedFrameId();

/// The newest swapped frame whose composition latch time
/// eglGetFrameTimestampsANDROID has reported. Returns false while no latch
/// time has arrived.
bool latestLatchTime(LatchTime *sample);

/// The GPU completion time of one swapped frame, in CLOCK_MONOTONIC
/// nanoseconds.
struct RenderComplete {
    quint64 frameId;
    qint64 renderCompleteNs;
};

/// The newest swapped frame whose rendering complete (GPU finish) time
/// eglGetFrameTimestampsANDROID has reported. Returns false while no such
/// time has arrived.
bool latestRenderComplete(RenderComplete *sample);
}

#endif // KIS_ANDROID_PRESENTATION_PROBE_H
