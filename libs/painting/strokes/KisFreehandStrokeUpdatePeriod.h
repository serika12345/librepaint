/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_FREEHAND_STROKE_UPDATE_PERIOD_H
#define KIS_FREEHAND_STROKE_UPDATE_PERIOD_H

#include <QtGlobal>

/**
 * The update period decision of FreehandStrokeStrategy::tryDoUpdate().
 *
 * The functions are pure so the contract test can replay the sequence of
 * attempts without a stroke, an image or a thread.
 */
namespace KisFreehandStrokeUpdatePeriod
{
/// Whether this attempt may write the dabs. A forced or pulled update runs at
/// once; every other attempt waits for the period since the last update that
/// started. The comparison keeps the nanosecond resolution, so a 1 ms period
/// does not round up to 2 ms.
inline bool isUpdateDue(qint64 elapsedNs, int periodMs, bool forceEnd, bool framePull)
{
    return forceEnd || framePull || elapsedNs > qint64(periodMs) * 1000000;
}

/// Whether the attempt restarts the period timer. The timer starts again only
/// when the attempt added update work; an attempt that found no prepared dabs
/// keeps the origin of the previous update, so the next attempt sees the whole
/// elapsed time. `restartOnGo` false keeps the former behaviour, which
/// restarted the timer on every due attempt, for the L1 comparison.
inline bool restartsTimer(bool updateStarted, bool restartOnGo)
{
    return !restartOnGo || updateStarted;
}
}

#endif // KIS_FREEHAND_STROKE_UPDATE_PERIOD_H
