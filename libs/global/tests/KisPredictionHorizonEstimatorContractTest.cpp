/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisPredictionHorizonEstimator.h"

#include <QTest>

#include <cmath>

// The estimator turns the delay between pen input and the displayed frame
// into the horizon of the prediction line on each canvas. The window, the
// preference of measured samples, the quantile and the clamp to the
// predictor's range are the contract of the tool and the canvas.
class KisPredictionHorizonEstimatorContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void quantileInterpolatesTheDelay()
    {
        KisPredictionHorizonEstimator estimator(0.4);
        for (int i = 1; i <= 10; ++i) {
            estimator.addSample(0, qint64(i) * 10000000, KisPredictionHorizonEstimator::Kind::Measured);
        }

        qreal horizonMs = 0.0;
        KisPredictionHorizonEstimator::Kind kind = KisPredictionHorizonEstimator::Kind::Estimated;
        QVERIFY(estimator.horizonMs(&horizonMs, &kind));
        // The delays are 10 to 100 ms; 0.4 of nine steps is 3.6, between 40
        // and 50 ms.
        QVERIFY(std::abs(horizonMs - 46.0) < 0.001);
        QCOMPARE(kind, KisPredictionHorizonEstimator::Kind::Measured);
    }

    void noValueBeforeEightSamples()
    {
        KisPredictionHorizonEstimator estimator;
        for (int i = 0; i < 7; ++i) {
            estimator.addSample(0, 30000000, KisPredictionHorizonEstimator::Kind::Measured);
        }

        qreal horizonMs = 0.0;
        QVERIFY(!estimator.horizonMs(&horizonMs));

        estimator.addSample(0, 30000000, KisPredictionHorizonEstimator::Kind::Measured);
        QVERIFY(estimator.horizonMs(&horizonMs));
        QVERIFY(std::abs(horizonMs - 30.0) < 0.001);
    }

    void measuredSamplesReplaceEstimatedOnes()
    {
        KisPredictionHorizonEstimator estimator(0.5);
        for (int i = 0; i < 8; ++i) {
            estimator.addSample(0, 30000000, KisPredictionHorizonEstimator::Kind::Estimated);
        }

        qreal horizonMs = 0.0;
        KisPredictionHorizonEstimator::Kind kind = KisPredictionHorizonEstimator::Kind::Measured;
        QVERIFY(estimator.horizonMs(&horizonMs, &kind));
        QCOMPARE(kind, KisPredictionHorizonEstimator::Kind::Estimated);
        QVERIFY(std::abs(horizonMs - 30.0) < 0.001);

        for (int i = 0; i < 7; ++i) {
            estimator.addSample(0, 50000000, KisPredictionHorizonEstimator::Kind::Measured);
        }

        QVERIFY(estimator.horizonMs(&horizonMs, &kind));
        QCOMPARE(kind, KisPredictionHorizonEstimator::Kind::Estimated);
        QVERIFY(std::abs(horizonMs - 30.0) < 0.001);

        estimator.addSample(0, 50000000, KisPredictionHorizonEstimator::Kind::Measured);
        QVERIFY(estimator.horizonMs(&horizonMs, &kind));
        QCOMPARE(kind, KisPredictionHorizonEstimator::Kind::Measured);
        QVERIFY(std::abs(horizonMs - 50.0) < 0.001);
    }

    void windowKeepsTheNewest120Samples()
    {
        KisPredictionHorizonEstimator estimator(0.9);
        for (int i = 0; i < 120; ++i) {
            estimator.addSample(0, 10000000, KisPredictionHorizonEstimator::Kind::Measured);
        }
        QCOMPARE(estimator.sampleCount(), 120);

        for (int i = 0; i < 12; ++i) {
            estimator.addSample(0, 50000000, KisPredictionHorizonEstimator::Kind::Measured);
        }
        QCOMPARE(estimator.sampleCount(), 120);

        qreal horizonMs = 0.0;
        QVERIFY(estimator.horizonMs(&horizonMs));
        // 108 samples at 10 ms and 12 at 50 ms: 0.9 of 119 steps is 107.1,
        // between the 10 ms at index 107 and the 50 ms at index 108.
        QVERIFY(std::abs(horizonMs - 14.0) < 0.001);

        estimator.addSample(0, 50000000, KisPredictionHorizonEstimator::Kind::Measured);
        QVERIFY(estimator.horizonMs(&horizonMs));
        // 107 samples at 10 ms and 13 at 50 ms: index 107 now holds 50 ms.
        QVERIFY(std::abs(horizonMs - 50.0) < 0.001);
    }

    void dropsSamplesOutsideTheDelayRange()
    {
        KisPredictionHorizonEstimator estimator;
        estimator.addSample(0, 0, KisPredictionHorizonEstimator::Kind::Measured);
        estimator.addSample(1000000, 0, KisPredictionHorizonEstimator::Kind::Measured);
        estimator.addSample(0, 1000000001, KisPredictionHorizonEstimator::Kind::Measured);
        QCOMPARE(estimator.sampleCount(), 0);

        qreal horizonMs = 0.0;
        QVERIFY(!estimator.horizonMs(&horizonMs));

        for (int i = 0; i < 8; ++i) {
            estimator.addSample(0, 30000000, KisPredictionHorizonEstimator::Kind::Measured);
        }
        estimator.addSample(0, 0, KisPredictionHorizonEstimator::Kind::Measured);
        QCOMPARE(estimator.sampleCount(), 8);
    }

    void clampsToThePredictionRange()
    {
        KisPredictionHorizonEstimator shortDelayEstimator;
        for (int i = 0; i < 8; ++i) {
            shortDelayEstimator.addSample(0, 2000000, KisPredictionHorizonEstimator::Kind::Measured);
        }
        qreal horizonMs = 0.0;
        QVERIFY(shortDelayEstimator.horizonMs(&horizonMs));
        QVERIFY(std::abs(horizonMs - 8.0) < 0.001);

        KisPredictionHorizonEstimator longDelayEstimator;
        for (int i = 0; i < 8; ++i) {
            longDelayEstimator.addSample(0, 200000000, KisPredictionHorizonEstimator::Kind::Measured);
        }
        QVERIFY(longDelayEstimator.horizonMs(&horizonMs));
        QVERIFY(std::abs(horizonMs - 60.0) < 0.001);
    }

    void recordsTheNewestInput()
    {
        KisPredictionHorizonEstimator estimator;
        QCOMPARE(estimator.latestInputNs(), qint64(-1));

        estimator.recordInputNs(123456789);
        QCOMPARE(estimator.latestInputNs(), qint64(123456789));

        estimator.addSample(0, 30000000, KisPredictionHorizonEstimator::Kind::Measured);
        estimator.reset();
        QCOMPARE(estimator.latestInputNs(), qint64(-1));
        QCOMPARE(estimator.sampleCount(), 0);
    }
};

QTEST_GUILESS_MAIN(KisPredictionHorizonEstimatorContractTest)

#include "KisPredictionHorizonEstimatorContractTest.moc"
