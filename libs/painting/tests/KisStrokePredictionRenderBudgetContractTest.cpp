/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <strokes/KisStrokePredictionRenderBudget.h>

#include <QTest>

// FreehandStrokeStrategy starts a prediction render only when the previous
// render used at most a quarter of the time since it started, so a long render
// of a dense brush cannot keep the real stroke points waiting.
class KisStrokePredictionRenderBudgetContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void firstRenderOfTheStrokeStartsAtOnce();
    void lightRenderKeepsEveryRefresh();
    void longRenderWaitsThreeTimesItsDuration();
};

void KisStrokePredictionRenderBudgetContractTest::firstRenderOfTheStrokeStartsAtOnce()
{
    QVERIFY(KisStrokePredictionRenderBudget::mayStart(0, -1, 0));
    QVERIFY(KisStrokePredictionRenderBudget::mayStart(5'000'000, -1, 20'000'000));
}

void KisStrokePredictionRenderBudgetContractTest::lightRenderKeepsEveryRefresh()
{
    // A 1 ms render allows the next render 4 ms after its start, earlier than
    // the next refresh of a 120 Hz display (8.3 ms).
    const qint64 start = 100'000'000;
    QVERIFY(!KisStrokePredictionRenderBudget::mayStart(start + 3'999'999, start, 1'000'000));
    QVERIFY(KisStrokePredictionRenderBudget::mayStart(start + 4'000'000, start, 1'000'000));
    QVERIFY(KisStrokePredictionRenderBudget::mayStart(start + 8'333'333, start, 1'000'000));
}

void KisStrokePredictionRenderBudgetContractTest::longRenderWaitsThreeTimesItsDuration()
{
    // The measured 12 ms render of c) Pencil-3 Large 4B on SM-T970: the next
    // render waits until 48 ms after the start, 36 ms after the end.
    const qint64 start = 100'000'000;
    const qint64 duration = 12'000'000;
    QVERIFY(!KisStrokePredictionRenderBudget::mayStart(start + duration, start, duration));
    QVERIFY(!KisStrokePredictionRenderBudget::mayStart(start + 47'999'999, start, duration));
    QVERIFY(KisStrokePredictionRenderBudget::mayStart(start + 48'000'000, start, duration));
}

QTEST_GUILESS_MAIN(KisStrokePredictionRenderBudgetContractTest)
#include "KisStrokePredictionRenderBudgetContractTest.moc"
