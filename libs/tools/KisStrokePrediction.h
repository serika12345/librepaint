/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_STROKE_PREDICTION_H
#define KIS_STROKE_PREDICTION_H

#include <KisStrokePredictor.h>

#include <QPointF>
#include <QVector>

#include <kritatools_export.h>

/**
 * Settings of the stroke predictor. The values are applied by the predictors
 * that use them.
 */
struct KisStrokePredictionSettings {
    qreal horizonMs = 16.7;
    qreal anchorMs = 24.0;           // 0 to 100
    qreal velocityWindowMs = 12.0;   // 4 to 50
    qreal gapResetMs = 20.0;         // 5 to 100
    qreal decelLongWindowMs = 20.0;  // history keep window
};

/**
 * One prediction of the stroke predictor, in document coordinates.
 */
struct KisStrokePredictionResult {
    bool valid = false;               // use polyline only when true
    QVector<QPointF> polyline;        // anchor point ... latest point ... prediction
    int latestIndex = -1;             // position of the latest real point
    QPointF velocity;                 // px/ms
    qreal speed = 0.0;                // px/ms
    qreal confidence = 0.0;           // 0 to 1
    qreal moveLength = 0.0;           // predicted move length px
    qreal latestPressure = 0.0;       // pressure of the latest real sample
    qreal predictedPressure = 0.0;    // pressure at the end of the prediction
    KisStrokePredictionSource source = KisStrokePredictionSource::None;
};

#endif // KIS_STROKE_PREDICTION_H
