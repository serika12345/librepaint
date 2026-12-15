/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_STROKE_PREDICTOR_FACTORY_H
#define KIS_STROKE_PREDICTOR_FACTORY_H

#include <KisStrokePrediction.h>
#include <KisStrokePredictor.h>

#include <QString>
#include <QTransform>
#include <memory>

#include "kritaui_export.h"

class KoPointerEvent;

/**
 * Chooses the predictor of a stroke when the press arrives. The choice is
 * fixed for the stroke.
 *
 * On iOS an installed prediction supplier and a press of the Apple Pencil,
 * that is a tablet event, select the predictor that follows the prediction
 * points of the system. On Android the stylus needs an installed supplier and
 * a press that the OS reports as predictable. Every other press, and every
 * press on the other platforms, uses effectivePredictorName(predictorName).
 * The environment variable LIBREPAINT_STROKE_PREDICTOR takes priority over
 * predictorName when it names one of "aosp-model", "kalman", "kalman-jerk"
 * and "linear". An unknown name selects "aosp-model". When the AOSP model
 * cannot be loaded, the effective predictor is the Kalman predictor.
 */
class KRITAUI_EXPORT KisStrokePredictorFactory
{
public:
    /// predictorName is the hidden setting: "aosp-model", "kalman",
    /// "kalman-jerk" or "linear". widgetToDocument is the linear part of the
    /// canvas widget to document transform.
    static std::unique_ptr<KisStrokePredictor> create(const KoPointerEvent &press,
                                                      const KisStrokePredictionSettings &settings,
                                                      const QString &predictorName,
                                                      const QTransform &widgetToDocument);

    /// Returns the predictor name that create() uses, after the environment
    /// variable, the configured name and the availability of the AOSP model
    /// are applied. The caller records this name when it reports the predictor
    /// of a stroke.
    static QString effectivePredictorName(const QString &predictorName);
};

#endif // KIS_STROKE_PREDICTOR_FACTORY_H
