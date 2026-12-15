/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisStrokePredictionReplay.h"

#include <QFile>
#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QPointF>
#include <QStringList>
#include <QTemporaryDir>
#include <QTest>

#include <cmath>

namespace
{
bool closeTo(qreal actual, qreal expected, qreal tolerance)
{
    return qAbs(actual - expected) <= tolerance;
}

#define VERIFY_CLOSE(actual, expected, tolerance)                              \
    QVERIFY2(closeTo((actual), (expected), (tolerance)),                       \
             qPrintable(QStringLiteral("%1 is not %2").arg(qreal(actual)).arg(qreal(expected))))

QVector<KisStrokePredictionReplayStroke> constantStroke(qreal speedPerMs,
                                                        qreal intervalMs,
                                                        int count)
{
    KisStrokePredictionReplayStroke stroke;
    for (int i = 0; i < count; ++i) {
        KisStrokePredictionReplaySample sample;
        sample.arrivalMs = intervalMs * i;
        sample.eventMs = intervalMs * i;
        sample.position = QPointF(speedPerMs * sample.eventMs, 0.0);
        sample.pressure = 1.0;
        stroke.samples.append(sample);
    }
    return {stroke};
}

/// Four events every 16.7 ms, one millisecond apart inside a burst.
QVector<KisStrokePredictionReplayStroke> burstStroke()
{
    KisStrokePredictionReplayStroke stroke;
    qreal arrivalMs = 0.0;
    for (int burst = 0; burst < 4; ++burst) {
        for (int i = 0; i < 4; ++i) {
            KisStrokePredictionReplaySample sample;
            sample.arrivalMs = arrivalMs;
            sample.eventMs = arrivalMs;
            sample.position = QPointF(5.0 * arrivalMs, 0.0);
            sample.pressure = 1.0;
            stroke.samples.append(sample);
            arrivalMs += 1.0;
        }
        arrivalMs += 13.7;
    }
    return {stroke};
}

QVector<KisStrokePredictionReplayStroke> circularStroke(qreal radius,
                                                        qreal speedPerMs,
                                                        qreal intervalMs,
                                                        int count,
                                                        bool clockwise)
{
    KisStrokePredictionReplayStroke stroke;
    const qreal angularStep = speedPerMs * intervalMs / radius;
    for (int i = 0; i < count; ++i) {
        KisStrokePredictionReplaySample sample;
        sample.arrivalMs = intervalMs * i;
        sample.eventMs = intervalMs * i;
        const qreal angle = (clockwise ? -1.0 : 1.0) * angularStep * i;
        sample.position = QPointF(radius * std::cos(angle), radius * std::sin(angle));
        sample.pressure = 1.0;
        stroke.samples.append(sample);
    }
    return {stroke};
}

QVector<KisStrokePredictionReplayStroke> sineStroke(qreal amplitude,
                                                    qreal wavelength,
                                                    qreal xSpeedPerMs,
                                                    qreal intervalMs,
                                                    int count)
{
    KisStrokePredictionReplayStroke stroke;
    const qreal waveNumber = 2.0 * std::acos(-1.0) / wavelength;
    for (int i = 0; i < count; ++i) {
        const qreal timeMs = intervalMs * i;
        const qreal x = xSpeedPerMs * timeMs;
        KisStrokePredictionReplaySample sample;
        sample.arrivalMs = timeMs;
        sample.eventMs = timeMs;
        sample.position = QPointF(x, amplitude * std::sin(waveNumber * x));
        sample.pressure = 1.0;
        stroke.samples.append(sample);
    }
    return {stroke};
}
} // namespace

class KisStrokePredictionReplayContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void stopOvershootFollowsTheCap();
    void fixedExpiryDoesNotExpireMidStroke();
    void shorterExpiryShortensTheVisibleStop();
    void expiryBelowTheArrivalGapExpiresMidStroke();
    void gapExpiryExpiresBetweenBursts();
    void decelerationFactorKeepsSteadyAhead();
    void cappedPredictionErrorIsTheLeadMinusTheCap();
    void validPredictionsAreCounted();
    void sampleDumpWritesOneRowPerPredictedSample();
    void curveMetricsSeparateTheOutwardAndAlongError();
    void curvePeakCurvatureIsTheTopTenPercent();
    void curveMetricsAreInTheReportJson();
    void aospModelPredictorRunsAndStopsAtTheModelLength();
};

