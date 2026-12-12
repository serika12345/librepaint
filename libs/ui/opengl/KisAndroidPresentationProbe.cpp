/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisAndroidPresentationProbe.h"

#ifdef Q_OS_ANDROID

#include "KisL1Switches.h"
#include <KisLatencyProbe.h>

#include <QCoreApplication>
#include <QJniEnvironment>
#include <QJniObject>
#include <QList>
#include <QTimer>

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <chrono>
#include <cstring>
#include <ctime>

namespace
{
constexpr int PollIntervalMs = 2;
// A frame that has no valid present time after this delay is reported as
// missing. The compositor publishes the timestamps at the next vsync.
constexpr qint64 MissingAfterMs = 500;

// The frame timestamps this probe records for every swapped frame. The first
// three were measured before the swap-to-latch investigation; the others
// separate the GPU finish (rendering complete), the queue time (requested
// present) and the buffer handoff (dequeue ready) inside swap -> latch.
constexpr int TimestampCount = 7;
const EGLint TimestampNames[TimestampCount] = {
    EGL_DISPLAY_PRESENT_TIME_ANDROID,
    EGL_COMPOSITION_LATCH_TIME_ANDROID,
    EGL_FIRST_COMPOSITION_START_TIME_ANDROID,
    EGL_REQUESTED_PRESENT_TIME_ANDROID,
    EGL_RENDERING_COMPLETE_TIME_ANDROID,
    EGL_DEQUEUE_READY_TIME_ANDROID,
    EGL_FIRST_COMPOSITION_GPU_FINISHED_TIME_ANDROID,
};

bool hasTimestamp(EGLnsecsANDROID value)
{
    return value != EGL_TIMESTAMP_PENDING_ANDROID
        && value != EGL_TIMESTAMP_INVALID_ANDROID
        && value > 0;
}

// The top-level surface of the Qt Activity is the SurfaceView that Qt created
// for the window. The frame rate vote and the buffer count belong to that
// view, while the canvas itself renders into a framebuffer object.
bool isSurfaceView(const QJniObject &view)
{
    QJniEnvironment environment;
    jclass surfaceViewClass = environment.findClass("android/view/SurfaceView");
    if (!surfaceViewClass) return false;
    // QJniEnvironment::findClass returns a reference that Qt keeps for the
    // class cache, so it must not be released as a local reference here.
    return environment.jniEnv()->IsInstanceOf(view.object(), surfaceViewClass) == JNI_TRUE;
}

QJniObject findSurfaceView(const QJniObject &view)
{
    if (!view.isValid()) return QJniObject();
    if (isSurfaceView(view)) return view;

    const jint count = view.callMethod<jint>("getChildCount");
    for (jint index = 0; index < count; ++index) {
        QJniObject child = view.callObjectMethod(
            "getChildAt", "(I)Landroid/view/View;", index);
        QJniObject found = findSurfaceView(child);
        if (found.isValid()) return found;
    }
    return QJniObject();
}

class Probe
{
public:
    Probe()
    {
        m_requested = KisLatencyProbe::enabled();
    }

    void aboutToCompose()
    {
        if (!m_requested || !m_enabled) return;
        // A rotation or a resize can replace the platform EGL surface. The
        // timestamps of the old surface do not describe frames of the new one,
        // so restart the probe: the next swap finds and enables the new
        // surface, and the frame after it is measured again.
        const EGLSurface currentSurface = eglGetCurrentSurface(EGL_DRAW);
        if (currentSurface != EGL_NO_SURFACE && currentSurface != m_surface) {
            m_surface = EGL_NO_SURFACE;
            m_enabled = false;
            m_pending.clear();
            m_reserved = 0;
            return;
        }
        // The id must be requested before the swap of the frame that is being
        // composed. The window surface was cached by the previous swap.
        m_reserved = reserve();
    }

    quint64 frameSwapped()
    {
        if (!m_requested) return 0;
        if (!m_enabled) {
            // The window surface is current after the composition, not
            // before it, so the first frame is used to find it.
            initialize();
            return 0;
        }

        const quint64 completed = m_reserved;
        m_reserved = 0;
        if (completed == 0) return 0;
        m_lastSwappedId = completed;
        m_pending.append(Pending{completed, 0});
        startPolling();
        return completed;
    }

    quint64 reservedFrameId()
    {
        return m_reserved;
    }

    int pendingFrameCount() const
    {
        return m_pending.size();
    }

    bool latestLatchTime(KisAndroidPresentationProbe::LatchTime *sample)
    {
        if (m_lastLatchFrameId == 0) return false;
        sample->frameId = m_lastLatchFrameId;
        sample->latchNs = m_lastLatchNs;
        return true;
    }

