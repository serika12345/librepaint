/*
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef KIS_LATENCY_PROBE_H
#define KIS_LATENCY_PROBE_H

#include "kritaglobal_export.h"
#include <QElapsedTimer>
#include <QtGlobal>

class QCoreApplication;

/**
 * Timestamped markers for measuring the time from pen input to display.
 *
 * The probe is enabled when the LIBREPAINT_LATENCY_LOG environment variable
 * names an output file at the first call. Otherwise every function returns
 * after one check and nothing is recorded.
 *
 * The output is CSV: a "# frequency=<ticks per second>" line, the header
 * "time,event,x,y,extra,thread", then one row per marker. Times use
 * QueryPerformanceCounter on Windows, the clock that PresentMon reports with
 * --qpc_time. On macOS and iOS times use clock_gettime_nsec_np(CLOCK_UPTIME_RAW),
 * which is mach_absolute_time in nanoseconds and matches the capture clock.
 * Elsewhere times use std::chrono::steady_clock nanoseconds. A
 * background thread writes the rows every 500 ms and when the process exits
 * normally.
 *
 * scripts/perf/pen-latency/analyze.py consumes the file. The events are:
 * native_pointer (Windows WM_POINTER message; extra = message << 32 | pointer
 * flags), native_wintab, native_mouse, qt_tablet_move, qt_mouse_move,
 * move_compressed, compressed_dispatch, outline_request, stroke_begin,
 * stroke_paint, stroke_job_start (a stroke job starts to run on an updater
 * thread), stroke_job_end (the stroke job returned), update_enqueue (a dirty
 * request of a stroke job reached the update queue; extra = the number of
 * walkers it added, 0 when it was collected into a queued walker),
 * update_hold (a queued walker was not taken although an updater slot was
 * free; extra bit 1 = the level of detail differs, bit 2 = a running merge
 * job intersects its access rect), projection_merge_queued (a walker left the
 * update queue for an updater slot; extra = the number of walkers that were
 * queued), projection_merge_enter (the merge job reached an updater thread,
 * before it takes the exclusive lock), update_deferred (an update was still
 * queued when a scheduler pass ended; extra bit 1 = the updates lock was
 * held, bit 2 = every slot was running, bit 4 = the pass served the strokes
 * queue first, bits 8 and above = the stroke jobs queued),
 * stroke_dab (the stroke
 * job has painted its dab into the paint device), stroke_drawn (the stroke
 * job has finished painting a contact point; x/y = the point in image
 * pixels, extra = the kernel event time in nanoseconds of the input sample
 * the point came from), stroke_dirty_issued (the
 * stroke asks the canvas to redraw; x/y = the newest painted point in image
 * pixels, extra = its event time in ms), projection_merge_start (an update
 * merge job starts to combine the dirty nodes into the projection),
 * projection_merge_end (the merge job returned), canvas_update_signal (the
 * image tells the canvas that the projection changed),
 * projection_update (extra 0 = the frameRenderStartCompressor timer, 1 = the
 * immediate child window canvas, 2 = a paced canvas pickup), projection_pickup (extra 0 = taken at the event loop
 * turn that coalesces the notifications, 1 = taken just before the pacer
 * issues a frame), canvas_projection_upload (x/y = the combined dirty
 * viewport rect, extra = the number of updates uploaded in one call; a paced
 * canvas records one mark per upload), canvas_update_dispatch,
 * canvas_busy_defer, canvas_update_issued, outline_state,
 * canvas_outline_doc,
 * canvas_outline_wdg, canvas_paint_event, canvas_initialize_gl,
 * canvas_resize_gl, canvas_swap_interval (extra = the swap interval of the
 * child window's context), paintgl_begin, paintgl_end and frame_swapped.
 * prediction_policy (extra = the policy reason), prediction_source (extra =
 * the predictor source), prediction_update, prediction_point, prediction_clear
 * and prediction_miss mark the display-only prediction line.
 * prediction_horizon (x = the horizon in milliseconds that the prediction
 * used, extra = 0 for the fixed setting, 1 for a window of measured samples
 * and 2 for a window of estimated samples) marks every prediction.
 * On Windows, the OpenGL canvas adds dwm_estimate (x = the estimated time
 * from the submission of a frame to its display in milliseconds, extra = the
 * number of refreshes added to the vertical blank) for every estimated
 * sample of the prediction horizon.
 * On Wayland,
 * KisWaylandPresentationProbe (libs/ui/opengl) adds present_available,
 * present_clock, present_request, present_feedback and present_discarded.
 * present_sequence (x = the request number, extra = the compositor's
 * presentation sequence number) and present_refresh (x = the request number,
 * extra = the refresh interval in nanoseconds) carry the values of the
 * same reply that present_feedback reports.
 * On Android, KisAndroidInputBridge (libs/ui/canvas) adds
 * android_bridge_installed, android_hover_input (the kernel event time is in
 * extra) and android_hover_device (x = the Android device id, y = the
 * QPointingDevice unique id, extra = its pointer type); android_ink_input
 * carries the kernel event time in extra (MotionEvent.getEventTimeNanos),
 * taken from the record that recordAndroidTouchEventTime stores for the
 * platform touch event, and android_ink_device records the same device
 * identity at a press. android_java_receive is written when the Activity
 * receives a stylus touch event; its own time is that app delivery time, x is
 * the event's history point count and extra is the kernel event time, so the
 * input to input manager interval separates into the platform delivery and the
 * Qt delivery. android_ui_dispatched is written after the Activity returns
 * from dispatchTouchEvent (extra = the same kernel event time), so it bounds
 * the append to Qt's window system event queue from above.
 * android_qt_dequeue is written when the Qt GUI thread hands the queued
 * QTabletEvent to the application (extra = the same kernel event time). The
 * stall intervals of the Android UI thread and the Qt GUI thread are the
 * android_ui_stall_begin/end and android_qt_stall_begin/end pairs; x is the
 * interval in microseconds and only an interval of 4 ms or more is recorded.
 * KisAndroidPresentationProbe (libs/ui/opengl) adds
 * android_present_available, android_present_clock, android_timestamp_support,
 * android_compositor_timing (x = composite interval, y = composite-to-present
 * latency, extra = composite deadline, all in nanoseconds),
 * android_swap_interval (x = requested interval, y = EGL_SWAP_BEHAVIOR,
 * extra = the eglSwapInterval result), android_swap_interval_context,
 * android_frame_rate_request (x = requested Hz, y = 1 when the SurfaceView was
 * found, extra = 1 when setFrameRate was called), android_frame_timeline
 * (x = the chosen timeline index, y = its deadline in nanoseconds, extra =
 * its expected presentation time in nanoseconds), android_egl_surface,
 * android_timestamps_enabled, android_frame_id (x = frame id), android_present
 * (x = frame id, y = EGL display present time in nanoseconds, extra =
 * composition latch time), android_compose_start, android_requested_present,
 * android_render_complete (GPU finish), android_dequeue_ready,
 * android_compose_gpu_finished and android_present_missing (all frame marks
 * carry the frame id in x and the timestamp in y, in nanoseconds).
 * pacer_issue (x = microseconds until the vertical blank it aims at, y = the
 * frame id used for the latch judgement, 0 when none, extra = that frame's
 * latch delay in nanoseconds, 0 when none) marks every paced issue.
 * pacer_skip_unlatched (x = the consecutive hold, y = the issue reason,
 * extra = the latch delay of the frame that showed the backlog) is written
 * when the frame pacer holds a frame because the newest reported latch time
 * came more than half a refresh period after the deadline that frame aimed
 * at. android_vsync (x = the Choreographer frame time, a vertical blank, in
 * nanoseconds) marks every vsync the Android display timing receives.
 * pacer_front_buffer_issue (x = microseconds from the issue to the vertical
 * blank the pacer was aiming at) marks an update issued during the front
 * buffer contact mode without a deadline. android_front_buffer_mode (x = 1
 * for the single buffer and 0 for the back buffer, y = the swap result,
 * extra = the render buffer switch's EGL error), android_front_buffer_swap
 * (x = the swap result, extra = its EGL error) and
 * android_front_buffer_auto_refresh (x = the eglSurfaceAttrib result, extra =
 * its EGL error) record the switches. android_contact_frame (x/y = the newest
 * contact input in the top-level window's device pixels, extra = its kernel
 * event time) marks each contact frame, and android_front_buffer_finish
 * carries the same values with glFinish's return as the mark time.
 *
 * The call-duration marks in andinput3 carry microseconds in x and are written
 * at the end of the call: gl_make_current_time and gl_context_restore_time,
 * gl_done_current_time, surface_make_current_time, surface_done_current_time,
 * canvas_swap_time, canvas_paint_time, canvas_busy_time,
 * projection_upload_time, stroke_job_time, gpu_sync_create_time,
 * gpu_sync_status_time, gpu_sync_wait_time and frame_compose_time. The last
 * one covers QOpenGLWidget's composition through the swap
 * (aboutToCompose to frameSwapped) and the child window's swap only
 * (frameIssued to frameSwapped). paintgl_end carries the paintGL duration in
 * x.
 *
 * The canvas update path records where an update stopped before a paint.
 * outline_state (one per outline request) uses extra bit 1 = the tool supports
 * an outline, bit 2 = a paint op preset exists, bit 4 = the brush outline rect
 * is not empty, bit 8 = the previous outline rect is still set and bit 16 = a
 * color preview rect exists. canvas_outline_doc carries the widget rect after
 * clipping in x/y and extra bit 1 = the document rect was empty.
 * canvas_outline_wdg carries the canvas widget size in x/y and extra bit 1 =
 * the clipped rect is empty, bit 2 = the widget is visible.
 * canvas_update_issued carries the canvas widget size and extra bit 1 = the
 * combined update rect was empty. canvas_paint_event carries the paint event
 * rect and extra bit 1 = the widget is visible, bit 2 = it is minimized,
 * bit 4 = the previous updateRect was still set. canvas_initialize_gl (extra =
 * 1 when a context was current) and canvas_resize_gl (x/y = the GL size) show
 * whether the canvas was recreated or resized during a run.
 * canvas_backend records the created canvas once (x = 1 for the QOpenGLWidget
 * OpenGL canvas, 2 for the OpenGL child window canvas and 3 for the QPainter
 * canvas). canvas_backend_fallback records a switch to the QPainter canvas
 * (extra = 1 when the platform reports no OpenGL support, 2 when OpenGL
 * initialization returned OPENGL_FAILED). opengl_shader_failure records the
 * display shader compilation failure that disables the OpenGL canvas.
 *
 * The renderer choice and its first frame check are recorded because
 * selectSurfaceConfig() runs before the usage logger is initialized, so a
 * measurement launch has no other place for them. l1_renderer_selection
 * carries x = the chosen renderer id, y = the number of candidates and
 * extra bit 1 = the choice was explicit; l1_renderer_skipped carries x = a
 * renderer id skipped by a failure mark; l1_first_frame_check carries x =
 * the checked renderer id and y = 1 when the check passed.
 *
 * The L1 experiments add last_frame_completed_on_gpu (extra = 1 when the
 * previous frame finished on the GPU), qt_update_deferred (Qt's frame
 * compressor deferred a paint), qt_update_deferred_skipped (H6 (frame update
 * throttle) painted despite the previous frame), gpu_wait_begin and
 * gpu_wait_end (H2 (waiting for the display handoff); extra = 1 when the
 * fence completed within the timeout) and l1_h2_state (H2's
 * decision for one paint call: extra bit 1 = the switch is on, bit 2 = the
 * previous frame's fence exists, bit 4 = the fence had already completed,
 * bit 8 = the fence was waited for, bit 16 = update compression deferred the
 * paint). The H2 wait runs before the update-compression early return, so a
 * deferred paint records its decision instead of skipping the wait.
 *
 * The dab queue of the brush records why an update attempt found no
 * completed dab: brush_prepared_missing carries x = the seqNo of the next job
 * to be painted (-1 without one), y = its status (0 New, 1 Running,
 * 2 Completed, -1 without one) and extra = the last completed seqNo * 100000
 * + the number of jobs in the queue. dab_job_add marks a dab appended to the
 * queue before its runner starts (x = its seqNo, y = type: 0 Dab,
 * 1 Postprocess, 2 Copy). dab_job_completed marks a rendering job
 * that returned (x = its seqNo). brush_update_attempt marks an update
 * attempt before it reads the queue: x = the jobs that completed since the
 * previous attempt and extra = the last completed seqNo. brush_update_skip
 * reason 5 marks the frame-pull early return that leaves the update to the
 * pacer.
 *
 * event_loop_blocked marks the GUI thread entering the event dispatcher's
 * wait, and event_loop_woke marks the first awake after that wait with x = the
 * wait in milliseconds. Paired with the input marks they show whether the
 * thread was waiting in the event loop while an injected input was pending.
 *
 * H1 (frames queued ahead) records whether its D3D11 call took effect:
 * l1_h1_egl_context (extra = 1 when Qt exposes the EGL context),
 * l1_h1_client_extensions and l1_h1_display_extensions (extra = bit 1 for
 * EGL_EXT_device_query, bit 2 for EGL_ANGLE_device_d3d),
 * l1_h1_device_query_ext (the display bits, kept for older analyses),
 * l1_h1_entry_points (bit 1 for eglQueryDisplayAttribEXT, bit 2 for
 * eglQueryDeviceAttribEXT), l1_h1_display_attrib (extra = EGLBoolean,
 * x = 1 when a device was returned), l1_h1_device_attrib (extra =
 * EGLBoolean, x = 1 when a D3D11 device was returned), l1_h1_device (extra =
 * 1 when the ANGLE D3D11 device was found), l1_h1_query_interface (extra =
 * HRESULT for IDXGIDevice1), l1_h1_set_max_frame_latency (x = requested
 * latency, extra = HRESULT) and l1_h1_get_max_frame_latency (x = requested
 * latency, extra = read-back latency, -1 when the read failed). The raw client
 * and display extension lists are written once to probe.egl.txt beside the
 * probe log.
 *
 * The context and GPU object markers count driver work per frame:
 * gl_make_current (extra bit 1 = the target context was already current,
 * bit 2 = a canvas context lock, bit 4 = restoring the previous context)
 * and gl_done_current (bit 1 = a doneCurrent call with no previous context).
 * gpu_texture_create/destroy (glGenTextures/glDeleteTextures),
 * gpu_texture_image (glTexImage2D),
 * gpu_buffer_create/destroy (QOpenGLBuffer
 * create/destroy) and gpu_buffer_allocate (QOpenGLBuffer allocate or
 * glBufferData), gpu_fbo_recreate (QOpenGLWidget recreated its framebuffer
 * object), gpu_sync_create/destroy (KisOpenGLSync's glFenceSync/glDeleteSync),
 * color_selector_update and color_selector_paint. The analyzer adds one
 * QOpenGLWidget paint activation per paintgl_begin and one composition
 * activation per canvas_about_to_compose, because those two calls happen
 * inside Qt and cannot be marked from the application.
 *
 * The focus and tool markers separate a pen press that reached the tool from
 * one that was dropped before it (2026-11-11: official Qt Windows builds
 * stopped repainting after the first press in 2 of 8 runs). qt_event records
 * FocusIn (x = 1), FocusOut (2), TabletPress (3), TabletRelease (4),
 * MouseButtonPress (5), MouseButtonRelease (6), Enter (7) and Leave (8);
 * y = the active tool mode (-1 without a tool) and extra bit 1 = the pointer
 * is inside the canvas, bit 2 = mouse events are blocked, bit 4 = the
 * shortcut matcher has seen the pointer enter, bit 8 = all actions are
 * suppressed, bit 16 = a popup widget is registered. A TabletPress records
 * one row when it is seen and, when it survives the popup check, a second
 * row just before the shortcut matcher is called with extra bit 32 set; a
 * press without that second row never reached the matcher. outline_gate
 * records one outline request: x = the view zoom, y = the effective physical
 * zoom, extra bit 1 = the tool
 * supports an outline, bit 2 = the outline is enabled, bit 4 = it is visible,
 * bit 8 = the configured outline style is visible, bit 16 = hover mode,
 * bit 32 = paint mode, bit 64 = the outline is shown while painting,
 * bit 128 = gesture mode. tool_action records a tool action becoming active
 * (extra = 1) or inactive (0); x = the KisTool::ToolAction value and y = 1
 * when a tool was active.
 */
