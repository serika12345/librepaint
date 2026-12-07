/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisAndroidPresentationProbe.h"

#ifdef Q_OS_ANDROID

#include <KisLatencyProbe.h>

#include <QCoreApplication>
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
        m_pending.append(Pending{completed, 0});
        startPolling();
        return completed;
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

        KisLatencyProbe::mark("android_present_available", 1, 0, 1);
        // EGL_ANDROID_get_frame_timestamps reports CLOCK_MONOTONIC.
        KisLatencyProbe::mark("android_present_clock", 0, 0, CLOCK_MONOTONIC);
        m_enabled = true;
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
            const EGLint names[] = {
                EGL_DISPLAY_PRESENT_TIME_ANDROID,
                EGL_COMPOSITION_LATCH_TIME_ANDROID,
                EGL_FIRST_COMPOSITION_START_TIME_ANDROID,
            };
            EGLnsecsANDROID values[3] = {0, 0, 0};
            const EGLBoolean ok = m_getFrameTimestamps(m_display, m_surface, pending.frameId,
                                                       3, names, values);
            if (ok == EGL_TRUE && values[0] != EGL_TIMESTAMP_PENDING_ANDROID
                && values[0] != EGL_TIMESTAMP_INVALID_ANDROID) {
                KisLatencyProbe::mark("android_present", double(pending.frameId),
                                      double(values[0]), qint64(values[1]));
                if (values[2] != EGL_TIMESTAMP_PENDING_ANDROID
                    && values[2] != EGL_TIMESTAMP_INVALID_ANDROID) {
                    KisLatencyProbe::mark("android_compose_start", double(pending.frameId),
                                          double(values[2]));
                }
                m_pending.removeAt(index);
                continue;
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

    bool m_requested = false;
    bool m_enabled = false;
    EGLDisplay m_display = EGL_NO_DISPLAY;
    EGLSurface m_surface = EGL_NO_SURFACE;
    PFNEGLGETNEXTFRAMEIDANDROIDPROC m_getNextFrameId = nullptr;
    PFNEGLGETFRAMETIMESTAMPSANDROIDPROC m_getFrameTimestamps = nullptr;
    QTimer *m_timer = nullptr;
    quint64 m_reserved = 0;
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
} // namespace KisAndroidPresentationProbe

#endif // Q_OS_ANDROID