    bool latestRenderComplete(KisAndroidPresentationProbe::RenderComplete *sample)
    {
        if (m_lastRenderCompleteFrameId == 0) return false;
        sample->frameId = m_lastRenderCompleteFrameId;
        sample->renderCompleteNs = m_lastRenderCompleteNs;
        return true;
    }

    KisAndroidPresentationProbe::LatchState lastSwapLatchState()
    {
        using KisAndroidPresentationProbe::LatchState;
        if (!m_requested || !m_enabled || m_lastSwappedId == 0) {
            return LatchState::Unknown;
        }
        const EGLint name = EGL_COMPOSITION_LATCH_TIME_ANDROID;
        EGLnsecsANDROID latch = EGL_TIMESTAMP_PENDING_ANDROID;
        if (m_getFrameTimestamps(m_display, m_surface, m_lastSwappedId, 1,
                                 &name, &latch) != EGL_TRUE) {
            return LatchState::Unknown;
        }
        if (latch == EGL_TIMESTAMP_PENDING_ANDROID) return LatchState::Pending;
        return hasTimestamp(latch) ? LatchState::Latched : LatchState::Unknown;
    }

private:
    void initialize()
    {
        m_display = eglGetCurrentDisplay();
        m_surface = eglGetCurrentSurface(EGL_DRAW);
        if (m_display == EGL_NO_DISPLAY || m_surface == EGL_NO_SURFACE) {
            KisLatencyProbe::mark("android_present_available", 0, 0, 0);
            m_requested = false;
            return;
        }

        const char *extensions = eglQueryString(m_display, EGL_EXTENSIONS);
        if (!extensions || !std::strstr(extensions, "EGL_ANDROID_get_frame_timestamps")) {
            KisLatencyProbe::mark("android_present_available", 0, 0, 0);
            m_requested = false;
            return;
        }

        m_getNextFrameId = reinterpret_cast<PFNEGLGETNEXTFRAMEIDANDROIDPROC>(
            eglGetProcAddress("eglGetNextFrameIdANDROID"));
        m_getFrameTimestamps = reinterpret_cast<PFNEGLGETFRAMETIMESTAMPSANDROIDPROC>(
            eglGetProcAddress("eglGetFrameTimestampsANDROID"));
        m_getTimestampSupported = reinterpret_cast<PFNEGLGETFRAMETIMESTAMPSUPPORTEDANDROIDPROC>(
            eglGetProcAddress("eglGetFrameTimestampSupportedANDROID"));
        m_getCompositorTiming = reinterpret_cast<PFNEGLGETCOMPOSITORTIMINGANDROIDPROC>(
            eglGetProcAddress("eglGetCompositorTimingANDROID"));
        if (!m_getNextFrameId || !m_getFrameTimestamps) {
            KisLatencyProbe::mark("android_present_available", 0, 0, 0);
            m_requested = false;
            return;
        }

        EGLint width = 0;
        EGLint height = 0;
        eglQuerySurface(m_display, m_surface, EGL_WIDTH, &width);
        eglQuerySurface(m_display, m_surface, EGL_HEIGHT, &height);
        KisLatencyProbe::mark("android_egl_surface", width, height, 0);

        // The timestamps are only recorded after they are enabled on the
        // surface (EGL_ANDROID_get_frame_timestamps).
        const EGLBoolean timestampsEnabled =
            eglSurfaceAttrib(m_display, m_surface, EGL_TIMESTAMPS_ANDROID, EGL_TRUE);
        KisLatencyProbe::mark("android_timestamps_enabled", 0, 0,
                              timestampsEnabled == EGL_TRUE ? 1 : 0);

        // Which of the timestamps this surface actually reports. Bit 1 is the
        // display present time, bit 2 the composition latch, bit 4 the first
        // composition start, bit 8 the requested present, bit 16 the rendering
        // complete (GPU finish), bit 32 the dequeue ready and bit 64 the first
        // composition GPU finish.
        qint64 supported = 0;
        if (m_getTimestampSupported) {
            for (int index = 0; index < TimestampCount; ++index) {
                if (m_getTimestampSupported(m_display, m_surface, TimestampNames[index]) == EGL_TRUE) {
                    supported |= qint64(1) << index;
                }
            }
        }
        KisLatencyProbe::mark("android_timestamp_support", 0, 0, supported);

        if (!m_settingsRecorded) {
            m_settingsRecorded = true;
            recordCompositorTiming();
            recordSwapInterval();
            recordFrameRate();
        }

        KisLatencyProbe::mark("android_present_available", 1, 0, 1);
        // EGL_ANDROID_get_frame_timestamps reports CLOCK_MONOTONIC.
        KisLatencyProbe::mark("android_present_clock", 0, 0, CLOCK_MONOTONIC);
        m_enabled = true;
    }

