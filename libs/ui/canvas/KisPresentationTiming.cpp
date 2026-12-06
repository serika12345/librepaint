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

// The probe replaces this with wp_presentation.clock_id when the compositor
// names its clock.
constexpr int defaultClockId =
#ifdef CLOCK_MONOTONIC
    CLOCK_MONOTONIC;
#else
    0;
#endif
}

KisPresentationTiming::KisPresentationTiming(NowFunction now)
    : m_now(std::move(now))
    , m_clockId(defaultClockId)
{
}

KisPresentationTiming::~KisPresentationTiming() = default;

void KisPresentationTiming::setClockId(int clockId)
{
    m_clockId.store(clockId, std::memory_order_relaxed);
}

qint64 KisPresentationTiming::nowNs() const
{
    if (m_now) return m_now();
#ifdef Q_OS_UNIX
    timespec value = {};
    if (clock_gettime(static_cast<clockid_t>(m_clockId.load(std::memory_order_relaxed)), &value) == 0) {
        return qint64(value.tv_sec) * 1'000'000'000LL + value.tv_nsec;
    }
#endif
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

void KisPresentationTiming::presented(qint64 presentationTimeNs, qint64 refreshNs)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_presentedNs = presentationTimeNs;
    m_periodNs = refreshNs;
    m_discardedInARow = 0;
    m_havePresented = true;
}

void KisPresentationTiming::discarded()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_discardedInARow < discardedInARowLimit) m_discardedInARow++;
}

bool KisPresentationTiming::vblank(qint64 *vblankNs, qint64 *periodNs) const
{
    if (!vblankNs || !periodNs) return false;

    std::lock_guard<std::mutex> lock(m_mutex);
    if (!m_havePresented || m_periodNs <= 0) return false;
    if (m_discardedInARow >= discardedInARowLimit) return false;

    // The presented time is one point on the grid. Extrapolate it to the first
    // vertical blank after now; the pacer rounds this point up again to leave
    // room for the paint, so it needs a point near now rather than a stale one.
    const qint64 now = nowNs();
    qint64 steps = 1;
    if (now >= m_presentedNs) steps = (now - m_presentedNs) / m_periodNs + 1;
    *vblankNs = m_presentedNs + steps * m_periodNs;
    *periodNs = m_periodNs;
    return true;
}