void KisStrokePredictionReplayContractTest::stopOvershootFollowsTheCap()
{
    const QVector<KisStrokePredictionReplayStroke> strokes =
        constantStroke(5.0, 4.17, 8);

    KisStrokePredictionReplaySettings settings;
    settings.capDiameters = 0.0;

    KisStrokePredictionReplayReport withoutCap =
        runKisStrokePredictionReplay(strokes, settings);
    QCOMPARE(withoutCap.stopOvershootPx.n, 1);
    VERIFY_CLOSE(withoutCap.stopOvershootPx.max, 5.0 * 16.7, 2.0);

    settings.capDiameters = 3.0;
    settings.diameter = 10.0;

    KisStrokePredictionReplayReport withCap =
        runKisStrokePredictionReplay(strokes, settings);
    QCOMPARE(withCap.stopOvershootPx.n, 1);
    VERIFY_CLOSE(withCap.stopOvershootPx.max, 30.0, 1.0);
}

void KisStrokePredictionReplayContractTest::fixedExpiryDoesNotExpireMidStroke()
{
    KisStrokePredictionReplaySettings settings;
    settings.gapExpiry = false;

    const QVector<KisStrokePredictionReplayStroke> strokes =
        constantStroke(5.0, 4.17, 8);

    const KisStrokePredictionReplayReport report =
        runKisStrokePredictionReplay(strokes, settings);

    QCOMPARE(report.midStrokeExpiry.n, 1);
    VERIFY_CLOSE(report.midStrokeExpiry.max, 0.0, 0.0);
}

void KisStrokePredictionReplayContractTest::shorterExpiryShortensTheVisibleStop()
{
    const QVector<KisStrokePredictionReplayStroke> strokes =
        constantStroke(5.0, 4.0, 8);

    KisStrokePredictionReplaySettings longExpiry;
    longExpiry.expiryMs = 20.0;

    KisStrokePredictionReplaySettings shortExpiry;
    shortExpiry.expiryMs = 5.0;

    const KisStrokePredictionReplayReport longReport =
        runKisStrokePredictionReplay(strokes, longExpiry);
    const KisStrokePredictionReplayReport shortReport =
        runKisStrokePredictionReplay(strokes, shortExpiry);

    QCOMPARE(longReport.stopVisibleMs.n, 1);
    QCOMPARE(shortReport.stopVisibleMs.n, 1);
    QVERIFY(shortReport.stopVisibleMs.max < longReport.stopVisibleMs.max);

    const QJsonObject json =
        kisStrokePredictionReplayReportJson(shortReport, shortExpiry);
    QCOMPARE(json.value(QStringLiteral("replay.stop_visible_ms"))
                 .toObject()
                 .value(QStringLiteral("max"))
                 .toDouble(),
             double(shortReport.stopVisibleMs.max));
    QVERIFY(json.contains(QStringLiteral("replay.stop_excess_area_px_ms")));
}

void KisStrokePredictionReplayContractTest::expiryBelowTheArrivalGapExpiresMidStroke()
{
    // One sample per frame: the idle gap is the frame interval.
    const QVector<KisStrokePredictionReplayStroke> strokes =
        constantStroke(5.0, 16.7, 8);

    KisStrokePredictionReplaySettings below;
    below.expiryMs = 16.0;

    const KisStrokePredictionReplayReport expired =
        runKisStrokePredictionReplay(strokes, below);
    QCOMPARE(expired.midStrokeExpiry.n, 1);
    QVERIFY(expired.midStrokeExpiry.sum >= 1.0);

    KisStrokePredictionReplaySettings above;
    above.expiryMs = 17.0;

    const KisStrokePredictionReplayReport kept =
        runKisStrokePredictionReplay(strokes, above);
    VERIFY_CLOSE(kept.midStrokeExpiry.sum, 0.0, 0.0);
}

void KisStrokePredictionReplayContractTest::gapExpiryExpiresBetweenBursts()
{
    const QVector<KisStrokePredictionReplayStroke> strokes = burstStroke();

    KisStrokePredictionReplaySettings gapSettings;
    gapSettings.gapExpiry = true;
    const KisStrokePredictionReplayReport gap =
        runKisStrokePredictionReplay(strokes, gapSettings);
    QCOMPARE(gap.midStrokeExpiry.n, 1);
    QVERIFY(gap.midStrokeExpiry.max >= 1.0);

    KisStrokePredictionReplaySettings fixedSettings;
    fixedSettings.gapExpiry = false;
    const KisStrokePredictionReplayReport fixed =
        runKisStrokePredictionReplay(strokes, fixedSettings);
    QCOMPARE(fixed.midStrokeExpiry.n, 1);
    VERIFY_CLOSE(fixed.midStrokeExpiry.max, 0.0, 0.0);
}

