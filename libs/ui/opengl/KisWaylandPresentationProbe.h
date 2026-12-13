/*
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef KIS_WAYLAND_PRESENTATION_PROBE_H
#define KIS_WAYLAND_PRESENTATION_PROBE_H

#include <QtGlobal>

#include <memory>

class QWindow;
class KisPredictionHorizonEstimator;

/**
 * Reads when the compositor showed each commit of a window on Wayland, for the
 * latency log.
 *
 * A Wayland compositor may build its screen cast apart from the display (KWin
 * redraws the scene on a timer), so a capture cannot tell when a frame reached
 * the screen there. wp_presentation reports the page flip time instead.
 *
 * Every requestFeedback() call requests wp_presentation feedback for the next
 * commit of the window's surface and records present_request (x = the request
 * number). The replies, handled on the probe's own event queue, record
 * present_feedback (x = the request number, y = the wp_presentation flags,
 * extra = the presentation time in nanoseconds of the compositor's clock) or
 * present_discarded (x = the request number). present_clock (extra = the
 * clock id) is recorded once; CLOCK_MONOTONIC is the clock of the probe.
 *
 * The probe is active when the platform is Wayland, the compositor offers
 * wp_presentation, and the latency log is on. Calls do nothing when it is
 * inactive.
 *
 * Remove when Qt reports the presentation time of a window itself, or when the
 * Issue #108 measurements no longer need it.
 */
namespace KisWaylandPresentationProbe
{
/// Requests feedback for the next commit of @p window. When @p estimator is
/// set and @p inputNs is not negative, the reply also becomes one measured
/// sample of the delay from that input to the display. @p inputNs is the
/// newest pen input of the frame, in the clock the compositor reports.
void requestFeedback(QWindow *window, qint64 inputNs = -1,
                     const std::shared_ptr<KisPredictionHorizonEstimator> &estimator = {});
}

#endif
