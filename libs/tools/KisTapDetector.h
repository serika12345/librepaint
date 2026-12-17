/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KISTAPDETECTOR_H
#define KISTAPDETECTOR_H

#include <QPointF>
#include <QVector>

#include <kritatools_export.h>

/** One change of a finger that touches the canvas while a stroke is running. */
struct KisTouchContact {
    enum Phase {
        Press,
        Move,
        Release,
        Cancel
    };

    Phase phase {Press};
    int id {0};
    /// Device-independent pixels. Only differences between contacts matter.
    QPointF position;
    qint64 timeMs {0};
    /// Longer axis of the contact area in device-independent pixels, 0 when
    /// the platform does not report it.
    qreal majorAxis {0.0};
};

/**
 * Tells a short finger tap from a palm that rests on the screen.
 *
 * A tap is a single contact that starts after reset(), stays in place, and
 * lifts soon. A second contact rejects the whole group until every contact has
 * lifted. Contacts whose press was never reported are ignored, so a palm that
 * rested before the detection started does not block a tap.
 */
class KRITATOOLS_EXPORT KisTapDetector
{
public:
    static constexpr qint64 MaxDurationMs = 250;
    static constexpr qreal MaxTravel = 12.0;

    void reset();

    /** Returns true when \p contact completes a tap. */
    bool feed(const KisTouchContact &contact);

private:
    QVector<int> m_contacts;
    QPointF m_pressPosition;
    qint64 m_pressTimeMs {0};
    bool m_rejected {false};
};

#endif // KISTAPDETECTOR_H