void KisStrokePredictionReplayContractTest::decelerationFactorKeepsSteadyAhead()
{
    const QVector<KisStrokePredictionReplayStroke> strokes =
        constantStroke(5.0, 4.0, 10);

    KisStrokePredictionReplaySettings withDecel;
    withDecel.decel = true;

    KisStrokePredictionReplaySettings withoutDecel;
    withoutDecel.decel = false;

    const KisStrokePredictionReplayReport on =
        runKisStrokePredictionReplay(strokes, withDecel);
    const KisStrokePredictionReplayReport off =
        runKisStrokePredictionReplay(strokes, withoutDecel);

    QVERIFY(on.aheadPx.n > 0);
    QCOMPARE(on.aheadPx.n, off.aheadPx.n);
    VERIFY_CLOSE(on.aheadPx.p50, off.aheadPx.p50, 1e-9);
}

/// A steady stroke whose lead over one horizon exceeds the cap: the error to
/// the real point one horizon later is the lead minus the cap.
void KisStrokePredictionReplayContractTest::cappedPredictionErrorIsTheLeadMinusTheCap()
{
    const qreal speed = 5.0;
    const QVector<KisStrokePredictionReplayStroke> strokes =
        constantStroke(speed, 4.17, 20);

    KisStrokePredictionReplaySettings settings;
    settings.capDiameters = 3.0;
    settings.diameter = 10.0;

    const qreal lead = speed * settings.horizonMs;
    const qreal cap = settings.capDiameters * settings.diameter;
    QVERIFY(lead > cap);

    const KisStrokePredictionReplayReport report =
        runKisStrokePredictionReplay(strokes, settings);

    QVERIFY(report.predictionErrorPx.n > 0);
    VERIFY_CLOSE(report.predictionErrorPx.p50, lead - cap, 1.0);
}

void KisStrokePredictionReplayContractTest::validPredictionsAreCounted()
{
    const QVector<KisStrokePredictionReplayStroke> strokes =
        constantStroke(5.0, 4.17, 8);

    KisStrokePredictionReplaySettings settings;

    const KisStrokePredictionReplayReport report =
        runKisStrokePredictionReplay(strokes, settings);

    QCOMPARE(report.predictionSamples, 8);
    QVERIFY(report.validPredictions > 0);
    QVERIFY(report.validPredictions <= report.predictionSamples);

    const QJsonObject json =
        kisStrokePredictionReplayReportJson(report, settings);
    const QJsonObject counted =
        json.value(QStringLiteral("replay.valid_predictions")).toObject();
    QCOMPARE(counted.value(QStringLiteral("valid")).toInt(),
             report.validPredictions);
    QCOMPARE(counted.value(QStringLiteral("samples")).toInt(),
             report.predictionSamples);

    const QVector<KisStrokePredictionReplayStroke> single =
        constantStroke(5.0, 4.17, 1);
    const KisStrokePredictionReplayReport one =
        runKisStrokePredictionReplay(single, settings);
    QCOMPARE(one.predictionSamples, 1);
    QCOMPARE(one.validPredictions, 0);
}

void KisStrokePredictionReplayContractTest::sampleDumpWritesOneRowPerPredictedSample()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("samples.csv"));

    const QVector<KisStrokePredictionReplayStroke> strokes =
        constantStroke(5.0, 4.17, 10);

    KisStrokePredictionReplaySettings settings;
    settings.predictor = QStringLiteral("kalman");
    settings.dumpSamples = true;

    const KisStrokePredictionReplayReport report =
        runKisStrokePredictionReplay(strokes, settings);
    QCOMPARE(report.samples.size(), report.predictionSamples);

    QString error;
    QVERIFY2(writeKisStrokePredictionReplaySamples(path, report.samples, &error),
             qPrintable(error));

    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
    const QStringList lines =
        QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    QCOMPARE(lines.size(), report.samples.size() + 1);
    QCOMPARE(lines.constFirst(),
             QStringLiteral("stroke,index,event_ms,arrival_ms,x,y,valid,speed,confidence"));

    int validRows = 0;
    for (int i = 1; i < lines.size(); ++i) {
        const QStringList fields = lines.at(i).split(QLatin1Char(','));
        QCOMPARE(fields.size(), 9);
        if (fields.at(6) == QStringLiteral("1")) {
            QVERIFY(fields.at(8).toDouble() > 0.0);
            ++validRows;
        }
    }
    QVERIFY(validRows > 0);
}