namespace KisLatencyProbe
{
KRITAGLOBAL_EXPORT bool enabled();
/// Returns the nanosecond time of the clock that mark() stamps, so a record
/// that keeps the same kind of time can be compared with the marks.
KRITAGLOBAL_EXPORT qint64 monotonicNowNanos();
/// Records @p event, which must be a string literal or otherwise outlive the process.
KRITAGLOBAL_EXPORT void mark(const char *event, double x = 0.0, double y = 0.0, qint64 extra = 0);
/// Records @p event at the current time shifted by @p offsetNanos, which places
/// the start of an interval that has already ended. The negative offset moves
/// the row before rows that were recorded earlier.
KRITAGLOBAL_EXPORT void markAt(const char *event, qint64 offsetNanos, double x = 0.0, double y = 0.0,
                               qint64 extra = 0);
/// Records @p event with the elapsed microseconds in x when it goes out of
/// scope. The row is written at the end of the interval, so a reader takes the
/// start as the row time minus x. Nothing is recorded when the probe is off.
class KRITAGLOBAL_EXPORT ScopedInterval
{
public:
    explicit ScopedInterval(const char *event);
    ~ScopedInterval();
    ScopedInterval(const ScopedInterval &) = delete;
    ScopedInterval &operator=(const ScopedInterval &) = delete;

private:
    const char *m_event;
    QElapsedTimer m_timer;
};

/// Records Windows pointer, Wintab and mouse messages when the probe is enabled.
KRITAGLOBAL_EXPORT void installNativeFilter(QCoreApplication *app);
/// Stores the nanosecond event time of an Android platform touch event for the
/// ink mark. The input manager looks it up with takeAndroidTouchEventTimeNanos
/// using QTabletEvent::timestamp() (milliseconds). The queue is plain code so
/// its millisecond matching runs in the host contract test.
KRITAGLOBAL_EXPORT void recordAndroidTouchEventTime(qint64 timestampMs, qint64 eventTimeNanos);
/// Returns the stored event time for @p timestampMs and removes the record.
/// Returns 0 when the probe is off or no record matches.
KRITAGLOBAL_EXPORT qint64 takeAndroidTouchEventTimeNanos(qint64 timestampMs);
/// Returns the stored event time for @p timestampMs without removing it, so a
/// mark that only observes the event keeps the record for the ink mark.
KRITAGLOBAL_EXPORT qint64 peekAndroidTouchEventTimeNanos(qint64 timestampMs);
/// The newest contact ink input that the input manager marked: the position in
/// the canvas widget's coordinates and the kernel event time.
struct AndroidInkContactInput {
    double x = 0.0;
    double y = 0.0;
    qint64 kernelTimeNanos = 0;
};
/// Stores the newest contact ink input for the Android frame probes. It runs
/// on the GUI thread, before the frame that shows the input is painted.
KRITAGLOBAL_EXPORT void recordAndroidInkContactInput(const AndroidInkContactInput &input);
/// Returns the newest contact ink input. Returns false when no contact input
/// has arrived.
KRITAGLOBAL_EXPORT bool lastAndroidInkContactInput(AndroidInkContactInput *input);
/// On Android, installs the probe's Qt GUI thread event filter, which marks the
/// dequeue of a tablet event, and the 1 ms tick that records a stall of that
/// thread. Does nothing when the probe is off or on another platform.
KRITAGLOBAL_EXPORT void installAndroidInputProbe();
/// Records @p gapNanos since the last tick of the Android UI thread (@p
/// uiThread true) or of the Qt GUI thread as a stall pair. Does nothing when
/// the gap is shorter than 4 ms or the probe is off.
KRITAGLOBAL_EXPORT void recordAndroidStall(bool uiThread, qint64 gapNanos);
}

#endif
