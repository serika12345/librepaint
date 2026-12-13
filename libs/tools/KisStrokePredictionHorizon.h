/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_STROKE_PREDICTION_HORIZON_H
#define KIS_STROKE_PREDICTION_HORIZON_H

#include <KisPredictionHorizonEstimator.h>

#include <kritatools_export.h>

/// Where the horizon of one stroke prediction came from.
enum class KisStrokePredictionHorizonSource {
    Fixed,
    Measured,
    Estimated
};

struct KisStrokePredictionHorizon {
    qreal horizonMs = 0.0;
    KisStrokePredictionHorizonSource source = KisStrokePredictionHorizonSource::Fixed;
};

/// The horizon for one prediction. A window with enough samples supplies a
/// measured or estimated horizon; otherwise, and while @p fixedOnly is set,
/// the horizon is the fixed @p fixedHorizonMs of the settings.
KRITATOOLS_EXPORT KisStrokePredictionHorizon
resolveStrokePredictionHorizon(const KisPredictionHorizonEstimator *estimator,
                               bool fixedOnly,
                               qreal fixedHorizonMs);

#endif // KIS_STROKE_PREDICTION_HORIZON_H
