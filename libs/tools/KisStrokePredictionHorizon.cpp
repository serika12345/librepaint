/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisStrokePredictionHorizon.h"

KisStrokePredictionHorizon
resolveStrokePredictionHorizon(const KisPredictionHorizonEstimator *estimator,
                               qreal fallbackHorizonMs)
{
    KisStrokePredictionHorizon horizon;
    horizon.horizonMs = fallbackHorizonMs;

    if (!estimator) return horizon;

    qreal value = 0.0;
    KisPredictionHorizonEstimator::Kind kind = KisPredictionHorizonEstimator::Kind::Measured;
    if (!estimator->horizonMs(&value, &kind)) return horizon;

    horizon.horizonMs = value;
    horizon.source = kind == KisPredictionHorizonEstimator::Kind::Measured
        ? KisStrokePredictionHorizonSource::Measured
        : KisStrokePredictionHorizonSource::Estimated;
    return horizon;
}
