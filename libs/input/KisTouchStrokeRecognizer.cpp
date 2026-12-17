/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisTouchStrokeRecognizer.h"

#include <QtGlobal>

void KisTouchStrokeRecognizer::begin()
{
    m_last.clear();
    m_fingerCount = 0;
    restartMovement();
}

void KisTouchStrokeRecognizer::restartMovement()
{
    m_position = QPointF();
    m_turnX = 0.0;
    m_direction = 0;
    m_turns = 0;
    m_travelX = 0.0;
    m_travelY = 0.0;
    m_lowestY = 0.0;
    m_largestRetreat = 0.0;
}

void KisTouchStrokeRecognizer::update(const QMap<int, QPointF> &contacts)
{
    if (contacts.size() > m_fingerCount) {
        m_fingerCount = contacts.size();
        m_last = contacts;
        restartMovement();
        return;
    }

    // A panel can lose a finger for a moment, so the fingers that stay carry
    // the movement on. The last finger alone is the end of the gesture.
    QPointF delta;
    int moved = 0;
    for (auto it = contacts.cbegin(); it != contacts.cend(); ++it) {
        const auto last = m_last.constFind(it.key());
        if (last != m_last.constEnd()) {
            delta += it.value() - last.value();
            ++moved;
        }
    }
    m_last = contacts;
    if (moved == 0 || (contacts.size() == 1 && m_fingerCount > 1)) {
        return;
    }
    delta /= moved;

    m_position += delta;
    m_travelX += qAbs(delta.x());
    m_travelY += qAbs(delta.y());
    m_lowestY = qMax(m_lowestY, m_position.y());
    m_largestRetreat = qMax(m_largestRetreat, m_lowestY - m_position.y());

    const qreal leg = m_position.x() - m_turnX;
    if (m_direction == 0) {
        if (qAbs(leg) >= ScrubLeg) {
            m_direction = leg > 0 ? 1 : -1;
            m_turnX = m_position.x();
        }
    } else if (leg * m_direction > 0) {
        m_turnX = m_position.x();
    } else if (qAbs(leg) >= ScrubLeg) {
        m_direction = -m_direction;
        m_turnX = m_position.x();
        m_turns++;
    }
}

KisTouchGestureType KisTouchStrokeRecognizer::type() const
{
    if (m_turns >= ScrubTurns && m_travelX > 1.5 * m_travelY) {
        return KisTouchGestureType::Scrub;
    }

    if (m_turns == 0
            && m_position.y() >= SwipeDistance
            && qAbs(m_position.x()) <= 0.5 * m_position.y()
            && m_largestRetreat < ScrubLeg) {
        return KisTouchGestureType::SwipeDown;
    }

    return KisTouchGestureType::Unsupported;
}

int KisTouchStrokeRecognizer::fingerCount() const
{
    return m_fingerCount;
}
