/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QElapsedTimer>
#include <QEventLoop>
#include <QSignalSpy>
#include <QTest>
#include <QTimer>

#include <memory>

#include <KisFramePullClock.h>

#include "canvas/KisCanvasFramePacer.h"

namespace
{
constexpr qint64 periodNs = 20'000'000;
constexpr qint64 marginNs = 5'000'000;

struct TimingState {
    QElapsedTimer clock;
    bool manualClock = false;
    qint64 manualNowNs = 0;
    bool knowsVBlank = true;
};

class FakeTiming : public KisDisplayTiming
{
public:
    explicit FakeTiming(std::shared_ptr<TimingState> state)
        : m_state(std::move(state))
    {
    }

    qint64 nowNs() const override
    {
        return m_state->manualClock ? m_state->manualNowNs : m_state->clock.nsecsElapsed() + periodNs;
    }

    bool vblank(qint64 *lastVBlankNs, qint64 *period) const override
    {
        if (!m_state->knowsVBlank) return false;
        // Windows reports the next vertical blank, ahead of now.
        const qint64 now = nowNs();
        *lastVBlankNs = now - now % periodNs + periodNs;
        *period = periodNs;
        return true;
    }

private:
    std::shared_ptr<TimingState> m_state;
};

// QTest::qWait processes events in slices with sleeps between them, which
// delays the pacer timers by up to 10 ms. Run the event loop instead.
void runEventLoop(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, Qt::PreciseTimer, &loop, &QEventLoop::quit);
    loop.exec();
}

// Issue one paced update on the manual clock and swap it at
// vblank + swapAfterVBlankNs. Returns false when no update was issued.
bool presentOnce(KisCanvasFramePacer &pacer, TimingState &state, qint64 swapAfterVBlankNs)
{
    QSignalSpy spy(&pacer, &KisCanvasFramePacer::issueRequested);
    pacer.requestFrame();
    if (spy.isEmpty() && !spy.wait(200)) return false;
    const qint64 vblank = pacer.lastIssuedVBlankNs();
    state.manualNowNs = vblank + swapAfterVBlankNs;
    pacer.notifyFrameSwapped();
    // The next request comes just after this vertical blank.
    state.manualNowNs = vblank + 1'000'000;
    return true;
}

struct Issue {
    qint64 timeNs;
    qint64 vblankNs;
    int reason;
};
}

class KisCanvasFramePacerContractTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void updatesAreIssuedOncePerRefreshBeforeItsVBlank();
    void activeStrokeIsPulledBeforeTheIssue();
    void withoutDisplayTimingTheUpdateIsIssuedAtOnce();
    void lateFramesRaiseTheLearnedMargin();
    void learnedMarginKeepsFewFramesLate();
};

void KisCanvasFramePacerContractTest::updatesAreIssuedOncePerRefreshBeforeItsVBlank()
{
    auto state = std::make_shared<TimingState>();
    state->clock.start();
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs,
                                KisCanvasFramePacer::FixedMargin);
    FakeTiming timing(state);

    QVector<Issue> issues;
    connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int reason) {
        issues.append({timing.nowNs(), pacer.lastIssuedVBlankNs(), reason});
    });

    // The canvas asks for an update every 2 ms, more often than the display
    // refreshes (Issue #108: the canvas painted every 10.6 ms against a
    // 16.7 ms refresh and the second present blocked the GUI thread).
    QTimer requests;
    requests.setTimerType(Qt::PreciseTimer);
    connect(&requests, &QTimer::timeout, &pacer, &KisCanvasFramePacer::requestFrame);
    requests.start(2);
    runEventLoop(300);
    requests.stop();

    QVERIFY2(issues.size() >= 8 && issues.size() <= 16,
             qPrintable(QString("%1 updates in 300 ms at a 20 ms refresh").arg(issues.size())));
    // The timers aim 8 ms before the vertical blank. A loaded test machine
    // may still wake a timer late, so one late update in five is tolerated.
    int late = 0;
    for (int i = 0; i < issues.size(); i++) {
        QCOMPARE(issues[i].reason, int(KisCanvasFramePacer::DeadlineReached));
        if (issues[i].timeNs >= issues[i].vblankNs) {
            late++;
        }
        // The update aims at the nearest refresh that leaves time for the
        // paint, not one refresh later.
        QVERIFY2(issues[i].vblankNs - issues[i].timeNs <= periodNs,
                 qPrintable(QString("update %1 aimed %2 us ahead")
                                .arg(i).arg((issues[i].vblankNs - issues[i].timeNs) / 1000)));
        if (i > 0) {
            QVERIFY2(issues[i].vblankNs - issues[i - 1].vblankNs >= periodNs,
                     "two updates were issued for one refresh");
        }
    }
    QVERIFY2(late * 5 <= issues.size(),
             qPrintable(QString("%1 of %2 updates came after their vertical blank")
                            .arg(late).arg(issues.size())));
}

