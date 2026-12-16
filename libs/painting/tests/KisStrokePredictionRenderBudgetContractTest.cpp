/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <strokes/KisStrokePredictionRenderBudget.h>

#include <QTest>

// A prediction render may use a quarter of the time between two render starts,
// so a dense brush cannot keep the real stroke points waiting. A stroke that
// exceeds it shortens its predicted line instead of skipping renders.
class KisStrokePredictionRenderBudgetContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void firstRenderOfTheStrokeHasNoLimit();
    void lightRenderStaysWithinTheBudget();
    void denseBrushRenderExceedsTheBudget();
};

void KisStrokePredictionRenderBudgetContractTest::firstRenderOfTheStrokeHasNoLimit()
{
    const qint64 budget = KisStrokePredictionRenderBudget::budgetNs(5'000'000, -1);
    QCOMPARE(budget, qint64(0));
    QVERIFY(!KisStrokePredictionRenderBudget::exceeds(20'000'000, budget));
}

void KisStrokePredictionRenderBudgetContractTest::lightRenderStaysWithinTheBudget()
{
    // One render per refresh of a 120 Hz display.
    const qint64 start = 100'000'000;
    const qint64 budget = KisStrokePredictionRenderBudget::budgetNs(start + 8'000'000, start);
    QCOMPARE(budget, qint64(2'000'000));
    QVERIFY(!KisStrokePredictionRenderBudget::exceeds(1'000'000, budget));
    QVERIFY(!KisStrokePredictionRenderBudget::exceeds(2'000'000, budget));
}

void KisStrokePredictionRenderBudgetContractTest::denseBrushRenderExceedsTheBudget()
{
    // The measured 12 ms render of c) Pencil-3 Large 4B on SM-T970.
    const qint64 start = 100'000'000;
    const qint64 budget = KisStrokePredictionRenderBudget::budgetNs(start + 13'000'000, start);
    QVERIFY(KisStrokePredictionRenderBudget::exceeds(12'000'000, budget));
}

QTEST_GUILESS_MAIN(KisStrokePredictionRenderBudgetContractTest)
#include "KisStrokePredictionRenderBudgetContractTest.moc"
