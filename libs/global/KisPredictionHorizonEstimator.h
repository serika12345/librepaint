/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef KIS_PREDICTION_HORIZON_ESTIMATOR_H
#define KIS_PREDICTION_HORIZON_ESTIMATOR_H

#include "kritaglobal_export.h"

#include <QtGlobal>

#include <deque>

/**
 * Estimates the stroke prediction horizon from the delay between pen input
 * and the display of the frame that shows it.
 *
 * A canvas keeps one estimator and the freehand tool asks it for the horizon
 * of every prediction. The estimator holds the newest delays in a window. The
 * caller adds a measured sample when a frame that shows pen input reaches the
 * screen, and an estimated sample for a delay that another source estimates
 * before enough measured samples exist. A window uses the measured samples
 * alone when it holds at least minimumSamples of them, otherwise the
 * estimated ones. A window with fewer samples of either kind has no value and
 * the caller keeps the configured fixed horizon.
 *
 * The quantile is the fraction of the window that the delay stays below, with
 * linear interpolation between the two nearest samples.
 *
 * Every call runs on the GUI thread; the estimator holds no lock and starts
 * no thread.
 */
class KRITAGLOBAL_EXPORT KisPredictionHorizonEstimator
{
public:
    enum class Kind {
        Measured,
        Estimated
    };

    static constexpr int windowSize = 120;
    static constexpr int minimumSamples = 8;
    // DECISIONS.md 2026-12-14 (line 340): measured horizons were 8.0 to
    // 12.0 ms over 10 pairs on a Linux GNOME Wayland host; the cited row does
    // not name the machine. Fixed 50 ms was removed 2026-12-15 (line 363).
    static constexpr qreal minHorizonMs = 8.0;
    static constexpr qreal maxHorizonMs = 60.0;

    /// @p quantile is clamped to 0 to 1. The default 0.4 comes from
    /// DECISIONS.md 2026-12-13 (line 335) and 2026-12-14 (line 340), measured
    /// over 10 pairs on a Linux GNOME Wayland host; the cited rows do not name
    /// the machine.
    explicit KisPredictionHorizonEstimator(qreal quantile = 0.4);

    /// Adds one delay from @p inputNs to @p displayNs, both in nanoseconds of
    /// one monotonic clock. A delay of zero or less, or of more than one
    /// second, is dropped as a wrong clock or a wrong pairing.
    void addSample(qint64 inputNs, qint64 displayNs, Kind kind);

    /// Returns the horizon in milliseconds and, when @p kind is given, the
    /// kind of sample it came from. Returns false when the window holds fewer
    /// than minimumSamples samples of the chosen kind.
    bool horizonMs(qreal *horizonMs, Kind *kind = nullptr) const;

    /// Records the newest pointer input that the tool gave to the predictor.
    /// The canvas takes it when it requests presentation feedback, so that a
    /// presented frame is paired with the input that produced it.
    void recordInputNs(qint64 inputNs);
    qint64 latestInputNs() const;

    /// Drops the window and the newest input.
    void reset();

    qreal quantile() const;
    int sampleCount() const;

private:
    struct Sample {
        qint64 delayNs = 0;
        Kind kind = Kind::Measured;
    };

    std::deque<Sample> m_window;
    qint64 m_latestInputNs = -1;
    qreal m_quantile = 0.4;
};

#endif // KIS_PREDICTION_HORIZON_ESTIMATOR_H
