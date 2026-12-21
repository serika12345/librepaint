/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_PLATFORM_PREDICTOR_SELECTION_H
#define KIS_PLATFORM_PREDICTOR_SELECTION_H

#include <KisStrokePredictor.h>

#include <kritatools_export.h>

/**
 * Chooses the predictor of the operating system for a press, as a pure
 * function of the platform flags so every platform case can be tested on the
 * development host.
 *
 * The Apple Pencil on iOS needs an installed supplier and a tablet event. The
 * stylus on Android needs the same, and the supplier also has to report that
 * the operating system predicts the current stroke. Every other press,
 * including a finger on either platform, returns None so the caller keeps the
 * app's own predictor.
 */
KRITATOOLS_EXPORT KisStrokePredictionSource
selectPlatformPredictionSource(bool isIos,
                               bool isAndroid,
                               bool androidAvailable,
                               bool supplierInstalled,
                               bool isTablet);

#endif // KIS_PLATFORM_PREDICTOR_SELECTION_H
