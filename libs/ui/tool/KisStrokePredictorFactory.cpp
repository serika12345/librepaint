/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisStrokePredictorFactory.h"

#include <KisAospModelStrokePredictor.h>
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

    if (!KisAospModelStrokePredictor::sharedModel()) {
        return nullptr;
    }

    qreal pixelScale = 1.0;
    if (QGuiApplication *gui = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
        QScreen *screen = QGuiApplication::screenAt(press.globalPos());
        if (!screen) screen = gui->primaryScreen();
        if (screen) pixelScale = screen->devicePixelRatio();
    }
    return std::make_unique<KisAospModelStrokePredictor>(
        settings, widgetToDocument, pixelScale);
}
