/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <strokes/KisStrokePredictionRenderBudget.h>

#include <QTest>

// The prediction renders of a stroke may use half of its time, so a dense
// brush cannot keep the real stroke points waiting. A stroke that exceeds the
// budget shortens its predicted line instead of skipping renders.
class KisStrokePredictionRenderBudgetContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void lightRenderIsNeverLimitedByUnevenUpdates();
    void denseBrushRenderIsLimited();
    void limitedRendersLeaveHalfOfTheTime();
    void pauseDoesNotCollectMoreThanTheMaximum();
};

void KisStrokePredictionRenderBudgetContractTest::lightRenderIsNeverLimitedByUnevenUpdates()
{
    // 3 ms renders at the 120 Hz updates of SM-T970, where an update can
    // follow the last one after 4 ms.
    KisStrokePredictionRenderBudget budget;
    qint64 now = 100'000'000;
    for (int i = 0; i < 1000; i++) {
        QCOMPARE(budget.start(now), qint64(0));
        QVERIFY(!budget.finish(now + 3'000'000));
        now += i % 2 ? 12'600'000 : 4'000'000;
    }
}

void KisStrokePredictionRenderBudgetContractTest::denseBrushRenderIsLimited()
{
    // The measured 12 ms render of c) Pencil-3 Large 4B on SM-T970.
    KisStrokePredictionRenderBudget budget;
    QCOMPARE(budget.start(100'000'000), qint64(0));
    QVERIFY(budget.finish(112'000'000));
    QVERIFY(budget.start(113'000'000) > 0);
    QVERIFY(!budget.finish(125'000'000));
}

void KisStrokePredictionRenderBudgetContractTest::limitedRendersLeaveHalfOfTheTime()
{
    KisStrokePredictionRenderBudget budget;
    const qint64 interval = 8'000'000;
    const int count = 1000;
    qint64 now = 100'000'000;
    qint64 used = 0;
    for (int i = 0; i < count; i++) {
        const qint64 deadline = budget.start(now);
        // A dense brush paints until the deadline and finishes its last piece.
        const qint64 duration = deadline ? deadline - now + 500'000 : 12'000'000;
        budget.finish(now + duration);
        used += duration;
        now += qMax(interval, duration);
    }
    QVERIFY(used <= count * interval / 2 + 2 * KisStrokePredictionRenderBudget::maximumCreditNs);
}

void KisStrokePredictionRenderBudgetContractTest::pauseDoesNotCollectMoreThanTheMaximum()
{
    KisStrokePredictionRenderBudget budget;
    budget.start(100'000'000);
    QVERIFY(budget.finish(120'000'000));
    const qint64 now = 5'000'000'000;
    QCOMPARE(budget.start(now), now + KisStrokePredictionRenderBudget::maximumCreditNs);
}

QTEST_GUILESS_MAIN(KisStrokePredictionRenderBudgetContractTest)
#include "KisStrokePredictionRenderBudgetContractTest.moc"
