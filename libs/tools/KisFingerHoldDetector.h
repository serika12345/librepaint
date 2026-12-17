/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KISFINGERHOLDDETECTOR_H
#define KISFINGERHOLDDETECTOR_H

#include <QPointF>

#include <kritatools_export.h>

#include <optional>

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
 * Tells whether a finger is held on the screen, apart from a palm.
 *
 * A finger is held from its touch to its lift. A palm is told by the size of
 * its contact; it is ignored and does not block a finger. While a finger is
 * held, further contacts are ignored.
 */
class KRITATOOLS_EXPORT KisFingerHoldDetector
{
public:
    /// Largest contact of a finger at its touch. On an SM-T970 fingers begin
    /// at 9 and palms at 10 or more device-independent pixels.
    static constexpr qreal MaxFingerSize = 9.5;

    /// Forgets the finger and accepts contacts up to \p maxFingerSize.
    void reset(qreal maxFingerSize = MaxFingerSize);

    /** Returns true while a finger is held, with \p contact applied. */
    bool feed(const KisTouchContact &contact);

private:
    std::optional<int> m_finger;
    qreal m_maxFingerSize {MaxFingerSize};
};

#endif // KISFINGERHOLDDETECTOR_H
