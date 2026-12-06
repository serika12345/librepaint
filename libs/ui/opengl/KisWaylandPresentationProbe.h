/*
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef KIS_WAYLAND_PRESENTATION_PROBE_H
#define KIS_WAYLAND_PRESENTATION_PROBE_H

#include <memory>

class QWindow;
class KisDisplayTiming;

/**
 * Reads when the compositor showed each commit of a window on Wayland.
 *
 * A Wayland compositor may build its screen cast apart from the display (KWin
 * redraws the scene on a timer), so a capture cannot tell when a frame reached
 * the screen there. wp_presentation reports the page flip time instead.
 *
 * Every call requests wp_presentation feedback for the next commit of the
 * window's surface and records present_request (x = the request number). The
 * replies, handled on their own event queue at the next call, record
 * present_feedback (x = the request number, y = the wp_presentation flags,
 * extra = the presentation time in nanoseconds of the compositor's clock) or
 * present_discarded (x = the request number). present_clock (extra = the
 * clock id) is recorded once; CLOCK_MONOTONIC is the clock of the probe.
 *
 * The presented times also feed the frame pacer's display timing. The probe
 * is active when the platform is Wayland, the compositor offers
 * wp_presentation, and either the latency log or frame pacing is on. Calls do
 * nothing when it is inactive.
 *
 * Remove when Qt reports the presentation time of a window itself, or when the
 * Issue #108 measurements no longer need it.
 */
namespace KisWaylandPresentationProbe
{
/// The display timing of the canvas surface, or null when the platform, the
/// compositor or the switches leave it unknown.
std::unique_ptr<KisDisplayTiming> createDisplayTiming();

void requestFeedback(QWindow *window);
}

#endif
