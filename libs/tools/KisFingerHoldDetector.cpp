/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisFingerHoldDetector.h"

void KisFingerHoldDetector::reset(qreal maxFingerSize)
{
    m_maxFingerSize = maxFingerSize;
    m_finger.reset();
}

bool KisFingerHoldDetector::feed(const KisTouchContact &contact)
{
    if (contact.phase == KisTouchContact::Press) {
        if (!m_finger && contact.majorAxis <= m_maxFingerSize) {
            m_finger = contact.id;
        }
    } else if (contact.phase != KisTouchContact::Move && m_finger == contact.id) {
        m_finger.reset();
    }
    return m_finger.has_value();
}
