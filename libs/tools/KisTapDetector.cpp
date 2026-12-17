/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisTapDetector.h"

#include <cmath>

void KisTapDetector::reset()
{
    m_contacts.clear();
    m_rejected = false;
}

bool KisTapDetector::feed(const KisTouchContact &contact)
{
    if (contact.phase == KisTouchContact::Press) {
        if (m_contacts.isEmpty()) {
            m_pressPosition = contact.position;
            m_pressTimeMs = contact.timeMs;
            m_rejected = false;
        } else {
            m_rejected = true;
        }
        if (!m_contacts.contains(contact.id)) {
            m_contacts.append(contact.id);
        }
        return false;
    }

    if (!m_contacts.contains(contact.id)) {
        return false;
    }

    const QPointF travel = contact.position - m_pressPosition;
    if (contact.phase == KisTouchContact::Cancel
        || std::hypot(travel.x(), travel.y()) > MaxTravel
        || contact.timeMs - m_pressTimeMs > MaxDurationMs) {
        m_rejected = true;
    }

    if (contact.phase == KisTouchContact::Move) {
        return false;
    }

    m_contacts.removeOne(contact.id);
    return m_contacts.isEmpty() && !m_rejected;
}
