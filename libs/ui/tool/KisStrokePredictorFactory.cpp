/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisStrokePredictorFactory.h"

#include <KisAospModelStrokePredictor.h>
#include <KisKalmanStrokePredictor.h>
#include <KisLinearStrokePredictor.h>
#include <KisPlatformPredictionBuffer.h>
#include <KisPlatformPredictorSelection.h>
#include <KisPlatformStrokePredictor.h>

#include <KoPointerEvent.h>

#include <QCoreApplication>
#include <QGuiApplication>
#include <QScreen>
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

    if (qEnvironmentVariable("LIBREPAINT_STROKE_PREDICTOR") == QLatin1String("aosp-model")) {
        if (KisAospModelStrokePredictor::sharedModel()) {
            qreal pixelScale = 1.0;
            if (QGuiApplication *gui = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
                QScreen *screen = QGuiApplication::screenAt(press.globalPos());
                if (!screen) screen = gui->primaryScreen();
                if (screen) pixelScale = screen->devicePixelRatio();
            }
            return std::make_unique<KisAospModelStrokePredictor>(
                settings, widgetToDocument, pixelScale);
        }
        return std::make_unique<KisKalmanStrokePredictor>(settings);
    }

    if (predictorName == QStringLiteral("linear")) {
        return std::make_unique<KisLinearStrokePredictor>(settings);
    }
    if (predictorName == QStringLiteral("kalman-jerk")) {
        return std::make_unique<KisKalmanStrokePredictor>(settings, true);
    }
    return std::make_unique<KisKalmanStrokePredictor>(settings);
}
