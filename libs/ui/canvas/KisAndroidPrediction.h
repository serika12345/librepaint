/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_ANDROID_PREDICTION_H
#define KIS_ANDROID_PREDICTION_H

#include <QtGlobal>

#include "kritaui_export.h"

/**
 * The C++ side of the Android prediction supplier.
 *
 * MainActivity.dispatchTouchEvent calls the Java native methods declared in
 * JNIWrappers.java, implemented here. They push the predicted points of
 * android.view.MotionPredictor into KisPlatformPredictionBuffer and report
 * whether the operating system predicts the stroke that starts now.
 */
namespace KisAndroidPrediction
{
/// Passes the prediction horizon of the stroke that starts now to the Java
/// supplier, which adds it to the event time it asks the OS predictor for.
/// The function does nothing on the other platforms.
KRITAUI_EXPORT void setHorizonMs(qreal horizonMs);
}

#endif // KIS_ANDROID_PREDICTION_H