void KisCanvasFramePacerContractTest::activeStrokeIsPulledBeforeTheIssue()
{
    auto state = std::make_shared<TimingState>();
    state->clock.start();
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs,
                                KisCanvasFramePacer::FixedMargin);
    KisFramePullClock *clock = KisFramePullClock::instance();

    QVector<int> reasons;
    connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int reason) {
        reasons.append(reason);
    });

    // The stroke answers every pull with a projection update, as the image
    // does after the stroke writes its dabs.
    int pulls = 0;
    const QMetaObject::Connection answer =
        connect(clock, &KisFramePullClock::pullRequested, this, [&] {
            pulls++;
            pacer.requestFrame();
            pacer.notifyProjectionUpdated();
        });

    clock->strokeStarted();
    runEventLoop(200);
    clock->strokeEnded();
    disconnect(answer);

    QVERIFY2(pulls >= 4, qPrintable(QString("%1 pulls in 200 ms").arg(pulls)));
    QVERIFY(!reasons.isEmpty());
    QVERIFY2(reasons.count(int(KisCanvasFramePacer::ProjectionAfterPull)) >= reasons.size() - 1,
             "the updates did not follow the pulled projection");
}

void KisCanvasFramePacerContractTest::withoutDisplayTimingTheUpdateIsIssuedAtOnce()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 1'000'000'000;
    state->knowsVBlank = false;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs,
                                KisCanvasFramePacer::FixedMargin);

    QSignalSpy spy(&pacer, &KisCanvasFramePacer::issueRequested);
    pacer.requestFrame();
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(0).toInt(), int(KisCanvasFramePacer::NoDisplayTiming));

    // The paint budget follows the measured time from the issue to the end
    // of the paint.
    state->manualNowNs += 7'000'000;
    pacer.notifyFrameComposing();
    QCOMPARE(pacer.paintBudgetNs(), qint64(7'000'000));
}

void KisCanvasFramePacerContractTest::lateFramesRaiseTheLearnedMargin()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 1'000'000'000;
    KisCanvasFramePacer learned(std::make_unique<FakeTiming>(state), 1'000'000,
                                KisCanvasFramePacer::LearnedMargin);

    // A swap that ends more than half a refresh after its vertical blank
    // means the compositor showed the frame one refresh late.
    QVERIFY(presentOnce(learned, *state, periodNs * 6 / 10));
    const qint64 afterLate = learned.marginNs();
    QVERIFY2(afterLate > 1'000'000, qPrintable(QString("margin %1 ns").arg(afterLate)));

    // Frames on time lower the margin again, more slowly.
    for (int i = 0; i < 10; i++) {
        QVERIFY(presentOnce(learned, *state, 1'000'000));
    }
    QVERIFY(learned.marginNs() < afterLate);
    QVERIFY(learned.marginNs() > 1'000'000);

    // A fixed margin stays as given.
    KisCanvasFramePacer fixed(std::make_unique<FakeTiming>(state), 1'000'000,
                              KisCanvasFramePacer::FixedMargin);
    QVERIFY(presentOnce(fixed, *state, periodNs * 6 / 10));
    QCOMPARE(fixed.marginNs(), qint64(1'000'000));
}

void KisCanvasFramePacerContractTest::learnedMarginKeepsFewFramesLate()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 1'000'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), 1'000'000,
                              KisCanvasFramePacer::LearnedMargin);

    // The compositor takes the frame 4 ms before the vertical blank: a
    // frame planned with less margin misses it and shows one refresh late.
    constexpr qint64 compositorLeadNs = 4'000'000;
    int late = 0;
    for (int i = 0; i < 300; i++) {
        const bool misses = pacer.marginNs() < compositorLeadNs;
        if (i >= 150 && misses) late++;
        QVERIFY(presentOnce(pacer, *state, misses ? periodNs : 1'000'000));
    }
    QVERIFY2(late * 100 <= 150 * 5, qPrintable(QString("%1 of 150 frames late").arg(late)));
    QVERIFY2(pacer.marginNs() < compositorLeadNs + periodNs / 16,
             qPrintable(QString("margin %1 ns").arg(pacer.marginNs())));
}

QTEST_MAIN(KisCanvasFramePacerContractTest)
#include "KisCanvasFramePacerContractTest.moc"
