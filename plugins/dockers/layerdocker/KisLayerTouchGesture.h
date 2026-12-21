/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KISLAYERTOUCHGESTURE_H
#define KISLAYERTOUCHGESTURE_H

#include <QMap>
#include <QPointF>
#include <QtGlobal>

/**
 * Recognizes the touch gestures on a row of the layer list.
 *
 * The caller feeds the fingers of every touch event and asks for the gesture
 * when the last finger lifts. One finger keeps its usual meaning, scrolling
 * and long-press dragging, unless it moves to the right soon after it landed.
 */
class KisLayerTouchGesture
{
public:
    enum Gesture {
        None,
        SwipeRight,
        TwoFingerTap,
        TwoFingerSwipeRight,
        TwoFingerHold
    };

    static constexpr qreal Slop = 16.0;
    static constexpr qreal SwipeDistance = 48.0;
    /// A finger that rests longer than this starts a drag of the layer.
    static constexpr qint64 SwipeStartMs = 300;
    static constexpr int HoldMs = 500;

    void begin(const QMap<int, QPointF> &contacts, qint64 timeMs);
    void update(const QMap<int, QPointF> &contacts, qint64 timeMs);
    void cancel();
    /// The hold took effect; the fingers do nothing more until they lift
    void finishHold() { m_held = true; }

    bool isActive() const { return m_active; }

    /// The mouse events that Qt makes from the first finger have to be dropped.
    bool takesMouse() const { return m_active && (m_fingers > 1 || m_horizontal); }

    /// Two fingers rest on the row
    bool canHold() const { return m_active && m_fingers == 2 && !m_moved && !m_lifted && !m_held; }

    /// The gesture if all fingers lifted now
    Gesture result() const;

private:
    bool m_active {false};
    bool m_moved {false};
    bool m_horizontal {false};
    bool m_lifted {false};
    bool m_held {false};
    int m_fingers {0};
    qint64 m_startMs {0};
    QMap<int, QPointF> m_start;
    QPointF m_delta;
};

#endif
