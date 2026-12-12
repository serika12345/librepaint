/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef KIS_FRAME_PULL_CLOCK_H
#define KIS_FRAME_PULL_CLOCK_H

#include "kritaglobal_export.h"

#include <QObject>

#include <atomic>

/**
 * Connects the canvas frame pacing (libs/ui) with the stroke update stream
 * (libs/painting), which cannot depend on the canvas.
 *
 * While a canvas paces its frames to the display, a stroke does not write its
 * rendered dabs into the layer on every pen event. The canvas asks for the
 * update shortly before the frame deadline with requestPull(), so the newest
 * dabs reach the frame that the compositor takes next (Issue #108).
 *
 * All members except isPacing() run on the GUI thread. isPacing() is read by
 * the stroke jobs on the worker threads.
 */
class KRITAGLOBAL_EXPORT KisFramePullClock : public QObject
{
    Q_OBJECT
public:
    static KisFramePullClock *instance();

    /// True while at least one canvas paces its frames and pulls updates.
    bool isPacing() const;
    void addPacingCanvas();
    void removePacingCanvas();

    /// Strokes whose update stream waits for pulls.
    int activeStrokes() const;
    void strokeStarted();
    void strokeEnded();

    /// Brush strokes whose line the current contact paints. Only the
    /// freehand helper that paints a brush line raises it; moves and
    /// transforms keep it at zero.
    int brushStrokes() const;
    void brushStrokeStarted();
    void brushStrokeEnded();

    /// Ask every active stroke for an update now.
    void requestPull();
    /// A pen point arrived for an active stroke while a canvas paces its
    /// frames. The canvas may pull the stroke update now instead of at the
    /// timer. The stroke threads call this; the canvas receives it on its
    /// own thread.
    void requestEagerPull();

Q_SIGNALS:
    void pullRequested();
    /// A pen point asked the pacer to pull before its timer.
    void eagerPullRequested();
    /// The number of active strokes went from zero to one.
    void strokesBecameActive();
    /// The number of active strokes went from one to zero.
    void strokesBecameInactive();
    /// The number of brush strokes went from zero to one.
    void brushStrokesBecameActive();
    /// The number of brush strokes went from one to zero.
    void brushStrokesBecameInactive();

private:
    KisFramePullClock() = default;

    std::atomic<int> m_pacingCanvases{0};
    std::atomic<int> m_activeStrokes{0};
    std::atomic<int> m_brushStrokes{0};
};

#endif // KIS_FRAME_PULL_CLOCK_H