    void recordCompositorTiming()
    {
        if (!m_getCompositorTiming) return;
        const EGLint names[] = {
            EGL_COMPOSITE_DEADLINE_ANDROID,
            EGL_COMPOSITE_INTERVAL_ANDROID,
            EGL_COMPOSITE_TO_PRESENT_LATENCY_ANDROID,
        };
        EGLnsecsANDROID values[3] = {0, 0, 0};
        const EGLBoolean ok = m_getCompositorTiming(m_display, m_surface, 3, names, values);
        // The deadline is relative to the query, the interval and the
        // composite-to-present latency are durations. extra holds the deadline.
        KisLatencyProbe::mark("android_compositor_timing", double(values[1]), double(values[2]),
                              ok == EGL_TRUE ? qint64(values[0]) : -1);
    }

    void recordSwapInterval()
    {
        const int requested = KisL1Switches::androidSwapInterval();
        EGLint behavior = -1;
        eglQuerySurface(m_display, m_surface, EGL_SWAP_BEHAVIOR, &behavior);
        EGLBoolean result = EGL_FALSE;
        if (requested >= 0) {
            // The current context is the one that swaps this window surface.
            result = eglSwapInterval(m_display, requested);
        }
        // x = the requested interval (-1 when unset), y = EGL_SWAP_BEHAVIOR of
        // the surface, extra = the eglSwapInterval result (0 when not called).
        KisLatencyProbe::mark("android_swap_interval", requested, behavior,
                              requested >= 0 ? qint64(result) : -1);

        // The context query is not part of EGL 1.5. Log its result and error
        // when the driver happens to expose EGL_SWAP_INTERVAL_EXT here.
        EGLContext context = eglGetCurrentContext();
        EGLint interval = -1;
        const EGLBoolean queried = eglQueryContext(m_display, context, EGL_SWAP_INTERVAL_EXT, &interval);
        KisLatencyProbe::mark("android_swap_interval_context", interval,
                              queried == EGL_TRUE ? 1 : 0, eglGetError());
    }

    void recordFrameRate()
    {
        const int rate = KisL1Switches::androidFrameRate();
        if (rate <= 0) return;

        // SurfaceView.setFrameRate(float, int) with
        // FRAME_RATE_COMPATIBILITY_FIXED_SOURCE = 1. The call is made through
        // JNI so the probe keeps working when the class changes without this
        // experiment.
        const QJniObject activity = QJniObject::callStaticObjectMethod(
            "org/qtproject/qt/android/QtNative", "activity",
            "()Landroid/app/Activity;");
        const QJniObject window = activity.callObjectMethod(
            "getWindow", "()Landroid/view/Window;");
        const QJniObject decor = window.callObjectMethod(
            "getDecorView", "()Landroid/view/View;");
        const QJniObject view = findSurfaceView(decor);

        bool called = false;
        if (view.isValid()) {
            view.callMethod<void>("setFrameRate", "(FI)V", float(rate), 1);
            QJniEnvironment environment;
            environment.checkAndClearExceptions();
            called = true;
        }
        // x = the requested rate, y = 1 when the SurfaceView was found,
        // extra = 1 when setFrameRate was called.
        KisLatencyProbe::mark("android_frame_rate_request", rate, view.isValid() ? 1 : 0,
                              called ? 1 : 0);
    }

    struct Pending {
        quint64 frameId;
        qint64 firstSeenMs;
    };

    quint64 reserve()
    {
        EGLuint64KHR id = 0;
        if (m_getNextFrameId(m_display, m_surface, &id) != EGL_TRUE) return 0;
        return quint64(id);
    }

    void startPolling()
    {
        if (m_timer) {
            if (!m_timer->isActive()) m_timer->start();
            return;
        }
        m_timer = new QTimer(qApp);
        m_timer->setInterval(PollIntervalMs);
        QObject::connect(m_timer, &QTimer::timeout, qApp, [this] { poll(); });
        m_timer->start();
    }

