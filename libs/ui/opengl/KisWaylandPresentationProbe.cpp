/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "KisWaylandPresentationProbe.h"

#include <KisL1Switches.h>
#include <KisLatencyProbe.h>

#include <canvas/KisPresentationTiming.h>

#include <QGuiApplication>
#include <QObject>
#include <QWindow>
#include <qpa/qplatformnativeinterface.h>

#include <cstdint>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <utility>

#include <poll.h>
#include <wayland-client.h>

#include "wayland-presentation-time-client-protocol.h"

namespace
{
// The initial lead from the wlpace1 record: the smallest commit lead that
// reached its target vertical blank was 5.44 ms, and every commit less than
// 5 ms before it was shown one refresh later.
constexpr qint64 initialWaylandLeadNs = 6'000'000;

// The listener data of one feedback object: the timing of the surface, the
// request number the latency log uses to pair request and reply, and the
// vertical blank the committed frame was meant for.
struct FeedbackRequest {
    quint64 number;
    std::shared_ptr<KisPresentationTiming> timing;
    qint64 targetVBlankNs;
};

class Feedback
{
public:
    static Feedback &instance()
    {
        static Feedback feedback;
        return feedback;
    }

    bool active() const { return m_presentation; }

    std::shared_ptr<KisPresentationTiming> clockTiming() const { return m_clockTiming; }

    /// The timing of the surface that window currently commits to, or null
    /// while that surface does not exist.
    std::shared_ptr<KisPresentationTiming> timingForWindow(QWindow *window)
    {
        wl_surface *surface = surfaceForWindow(window);
        return surface ? timingForSurface(surface) : nullptr;
    }

    void request(QWindow *window)
    {
        dispatch();
        wl_surface *surface = surfaceForWindow(window);
        if (!surface) return;
        std::shared_ptr<KisPresentationTiming> timing = timingForSurface(surface);
        watchWindow(window, surface);
        auto *request = new FeedbackRequest{++m_requests, timing, timing->pendingTargetNs()};
        // The feedback object is created on m_queue (the queue of m_presentation),
        // so Qt's own event dispatch never runs these listeners.
        struct wp_presentation_feedback *feedback = wp_presentation_feedback(m_presentation, surface);
        wp_presentation_feedback_add_listener(feedback, &s_feedbackListener, request);
        KisLatencyProbe::mark("present_request", double(request->number));
    }

    /// Take the presentation events the compositor has already sent without
    /// blocking the GUI thread.
    void dispatch()
    {
        if (!m_display || !m_queue) return;
        wl_display_dispatch_queue_pending(m_display, m_queue);
        if (wl_display_prepare_read_queue(m_display, m_queue) != 0) return;
        wl_display_flush(m_display);
        pollfd fd = {wl_display_get_fd(m_display), POLLIN, 0};
        if (::poll(&fd, 1, 0) > 0 && (fd.revents & POLLIN)) {
            wl_display_read_events(m_display);
            wl_display_dispatch_queue_pending(m_display, m_queue);
        } else {
            wl_display_cancel_read(m_display);
        }
    }

private:
    Feedback()
        : m_clockTiming(std::make_shared<KisPresentationTiming>())
    {
        // The timing runs the pacer even when the latency log is off; the log
        // alone still needs the probe when frame pacing is switched off.
        if (QGuiApplication::platformName() != QLatin1String("wayland")) return;
        if (!KisLatencyProbe::enabled() && KisL1Switches::framePacing() == 0) return;
        auto *app = qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>();
        if (!app || !app->display()) return;
        m_display = app->display();
        m_queue = wl_display_create_queue(m_display);
        auto *wrapper = static_cast<wl_display *>(wl_proxy_create_wrapper(m_display));
        wl_proxy_set_queue(reinterpret_cast<wl_proxy *>(wrapper), m_queue);
        wl_registry *registry = wl_display_get_registry(wrapper);
        wl_proxy_wrapper_destroy(wrapper);
        wl_registry_add_listener(registry, &s_registryListener, this);
        wl_display_roundtrip_queue(m_display, m_queue);
        if (m_presentation) {
            wp_presentation_add_listener(m_presentation, &s_presentationListener, this);
            wl_display_roundtrip_queue(m_display, m_queue);
        }
        wl_registry_destroy(registry);
        KisLatencyProbe::mark("present_available", m_presentation ? 1 : 0);
    }

    static wl_surface *surfaceForWindow(QWindow *window)
    {
        if (!window) return nullptr;
        return static_cast<wl_surface *>(
            QGuiApplication::platformNativeInterface()->nativeResourceForWindow("surface", window));
    }

    std::shared_ptr<KisPresentationTiming> timingForSurface(wl_surface *surface)
    {
        auto it = m_timings.find(surface);
        if (it != m_timings.end()) return it->second;
        auto timing = std::make_shared<KisPresentationTiming>(KisPresentationTiming::NowFunction(),
                                                              initialWaylandLeadNs);
        if (m_clockId >= 0) timing->setClockId(m_clockId);
        m_timings.emplace(surface, timing);
        return timing;
    }

