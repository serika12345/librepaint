/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <KisComposedDisplayEstimate.h>

#include <QTest>

/**
 * Contract of the display time that Windows estimates for a composited frame
 * from the vertical blank and the refresh period. The function is pure
 * arithmetic, so the tests run on every platform.
 */
class KisComposedDisplayEstimateContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void takesTheFirstBlankAfterTheSubmission();
    void addsOneRefreshPerComposeFrame();
    void staysOnTheReportedGrid();
    void takesNoRefreshFromAPeriodOfZero();
};

void KisComposedDisplayEstimateContractTest::takesTheFirstBlankAfterTheSubmission()
{
    const qint64 periodNs = 16666667;
    const qint64 vblankNs = 1000000000;

    // A frame submitted before the blank is composited at that blank.
    QCOMPARE(estimateComposedDisplayNs(vblankNs - 1000000, vblankNs, periodNs, 0),
             vblankNs);
    // A frame submitted after the blank waits for the next one.
    QCOMPARE(estimateComposedDisplayNs(vblankNs + 1000000, vblankNs, periodNs, 0),
             vblankNs + periodNs);
    // A frame submitted on the blank cannot join the blank it meets.
    QCOMPARE(estimateComposedDisplayNs(vblankNs, vblankNs, periodNs, 0),
             vblankNs + periodNs);
}

void KisComposedDisplayEstimateContractTest::addsOneRefreshPerComposeFrame()
{
    const qint64 periodNs = 16666667;
    const qint64 vblankNs = 1000000000;
    const qint64 submitNs = vblankNs + 1000000;

    QCOMPARE(estimateComposedDisplayNs(submitNs, vblankNs, periodNs, 0),
             vblankNs + periodNs);
    QCOMPARE(estimateComposedDisplayNs(submitNs, vblankNs, periodNs, 1),
             vblankNs + 2 * periodNs);
    QCOMPARE(estimateComposedDisplayNs(submitNs, vblankNs, periodNs, 2),
             vblankNs + 3 * periodNs);
}

void KisComposedDisplayEstimateContractTest::staysOnTheReportedGrid()
{
    const qint64 periodNs = 16666667;
    const qint64 vblankNs = 1000000000;

    // The reported blank is three refreshes after the submission.
    QCOMPARE(estimateComposedDisplayNs(vblankNs + 3 * periodNs + 1, vblankNs, periodNs, 0),
             vblankNs + 4 * periodNs);
    // The reported blank is three refreshes before the submission.
    QCOMPARE(estimateComposedDisplayNs(vblankNs - 3 * periodNs + 1, vblankNs, periodNs, 1),
             vblankNs - periodNs);
    // A submission a whole number of refreshes before the blank takes the
    // previous one, which is still after it.
    QCOMPARE(estimateComposedDisplayNs(vblankNs - 2 * periodNs, vblankNs, periodNs, 0),
             vblankNs - periodNs);
}

void KisComposedDisplayEstimateContractTest::takesNoRefreshFromAPeriodOfZero()
{
    QCOMPARE(estimateComposedDisplayNs(1000, 900, 0, 1), qint64(1000));
}

QTEST_GUILESS_MAIN(KisComposedDisplayEstimateContractTest)

#include "KisComposedDisplayEstimateContractTest.moc"
