/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KISTOUCHSTROKERECOGNIZER_H
#define KISTOUCHSTROKERECOGNIZER_H

#include <kritainput_export.h>

#include <QMap>
#include <QPointF>

#include <KisTouchGestureType.h>

/**
 * Tells a scrub from a downward swipe by the common movement of the fingers.
 *
 * Both gestures start with the same fingers moving, so the type is known only
 * when the fingers lift: the caller feeds every touch event to update() and
 * asks type() at the end of the sequence. Fingers that move apart or turn
 * around each other have little common movement and give Unsupported.
 */
class KRITAINPUT_EXPORT KisTouchStrokeRecognizer
{
public:
    /// A change of direction counts after the fingers moved this far.
    static constexpr qreal ScrubLeg = 24.0;
    /// A scrub goes there, back and there again.
    static constexpr int ScrubTurns = 2;
    static constexpr qreal SwipeDistance = 60.0;

    void begin();

    /// \p contacts holds the fingers that touch the screen, by their id.
    void update(const QMap<int, QPointF> &contacts);

    /// Scrub, SwipeDown or Unsupported
    KisTouchGestureType type() const;

    /// The largest number of fingers in the sequence
    int fingerCount() const;

private:
    void restartMovement();

    QMap<int, QPointF> m_last;
    int m_fingerCount {0};
    QPointF m_position;
    qreal m_turnX {0.0};
    int m_direction {0};
    int m_turns {0};
    qreal m_travelX {0.0};
    qreal m_travelY {0.0};
    qreal m_lowestY {0.0};
    qreal m_largestRetreat {0.0};
};

#endif
