/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisStrokePrediction.h"
#include "KisStrokeSampleHistory.h"

#include <QPointF>
#include <QString>
#include <QTest>
#include <QVector>

#include <algorithm>
#include <cmath>

namespace
{
constexpr qreal Tolerance = 1e-9;

struct Sample {
    QPointF position;
    qreal timeMs = 0.0;
    qreal pressure = 1.0;
};

qreal historyKeepMs(const KisStrokePredictionSettings &settings)
{
    return std::max(settings.velocityWindowMs, settings.decelLongWindowMs);
}

/// Feed the samples to the history and compare the anchor polyline with the
/// positions the anchor rule expects.
bool anchorMatches(const QString &caseName, const QVector<Sample> &samples,
                   const KisStrokePredictionSettings &settings,
                   const QVector<QPointF> &expected, QString *error)
{
    KisStrokeSampleHistory history(historyKeepMs(settings), settings.anchorMs, settings.gapResetMs);

    for (const Sample &sample : samples) {
        history.add(sample.position, sample.timeMs, sample.pressure);
    }

    const QVector<QPointF> actual = history.anchorPolyline();
    if (actual.size() != expected.size()) {
        *error = QStringLiteral("%1: the anchor has %2 points, the contract is %3")
                     .arg(caseName).arg(actual.size()).arg(expected.size());
        return false;
    }
    for (int point = 0; point < expected.size(); ++point) {
        if (std::abs(actual.at(point).x() - expected.at(point).x()) > Tolerance
            || std::abs(actual.at(point).y() - expected.at(point).y()) > Tolerance) {
            *error = QStringLiteral("%1: point %2 differs").arg(caseName).arg(point);
            return false;
        }
    }

    return true;
}

QVector<Sample> constantSpeed(qreal speed, qreal intervalMs, int count)
{
    QVector<Sample> samples;
    for (int i = 0; i < count; ++i) {
        const qreal time = intervalMs * i;
        samples.append({QPointF(speed * time, 0.0), time, 1.0});
    }
    return samples;
}

QVector<QPointF> linePositions(qreal firstX, qreal lastX, qreal step)
{
    QVector<QPointF> positions;
    for (qreal x = firstX; x <= lastX + 1e-9; x += step) {
        positions.append(QPointF(x, 0.0));
    }
    return positions;
}
} // namespace

class KisStrokeSampleHistoryContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void anchorKeepsTheSamplesWithinTheAnchorWindow();
    void anchorWithAShortWindowKeepsFewerSamples();
    void anchorStartsAfterATrim();
    void anchorRestartsAfterAGap();
    void sameTimeReplacesThePreviousSample();
    void aGapRestartsTheHistory();
    void aTimeGoingBackwardsRestartsTheHistory();
    void oldPointsAreTrimmed();
    void thePointCountIsCappedAt64();
};

void KisStrokeSampleHistoryContractTest::anchorKeepsTheSamplesWithinTheAnchorWindow()
{
    const QVector<Sample> samples = constantSpeed(2.0, 4.0, 12);

    QString error;
    QVERIFY2(anchorMatches(QStringLiteral("constant speed"), samples,
                           KisStrokePredictionSettings(),
                           linePositions(40.0, 88.0, 8.0), &error),
             qPrintable(error));
}

void KisStrokeSampleHistoryContractTest::anchorWithAShortWindowKeepsFewerSamples()
{
    KisStrokePredictionSettings settings;
    settings.anchorMs = 10.0;

    QString error;
    QVERIFY2(anchorMatches(QStringLiteral("short anchor"), constantSpeed(2.0, 4.0, 12),
                           settings, linePositions(72.0, 88.0, 8.0), &error),
             qPrintable(error));
}

void KisStrokeSampleHistoryContractTest::anchorStartsAfterATrim()
{
    QString error;
    QVERIFY2(anchorMatches(QStringLiteral("trim"), constantSpeed(1.0, 4.0, 40),
                           KisStrokePredictionSettings(),
                           linePositions(132.0, 156.0, 4.0), &error),
             qPrintable(error));
}

void KisStrokeSampleHistoryContractTest::anchorRestartsAfterAGap()
{
    QVector<Sample> samples = constantSpeed(2.0, 4.0, 5);
    samples.append({QPointF(10.0, 0.0), 60.0, 1.0});
    samples.append({QPointF(20.0, 0.0), 64.0, 1.0});
    samples.append({QPointF(30.0, 0.0), 68.0, 1.0});

    QString error;
    QVERIFY2(anchorMatches(QStringLiteral("gap"), samples,
                           KisStrokePredictionSettings(),
                           linePositions(10.0, 30.0, 10.0), &error),
             qPrintable(error));
}

void KisStrokeSampleHistoryContractTest::sameTimeReplacesThePreviousSample()
{
    KisStrokeSampleHistory history(12.0, 24.0, 20.0);

    QVERIFY(!history.add(QPointF(0.0, 0.0), 0.0, 1.0));
    QVERIFY(!history.add(QPointF(10.0, 0.0), 10.0, 1.0));

    QCOMPARE(history.size(), 2);
    QVERIFY(!history.add(QPointF(12.0, 3.0), 10.0, 0.5));

    QCOMPARE(history.size(), 2);
    QCOMPARE(history.latest().position, QPointF(12.0, 3.0));
    QCOMPARE(history.latest().time, 10.0);
    QCOMPARE(history.latest().pressure, 0.5);
}

void KisStrokeSampleHistoryContractTest::aGapRestartsTheHistory()
{
    KisStrokeSampleHistory history(12.0, 24.0, 20.0);

    history.add(QPointF(0.0, 0.0), 0.0, 1.0);
    QVERIFY(!history.add(QPointF(10.0, 0.0), 10.0, 1.0));
    QVERIFY(history.add(QPointF(20.0, 0.0), 30.0, 1.0));

    QCOMPARE(history.size(), 1);
    QCOMPARE(history.latest().position, QPointF(20.0, 0.0));
}

void KisStrokeSampleHistoryContractTest::aTimeGoingBackwardsRestartsTheHistory()
{
    KisStrokeSampleHistory history(12.0, 24.0, 20.0);

    history.add(QPointF(0.0, 0.0), 10.0, 1.0);
    QVERIFY(history.add(QPointF(20.0, 0.0), 0.0, 1.0));

    QCOMPARE(history.size(), 1);
    QCOMPARE(history.latest().time, 0.0);
}

void KisStrokeSampleHistoryContractTest::oldPointsAreTrimmed()
{
    // The kept span is the largest of keepMs, anchorMs and gapResetMs, so the
    // 24 ms of the default anchor leaves the points from 176 ms to 196 ms.
    KisStrokeSampleHistory history(12.0, 24.0, 20.0);
    for (int i = 0; i <= 49; ++i) {
        history.add(QPointF(4.0 * i, 0.0), 4.0 * i, 1.0);
    }

    QCOMPARE(history.size(), 7);
}

void KisStrokeSampleHistoryContractTest::thePointCountIsCappedAt64()
{
    KisStrokeSampleHistory history(500.0, 24.0, 500.0);
    for (int i = 0; i < 100; ++i) {
        history.add(QPointF(i, 0.0), i, 1.0);
    }

    QCOMPARE(history.size(), 64);
}

QTEST_GUILESS_MAIN(KisStrokeSampleHistoryContractTest)

#include "KisStrokeSampleHistoryContractTest.moc"