    void poll()
    {
        const qint64 now = qint64(std::chrono::duration_cast<std::chrono::milliseconds>(
                                      std::chrono::steady_clock::now().time_since_epoch()).count());
        for (int index = 0; index < m_pending.size();) {
            Pending &pending = m_pending[index];
            EGLnsecsANDROID values[TimestampCount] = {};
            const EGLBoolean ok = m_getFrameTimestamps(m_display, m_surface, pending.frameId,
                                                        TimestampCount, TimestampNames, values);
            if (ok == EGL_TRUE) {
                // The latch time can arrive before the display present time.
                // Keep it as soon as it is reported so the pacer judges the
                // newest latched frame instead of waiting another refresh for
                // the present time.
                if (hasTimestamp(values[1])) {
                    m_lastLatchFrameId = pending.frameId;
                    m_lastLatchNs = qint64(values[1]);
                }
                // The GPU completion can arrive before the display present
                // time as well; keep it for the paint budget as soon as it is
                // reported.
                if (hasTimestamp(values[4])) {
                    m_lastRenderCompleteFrameId = pending.frameId;
                    m_lastRenderCompleteNs = qint64(values[4]);
                }
                if (hasTimestamp(values[0])) {
                    recordFrame(pending.frameId, values);
                    m_pending.removeAt(index);
                    continue;
                }
            }

            if (pending.firstSeenMs == 0) pending.firstSeenMs = now;
            if (now - pending.firstSeenMs >= MissingAfterMs) {
                KisLatencyProbe::mark("android_present_missing", double(pending.frameId));
                m_pending.removeAt(index);
                continue;
            }
            ++index;
        }
        if (m_pending.isEmpty() && m_timer) m_timer->stop();
    }

    void recordFrame(quint64 frameId, const EGLnsecsANDROID *values)
    {
        const EGLnsecsANDROID present = values[0];
        const EGLnsecsANDROID latch = values[1];
        const EGLnsecsANDROID composeStart = values[2];
        const EGLnsecsANDROID requestedPresent = values[3];
        const EGLnsecsANDROID renderComplete = values[4];
        const EGLnsecsANDROID dequeueReady = values[5];
        const EGLnsecsANDROID composeGpuFinished = values[6];

        KisLatencyProbe::mark("android_present", double(frameId), double(present),
                              hasTimestamp(latch) ? qint64(latch) : 0);
        if (hasTimestamp(composeStart)) {
            KisLatencyProbe::mark("android_compose_start", double(frameId), double(composeStart));
        }
        if (hasTimestamp(requestedPresent)) {
            KisLatencyProbe::mark("android_requested_present", double(frameId), double(requestedPresent));
        }
        if (hasTimestamp(renderComplete)) {
            KisLatencyProbe::mark("android_render_complete", double(frameId), double(renderComplete));
        }
        if (hasTimestamp(dequeueReady)) {
            KisLatencyProbe::mark("android_dequeue_ready", double(frameId), double(dequeueReady));
        }
        if (hasTimestamp(composeGpuFinished)) {
            KisLatencyProbe::mark("android_compose_gpu_finished", double(frameId), double(composeGpuFinished));
        }
    }

    bool m_requested = false;
    bool m_enabled = false;
    bool m_settingsRecorded = false;
    EGLDisplay m_display = EGL_NO_DISPLAY;
    EGLSurface m_surface = EGL_NO_SURFACE;
    PFNEGLGETNEXTFRAMEIDANDROIDPROC m_getNextFrameId = nullptr;
    PFNEGLGETFRAMETIMESTAMPSANDROIDPROC m_getFrameTimestamps = nullptr;
    PFNEGLGETFRAMETIMESTAMPSUPPORTEDANDROIDPROC m_getTimestampSupported = nullptr;
    PFNEGLGETCOMPOSITORTIMINGANDROIDPROC m_getCompositorTiming = nullptr;
    QTimer *m_timer = nullptr;
    quint64 m_reserved = 0;
    /// The frame id that frameSwapped() reported last.
    quint64 m_lastSwappedId = 0;
    /// The newest frame whose composition latch time has arrived.
    quint64 m_lastLatchFrameId = 0;
    qint64 m_lastLatchNs = 0;
    /// The newest frame whose rendering complete time has arrived.
    quint64 m_lastRenderCompleteFrameId = 0;
    qint64 m_lastRenderCompleteNs = 0;
    QList<Pending> m_pending;
};

Probe &probe()
{
    static Probe instance;
    return instance;
}
} // namespace

namespace KisAndroidPresentationProbe
{
void aboutToCompose()
{
    probe().aboutToCompose();
}

quint64 frameSwapped()
{
    return probe().frameSwapped();
}

int pendingFrameCount()
{
    return probe().pendingFrameCount();
}

KisAndroidPresentationProbe::LatchState lastSwapLatchState()
{
    return probe().lastSwapLatchState();
}

quint64 reservedFrameId()
{
    return probe().reservedFrameId();
}

bool latestLatchTime(LatchTime *sample)
{
    return probe().latestLatchTime(sample);
}

bool latestRenderComplete(RenderComplete *sample)
{
    return probe().latestRenderComplete(sample);
}
} // namespace KisAndroidPresentationProbe

#endif // Q_OS_ANDROID