void KisStrokePredictionReplayContractTest::curveMetricsSeparateTheOutwardAndAlongError()
{
    const QVector<KisStrokePredictionReplayStroke> straight =
        constantStroke(3.0, 4.0, 60);

    KisStrokePredictionReplaySettings settings;
    settings.predictor = QStringLiteral("linear");
    settings.horizonMs = 50.0;
    settings.capDiameters = 0.0;

    const KisStrokePredictionReplayReport steady =
        runKisStrokePredictionReplay(straight, settings);
    QVERIFY(steady.curveOutwardPx.n > 0);
    QCOMPARE(steady.curvePeakOutwardPx.n, 0);
    QCOMPARE(steady.curvePeakAlongPx.n, 0);
    VERIFY_CLOSE(steady.curveOutwardPx.p50, 0.0, 0.05);
    VERIFY_CLOSE(steady.curveAlongPx.p50, 0.0, 0.05);

    // A cap shortens the prediction behind the real point one horizon later:
    // the along error is negative in the travel direction.
    settings.capDiameters = 1.0;
    settings.diameter = 5.0;
    const KisStrokePredictionReplayReport capped =
        runKisStrokePredictionReplay(straight, settings);
    QVERIFY(capped.curveAlongPx.n > 0);
    VERIFY_CLOSE(capped.curveAlongPx.p50, 5.0 - 3.0 * 50.0, 2.0);
    VERIFY_CLOSE(capped.curveOutwardPx.p50, 0.0, 0.05);

    // A linear prediction of a constant turn leaves the circle outward on
    // both turn directions.
    settings.capDiameters = 0.0;
    settings.horizonMs = 33.3;
    for (bool clockwise : {false, true}) {
        const QVector<KisStrokePredictionReplayStroke> circle =
            circularStroke(100.0, 3.0, 4.0, 120, clockwise);
        const KisStrokePredictionReplayReport report =
            runKisStrokePredictionReplay(circle, settings);
        QVERIFY(report.curvePeakOutwardPx.n > 0);
        QCOMPARE(report.curveOutwardPx.n, 0);
        QVERIFY2(report.curvePeakOutwardPx.p50 > 1.0,
                 qPrintable(QStringLiteral("outward was %1")
                                .arg(report.curvePeakOutwardPx.p50)));
    }
}

void KisStrokePredictionReplayContractTest::curvePeakCurvatureIsTheTopTenPercent()
{
    KisStrokePredictionReplaySettings settings;
    settings.predictor = QStringLiteral("linear");
    settings.horizonMs = 33.3;
    settings.capDiameters = 0.0;

    const QVector<KisStrokePredictionReplayStroke> sine =
        sineStroke(40.0, 300.0, 2.0, 4.0, 500);
    const KisStrokePredictionReplayReport report =
        runKisStrokePredictionReplay(sine, settings);

    QVERIFY(report.curvePeakOutwardPx.n > 0);
    QVERIFY(report.curveOutwardPx.n > 0);
    QVERIFY(report.curvePeakOutwardPx.n < report.curveOutwardPx.n);
    QVERIFY2(report.curvePeakOutwardPx.p50 > report.curveOutwardPx.p50,
             qPrintable(QStringLiteral("peak %1 is not above rest %2")
                            .arg(report.curvePeakOutwardPx.p50)
                            .arg(report.curveOutwardPx.p50)));
    QVERIFY(report.curvePeakOutwardPx.p50 > 0.0);
}

void KisStrokePredictionReplayContractTest::curveMetricsAreInTheReportJson()
{
    KisStrokePredictionReplaySettings settings;
    settings.predictor = QStringLiteral("linear");
    settings.horizonMs = 33.3;
    settings.capDiameters = 0.0;

    const QVector<KisStrokePredictionReplayStroke> circle =
        circularStroke(100.0, 3.0, 4.0, 120, false);
    const KisStrokePredictionReplayReport report =
        runKisStrokePredictionReplay(circle, settings);
    const QJsonObject json = kisStrokePredictionReplayReportJson(report, settings);

    const QList<QPair<QString, KisStrokePredictionReplayStat>> stats = {
        {QStringLiteral("replay.curve_outward_px"), report.curveOutwardPx},
        {QStringLiteral("replay.curve_along_px"), report.curveAlongPx},
        {QStringLiteral("replay.curve_peak_outward_px"), report.curvePeakOutwardPx},
        {QStringLiteral("replay.curve_peak_along_px"), report.curvePeakAlongPx},
    };
    for (const auto &entry : stats) {
        QVERIFY(json.contains(entry.first));
        const QJsonObject object = json.value(entry.first).toObject();
        QCOMPARE(object.value(QStringLiteral("n")).toInt(), entry.second.n);
        QCOMPARE(object.value(QStringLiteral("p50")).toDouble(), double(entry.second.p50));
        QCOMPARE(object.value(QStringLiteral("p95")).toDouble(), double(entry.second.p95));
        QCOMPARE(object.value(QStringLiteral("max")).toDouble(), double(entry.second.max));
    }
}

