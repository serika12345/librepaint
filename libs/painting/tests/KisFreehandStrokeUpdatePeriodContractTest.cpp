/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <strokes/KisFreehandStrokeUpdatePeriod.h>

#include <QTest>

// FreehandStrokeStrategy::tryDoUpdate() skips an attempt whose period has not
// elapsed, and an attempt that found no prepared dabs adds no update work.
// The period timer must keep running through such an attempt, so the next
// attempt sees the whole elapsed time.
class KisFreehandStrokeUpdatePeriodContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void nanosecondComparisonReachesAOneMillisecondPeriod();
    void skippedAttemptKeepsTheOriginForTheNextAttempt();
};

void KisFreehandStrokeUpdatePeriodContractTest::nanosecondComparisonReachesAOneMillisecondPeriod()
{
    // elapsed() truncates to milliseconds, so a 1 ms period used to need
    // 2 ms or more. The nanosecond comparison reaches the period exactly.
    QVERIFY(!KisFreehandStrokeUpdatePeriod::isUpdateDue(1'000'000, 1, false, false));
    QVERIFY(KisFreehandStrokeUpdatePeriod::isUpdateDue(1'000'001, 1, false, false));
    QVERIFY(!KisFreehandStrokeUpdatePeriod::isUpdateDue(10'000'000, 10, false, false));
    QVERIFY(KisFreehandStrokeUpdatePeriod::isUpdateDue(10'000'001, 10, false, false));
    QVERIFY(KisFreehandStrokeUpdatePeriod::isUpdateDue(0, 40, true, false));
    QVERIFY(KisFreehandStrokeUpdatePeriod::isUpdateDue(0, 40, false, true));
}

void KisFreehandStrokeUpdatePeriodContractTest::skippedAttemptKeepsTheOriginForTheNextAttempt()
{
    // Replay the sequence of lnxproj2: the point job asks for an update 2.000
    // ms after the previous one, the dabs are not prepared yet, so the
    // attempt adds no work. The dab job finishes 0.030 ms later and asks
    // again.
    qint64 originNs = 0;
    const auto attempt = [&originNs](qint64 nowNs, bool workAdded, bool restartOnGo) {
        if (!KisFreehandStrokeUpdatePeriod::isUpdateDue(
                nowNs - originNs, 1, false, false)) {
            return false;
        }
        if (KisFreehandStrokeUpdatePeriod::restartsTimer(workAdded, restartOnGo)) {
            originNs = nowNs;
        }
        return workAdded;
    };

    QVERIFY(!attempt(2'000'000, false, true));
    QCOMPARE(originNs, qint64(0));
    QVERIFY(attempt(2'030'000, true, true));
    QCOMPARE(originNs, qint64(2'030'000));

    // The former behaviour restarted on the due attempt even without work,
    // so the next attempt stayed below the 1 ms period.
    originNs = 0;
    QVERIFY(!attempt(2'000'000, false, false));
    QCOMPARE(originNs, qint64(2'000'000));
    QVERIFY(!attempt(2'030'000, true, false));
}

QTEST_GUILESS_MAIN(KisFreehandStrokeUpdatePeriodContractTest)

#include "KisFreehandStrokeUpdatePeriodContractTest.moc"
