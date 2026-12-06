/*
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "KisWaylandPresentationProbe.h"

#include <KisL1Switches.h>
#include <KisLatencyProbe.h>

#include <canvas/KisPresentationTiming.h>

#include <QGuiApplication>
#include <QWindow>
#include <qpa/qplatformnativeinterface.h>

#include <cstdint>
#include <cstring>
#include <memory>
#include <utility>

#include <wayland-client.h>

#include "wayland-presentation-time-client-protocol.h"

namespace
{
class WaylandDisplayTiming : public KisDisplayTiming
{
public:
    explicit WaylandDisplayTiming(std::shared_ptr<KisPresentationTiming> timing)
        : m_timing(std::move(timing))
    {
    }

    qint64 nowNs() const override { return m_timing->nowNs(); }
    bool vblank(qint64 *vblankNs, qint64 *periodNs) const override
    {
        return m_timing->vblank(vblankNs, periodNs);
    }

private:
    std::shared_ptr<KisPresentationTiming> m_timing;
};

// The listener data of one feedback object: the probe that owns the timing
// and the request number the latency log uses to pair request and reply.
struct FeedbackRequest {
    class Feedback *owner;
    quint64 number;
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

    std::shared_ptr<KisPresentationTiming> timing() const { return m_timing; }

    void request(QWindow *window)
    {
        dispatch();
        auto *surface = static_cast<wl_surface *>(
            QGuiApplication::platformNativeInterface()->nativeResourceForWindow("surface", window));
        if (!surface) return;
        auto *request = new FeedbackRequest{this, ++m_requests};
        // The feedback object is created on m_queue (the queue of m_presentation),
        // so Qt's own event dispatch never runs these listeners.
        struct wp_presentation_feedback *feedback = wp_presentation_feedback(m_presentation, surface);
        wp_presentation_feedback_add_listener(feedback, &s_feedbackListener, request);
        KisLatencyProbe::mark("present_request", double(request->number));
    }

private:
    Feedback()
        : m_timing(std::make_shared<KisPresentationTiming>())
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

    void dispatch() { wl_display_dispatch_queue_pending(m_display, m_queue); }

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
        static_cast<Feedback *>(data)->m_timing->setClockId(int(clock));
        KisLatencyProbe::mark("present_clock", 0, 0, qint64(clock));
    }
    static void syncOutput(void *, struct wp_presentation_feedback *, wl_output *) {}
    static void presented(void *data, struct wp_presentation_feedback *feedback, uint32_t secHi, uint32_t secLo,
                          uint32_t nsec, uint32_t refresh, uint32_t, uint32_t, uint32_t flags)
    {
        std::unique_ptr<FeedbackRequest> request(static_cast<FeedbackRequest *>(data));
        const qint64 time = qint64((quint64(secHi) << 32) | secLo) * 1000000000 + nsec;
        request->owner->m_timing->presented(time, qint64(refresh));
        KisLatencyProbe::mark("present_feedback", double(request->number), flags, time);
        wp_presentation_feedback_destroy(feedback);
    }
    static void discarded(void *data, struct wp_presentation_feedback *feedback)
    {
        std::unique_ptr<FeedbackRequest> request(static_cast<FeedbackRequest *>(data));
        request->owner->m_timing->discarded();
        KisLatencyProbe::mark("present_discarded", double(request->number));
        wp_presentation_feedback_destroy(feedback);
    }

    static constexpr wl_registry_listener s_registryListener = {global, globalRemove};
    static constexpr wp_presentation_listener s_presentationListener = {clockId};
    static constexpr wp_presentation_feedback_listener s_feedbackListener = {syncOutput, presented, discarded};

    std::shared_ptr<KisPresentationTiming> m_timing;
    wl_display *m_display = nullptr;
    wl_event_queue *m_queue = nullptr;
    wp_presentation *m_presentation = nullptr;
    quint64 m_requests = 0;
};
} // namespace

namespace KisWaylandPresentationProbe
{
std::unique_ptr<KisDisplayTiming> createDisplayTiming()
{
    Feedback &feedback = Feedback::instance();
    if (!feedback.active()) return nullptr;
    return std::make_unique<WaylandDisplayTiming>(feedback.timing());
}

void requestFeedback(QWindow *window)
{
    if (!window) return;
    Feedback &feedback = Feedback::instance();
    if (!feedback.active()) return;
    feedback.request(window);
}
}
