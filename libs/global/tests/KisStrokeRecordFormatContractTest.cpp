/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisStrokeRecordFormat.h"

#include <QTest>

#include <cmath>

namespace
{

const KisStrokeRecordKind kAllKinds[] = {
    KisStrokeRecordKind::TabletPress,
    KisStrokeRecordKind::TabletMove,
    KisStrokeRecordKind::TabletRelease,
    KisStrokeRecordKind::TabletEnterProximity,
    KisStrokeRecordKind::TabletLeaveProximity,
    KisStrokeRecordKind::MousePress,
    KisStrokeRecordKind::MouseMove,
    KisStrokeRecordKind::MouseRelease,
};

const char *const kAllKindNames[] = {
    "tablet_press",
    "tablet_move",
    "tablet_release",
    "tablet_enter",
    "tablet_leave",
    "mouse_press",
    "mouse_move",
    "mouse_release",
};

// A value written with 8 significant digits keeps a relative error below
// 5e-8, so this bound accepts the written form of any value.
bool closeEnough(double actual, double expected)
{
    const double scale = qMax(1.0, qMax(std::abs(actual), std::abs(expected)));
    return std::abs(actual - expected) <= scale * 1e-7;
}

KisStrokeRecordInfo sampleInfo()
{
    KisStrokeRecordInfo info;
    info.os = QStringLiteral("macOS");
    info.commit = QStringLiteral("741cb9378e9a2a46378ee9643d9147e3bb61e814");
    info.recordedAt = QStringLiteral("2026-12-14T12:34:56.789Z");
    info.viewWidth = 1234.5678901;
    info.viewHeight = 987.65432109;
    info.devicePixelRatio = 2.0;
    info.zoom = 0.33333333333;
    info.brushSize = 17.123456789;
    return info;
}

QVector<KisStrokeRecordSample> sampleSamples()
{
    QVector<KisStrokeRecordSample> samples;
    for (int i = 0; i < 8; ++i) {
        KisStrokeRecordSample sample;
        sample.eventMs = 1000 + i;
        sample.monotonicNs = 1234567890123 + i * 1000000;
        sample.kind = kAllKinds[i];
        sample.x = 123.4567891 + i;
        sample.y = 987.6543219 - i;
        sample.pressure = 0.123456789 + i * 0.01;
        sample.xTilt = -12.3456789;
        sample.yTilt = 56.78912345;
        sample.rotation = -45.12345678;
        sample.tangentialPressure = 0.000123456789;
        sample.buttons = i % 2;
        sample.pointerType = 2;
        sample.deviceType = i < 5 ? 1 : 3;
        samples.append(sample);
    }
    return samples;
}

} // namespace

/**
 * Contract of the JSON record of one stroke. scripts/perf/strokes/stroke_record.py
 * reads the same format, so the columns keep their order and every kind keeps
 * its name.
 */
class KisStrokeRecordFormatContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void roundTripsSamples();
    void roundTripsAnEmptyRecord();
    void writesEveryKindAsItsName();
    void rejectsBrokenRecords();
};

void KisStrokeRecordFormatContractTest::roundTripsSamples()
{
    const KisStrokeRecordInfo info = sampleInfo();
    const QVector<KisStrokeRecordSample> samples = sampleSamples();

    const QByteArray json = toJson(info, samples);

    KisStrokeRecordInfo readInfo;
    QVector<KisStrokeRecordSample> readSamples;
    QString error;
    QVERIFY2(fromJson(json, &readInfo, &readSamples, &error), qPrintable(error));

    QCOMPARE(readInfo.os, info.os);
    QCOMPARE(readInfo.commit, info.commit);
    QCOMPARE(readInfo.recordedAt, info.recordedAt);
    QVERIFY(closeEnough(readInfo.viewWidth, info.viewWidth));
    QVERIFY(closeEnough(readInfo.viewHeight, info.viewHeight));
    QVERIFY(closeEnough(readInfo.devicePixelRatio, info.devicePixelRatio));
    QVERIFY(closeEnough(readInfo.zoom, info.zoom));
    QVERIFY(closeEnough(readInfo.brushSize, info.brushSize));

    QCOMPARE(readSamples.size(), samples.size());
    for (int i = 0; i < samples.size(); ++i) {
        const KisStrokeRecordSample &expected = samples.at(i);
        const KisStrokeRecordSample &actual = readSamples.at(i);
        QCOMPARE(actual.eventMs, expected.eventMs);
        QCOMPARE(actual.monotonicNs, expected.monotonicNs);
        QCOMPARE(int(actual.kind), int(expected.kind));
        QVERIFY(closeEnough(actual.x, expected.x));
        QVERIFY(closeEnough(actual.y, expected.y));
        QVERIFY(closeEnough(actual.pressure, expected.pressure));
        QVERIFY(closeEnough(actual.xTilt, expected.xTilt));
        QVERIFY(closeEnough(actual.yTilt, expected.yTilt));
        QVERIFY(closeEnough(actual.rotation, expected.rotation));
        QVERIFY(closeEnough(actual.tangentialPressure, expected.tangentialPressure));
        QCOMPARE(actual.buttons, expected.buttons);
        QCOMPARE(actual.pointerType, expected.pointerType);
        QCOMPARE(actual.deviceType, expected.deviceType);
    }
}

void KisStrokeRecordFormatContractTest::roundTripsAnEmptyRecord()
{
    const QByteArray json = toJson(sampleInfo(), {});

    KisStrokeRecordInfo info;
    QVector<KisStrokeRecordSample> samples;
    QString error;
    QVERIFY2(fromJson(json, &info, &samples, &error), qPrintable(error));
    QCOMPARE(info.os, QStringLiteral("macOS"));
    QVERIFY(samples.isEmpty());
}

void KisStrokeRecordFormatContractTest::writesEveryKindAsItsName()
{
    for (int i = 0; i < 8; ++i) {
        KisStrokeRecordSample sample;
        sample.kind = kAllKinds[i];
        const QByteArray json = toJson(KisStrokeRecordInfo(), {sample});
        QVERIFY2(json.contains(QByteArray(kAllKindNames[i])), kAllKindNames[i]);

        QVector<KisStrokeRecordSample> samples;
        QString error;
        QVERIFY2(fromJson(json, nullptr, &samples, &error), qPrintable(error));
        QCOMPARE(samples.size(), 1);
        QCOMPARE(int(samples.at(0).kind), int(kAllKinds[i]));
    }
}

void KisStrokeRecordFormatContractTest::rejectsBrokenRecords()
{
    const QByteArray good = toJson(sampleInfo(), sampleSamples());

    const QList<QByteArray> broken = {
        // A different format name.
        QByteArray(good).replace("\"format\": \"librepaint-stroke-record\"",
                                 "\"format\": \"other\""),
        // A version that this reader does not understand.
        QByteArray(good).replace("\"version\": 1", "\"version\": 2"),
        // A column that moved or changed its name.
        QByteArray(good).replace("\"event_ms\"", "\"event_ms_x\""),
        // A row that lost a column.
        QByteArray(toJson(sampleInfo(), {})).replace("\"rows\": [\n]",
                                                     "\"rows\": [\n[1, 2]\n]"),
    };

    for (const QByteArray &json : broken) {
        KisStrokeRecordInfo info;
        QVector<KisStrokeRecordSample> samples;
        QString error;
        QCOMPARE(fromJson(json, &info, &samples, &error), false);
        QVERIFY2(!error.isEmpty(), "a rejection carries its reason");
    }
}

QTEST_GUILESS_MAIN(KisStrokeRecordFormatContractTest)

#include "KisStrokeRecordFormatContractTest.moc"