    void watchWindow(QWindow *window, wl_surface *surface)
    {
        auto it = m_windows.find(window);
        if (it != m_windows.end()) {
            if (it->second != surface) m_timings.erase(it->second);
            it->second = surface;
            return;
        }
        m_windows.emplace(window, surface);
        // Pending feedback objects belong to the surface. A closed canvas
        // window takes its surface away, so release what is left there.
        QObject::connect(window, &QObject::destroyed, qGuiApp, [this, window] {
            forgetWindow(window);
        });
    }

    void forgetWindow(QWindow *window)
    {
        auto it = m_windows.find(window);
        if (it == m_windows.end()) return;
        m_timings.erase(it->second);
        m_windows.erase(it);
        if (m_windows.empty()) dispatch();
    }

    static void global(void *data, wl_registry *registry, uint32_t name, const char *interface, uint32_t)
    {
        if (std::strcmp(interface, wp_presentation_interface.name) == 0) {
            static_cast<Feedback *>(data)->m_presentation =
                static_cast<wp_presentation *>(wl_registry_bind(registry, name, &wp_presentation_interface, 1));
        }
    }
    static void globalRemove(void *, wl_registry *, uint32_t) {}
    static void clockId(void *data, wp_presentation *, uint32_t clock)
    {
        auto *feedback = static_cast<Feedback *>(data);
        feedback->m_clockId = int(clock);
        feedback->m_clockTiming->setClockId(feedback->m_clockId);
        for (auto &entry : feedback->m_timings) entry.second->setClockId(feedback->m_clockId);
        KisLatencyProbe::mark("present_clock", 0, 0, qint64(clock));
    }
    static void syncOutput(void *, struct wp_presentation_feedback *, wl_output *) {}
    static void presented(void *data, struct wp_presentation_feedback *feedback, uint32_t secHi, uint32_t secLo,
                          uint32_t nsec, uint32_t refresh, uint32_t, uint32_t, uint32_t flags)
    {
        std::unique_ptr<FeedbackRequest> request(static_cast<FeedbackRequest *>(data));
        const qint64 time = qint64((quint64(secHi) << 32) | secLo) * 1000000000 + nsec;
        const bool vsync = flags & WP_PRESENTATION_FEEDBACK_KIND_VSYNC;
        request->timing->presented(time, qint64(refresh), vsync, request->targetVBlankNs);
        KisLatencyProbe::mark("present_feedback", double(request->number), flags, time);
        wp_presentation_feedback_destroy(feedback);
    }
    static void discarded(void *data, struct wp_presentation_feedback *feedback)
    {
        std::unique_ptr<FeedbackRequest> request(static_cast<FeedbackRequest *>(data));
        request->timing->discarded();
        KisLatencyProbe::mark("present_discarded", double(request->number));
        wp_presentation_feedback_destroy(feedback);
    }

    static constexpr wl_registry_listener s_registryListener = {global, globalRemove};
    static constexpr wp_presentation_listener s_presentationListener = {clockId};
    static constexpr wp_presentation_feedback_listener s_feedbackListener = {syncOutput, presented, discarded};

    std::shared_ptr<KisPresentationTiming> m_clockTiming;
    std::unordered_map<wl_surface *, std::shared_ptr<KisPresentationTiming>> m_timings;
    std::unordered_map<QWindow *, wl_surface *> m_windows;
    wl_display *m_display = nullptr;
    wl_event_queue *m_queue = nullptr;
    wp_presentation *m_presentation = nullptr;
    int m_clockId = -1;
    quint64 m_requests = 0;
};

class WaylandDisplayTiming : public KisDisplayTiming
{
public:
    WaylandDisplayTiming(std::shared_ptr<KisPresentationTiming> clock,
                         std::function<QWindow *()> window)
        : m_clock(std::move(clock))
        , m_window(std::move(window))
    {
    }

    qint64 nowNs() const override { return m_clock->nowNs(); }

    bool vblank(qint64 *vblankNs, qint64 *periodNs) const override
    {
        // Refresh the grid with the latest presented event before the pacer
        // chooses its target.
        Feedback::instance().dispatch();
        std::shared_ptr<KisPresentationTiming> timing = surfaceTiming();
        return timing && timing->vblank(vblankNs, periodNs);
    }

    qint64 compositorLeadNs() const override
    {
        std::shared_ptr<KisPresentationTiming> timing = surfaceTiming();
        return timing ? timing->compositorLeadNs() : 0;
    }

    void frameIssued(qint64 targetVBlankNs) override
    {
        std::shared_ptr<KisPresentationTiming> timing = surfaceTiming();
        if (timing) timing->setPendingTargetNs(targetVBlankNs);
    }

private:
    std::shared_ptr<KisPresentationTiming> surfaceTiming() const
    {
        return Feedback::instance().timingForWindow(m_window ? m_window() : nullptr);
    }

    std::shared_ptr<KisPresentationTiming> m_clock;
    std::function<QWindow *()> m_window;
};
} // namespace

namespace KisWaylandPresentationProbe
{
std::unique_ptr<KisDisplayTiming> createDisplayTiming(std::function<QWindow *()> window)
{
    Feedback &feedback = Feedback::instance();
    if (!feedback.active()) return nullptr;
    return std::make_unique<WaylandDisplayTiming>(feedback.clockTiming(), std::move(window));
}

void requestFeedback(QWindow *window)
{
    if (!window) return;
    Feedback &feedback = Feedback::instance();
    if (!feedback.active()) return;
    feedback.request(window);
}
} // namespace
