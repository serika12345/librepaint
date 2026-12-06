/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef KIS_PRESENTATION_TIMING_H
#define KIS_PRESENTATION_TIMING_H

#include "KisCanvasFramePacer.h"
#include "kritaui_export.h"

#include <atomic>
#include <functional>
#include <mutex>

/**
 * Display timing built from the presentation feedback of a Wayland surface.
 *
 * wp_presentation reports the time a committed surface reached the display
 * and the refresh period of that display. The presented time is one point on
 * the refresh grid; vblank() advances the grid from that point to the first
 * vertical blank after now. Until a presented event arrives, while the
 * compositor reports a zero refresh (variable refresh), and after several
 * discarded frames in a row, vblank() returns false so the pacer can issue
 * at once.
 *
 * nowNs() uses the presentation clock named by wp_presentation.clock_id,
 * which defaults to CLOCK_MONOTONIC until the compositor names it. The
 * timestamps need no conversion because both come from the same clock.
 *
 * The Wayland probe dispatches its private event queue when the canvas
 * commits a frame, so the feedback callbacks run on the GUI thread, the
 * thread that reads vblank(). The stored values are still behind a mutex so a
 * callback on another thread cannot tear them.
 */
class KRITAUI_EXPORT KisPresentationTiming : public KisDisplayTiming
{
public:
    using NowFunction = std::function<qint64()>;

    explicit KisPresentationTiming(NowFunction now = {});
    ~KisPresentationTiming() override;

    /// The clock of the presented timestamps (wp_presentation.clock_id).
    void setClockId(int clockId);
    /// One compositor presentation: the time on the display and the period.
    void presented(qint64 presentationTimeNs, qint64 refreshNs);
    /// The compositor discarded the requested frame before showing it.
    void discarded();

    qint64 nowNs() const override;
    bool vblank(qint64 *vblankNs, qint64 *periodNs) const override;

private:
    mutable std::mutex m_mutex;
    const NowFunction m_now;
    std::atomic<int> m_clockId;
    qint64 m_presentedNs = 0;
    qint64 m_periodNs = 0;
    int m_discardedInARow = 0;
    bool m_havePresented = false;
};

#endif // KIS_PRESENTATION_TIMING_H
