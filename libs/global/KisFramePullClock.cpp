/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisFramePullClock.h"

KisFramePullClock *KisFramePullClock::instance()
{
    // Kept for the whole process: strokes and canvases may outlive any
    // static destruction order.
    static KisFramePullClock *clock = new KisFramePullClock();
    return clock;
}

bool KisFramePullClock::isPacing() const
{
    return m_pacingCanvases.load(std::memory_order_acquire) > 0;
}

void KisFramePullClock::addPacingCanvas()
{
    m_pacingCanvases.fetch_add(1, std::memory_order_acq_rel);
}

void KisFramePullClock::removePacingCanvas()
{
    m_pacingCanvases.fetch_sub(1, std::memory_order_acq_rel);
}

int KisFramePullClock::activeStrokes() const
{
    return m_activeStrokes.load(std::memory_order_acquire);
}

void KisFramePullClock::strokeStarted()
{
    if (m_activeStrokes.fetch_add(1, std::memory_order_acq_rel) == 0) {
        Q_EMIT strokesBecameActive();
    }
}

void KisFramePullClock::strokeEnded()
{
    if (m_activeStrokes.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        Q_EMIT strokesBecameInactive();
    }
}

int KisFramePullClock::brushStrokes() const
{
    return m_brushStrokes.load(std::memory_order_acquire);
}

void KisFramePullClock::brushStrokeStarted()
{
    if (m_brushStrokes.fetch_add(1, std::memory_order_acq_rel) == 0) {
        Q_EMIT brushStrokesBecameActive();
    }
}

void KisFramePullClock::brushStrokeEnded()
{
    if (m_brushStrokes.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        Q_EMIT brushStrokesBecameInactive();
    }
}

void KisFramePullClock::requestPull()
{
    Q_EMIT pullRequested();
}

void KisFramePullClock::requestEagerPull()
{
    Q_EMIT eagerPullRequested();
}
