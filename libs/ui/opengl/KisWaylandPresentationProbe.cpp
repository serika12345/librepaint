/*
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "KisWaylandPresentationProbe.h"

#include <KisLatencyProbe.h>

#include <QGuiApplication>
#include <QWindow>
#include <qpa/qplatformnativeinterface.h>

#include <cstdint>
#include <cstring>

#include <wayland-client.h>

#include "wayland-presentation-time-client-protocol.h"

namespace
{
class Feedback
{
public:
    static Feedback *instance()
    {
        static Feedback feedback;
        return feedback.m_presentation ? &feedback : nullptr;
    }

    void request(QWindow *window)
    {
        dispatch();
        auto *surface = static_cast<wl_surface *>(
            QGuiApplication::platformNativeInterface()->nativeResourceForWindow("surface", window));
        if (!surface) return;
        const quint64 number = ++m_requests;
        // The feedback object is created on m_queue (the queue of m_presentation),
        // so Qt's own event dispatch never runs these listeners.
        struct wp_presentation_feedback *feedback = wp_presentation_feedback(m_presentation, surface);
        wp_presentation_feedback_add_listener(feedback, &s_feedbackListener,
                                              reinterpret_cast<void *>(static_cast<uintptr_t>(number)));
        KisLatencyProbe::mark("present_request", double(number));
    }

private:
    Feedback()
    {
        if (!KisLatencyProbe::enabled() || QGuiApplication::platformName() != QLatin1String("wayland")) return;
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
    static void clockId(void *, wp_presentation *, uint32_t clock)
    {
        KisLatencyProbe::mark("present_clock", 0, 0, qint64(clock));
    }
    static void syncOutput(void *, struct wp_presentation_feedback *, wl_output *) {}
    static void presented(void *data, struct wp_presentation_feedback *feedback, uint32_t secHi, uint32_t secLo,
                          uint32_t nsec, uint32_t, uint32_t, uint32_t, uint32_t flags)
    {
        const qint64 time = qint64((quint64(secHi) << 32) | secLo) * 1000000000 + nsec;
        KisLatencyProbe::mark("present_feedback", double(reinterpret_cast<uintptr_t>(data)), flags, time);
        wp_presentation_feedback_destroy(feedback);
    }
    static void discarded(void *data, struct wp_presentation_feedback *feedback)
    {
        KisLatencyProbe::mark("present_discarded", double(reinterpret_cast<uintptr_t>(data)));
        wp_presentation_feedback_destroy(feedback);
    }

    static constexpr wl_registry_listener s_registryListener = {global, globalRemove};
    static constexpr wp_presentation_listener s_presentationListener = {clockId};
    static constexpr wp_presentation_feedback_listener s_feedbackListener = {syncOutput, presented, discarded};

    wl_display *m_display = nullptr;
    wl_event_queue *m_queue = nullptr;
    wp_presentation *m_presentation = nullptr;
    quint64 m_requests = 0;
};
} // namespace

namespace KisWaylandPresentationProbe
{
void requestFeedback(QWindow *window)
{
    if (!window || !KisLatencyProbe::enabled()) return;
    if (Feedback *feedback = Feedback::instance()) feedback->request(window);
}
}
