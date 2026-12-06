/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisPresentationTiming.h"

#include <KisLatencyProbe.h>

#include <algorithm>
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

// The lead moves toward the compositor's deadline: one millisecond later for
// every presented frame that missed its blank, and a quarter millisecond
// earlier after thirty on-time frames in a row.
constexpr qint64 leadIncreaseNs = 1'000'000;
constexpr qint64 leadDecreaseNs = 250'000;
constexpr int onTimeRunToDecrease = 30;
// The lead never grows past this distance before the period, so the pacer can
// still paint the frame before the blank it targets.
constexpr qint64 leadCapMarginNs = 2'000'000;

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

KisPresentationTiming::KisPresentationTiming(NowFunction now, qint64 initialLeadNs)
    : m_now(std::move(now))
    , m_clockId(defaultClockId)
    , m_leadNs(std::max<qint64>(0, initialLeadNs))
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

void KisPresentationTiming::setPendingTargetNs(qint64 targetVBlankNs)
{
    m_pendingTargetNs = targetVBlankNs;
}

void KisPresentationTiming::presented(qint64 presentationTimeNs, qint64 refreshNs,
                                      bool vsync, qint64 targetVBlankNs)
{
    if (vsync) {
        m_presentedNs = presentationTimeNs;
        m_periodNs = refreshNs;
        m_havePresented = true;
        if (m_periodNs > 0) {
            const qint64 cap = std::max<qint64>(0, m_periodNs - leadCapMarginNs);
            if (m_leadNs > cap) {
                m_leadNs = cap;
                KisLatencyProbe::mark("pacer_lead", double(m_leadNs) / 1000.0);
            }
        }
    }
    m_discardedInARow = 0;

    // Only a frame meant for a known blank can tell whether the lead was
    // enough, and only a vsync presentation is exact enough to compare with
    // that blank. Compare against half a period because both times lie on the
    // same grid: a frame is either at its target or one refresh or more after
    // it.
    if (!vsync || targetVBlankNs <= 0 || refreshNs <= 0) return;

    const qint64 late = presentationTimeNs - targetVBlankNs;
    const qint64 previousLeadNs = m_leadNs;
    if (late >= refreshNs / 2) {
        const qint64 cap = std::max<qint64>(0, refreshNs - leadCapMarginNs);
        m_leadNs = std::min(m_leadNs + leadIncreaseNs, cap);
        m_onTimeInARow = 0;
    } else if (++m_onTimeInARow >= onTimeRunToDecrease) {
        m_leadNs = std::max<qint64>(0, m_leadNs - leadDecreaseNs);
        m_onTimeInARow = 0;
    }
    if (m_leadNs != previousLeadNs) {
        KisLatencyProbe::mark("pacer_lead", double(m_leadNs) / 1000.0);
    }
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
