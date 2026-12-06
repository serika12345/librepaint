/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef KIS_PRESENTATION_TIMING_H
#define KIS_PRESENTATION_TIMING_H

#include "KisCanvasFramePacer.h"
#include "kritaui_export.h"

#include <functional>

/**
 * Display timing built from the presentation feedback of one Wayland surface.
 *
 * wp_presentation reports the time a committed surface reached the display
 * and the refresh period of that display. The presented time is one point on
 * the refresh grid; vblank() advances the grid from that point to the first
 * vertical blank after now. Until a presented event arrives, while the
 * compositor reports a zero refresh (variable refresh), after several
 * discarded frames in a row, when the clock cannot be read, and when the
 * presented time is more than a second from now, vblank() returns false so
 * the pacer can issue at once.
 *
 * nowNs() uses the presentation clock named by wp_presentation.clock_id,
 * which defaults to CLOCK_MONOTONIC until the compositor names it. The
 * timestamps need no conversion because both come from the same clock.
 *
 * The Wayland probe dispatches its private event queue from the GUI thread,
 * right before the pacer reads vblank(), and the callbacks run there too, so
 * every field is read and written on the GUI thread and needs no lock.
 */
class KRITAUI_EXPORT KisPresentationTiming : public KisDisplayTiming
{
public:
    using NowFunction = std::function<qint64()>;

    explicit KisPresentationTiming(NowFunction now = {});
    ~KisPresentationTiming() override;

    /// The clock of the presented timestamps (wp_presentation.clock_id).
    void setClockId(int clockId);
    /// One compositor presentation. Only a vsync presentation is a point on
    /// the refresh grid; any presented event clears the discarded streak.
    void presented(qint64 presentationTimeNs, qint64 refreshNs, bool vsync = true);
    /// The compositor discarded the requested frame before showing it.
    void discarded();

    qint64 nowNs() const override;
    bool vblank(qint64 *vblankNs, qint64 *periodNs) const override;

private:
    /// Reads now on the presentation clock; false when it cannot be read.
    bool readNowNs(qint64 *nowNs) const;

    const NowFunction m_now;
    int m_clockId;
    qint64 m_presentedNs = 0;
    qint64 m_periodNs = 0;
    int m_discardedInARow = 0;
    bool m_havePresented = false;
};

#endif // KIS_PRESENTATION_TIMING_H
