/*
 * Portions of this file are derived from AOSP frameworks/native
 * (libs/input/MotionPredictor.cpp, libs/input/TfLiteMotionPredictor.cpp and
 * include/input/TfLiteMotionPredictor.h).
 * Copyright (C) The Android Open Source Project
 * Licensed under the Apache License, Version 2.0.
 *
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_AOSP_MODEL_STROKE_PREDICTOR_H
#define KIS_AOSP_MODEL_STROKE_PREDICTOR_H

#include <KisStrokePrediction.h>
#include <KisStrokePredictor.h>

#include <QScopedPointer>
#include <QTransform>

#include <memory>

#include <kritatools_export.h>

class KisTfliteMiniModel;

/**
 * The AOSP motion predictor running the trained TensorFlow Lite model.
 *
 * This is the predictor of Windows, macOS and Linux. It ports the record
 * state, the five sample ring buffers, the jerk tracker and the prediction
 * loop of AOSP's MotionPredictor, and runs the model with KisTfliteMiniModel.
 *
 * Coordinates of the samples are document coordinates. The predictor maps
 * them back to widget coordinates with the inverse of the linear
 * widgetToDocument transform and multiplies by the pixel scale (the device
 * pixel ratio, or LIBREPAINT_AOSP_PIXEL_SCALE when set). Predicted points are
 * mapped back to document coordinates.
 *
 * Times are the sample times in milliseconds. A sample with the same time as
 * the previous one replaces it. With LIBREPAINT_AOSP_RESAMPLE_HZ (default
 * 240, 0 disables) the predictor interpolates real samples into grid points
 * 4.1667 ms apart and feeds only the grid points to the model. The prediction
 * line still starts at the latest real sample.
 *
 * The model file is taken from LIBREPAINT_AOSP_MODEL_FILE when set and
 * otherwise found through KoResourcePaths as data/predictor. The model is
 * loaded once per process and path and the result is logged once. When the
 * model is unavailable, sharedModel() returns an empty pointer and the factory
 * returns an empty predictor.
 */
class KRITATOOLS_EXPORT KisAospModelStrokePredictor : public KisStrokePredictor
{
public:
    KisAospModelStrokePredictor(const KisStrokePredictionSettings &settings,
                                const QTransform &widgetToDocument,
                                qreal devicePixelRatio);
    ~KisAospModelStrokePredictor() override;

    void reset() override;
    void addSample(const KisStrokePredictionSample &sample) override;
    KisStrokePredictionResult predict(qreal horizonMs) const override;
    KisStrokePredictionSource source() const override;

    /// Loads the model and logs the outcome once per process and path.
    /// Returns an empty pointer when the model cannot be read or rejected.
    static std::shared_ptr<KisTfliteMiniModel> sharedModel();

    /// The prediction length the loaded model can reach: its output length
    /// times 4.1667 ms. Returns 0 when the model is unavailable.
    static qreal maximumHorizonMs();

private:
    struct Private;
    const QScopedPointer<Private> m_d;
};

#endif // KIS_AOSP_MODEL_STROKE_PREDICTOR_H
