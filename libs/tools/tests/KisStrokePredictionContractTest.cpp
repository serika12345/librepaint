/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisStrokePredictionHorizon.h"

#include <KisPredictionHorizonEstimator.h>

#include <QTest>

#include <QtGlobal>

namespace
{

bool closeTo(qreal actual, qreal expected, qreal tolerance)
{
    return qAbs(actual - expected) <= tolerance;
}

#define VERIFY_CLOSE(actual, expected, tolerance)                              \
    QVERIFY2(closeTo((actual), (expected), (tolerance)),                       \
             qPrintable(QStringLiteral("%1 is not %2").arg(qreal(actual)).arg(qreal(expected))))

} // namespace

class KisStrokePredictionContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void estimatorHorizonReplacesTheFallback();
    void estimatedHorizonReplacesTheFallback();
    void fallbackWhileTheEstimatorHasNoValue();
};

void KisStrokePredictionContractTest::estimatorHorizonReplacesTheFallback()
{
    KisPredictionHorizonEstimator estimator;
    for (int i = 0; i < KisPredictionHorizonEstimator::minimumSamples; ++i) {
        estimator.addSample(0, 30000000, KisPredictionHorizonEstimator::Kind::Measured);
    }

    const KisStrokePredictionHorizon horizon =
        resolveStrokePredictionHorizon(&estimator, 20.8);
    VERIFY_CLOSE(horizon.horizonMs, 30.0, 0.001);
    QCOMPARE(horizon.source, KisStrokePredictionHorizonSource::Measured);
}

void KisStrokePredictionContractTest::estimatedHorizonReplacesTheFallback()
{
    KisPredictionHorizonEstimator estimator;
    for (int i = 0; i < KisPredictionHorizonEstimator::minimumSamples; ++i) {
        estimator.addSample(0, 40000000, KisPredictionHorizonEstimator::Kind::Estimated);
    }

    const KisStrokePredictionHorizon horizon =
        resolveStrokePredictionHorizon(&estimator, 20.8);
    VERIFY_CLOSE(horizon.horizonMs, 40.0, 0.001);
    QCOMPARE(horizon.source, KisStrokePredictionHorizonSource::Estimated);
}

void KisStrokePredictionContractTest::fallbackWhileTheEstimatorHasNoValue()
{
    KisPredictionHorizonEstimator estimator;
    for (int i = 0; i < KisPredictionHorizonEstimator::minimumSamples - 1; ++i) {
        estimator.addSample(0, 30000000, KisPredictionHorizonEstimator::Kind::Measured);
    }

    const KisStrokePredictionHorizon horizon =
        resolveStrokePredictionHorizon(&estimator, 20.8);
    VERIFY_CLOSE(horizon.horizonMs, 20.8, 0.001);
    QCOMPARE(horizon.source, KisStrokePredictionHorizonSource::Fixed);

    const KisStrokePredictionHorizon withoutEstimator =
        resolveStrokePredictionHorizon(nullptr, 20.8);
    VERIFY_CLOSE(withoutEstimator.horizonMs, 20.8, 0.001);
    QCOMPARE(withoutEstimator.source, KisStrokePredictionHorizonSource::Fixed);
}

QTEST_GUILESS_MAIN(KisStrokePredictionContractTest)

#include "KisStrokePredictionContractTest.moc"
