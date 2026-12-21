/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisLatencyProbe.h"

#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#ifdef Q_OS_MACOS
#include <mach/mach_time.h>
#endif

// scripts/perf/pen-latency/analyze.py reads the probe file. It needs the
// clock frequency line, the column header, and rows in recording order with
// non-decreasing times, so that markers can be matched against PresentMon.
class KisLatencyProbeContractTest : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_dir;
    QString m_path;

    QStringList probeRows()
    {
        QFile file(m_path);
        if (!file.open(QIODevice::ReadOnly)) return {};
        QStringList rows;
        const QStringList lines = QString::fromUtf8(file.readAll())
                                      .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        for (const QString &line : lines) {
            if (line.startsWith(QLatin1Char('#')) || line.startsWith(QLatin1String("time,"))) continue;
            rows.append(line);
        }
        return rows;
    }

private Q_SLOTS:
    void initTestCase()
    {
        QVERIFY(m_dir.isValid());
        m_path = m_dir.filePath(QStringLiteral("probe.csv"));
        // The probe reads the variable once, at its first use.
        qputenv("LIBREPAINT_LATENCY_LOG", QFile::encodeName(m_path));
    }

    void writesMarkersInRecordingOrder()
    {
        QVERIFY(KisLatencyProbe::enabled());
        KisLatencyProbe::mark("outline_request", 12.5, 34.25, 7);
        KisLatencyProbe::mark("paintgl_begin");

        QStringList lines;
        // The writer thread flushes every 500 ms.
        QTRY_VERIFY_WITH_TIMEOUT(
            [&] {
                QFile file(m_path);
                if (!file.open(QIODevice::ReadOnly)) return false;
                lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
                return lines.size() >= 4;
            }(),
            5000);

        QVERIFY(lines[0].startsWith(QLatin1String("# frequency=")));
        QVERIFY(lines[0].mid(12).toLongLong() > 0);
        QCOMPARE(lines[1], QStringLiteral("time,event,x,y,extra,thread"));

        const QStringList first = lines[2].split(QLatin1Char(','));
        const QStringList second = lines[3].split(QLatin1Char(','));
        QCOMPARE(first.size(), 6);
        QCOMPARE(first[1], QStringLiteral("outline_request"));
        QCOMPARE(first[2].toDouble(), 12.5);
        QCOMPARE(first[3].toDouble(), 34.25);
        QCOMPARE(first[4], QStringLiteral("7"));
        QCOMPARE(second[1], QStringLiteral("paintgl_begin"));
        QVERIFY(second[0].toLongLong() >= first[0].toLongLong());
    }

#ifdef Q_OS_MACOS
    void recordsTheMachAbsoluteTimeClock()
    {
        mach_timebase_info_data_t info;
        QCOMPARE(mach_timebase_info(&info), KERN_SUCCESS);

        // The marker is recorded between these two readings, so its time is
        // within the interval when the probe uses the same clock as the
        // capture code. The steady clock differs by the time spent asleep.
        const quint64 before = mach_absolute_time();
        KisLatencyProbe::mark("clock_probe");
        const quint64 after = mach_absolute_time();
        const auto toNanoseconds = [&info](quint64 ticks) {
            return static_cast<qint64>(
                (static_cast<unsigned __int128>(ticks) * info.numer) / info.denom);
        };

        qint64 recorded = -1;
        // The writer thread flushes every 500 ms.
        QTRY_VERIFY_WITH_TIMEOUT(
            [&] {
                QFile file(m_path);
                if (!file.open(QIODevice::ReadOnly)) return false;
                const QList<QByteArray> lines = file.readAll().split('\n');
                for (const QByteArray &line : lines) {
                    const QList<QByteArray> fields = line.split(',');
                    if (fields.size() >= 2 && fields[1] == "clock_probe") {
                        recorded = fields[0].toLongLong();
                        return true;
                    }
                }
                return false;
            }(),
            5000);

        QVERIFY(recorded >= 0);
        QVERIFY(qAbs(recorded - toNanoseconds(before)) < 1000000);
        QVERIFY(qAbs(recorded - toNanoseconds(after)) < 1000000);
    }