void KisStrokePredictionReplayContractTest::aospModelPredictorRunsAndStopsAtTheModelLength()
{
    const QByteArray previousModel = qgetenv("LIBREPAINT_AOSP_MODEL_FILE");
    const QByteArray previousPixelScale = qgetenv("LIBREPAINT_AOSP_PIXEL_SCALE");
    const QByteArray previousResample = qgetenv("LIBREPAINT_AOSP_RESAMPLE_HZ");
    const QByteArray previousPruning = qgetenv("LIBREPAINT_AOSP_JERK_PRUNING");
    qputenv("LIBREPAINT_AOSP_MODEL_FILE", QByteArray(AOSP_MODEL_PATH));
    qunsetenv("LIBREPAINT_AOSP_PIXEL_SCALE");
    qunsetenv("LIBREPAINT_AOSP_RESAMPLE_HZ");
    qunsetenv("LIBREPAINT_AOSP_JERK_PRUNING");

    const QVector<KisStrokePredictionReplayStroke> circle =
        circularStroke(100.0, 3.0, 4.0, 120, false);

    KisStrokePredictionReplaySettings settings;
    settings.predictor = QStringLiteral("aosp-model");
    settings.horizonMs = 50.0;
    settings.capDiameters = 0.0;
    QCOMPARE(settings.pixelScale, 2.0);

    const KisStrokePredictionReplayReport longHorizon =
        runKisStrokePredictionReplay(circle, settings);
    QVERIFY(longHorizon.validPredictions > 0);
    QVERIFY(longHorizon.curvePeakOutwardPx.n > 0);

    settings.horizonMs = 25.0;
    const KisStrokePredictionReplayReport cappedHorizon =
        runKisStrokePredictionReplay(circle, settings);
    QVERIFY(cappedHorizon.validPredictions > 0);
    QVERIFY(cappedHorizon.curvePeakOutwardPx.n > 0);

    settings.horizonMs = 16.7;
    const KisStrokePredictionReplayReport shortHorizon =
        runKisStrokePredictionReplay(circle, settings);
    QVERIFY(qAbs(longHorizon.curvePeakAlongPx.p95 - shortHorizon.curvePeakAlongPx.p95) > 1e-6);

    settings.horizonMs = 50.0;
    settings.pixelScale = 1.5;
    const QJsonObject json = kisStrokePredictionReplayReportJson(longHorizon, settings);
    const QJsonObject arguments = json.value(QStringLiteral("arguments")).toObject();
    QCOMPARE(arguments.value(QStringLiteral("predictor")).toString(),
             QStringLiteral("aosp-model"));
    QCOMPARE(arguments.value(QStringLiteral("pixel_scale")).toDouble(), 1.5);

    if (previousModel.isEmpty()) qunsetenv("LIBREPAINT_AOSP_MODEL_FILE");
    else qputenv("LIBREPAINT_AOSP_MODEL_FILE", previousModel);
    if (previousPixelScale.isEmpty()) qunsetenv("LIBREPAINT_AOSP_PIXEL_SCALE");
    else qputenv("LIBREPAINT_AOSP_PIXEL_SCALE", previousPixelScale);
    if (previousResample.isEmpty()) qunsetenv("LIBREPAINT_AOSP_RESAMPLE_HZ");
    else qputenv("LIBREPAINT_AOSP_RESAMPLE_HZ", previousResample);
    if (previousPruning.isEmpty()) qunsetenv("LIBREPAINT_AOSP_JERK_PRUNING");
    else qputenv("LIBREPAINT_AOSP_JERK_PRUNING", previousPruning);
}

QTEST_GUILESS_MAIN(KisStrokePredictionReplayContractTest)

#include "KisStrokePredictionReplayContractTest.moc"
