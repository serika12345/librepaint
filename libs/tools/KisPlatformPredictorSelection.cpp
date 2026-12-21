/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisPlatformPredictorSelection.h"

KisStrokePredictionSource
selectPlatformPredictionSource(bool isIos,
                               bool isAndroid,
                               bool androidAvailable,
                               bool supplierInstalled,
                               bool isTablet)
{
    if (!isTablet || !supplierInstalled) {
        return KisStrokePredictionSource::None;
    }

    if (isIos) {
        return KisStrokePredictionSource::IosSystem;
    }

    if (isAndroid && androidAvailable) {
        return KisStrokePredictionSource::AndroidSystem;
    }

    return KisStrokePredictionSource::None;
}