#endif
    void matchesAndroidTouchEventTimeByMillisecond()
    {
        // MainActivity records getEventTimeNanos() under the millisecond
        // getEventTime() that Qt puts in QTabletEvent::timestamp(), so the ink
        // mark takes the record of the same millisecond and drops the backlog.
        KisLatencyProbe::recordAndroidTouchEventTime(1000, 111);
        KisLatencyProbe::recordAndroidTouchEventTime(1000, 222);
        KisLatencyProbe::recordAndroidTouchEventTime(1001, 333);

        QCOMPARE(KisLatencyProbe::takeAndroidTouchEventTimeNanos(999), qint64(0));
        QCOMPARE(KisLatencyProbe::takeAndroidTouchEventTimeNanos(1000), qint64(111));
        QCOMPARE(KisLatencyProbe::takeAndroidTouchEventTimeNanos(1001), qint64(333));
        QCOMPARE(KisLatencyProbe::takeAndroidTouchEventTimeNanos(1001), qint64(0));

        // A record older than the looked-up millisecond is stale backlog and
        // must not satisfy a later lookup.
        KisLatencyProbe::recordAndroidTouchEventTime(1002, 444);
        QCOMPARE(KisLatencyProbe::takeAndroidTouchEventTimeNanos(1005), qint64(0));
        QCOMPARE(KisLatencyProbe::takeAndroidTouchEventTimeNanos(1002), qint64(0));

        // A zero event time is not a record.
        KisLatencyProbe::recordAndroidTouchEventTime(1006, 0);
        QCOMPARE(KisLatencyProbe::takeAndroidTouchEventTimeNanos(1006), qint64(0));
    }

    void peeksAndroidTouchEventTimeWithoutRemovingIt()
    {
        // The Qt GUI thread marks the dequeue with the same kernel event time
        // that the input manager later takes, so the peek must return the
        // value the take returns and leave the record in place.
        KisLatencyProbe::recordAndroidTouchEventTime(2000, 555);
        QCOMPARE(KisLatencyProbe::peekAndroidTouchEventTimeNanos(1999), qint64(0));
        QCOMPARE(KisLatencyProbe::peekAndroidTouchEventTimeNanos(2000), qint64(555));
        QCOMPARE(KisLatencyProbe::peekAndroidTouchEventTimeNanos(2000), qint64(555));
        QCOMPARE(KisLatencyProbe::takeAndroidTouchEventTimeNanos(2000), qint64(555));
        QCOMPARE(KisLatencyProbe::peekAndroidTouchEventTimeNanos(2000), qint64(0));
    }

    void recordsOneStallPairOnlyForLongGaps()
    {
        QVERIFY(KisLatencyProbe::enabled());
        const QStringList before = probeRows();
        KisLatencyProbe::recordAndroidStall(true, 1000);
        KisLatencyProbe::recordAndroidStall(false, 3999999);
        QCOMPARE(probeRows().size(), before.size());

        KisLatencyProbe::recordAndroidStall(true, 5000000);
        QStringList rows;
        QTRY_COMPARE_WITH_TIMEOUT((rows = probeRows()).size(), before.size() + 2, 5000);
        const QStringList begin = rows.at(rows.size() - 2).split(QLatin1Char(','));
        const QStringList end = rows.at(rows.size() - 1).split(QLatin1Char(','));
        QCOMPARE(begin.value(1), QStringLiteral("android_ui_stall_begin"));
        QCOMPARE(begin.value(2), QStringLiteral("5000.00"));
        QCOMPARE(end.value(1), QStringLiteral("android_ui_stall_end"));
        QCOMPARE(end.value(2), QStringLiteral("5000.00"));
        QVERIFY(end.value(0).toLongLong() - begin.value(0).toLongLong() >= 4900000);
    }

    void recordsScopedIntervalDuration()
    {
        QVERIFY(KisLatencyProbe::enabled());
        const QStringList before = probeRows();
        {
            KisLatencyProbe::ScopedInterval interval("test_interval_time");
            QTest::qSleep(20);
        }
        QStringList rows;
        QTRY_COMPARE_WITH_TIMEOUT((rows = probeRows()).size(), before.size() + 1, 5000);
        const QStringList row = rows.constLast().split(QLatin1Char(','));
        QCOMPARE(row.value(1), QStringLiteral("test_interval_time"));
        // x is the elapsed microseconds, recorded at the end of the interval.
        QVERIFY(row.value(2).toDouble() >= 15000.0);
        QVERIFY(row.value(2).toDouble() < 500000.0);
    }
};

QTEST_GUILESS_MAIN(KisLatencyProbeContractTest)

#include "KisLatencyProbeContractTest.moc"
