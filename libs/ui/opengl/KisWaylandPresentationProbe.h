/*
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef KIS_WAYLAND_PRESENTATION_PROBE_H
#define KIS_WAYLAND_PRESENTATION_PROBE_H

#include <functional>
#include <memory>

class QWindow;
class KisDisplayTiming;

/**
 * Reads when the compositor showed each commit of a window on Wayland, for the
 * latency log and the product frame pacer.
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
 * The presented times feed one display timing per surface, so two canvases on
 * outputs with different refresh rates or phases keep separate grids. The
 * timing also learns the compositor lead from the presented time of the frame
 * the pacer issued for a known vertical blank.
 *
 * The probe is active when the platform is Wayland, the compositor offers
 * wp_presentation, and either the latency log or frame pacing is on. Calls do
 * nothing when it is inactive.
 *
 * Remove when Qt reports the presentation time of a window itself, or when the
 * Issue #108 measurements no longer need it.
 */
namespace KisWaylandPresentationProbe
{
/// The display timing of the surface that window commits to, or null when the
/// platform, the compositor or the switches leave it unknown. window may be
/// empty or return null until the native window exists.
std::unique_ptr<KisDisplayTiming> createDisplayTiming(std::function<QWindow *()> window);

void requestFeedback(QWindow *window);
}

#endif
