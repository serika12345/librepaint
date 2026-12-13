/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "KisWaylandPresentationProbe.h"

#include <KisLatencyProbe.h>
#include <KisPredictionHorizonEstimator.h>

#include <QGuiApplication>
#include <QWindow>
#include <qpa/qplatformnativeinterface.h>

#include <cstdint>
#include <cstring>
#include <memory>

#include <poll.h>
#include <wayland-client.h>

#include "wayland-presentation-time-client-protocol.h"

namespace
{
// The listener data of one feedback object: the request number the latency
// log uses to pair request and reply, and the input that the frame shows.
struct FeedbackRequest {
    quint64 number;
    qint64 inputNs = -1;
    std::shared_ptr<KisPredictionHorizonEstimator> estimator;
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

    void request(QWindow *window, qint64 inputNs,
                 const std::shared_ptr<KisPredictionHorizonEstimator> &estimator)
    {
        dispatch();
        wl_surface *surface = surfaceForWindow(window);
        if (!surface) return;
        auto *request = new FeedbackRequest{++m_requests, inputNs, estimator};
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
    {
        // No canvas keeps a pacer on Wayland, so only the latency log needs
        // the presented time.
        if (QGuiApplication::platformName() != QLatin1String("wayland")) return;
        if (!KisLatencyProbe::enabled()) return;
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
                          uint32_t nsec, uint32_t refresh, uint32_t seqHi, uint32_t seqLo, uint32_t flags)
    {
        std::unique_ptr<FeedbackRequest> request(static_cast<FeedbackRequest *>(data));
        const qint64 time = qint64((quint64(secHi) << 32) | secLo) * 1000000000 + nsec;
        // The sequence number is the output's vertical retrace counter and
        // refresh is the number of nanoseconds to the next refresh. Both
        // describe how many display periods the commit waited.
        const qint64 sequence = qint64((quint64(seqHi) << 32) | seqLo);
        KisLatencyProbe::mark("present_sequence", double(request->number), 0, sequence);
        KisLatencyProbe::mark("present_refresh", double(request->number), 0, qint64(refresh));
        KisLatencyProbe::mark("present_feedback", double(request->number), flags, time);
        // The compositor reports when the frame reached the screen. When the
        // canvas supplied the input of that frame, the pair also feeds the
        // prediction horizon. Both times are CLOCK_MONOTONIC nanoseconds;
        // present_clock records the compositor's clock id.
        if (request->estimator && request->inputNs >= 0) {
            request->estimator->addSample(request->inputNs, time,
                                          KisPredictionHorizonEstimator::Kind::Measured);
        }
        wp_presentation_feedback_destroy(feedback);
    }
    static void discarded(void *data, struct wp_presentation_feedback *feedback)
    {
        std::unique_ptr<FeedbackRequest> request(static_cast<FeedbackRequest *>(data));
        KisLatencyProbe::mark("present_discarded", double(request->number));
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
void requestFeedback(QWindow *window, qint64 inputNs,
                     const std::shared_ptr<KisPredictionHorizonEstimator> &estimator)
{
    if (!window) return;
    Feedback &feedback = Feedback::instance();
    if (!feedback.active()) return;
    feedback.request(window, inputNs, estimator);
}
} // namespace
