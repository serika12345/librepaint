/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisPresentationTiming.h"

#include <chrono>
#include <utility>

#ifdef Q_OS_UNIX
#include <time.h>
#endif

namespace
{
// A single discarded frame does not mean the grid is gone: the compositor can
// drop a commit while another frame is still on the display. Several in a row
// leave no presented time near now, so the pacer returns to an immediate issue.
constexpr int discardedInARowLimit = 3;

// The presented time must belong to the same clock as nowNs(). A gap beyond
// this between them means the clock id was wrong or the feedback is stale.
constexpr qint64 clockToleranceNs = 1'000'000'000LL;

// The probe replaces this with wp_presentation.clock_id when the compositor
// names its clock.
constexpr int defaultClockId =
#ifdef CLOCK_MONOTONIC
    CLOCK_MONOTONIC;
#else
    0;
#endif

qint64 steadyNowNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
}

KisPresentationTiming::KisPresentationTiming(NowFunction now)
    : m_now(std::move(now))
    , m_clockId(defaultClockId)
{
}

KisPresentationTiming::~KisPresentationTiming() = default;

void KisPresentationTiming::setClockId(int clockId)
{
    m_clockId = clockId;
}

bool KisPresentationTiming::readNowNs(qint64 *nowNs) const
{
    if (m_now) {
        *nowNs = m_now();
        return true;
    }
#ifdef Q_OS_UNIX
    timespec value = {};
    if (clock_gettime(static_cast<clockid_t>(m_clockId), &value) == 0) {
        *nowNs = qint64(value.tv_sec) * 1'000'000'000LL + value.tv_nsec;
        return true;
    }
    return false;
#else
    *nowNs = steadyNowNs();
    return true;
#endif
}

qint64 KisPresentationTiming::nowNs() const
{
    qint64 now = 0;
    if (readNowNs(&now)) return now;
    // The marks still need a time when the presentation clock cannot be read;
    // vblank() falls back to an immediate issue in that case.
    return steadyNowNs();
}

void KisPresentationTiming::presented(qint64 presentationTimeNs, qint64 refreshNs,
                                      bool vsync)
{
    if (vsync) {
        m_presentedNs = presentationTimeNs;
        m_periodNs = refreshNs;
        m_havePresented = true;
    }
    m_discardedInARow = 0;
}

void KisPresentationTiming::discarded()
{
    if (m_discardedInARow < discardedInARowLimit) m_discardedInARow++;
}

bool KisPresentationTiming::vblank(qint64 *vblankNs, qint64 *periodNs) const
{
    if (!vblankNs || !periodNs) return false;
    if (!m_havePresented || m_periodNs <= 0) return false;
    if (m_discardedInARow >= discardedInARowLimit) return false;

    qint64 now = 0;
    if (!readNowNs(&now)) return false;
    // With the presented time on another clock, the extrapolation would land
    // far from now. Fall back to an immediate issue instead.
    if (now - m_presentedNs > clockToleranceNs) return false;
    if (m_presentedNs - now > clockToleranceNs) return false;

    // The presented time is one point on the grid. Extrapolate it to the first
    // vertical blank after now; the pacer rounds this point up again to leave
    // room for the paint, so it needs a point near now rather than a stale one.
    // A presented time still ahead of now is already that point.
    qint64 steps = 0;
    if (now >= m_presentedNs) steps = (now - m_presentedNs) / m_periodNs + 1;
    *vblankNs = m_presentedNs + steps * m_periodNs;
    *periodNs = m_periodNs;
    return true;
}
