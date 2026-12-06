/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisStrokePredictorFactory.h"

#include <KisKalmanStrokePredictor.h>
#include <KisLinearStrokePredictor.h>
#include <KisPlatformPredictionBuffer.h>
#include <KisPlatformPredictorSelection.h>
#include <KisPlatformStrokePredictor.h>

#include <KoPointerEvent.h>

#include <QtGlobal>

namespace
{
constexpr bool isIosPlatform()
{
#if defined(Q_OS_IOS)
    return true;
#else
    return false;
#endif
}

constexpr bool isAndroidPlatform()
{
#if defined(Q_OS_ANDROID)
    return true;
#else
    return false;
#endif
}
}

std::unique_ptr<KisStrokePredictor> KisStrokePredictorFactory::create(
    const KoPointerEvent &press,
    const KisStrokePredictionSettings &settings,
    const QString &predictorName,
    const QTransform &widgetToDocument)
{
    KisPlatformPredictionBuffer &buffer = KisPlatformPredictionBuffer::instance();

    const KisStrokePredictionSource platformSource =
        selectPlatformPredictionSource(isIosPlatform(),
                                       isAndroidPlatform(),
                                       buffer.strokeAvailable(),
                                       buffer.supplierInstalled(),
                                       press.isTabletEvent());

    if (platformSource != KisStrokePredictionSource::None) {
        return std::make_unique<KisPlatformStrokePredictor>(
            settings, platformSource, buffer, widgetToDocument);
    }

    if (predictorName == QStringLiteral("linear")) {
        return std::make_unique<KisLinearStrokePredictor>(settings);
    }
    if (predictorName == QStringLiteral("kalman-jerk")) {
        return std::make_unique<KisKalmanStrokePredictor>(settings, true);
    }
    return std::make_unique<KisKalmanStrokePredictor>(settings);
}
