/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisLayerTouchGesture.h"

void KisLayerTouchGesture::begin(const QMap<int, QPointF> &contacts, qint64 timeMs)
{
    *this = KisLayerTouchGesture();
    m_active = !contacts.isEmpty();
    m_fingers = contacts.size();
    m_start = contacts;
    m_startMs = timeMs;
}

void KisLayerTouchGesture::update(const QMap<int, QPointF> &contacts, qint64 timeMs)
{
    if (!m_active) {
        return;
    }

    if (contacts.size() > m_fingers) {
        // One finger that already scrolls or drags keeps doing so.
        if (m_moved || m_lifted) {
            cancel();
            return;
        }
        m_fingers = contacts.size();
        m_start = contacts;
        return;
    }

    if (contacts.size() < m_fingers) {
        m_lifted = true;
        return;
    }

    if (m_lifted || contacts.keys() != m_start.keys()) {
        return;
    }

    // The slowest finger decides, so fingers that pinch give no swipe.
    QPointF delta = contacts.first() - m_start.first();
    for (auto it = contacts.cbegin(); it != contacts.cend(); ++it) {
        const QPointF finger = it.value() - m_start.value(it.key());
        if (!m_moved && QPointF::dotProduct(finger, finger) > Slop * Slop) {
            m_moved = true;
            m_horizontal = finger.x() > 2.0 * qAbs(finger.y())
                && (m_fingers > 1 || timeMs - m_startMs <= SwipeStartMs);
        }
        if (finger.x() < delta.x()) {
            delta = finger;
        }
    }
    m_delta = delta;
}

void KisLayerTouchGesture::cancel()
{
    *this = KisLayerTouchGesture();
}

KisLayerTouchGesture::Gesture KisLayerTouchGesture::result() const
{
    if (!m_active || m_held || m_fingers > 2) {
        return None;
    }

    if (!m_moved) {
        return m_fingers == 2 ? TwoFingerTap : None;
    }

    if (m_horizontal && m_delta.x() >= SwipeDistance && m_delta.x() > 2.0 * qAbs(m_delta.y())) {
        return m_fingers == 2 ? TwoFingerSwipeRight : SwipeRight;
    }

    return None;
}
