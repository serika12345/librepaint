/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QElapsedTimer>
#include <QEventLoop>
#include <QSignalSpy>
#include <QTest>
#include <QTimer>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

#include <KisFramePullClock.h>

#include "canvas/KisCanvasFramePacer.h"

namespace
{
constexpr qint64 periodNs = 20'000'000;
constexpr qint64 marginNs = 5'000'000;

struct TimingState {
    QElapsedTimer clock;
    bool manualClock = false;
    std::atomic<qint64> manualNowNs{0};
    bool knowsVBlank = true;
    /// Platforms that take several presents within one refresh (macOS, iOS)
    /// set this; Windows keeps one issue per refresh.
    bool allowsMultiplePresents = false;
    // The compositor deadline sits this long before the reported vertical
    // blank, as Android's frame timeline reports it.
    qint64 deadlineLeadNs = 0;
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
        return m_state->manualClock ? m_state->manualNowNs.load()
                                    : m_state->clock.nsecsElapsed() + periodNs;
    }

    bool vblank(qint64 *lastVBlankNs, qint64 *period) const override
    {
        if (!m_state->knowsVBlank) return false;
        // Windows reports the next vertical blank, ahead of now; Android's
        // deadline timing reports it earlier by the deadline lead.
        const qint64 now = nowNs();
        *lastVBlankNs = now - now % periodNs + periodNs - m_state->deadlineLeadNs;
        *period = periodNs;
        return true;
    }

    bool allowsMultiplePresentsPerVBlank() const override
    {
        return m_state->allowsMultiplePresents;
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

struct Issue {
    qint64 timeNs;
    qint64 vblankNs;
    int reason;
};

// Feeds the pacer the frame id that the presentation layer reserved for the
// frame being composed and the newest frame whose latch time the probe has
// reported.
struct LatchFeed {
    quint64 composingFrameId = 0;
    bool haveSample = false;
    KisCanvasFramePacer::LatchSample sample;

    void install(KisCanvasFramePacer &pacer)
    {
        pacer.setComposingFrameIdHandler([this] { return composingFrameId; });
        pacer.setLatchSampleHandler(
            [this](KisCanvasFramePacer::LatchSample *out) {
                if (!haveSample) return false;
                *out = sample;
                return true;
            });
    }
};

// Feeds the pacer one frame's rendering complete time from the presentation
// probe, together with the frame id that the composing frame used.
struct GpuFeed {
    quint64 composingFrameId = 0;
    bool haveSample = false;
    KisCanvasFramePacer::RenderCompleteSample sample;

    void install(KisCanvasFramePacer &pacer)
    {
        pacer.setComposingFrameIdHandler([this] { return composingFrameId; });
        pacer.setRenderCompleteSampleHandler(
            [this](KisCanvasFramePacer::RenderCompleteSample *out) {
                if (!haveSample) return false;
                *out = sample;
                return true;
            });
    }
};

// Leaves the pacer with one stroke budget sample of budgetNs, measured from a
// pull to a projection update, and with no timer behind.
bool measureStrokeBudget(KisCanvasFramePacer &pacer, KisFramePullClock *clock,
                         const std::shared_ptr<TimingState> &state,
                         qint64 budgetNs)
{
    bool pulled = false;
    const QMetaObject::Connection answer =
        QObject::connect(clock, &KisFramePullClock::pullRequested,
                         [&] { pulled = true; });
    clock->strokeStarted();
    QElapsedTimer wait;
    wait.start();
    while (!pulled && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    if (pulled) {
        state->manualNowNs += budgetNs;
        pacer.notifyProjectionUpdated();
    }
    clock->strokeEnded();
    QObject::disconnect(answer);
    runEventLoop(30);
    return pulled && pacer.strokeBudgetNs() == budgetNs;
}

// Leaves the pacer with one pull wake that came @p lateNs after its planned
// deadline. With @p guiWork the manual clock moves from a zero-delay timer,
// as when GUI work outlasts the deadline and the loop only waits afterwards;
// without it the clock moves from another thread, so the loop waits across
// the deadline and the wake is timer lateness.
bool measureLatePull(KisCanvasFramePacer &pacer, KisFramePullClock *clock,
                     const std::shared_ptr<TimingState> &state,
                     qint64 lateNs, bool guiWork)
{
    bool pulled = false;
    QEventLoop loop;
    const QMetaObject::Connection pullMark =
        QObject::connect(clock, &KisFramePullClock::pullRequested, &loop, [&] {
            pulled = true;
            loop.quit();
        });

    clock->strokeStarted();
    pacer.requestFrame();
    const qint64 deadlineNs = pacer.lastPullPlannedNs();
    if (deadlineNs <= state->manualNowNs.load()) {
        clock->strokeEnded();
        QObject::disconnect(pullMark);
        return false;
    }

    std::thread advance;
    if (guiWork) {
        QTimer::singleShot(0, &loop, [state, deadlineNs, lateNs] {
            state->manualNowNs = deadlineNs + lateNs;
        });
    } else {
        advance = std::thread([state, deadlineNs, lateNs] {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            state->manualNowNs = deadlineNs + lateNs;
        });
    }
    QTimer::singleShot(1000, &loop, &QEventLoop::quit);
    loop.exec();
    if (advance.joinable()) advance.join();

    clock->strokeEnded();
    QObject::disconnect(pullMark);
    runEventLoop(30);
    return pulled;
}
}

class KisCanvasFramePacerContractTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void initTestCase()
    {
        // The latch gate is on unless the environment says 0, and the accessor
        // keeps its first value for the process. Set it before any pacer reads
        // it; the slots below drive the deadline judgement through the clock.
        qputenv("LIBREPAINT_ANDROID_LATCH_GATE", "1");
    }

    void updatesAreIssuedOncePerRefreshBeforeItsVBlank();
    void skippedFrameIsIssuedForTheNextVBlank();
    void gpuCompletionSetsThePaintBudget();
    void androidGpuCompletionSetsThePaintBudget();
    void androidGpuBudgetOffKeepsTheComposingBudget();
    void activeStrokeIsPulledBeforeTheIssue();
    void strokeFramesTargetABlankThatLeavesThePullItsBudget();
    void strokeStartingWhileAnIssueIsArmedKeepsItsTarget();
    void strokeStartingAfterThePullDeadlinePullsForTheArmedTarget();
    void subMillisecondBudgetMovesTheTarget();
    void subMillisecondBudgetPullsForAnArmedTarget();
    void replannedPullUsesTheArmedIssueFireTime();
    void strokeStartingWithAGrownBudgetReplansThePull();
    void growingBudgetMovesAnArmedPullEarlier();
    void scheduleAfterThePullDeadlinePullsForTheArmedTarget();
    void requestFrameBeforeThePullDeadlineKeepsThePlan();
    void theLeadDoesNotMoveAnArmedTargetPastThePullDeadline();
    void thePullIsPlannedBeforeTheRecentWakeLateness();
    void timerOnlyPullWakeRaisesTheLead();
    void guiBusyPullWakeDoesNotRaiseTheLead();
    void hoverFramesKeepTheNextVBlank();
    void hoverFrameIsIssuedWithoutWaitingForTheVBlank();
    void hoverRequestsInOneRefreshAreEachIssuedAtOnce();
    void strokeStartingAfterAHoverIssueKeepsTheNextBlank();
    void strokeStartingWhileTheIssueTimerRunsPullsForTheArmedBlank();
    void strokeStartingWhileTheNextBlankWaitsKeepsIt();
    void issuePrecedesTheCompositorDeadlineByThePaintBudget();
    void projectionArrivingAfterThePullIsPickedUpBeforeTheIssue();
    void projectionArrivingAfterTheZeroDelayPickupIsTakenBeforeTheIssue();
    void notificationsBeforeTheTurnCauseOnePickup();
    void withoutDisplayTimingTheUpdateIsIssuedAtOnce();
    void eagerStrokePullsWhenTheProjectionIsIdle();
    void eagerStrokeCoalescesPointsDuringAProjectionUpdate();
    void eagerStrokeDefersPointsAfterTheIssueDeadline();
    void eagerStrokeKeepsOneIssuePerRefresh();
    void disabledEagerStrokeKeepsThePullOnTheTimer();
    void stillStrokeIssuesAFrameEveryRefreshWithKeepAlive();
    void stillStrokeIssuesNoFrameWithoutKeepAlive();
    void frontBufferContactIssuesTheUpdateImmediately();
    void frontBufferContactWaitsForTheDeadlineWithoutTheSwitch();
    void brushStrokeEndRequestsTheReturnFrame();
    void androidFramePeriodWaitsForEightDifferences();
    void androidFramePeriodIsTheMedianOfTheRecentDifferences();
    void androidFramePeriodSkipsACallbackThatMissedFrames();
    void earliestDeadlineSkipsTheOnesTheFrameCannotMeet();
    void latchDelayOverHalfAPeriodShowsBacklog();
    void latchedFrameKeepsTheIssue();
    void backloggedLatchHoldsTheNextIssueOnce();
    void latchWithinTwoPeriodsHoldsTheNextIssue();
    void frameWithoutADeadlineKeepsTheIssueTime();
};

void KisCanvasFramePacerContractTest::updatesAreIssuedOncePerRefreshBeforeItsVBlank()
{
    auto state = std::make_shared<TimingState>();
    state->clock.start();
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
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

void KisCanvasFramePacerContractTest::skippedFrameIsIssuedForTheNextVBlank()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 1'000'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);

    QVector<qint64> issuedVBlanks;
    connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int) {
        issuedVBlanks.append(pacer.lastIssuedVBlankNs());
        if (issuedVBlanks.size() == 1) {
            // The canvas could not draw the frame. The update must stay
            // pending.
            pacer.notifyFrameSkipped();
        }
    });

    pacer.requestFrame();
    QElapsedTimer wait;
    wait.start();
    while (issuedVBlanks.size() < 2 && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    if (issuedVBlanks.size() < 2) {
        runEventLoop(30);
    }

    QCOMPARE(issuedVBlanks.size(), 2);
    QCOMPARE(issuedVBlanks[0], qint64(1'020'000'000));
    // The same pending frame is issued again for the following vertical
    // blank, without another requestFrame().
    QCOMPARE(issuedVBlanks[1], issuedVBlanks[0] + periodNs);

    // The second issue consumed the update; no third issue follows.
    runEventLoop(40);
    QCOMPARE(issuedVBlanks.size(), 2);
}

void KisCanvasFramePacerContractTest::gpuCompletionSetsThePaintBudget()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 1'000'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);

    // Without any sample the pacer starts from its fixed first-frame budget.
    QVERIFY(pacer.paintBudgetNs() < 4'500'000);

    // The flip path ends the paint at the GPU completion, which includes the
    // unlock, the present and the GPU work after them.
    pacer.notifyFrameGpuDone(4'500'000);
    QCOMPARE(pacer.paintBudgetNs(), qint64(4'500'000));
}

void KisCanvasFramePacerContractTest::androidGpuCompletionSetsThePaintBudget()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 1'000'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    GpuFeed feed;
    feed.install(pacer);
    pacer.setGpuBudgetForTest(true);

    QVector<qint64> issuedVBlanks;
    connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int) {
        issuedVBlanks.append(pacer.lastIssuedVBlankNs());
        if (issuedVBlanks.size() == 1) {
            // The frame was issued at 1.000 s and composed under frame 41;
            // the GPU finished 6 ms after the issue.
            feed.composingFrameId = 41;
            pacer.notifyFrameComposing();
            feed.sample = {41, 1'006'000'000};
            feed.haveSample = true;
        }
    });

    pacer.requestFrame();
    QElapsedTimer wait;
    wait.start();
    while (issuedVBlanks.isEmpty() && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    QCOMPARE(issuedVBlanks.size(), 1);
    QCOMPARE(issuedVBlanks[0], qint64(1'020'000'000));

    // The next schedule takes the rendering complete time as the paint
    // budget: 6 ms from the issue at 1.000 s, not the 0 ms composing wait.
    state->manualNowNs = 1'025'000'000;
    pacer.requestFrame();
    wait.restart();
    while (issuedVBlanks.size() < 2 && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    QCOMPARE(issuedVBlanks.size(), 2);
    QCOMPARE(pacer.paintBudgetNs(), qint64(6'000'000));
}

void KisCanvasFramePacerContractTest::androidGpuBudgetOffKeepsTheComposingBudget()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 1'000'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    GpuFeed feed;
    feed.install(pacer);

    QVector<qint64> issuedVBlanks;
    connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int) {
        issuedVBlanks.append(pacer.lastIssuedVBlankNs());
        if (issuedVBlanks.size() == 1) {
            feed.composingFrameId = 41;
            pacer.notifyFrameComposing();
            feed.sample = {41, 1'006'000'000};
            feed.haveSample = true;
        }
    });

    pacer.requestFrame();
    QElapsedTimer wait;
    wait.start();
    while (issuedVBlanks.isEmpty() && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    QCOMPARE(issuedVBlanks.size(), 1);

    state->manualNowNs = 1'025'000'000;
    pacer.requestFrame();
    wait.restart();
    while (issuedVBlanks.size() < 2 && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    // The default keeps the composing sample, whose elapsed time was 0 and
    // which the minimum budget raises to 0.5 ms.
    QCOMPARE(issuedVBlanks.size(), 2);
    QCOMPARE(pacer.paintBudgetNs(), qint64(500'000));
}

void KisCanvasFramePacerContractTest::activeStrokeIsPulledBeforeTheIssue()
{
    auto state = std::make_shared<TimingState>();
    state->clock.start();
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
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

void KisCanvasFramePacerContractTest::strokeFramesTargetABlankThatLeavesThePullItsBudget()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 1'011'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    KisFramePullClock *clock = KisFramePullClock::instance();

    // Read this pacer's stroke budget from a first pull whose projection
    // update arrives 5 ms later.
    bool warmedUpPull = false;
    QMetaObject::Connection answer =
        connect(clock, &KisFramePullClock::pullRequested, this, [&] {
            warmedUpPull = true;
        });
    QElapsedTimer wait;
    wait.start();
    clock->strokeStarted();
    while (!warmedUpPull && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    QVERIFY(warmedUpPull);
    state->manualNowNs += 5'000'000;
    pacer.notifyProjectionUpdated();
    clock->strokeEnded();
    disconnect(answer);
    QCOMPARE(pacer.strokeBudgetNs(), qint64(5'000'000));
    // Let the issue timer of the warm-up pull pass, so it does not issue the
    // request of the measurement below.
    runEventLoop(30);

    // The next vertical blank is 9 ms after now, so its issue time without the
    // stroke budget (the paint budget and the margin only) is 1 ms after now.
    // The pacer must prefer the following blank, which leaves the pull its
    // stroke budget before the issue.
    state->manualNowNs = 2'011'000'000;
    QElapsedTimer sinceSchedule;
    QStringList order;
    qint64 pullAtNs = -1;
    qint64 issueAtNs = -1;
    qint64 issuedVBlankNs = 0;
    int issueReason = -1;
    QMetaObject::Connection pullMark =
        connect(clock, &KisFramePullClock::pullRequested, this, [&] {
            pullAtNs = sinceSchedule.nsecsElapsed();
            order << QStringLiteral("pull");
        });
    QMetaObject::Connection issueMark =
        connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int reason) {
            issueAtNs = sinceSchedule.nsecsElapsed();
            issuedVBlankNs = pacer.lastIssuedVBlankNs();
            issueReason = reason;
            order << QStringLiteral("issue");
            // End the stroke before the issue schedules the next frame, so this
            // test leaves no timer behind.
            clock->strokeEnded();
        });

    sinceSchedule.start();
    clock->strokeStarted();
    pacer.requestFrame();
    wait.restart();
    while (issueAtNs < 0 && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    if (issueAtNs < 0) clock->strokeEnded();
    disconnect(pullMark);
    disconnect(issueMark);

    QCOMPARE(issueReason, int(KisCanvasFramePacer::DeadlineReached));
    QVERIFY(pullAtNs >= 0);
    QVERIFY2(order.first() == QStringLiteral("pull"),
             qPrintable(order.join(QStringLiteral(", "))));
    // The following blank is 29 ms after the schedule; the pull is planned
    // 16 ms after it and the issue 21 ms after it.
    QCOMPARE(issuedVBlankNs, qint64(2'040'000'000));
    QVERIFY2(pullAtNs >= 10'000'000,
             qPrintable(QString("pull after %1 ms").arg(pullAtNs / 1'000'000)));
    QVERIFY2(issueAtNs - pullAtNs >= 3'000'000,
             qPrintable(QString("%1 ms from pull to issue")
                            .arg((issueAtNs - pullAtNs) / 1'000'000)));
}

void KisCanvasFramePacerContractTest::strokeStartingWhileAnIssueIsArmedKeepsItsTarget()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 2'000'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    KisFramePullClock *clock = KisFramePullClock::instance();
    QCOMPARE(clock->activeStrokes(), 0);

    QElapsedTimer sinceSchedule;
    qint64 pullAtNs = -1;
    qint64 issueAtNs = -1;
    qint64 issuedVBlankNs = 0;
    QMetaObject::Connection pullMark =
        connect(clock, &KisFramePullClock::pullRequested, this, [&] {
            if (pullAtNs < 0) pullAtNs = sinceSchedule.nsecsElapsed();
        });
    QMetaObject::Connection issueMark =
        connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int) {
            issueAtNs = sinceSchedule.nsecsElapsed();
            issuedVBlankNs = pacer.lastIssuedVBlankNs();
            clock->strokeEnded();
        });

    // A hover frame arms the issue for the next blank, 12 ms ahead, without a
    // pull. The stroke starts while that issue is armed, but the pull time is
    // still 10 ms ahead, so the blank stays and the pull is armed from now.
    pacer.requestFrame();
    sinceSchedule.start();
    clock->strokeStarted();
    // The issue stays 12 ms after now and the pull is planned 2 ms before it.
    QCOMPARE(pacer.lastPullPlannedNs(), qint64(2'010'000'000));

    QElapsedTimer wait;
    wait.start();
    while (issueAtNs < 0 && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    if (issueAtNs < 0) clock->strokeEnded();
    disconnect(pullMark);
    disconnect(issueMark);

    QCOMPARE(issuedVBlankNs, qint64(2'020'000'000));
    QVERIFY2(pullAtNs >= 0, "the stroke start did not arm a pull");
}

void KisCanvasFramePacerContractTest::strokeStartingAfterThePullDeadlinePullsForTheArmedTarget()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 2'011'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    KisFramePullClock *clock = KisFramePullClock::instance();
    QCOMPARE(clock->activeStrokes(), 0);

    QElapsedTimer sinceSchedule;
    qint64 pullAtNs = -1;
    qint64 issueAtNs = -1;
    qint64 issuedVBlankNs = 0;
    QMetaObject::Connection pullMark =
        connect(clock, &KisFramePullClock::pullRequested, this, [&] {
            if (pullAtNs < 0) pullAtNs = sinceSchedule.nsecsElapsed();
        });
    QMetaObject::Connection issueMark =
        connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int) {
            issueAtNs = sinceSchedule.nsecsElapsed();
            issuedVBlankNs = pacer.lastIssuedVBlankNs();
            clock->strokeEnded();
        });

    // The hover frame's issue fires 1 ms ahead, which leaves the 2 ms stroke
    // budget no room, so the pull deadline has already passed when the stroke
    // starts. The pacer pulls at once for the armed blank instead of moving
    // the target to the following blank: a later input may still run
    // schedule() after the deadline, and moving the target there would keep
    // postponing the issue (2026-12-09, ipadstall1).
    pacer.requestFrame();
    sinceSchedule.start();
    clock->strokeStarted();
    QCOMPARE(pacer.lastPullPlannedNs(), qint64(0));

    QElapsedTimer wait;
    wait.start();
    while (issueAtNs < 0 && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    if (issueAtNs < 0) clock->strokeEnded();
    disconnect(pullMark);
    disconnect(issueMark);

    QCOMPARE(issuedVBlankNs, qint64(2'020'000'000));
    QVERIFY2(pullAtNs >= 0, "the stroke start did not pull for the armed blank");
}
void KisCanvasFramePacerContractTest::subMillisecondBudgetMovesTheTarget()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 1'000'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    KisFramePullClock *clock = KisFramePullClock::instance();
    QVERIFY(measureStrokeBudget(pacer, clock, state, 1'200'000));
    QCOMPARE(pacer.strokeBudgetNs(), qint64(1'200'000));

    // 9.5 ms to the next blank leave the issue only 1.5 ms, which the timers
    // round to 1 ms; the 1.2 ms budget cannot fit before it. The pacer must
    // take the following blank instead of pulling in the issue's last whole
    // millisecond.
    state->manualNowNs = 2'010'500'000;
    qint64 issuedVBlankNs = 0;
    QMetaObject::Connection issueMark =
        connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int) {
            issuedVBlankNs = pacer.lastIssuedVBlankNs();
            clock->strokeEnded();
        });

    clock->strokeStarted();
    pacer.requestFrame();
    // The following blank is 29.5 ms after now; its pull is planned 19 ms
    // after now and its issue 21 ms after now, so two whole milliseconds
    // separate them.
    const qint64 plannedPullNs = pacer.lastPullPlannedNs();

    QElapsedTimer wait;
    wait.start();
    while (issuedVBlankNs == 0 && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    disconnect(issueMark);
    if (issuedVBlankNs == 0) clock->strokeEnded();

    QCOMPARE(plannedPullNs, qint64(2'029'500'000));
    QCOMPARE(issuedVBlankNs, qint64(2'040'000'000));
}

void KisCanvasFramePacerContractTest::subMillisecondBudgetPullsForAnArmedTarget()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 1'000'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    KisFramePullClock *clock = KisFramePullClock::instance();
    QVERIFY(measureStrokeBudget(pacer, clock, state, 1'200'000));

    // A hover frame arms the blank 9.5 ms after now; its issue timer rounds
    // the 1.5 ms wait down to 1 ms, which leaves the 1.2 ms budget no room.
    // The pull deadline has passed when the stroke starts, so the pacer pulls
    // at once for the armed blank and keeps its target.
    state->manualNowNs = 2'010'500'000;
    qint64 issuedVBlankNs = 0;
    QMetaObject::Connection issueMark =
        connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int) {
            issuedVBlankNs = pacer.lastIssuedVBlankNs();
            clock->strokeEnded();
        });

    pacer.requestFrame();
    QCOMPARE(pacer.lastPullPlannedNs(), qint64(0));
    clock->strokeStarted();
    QCOMPARE(pacer.lastPullPlannedNs(), qint64(0));

    QElapsedTimer wait;
    wait.start();
    while (issuedVBlankNs == 0 && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    disconnect(issueMark);
    if (issuedVBlankNs == 0) clock->strokeEnded();

    QCOMPARE(issuedVBlankNs, qint64(2'020'000'000));
}
void KisCanvasFramePacerContractTest::replannedPullUsesTheArmedIssueFireTime()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 1'000'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    KisFramePullClock *clock = KisFramePullClock::instance();
    QVERIFY(measureStrokeBudget(pacer, clock, state, 1'200'000));

    // The hover frame at 2.00005 s arms the issue for the blank at 2.01995 s,
    // 11.9 ms ahead; the issue timer rounds that wait down to 11 ms and fires
    // at 2.01105 s. The stroke starts 0.9 ms later. The pull must be planned
    // from the fire time, so 2.01105 s minus the 1.2 ms budget leaves 8.9 ms
    // and the pull waits 8 ms, until 2.00895 s. The unrounded issue time would
    // wait 9 ms and leave the pull 1.1 ms before the issue.
    state->manualNowNs = 2'000'050'000;
    pacer.requestFrame();
    state->manualNowNs = 2'000'950'000;
    clock->strokeStarted();
    const qint64 plannedPullNs = pacer.lastPullPlannedNs();
    clock->strokeEnded();

    QCOMPARE(plannedPullNs, qint64(2'008'950'000));
}

void KisCanvasFramePacerContractTest::strokeStartingWithAGrownBudgetReplansThePull()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 1'000'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    KisFramePullClock *clock = KisFramePullClock::instance();
    QVERIFY(measureStrokeBudget(pacer, clock, state, 5'000'000));
    QCOMPARE(pacer.strokeBudgetNs(), qint64(5'000'000));

    // The hover frame arms the blank 20 ms after now with no stroke budget.
    // The stroke's 5 ms budget needs the pull 5 ms before the 12 ms issue, so
    // the re-plan moves the pull and keeps the blank.
    state->manualNowNs = 2'000'000'000;
    qint64 issuedVBlankNs = 0;
    QMetaObject::Connection issueMark =
        connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int) {
            issuedVBlankNs = pacer.lastIssuedVBlankNs();
            clock->strokeEnded();
        });

    pacer.requestFrame();
    clock->strokeStarted();
    const qint64 plannedPullNs = pacer.lastPullPlannedNs();

    QElapsedTimer wait;
    wait.start();
    while (issuedVBlankNs == 0 && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    disconnect(issueMark);
    if (issuedVBlankNs == 0) clock->strokeEnded();

    QCOMPARE(plannedPullNs, qint64(2'007'000'000));
    QCOMPARE(issuedVBlankNs, qint64(2'020'000'000));
}

void KisCanvasFramePacerContractTest::growingBudgetMovesAnArmedPullEarlier()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 1'000'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    KisFramePullClock *clock = KisFramePullClock::instance();
    QVERIFY(measureStrokeBudget(pacer, clock, state, 6'000'000));

    // The stroke's first pull wakes after the manual clock has moved 11 ms on,
    // so its projection update is late. No frame is pending, so the issue
    // timer at 12 ms only re-arms the following blank with the 6 ms budget.
    state->manualNowNs = 2'000'000'000;
    bool firstPull = false;
    QMetaObject::Connection pullMark =
        connect(clock, &KisFramePullClock::pullRequested, this, [&] {
            if (firstPull) return;
            firstPull = true;
            state->manualNowNs = 2'011'000'000;
        });
    qint64 issuedVBlankNs = 0;
    QMetaObject::Connection issueMark =
        connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int) {
            issuedVBlankNs = pacer.lastIssuedVBlankNs();
            clock->strokeEnded();
        });

    clock->strokeStarted();
    QElapsedTimer wait;
    wait.start();
    while (!firstPull && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    disconnect(pullMark);
    if (!firstPull) {
        clock->strokeEnded();
        QFAIL("the stroke did not pull");
    }
    wait.restart();
    while (pacer.lastPullPlannedNs() != qint64(2'026'000'000) &&
           wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    const qint64 armedPullNs = pacer.lastPullPlannedNs();

    // The late projection raises the budget to 11 ms, which the re-plan caps
    // at half a refresh; the pull that is already armed moves 4 ms earlier.
    pacer.notifyProjectionUpdated();
    const qint64 grownBudgetNs = pacer.strokeBudgetNs();
    pacer.requestFrame();
    const qint64 replannedPullNs = pacer.lastPullPlannedNs();

    wait.restart();
    while (issuedVBlankNs == 0 && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    disconnect(issueMark);
    if (issuedVBlankNs == 0) clock->strokeEnded();

    QCOMPARE(armedPullNs, qint64(2'026'000'000));
    QCOMPARE(grownBudgetNs, qint64(11'000'000));
    QCOMPARE(replannedPullNs, qint64(2'022'000'000));
    QCOMPARE(issuedVBlankNs, qint64(2'040'000'000));
}

void KisCanvasFramePacerContractTest::scheduleAfterThePullDeadlinePullsForTheArmedTarget()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 1'000'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    KisFramePullClock *clock = KisFramePullClock::instance();
    QVERIFY(measureStrokeBudget(pacer, clock, state, 5'000'000));

    // A hover frame at 2.000 s arms the blank at 2.020 s; its issue fires at
    // 2.012 s. The stroke arms the pull 5 ms before that fire, at 2.007 s.
    state->manualNowNs = 2'000'000'000;
    pacer.requestFrame();
    clock->strokeStarted();
    QCOMPARE(pacer.lastPullPlannedNs(), qint64(2'007'000'000));

    QTimer requests;
    requests.setTimerType(Qt::PreciseTimer);
    int pulls = 0;
    QVector<qint64> issuedVBlanks;
    QMetaObject::Connection pullMark =
        connect(clock, &KisFramePullClock::pullRequested, this, [&] { pulls++; });
    QMetaObject::Connection issueMark =
        connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int) {
            issuedVBlanks.append(pacer.lastIssuedVBlankNs());
            requests.stop();
        });

    // An input just after the pull deadline pulls for the armed blank and
    // leaves it there. Inputs every 4 ms until the issue must not move it:
    // the old re-plan moved the target on every one of them and neither the
    // pull nor the issue ever fired (2026-12-09, ipadstall1).
    state->manualNowNs = 2'007'500'000;
    pacer.requestFrame();
    QCOMPARE(pacer.lastPullPlannedNs(), qint64(0));
    QCOMPARE(pulls, 1);
    connect(&requests, &QTimer::timeout, this, [&] {
        state->manualNowNs += 4'000'000;
        pacer.requestFrame();
    });
    requests.start(4);

    QElapsedTimer wait;
    wait.start();
    while (issuedVBlanks.isEmpty() && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    requests.stop();
    clock->strokeEnded();
    disconnect(pullMark);
    disconnect(issueMark);

    QCOMPARE(issuedVBlanks.size(), 1);
    QCOMPARE(issuedVBlanks.first(), qint64(2'020'000'000));
}

void KisCanvasFramePacerContractTest::requestFrameBeforeThePullDeadlineKeepsThePlan()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 1'000'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    KisFramePullClock *clock = KisFramePullClock::instance();
    QVERIFY(measureStrokeBudget(pacer, clock, state, 5'000'000));

    state->manualNowNs = 2'000'000'000;
    pacer.requestFrame();
    clock->strokeStarted();
    QCOMPARE(pacer.lastPullPlannedNs(), qint64(2'007'000'000));

    int pulls = 0;
    qint64 issuedVBlankNs = 0;
    QMetaObject::Connection pullMark =
        connect(clock, &KisFramePullClock::pullRequested, this, [&] { pulls++; });
    QMetaObject::Connection issueMark =
        connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int) {
            issuedVBlankNs = pacer.lastIssuedVBlankNs();
            clock->strokeEnded();
        });

    // An input 1 ms before the pull deadline leaves the pull and the target
    // where they are, as before the change.
    state->manualNowNs = 2'006'000'000;
    pacer.requestFrame();
    QCOMPARE(pacer.lastPullPlannedNs(), qint64(2'007'000'000));
    QCOMPARE(pulls, 0);

    QElapsedTimer wait;
    wait.start();
    while (issuedVBlankNs == 0 && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    disconnect(pullMark);
    disconnect(issueMark);
    if (issuedVBlankNs == 0) clock->strokeEnded();

    QCOMPARE(pulls, 1);
    QCOMPARE(issuedVBlankNs, qint64(2'020'000'000));
}
void KisCanvasFramePacerContractTest::theLeadDoesNotMoveAnArmedTargetPastThePullDeadline()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 1'000'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    KisFramePullClock *clock = KisFramePullClock::instance();

    // Let one pull wake 10 ms after its deadline while the GUI thread waits,
    // so the wake is timer lateness and the next pull is planned 2 ms earlier
    // than its budget alone (the 2 ms cap).
    QElapsedTimer wait;
    QVERIFY(measureLatePull(pacer, clock, state, 10'000'000, false));
    QCOMPARE(pacer.pullLeadSamples(), 1);
    QCOMPARE(pacer.pullLeadNs(), qint64(2'000'000));

    // A hover frame arms the blank 11 ms after now, 3 ms before its issue. The
    // 2 ms budget alone fits, but with the 2 ms lead the pull time is already
    // past. The pacer pulls at once for the armed blank instead of taking the
    // following one; without a timer wake the lead does not shorten the 3 ms
    // that the pull has.
    state->manualNowNs = 2'009'000'000;
    qint64 issuedVBlankNs = 0;
    QMetaObject::Connection issueMark =
        connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int) {
            issuedVBlankNs = pacer.lastIssuedVBlankNs();
            clock->strokeEnded();
        });

    pacer.requestFrame();
    clock->strokeStarted();
    QCOMPARE(pacer.lastPullPlannedNs(), qint64(0));

    wait.restart();
    while (issuedVBlankNs == 0 && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    disconnect(issueMark);
    if (issuedVBlankNs == 0) clock->strokeEnded();

    QCOMPARE(issuedVBlankNs, qint64(2'020'000'000));
}

void KisCanvasFramePacerContractTest::thePullIsPlannedBeforeTheRecentWakeLateness()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 2'000'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    KisFramePullClock *clock = KisFramePullClock::instance();
    QCOMPARE(clock->activeStrokes(), 0);
    QCOMPARE(pacer.pullLeadNs(), qint64(0));

    // Let one pull wake 10 ms after its planned time while the GUI thread
    // waits for events, so the wake is timer lateness rather than GUI work.
    QElapsedTimer wait;
    QVERIFY(measureLatePull(pacer, clock, state, 10'000'000, false));
    // The 10 ms wake is capped at the 2 ms that a timer can lose.
    QCOMPARE(pacer.pullLeadSamples(), 1);
    QCOMPARE(pacer.pullLeadNs(), qint64(2'000'000));

    // The next stroke frame plans the pull 2 ms before the budget alone:
    // the pull is planned 8 ms after now, not 10 ms.
    QElapsedTimer sinceSchedule;
    qint64 pullAtNs = -1;
    qint64 nextIssueAtNs = -1;
    qint64 nextVBlankNs = 0;
    QMetaObject::Connection pullMark =
        connect(clock, &KisFramePullClock::pullRequested, this, [&] {
            if (pullAtNs < 0) pullAtNs = sinceSchedule.nsecsElapsed();
        });
    QMetaObject::Connection nextIssueMark =
        connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int) {
            nextIssueAtNs = sinceSchedule.nsecsElapsed();
            nextVBlankNs = pacer.lastIssuedVBlankNs();
            clock->strokeEnded();
        });

    state->manualNowNs = 3'000'000'000;
    sinceSchedule.start();
    clock->strokeStarted();
    pacer.requestFrame();
    // The issue is 12 ms after now; the pull is planned 4 ms before it, the
    // 2 ms stroke budget and the 2 ms lead.
    QCOMPARE(pacer.lastPullPlannedNs(), qint64(3'008'000'000));
    wait.restart();
    while (nextIssueAtNs < 0 && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    if (nextIssueAtNs < 0) clock->strokeEnded();
    disconnect(pullMark);
    disconnect(nextIssueMark);

    QCOMPARE(nextVBlankNs, qint64(3'020'000'000));
    QVERIFY2(pullAtNs >= 0, "the measured frame did not pull");
    QVERIFY2(nextIssueAtNs - pullAtNs >= 1'500'000,
             qPrintable(QString("%1 ms from pull to issue")
                            .arg((nextIssueAtNs - pullAtNs) / 1'000'000)));
}

void KisCanvasFramePacerContractTest::timerOnlyPullWakeRaisesTheLead()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 2'012'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    KisFramePullClock *clock = KisFramePullClock::instance();
    QCOMPARE(pacer.pullLeadSamples(), 0);

    // The GUI thread waits for events across the deadline and wakes 10 ms
    // late: the sample is timer lateness, so it raises the lead to its cap.
    QVERIFY(measureLatePull(pacer, clock, state, 10'000'000, false));
    QCOMPARE(pacer.pullLeadSamples(), 1);
    QCOMPARE(pacer.pullLeadNs(), qint64(2'000'000));

    // The lead is the 90th percentile of the timer-only samples, so a second
    // timer-only wake of 3 ms keeps it at the capped 10 ms sample.
    state->manualNowNs = 2'011'000'000;
    QVERIFY(measureLatePull(pacer, clock, state, 3'000'000, false));
    QCOMPARE(pacer.pullLeadSamples(), 2);
    QCOMPARE(pacer.pullLeadNs(), qint64(2'000'000));
}

void KisCanvasFramePacerContractTest::guiBusyPullWakeDoesNotRaiseTheLead()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 2'012'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    KisFramePullClock *clock = KisFramePullClock::instance();
    QCOMPARE(pacer.pullLeadNs(), qint64(0));

    // The GUI thread works past the deadline and the loop waits only
    // afterwards, so the 10 ms wake is that work, not timer lateness.
    QVERIFY(measureLatePull(pacer, clock, state, 10'000'000, true));
    QCOMPARE(pacer.pullLeadSamples(), 0);
    QCOMPARE(pacer.pullLeadNs(), qint64(0));

    // A timer-only wake raises the lead afterwards: the busy sample does not
    // fill the window against the timer-only ones.
    state->manualNowNs = 2'011'000'000;
    QVERIFY(measureLatePull(pacer, clock, state, 1'000'000, false));
    QCOMPARE(pacer.pullLeadSamples(), 1);
    QCOMPARE(pacer.pullLeadNs(), qint64(1'000'000));
}

void KisCanvasFramePacerContractTest::hoverFramesKeepTheNextVBlank()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 2'011'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    KisFramePullClock *clock = KisFramePullClock::instance();
    QCOMPARE(clock->activeStrokes(), 0);

    bool pulled = false;
    QMetaObject::Connection pullMark =
        connect(clock, &KisFramePullClock::pullRequested, this, [&] {
            pulled = true;
        });
    qint64 issuedVBlankNs = 0;
    QMetaObject::Connection issueMark =
        connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int) {
            issuedVBlankNs = pacer.lastIssuedVBlankNs();
        });

    pacer.requestFrame();
    QElapsedTimer wait;
    wait.start();
    while (!issuedVBlankNs && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    disconnect(pullMark);
    disconnect(issueMark);

    // Without a stroke the hover frame keeps the next blank 9 ms after now.
    QCOMPARE(issuedVBlankNs, qint64(2'020'000'000));
    QVERIFY(!pulled);
}

void KisCanvasFramePacerContractTest::hoverFrameIsIssuedWithoutWaitingForTheVBlank()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 2'011'000'000;
    state->allowsMultiplePresents = true;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);

    QElapsedTimer sinceRequest;
    QVector<Issue> issues;
    QMetaObject::Connection issueMark =
        connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int reason) {
            issues.append({sinceRequest.nsecsElapsed(), pacer.lastIssuedVBlankNs(), reason});
        });

    sinceRequest.start();
    pacer.requestFrame();

    QCOMPARE(issues.size(), 1);
    QCOMPARE(issues[0].reason, int(KisCanvasFramePacer::NoActiveStroke));
    QCOMPARE(issues[0].vblankNs, qint64(2'020'000'000));
    // The issue does not wait for the paint budget and the margin before the
    // blank: the hover paint takes about 0.2 ms.
    QVERIFY2(issues[0].timeNs < 1'000'000,
             qPrintable(QString("%1 us to the issue").arg(issues[0].timeNs / 1000)));

    // The one update gets one issue and leaves no timer behind.
    runEventLoop(40);
    disconnect(issueMark);
    QCOMPARE(issues.size(), 1);
}

void KisCanvasFramePacerContractTest::hoverRequestsInOneRefreshAreEachIssuedAtOnce()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 2'011'000'000;
    state->allowsMultiplePresents = true;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);

    QElapsedTimer sinceRequest;
    QVector<Issue> issues;
    QMetaObject::Connection issueMark =
        connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int reason) {
            issues.append({sinceRequest.nsecsElapsed(), pacer.lastIssuedVBlankNs(), reason});
        });

    // Three updates in one refresh each go out at once, all for the blank
    // ahead, without waiting for a timer or for the next blank.
    sinceRequest.start();
    pacer.requestFrame();
    QCOMPARE(issues.size(), 1);
    state->manualNowNs = 2'012'000'000;
    pacer.requestFrame();
    QCOMPARE(issues.size(), 2);
    state->manualNowNs = 2'013'000'000;
    pacer.requestFrame();
    QCOMPARE(issues.size(), 3);
    for (const Issue &issue : issues) {
        QCOMPARE(issue.reason, int(KisCanvasFramePacer::NoActiveStroke));
        QCOMPARE(issue.vblankNs, qint64(2'020'000'000));
        QVERIFY2(issue.timeNs < 1'000'000,
                 qPrintable(QString("%1 us to the issue").arg(issue.timeNs / 1000)));
    }

    // No timer stays behind to issue the consumed updates again.
    runEventLoop(40);
    disconnect(issueMark);
    QCOMPARE(issues.size(), 3);
}

void KisCanvasFramePacerContractTest::strokeStartingAfterAHoverIssueKeepsTheNextBlank()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 2'000'000'000;
    state->allowsMultiplePresents = true;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    KisFramePullClock *clock = KisFramePullClock::instance();
    QCOMPARE(clock->activeStrokes(), 0);

    QVector<qint64> issuedVBlanks;
    QMetaObject::Connection issueMark =
        connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int) {
            issuedVBlanks.append(pacer.lastIssuedVBlankNs());
        });

    // The hover frame goes out at once for the blank 20 ms ahead.
    pacer.requestFrame();
    QCOMPARE(issuedVBlanks.size(), 1);
    QCOMPARE(issuedVBlanks.first(), qint64(2'020'000'000));

    // The stroke starts in the same refresh; its update must not get a second
    // issue for the blank that already has one.
    clock->strokeStarted();
    pacer.requestFrame();
    QCOMPARE(issuedVBlanks.size(), 1);

    // The stroke update goes out for the following blank.
    QElapsedTimer wait;
    wait.start();
    while (issuedVBlanks.size() < 2 && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    clock->strokeEnded();
    disconnect(issueMark);

    QCOMPARE(issuedVBlanks.size(), 2);
    QCOMPARE(issuedVBlanks.at(1), qint64(2'040'000'000));
}

void KisCanvasFramePacerContractTest::strokeStartingWhileTheIssueTimerRunsPullsForTheArmedBlank()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 2'011'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    KisFramePullClock *clock = KisFramePullClock::instance();
    QCOMPARE(clock->activeStrokes(), 0);

    // The hover request arms its issue 1 ms after now, too close for the
    // stroke budget. The stroke starts before that timer fires, so the pacer
    // pulls at once for the armed blank and keeps its issue.
    pacer.requestFrame();

    int issueCount = 0;
    qint64 issuedVBlankNs = 0;
    QMetaObject::Connection issueMark =
        connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int) {
            issueCount++;
            issuedVBlankNs = pacer.lastIssuedVBlankNs();
            clock->strokeEnded();
        });

    state->manualNowNs = 2'011'500'000;
    clock->strokeStarted();
    // The pull has no timer: it runs inside the schedule that the stroke
    // start triggers. The armed issue keeps the blank 9 ms after now.
    QCOMPARE(pacer.lastPullPlannedNs(), qint64(0));

    QElapsedTimer wait;
    wait.start();
    while (issueCount == 0 && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    disconnect(issueMark);
    if (issueCount == 0) clock->strokeEnded();

    QCOMPARE(issueCount, 1);
    QCOMPARE(issuedVBlankNs, qint64(2'020'000'000));
}

void KisCanvasFramePacerContractTest::strokeStartingWhileTheNextBlankWaitsKeepsIt()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 2'011'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    KisFramePullClock *clock = KisFramePullClock::instance();
    QCOMPARE(clock->activeStrokes(), 0);

    QVector<qint64> issuedVBlanks;
    QMetaObject::Connection issueMark =
        connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int) {
            issuedVBlanks.append(pacer.lastIssuedVBlankNs());
        });

    // The first hover frame goes out for the blank 9 ms after now.
    pacer.requestFrame();
    QElapsedTimer wait;
    wait.start();
    while (issuedVBlanks.size() < 1 && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    QCOMPARE(issuedVBlanks.size(), 1);
    QCOMPARE(issuedVBlanks.first(), qint64(2'020'000'000));

    // The next hover update waits for the blank after that, so its issue timer
    // runs 12 ms after the blank at 2.020 s.
    state->manualNowNs = 2'012'000'000;
    pacer.requestFrame();
    QCOMPARE(issuedVBlanks.size(), 1);

    // The stroke starts while that timer runs. It must not issue again for the
    // blank that already has one, and its pull must not move the armed blank
    // earlier: the pull is planned 30 ms after the stroke's start time.
    state->manualNowNs = 2'013'000'000;
    clock->strokeStarted();
    QCOMPARE(issuedVBlanks.size(), 1);
    QCOMPARE(pacer.lastIssuedVBlankNs(), qint64(2'020'000'000));
    QCOMPARE(pacer.lastPullPlannedNs(), qint64(2'030'000'000));

    wait.restart();
    while (issuedVBlanks.size() < 2 && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    clock->strokeEnded();
    disconnect(issueMark);

    QCOMPARE(issuedVBlanks.size(), 2);
    QCOMPARE(issuedVBlanks.at(1), qint64(2'040'000'000));
}

void KisCanvasFramePacerContractTest::issuePrecedesTheCompositorDeadlineByThePaintBudget()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 1'000'000'000;
    // Android's frame timeline puts the compositor deadline 4 ms before the
    // vertical blank.
    state->deadlineLeadNs = 4'000'000;
    // The 3 ms initial paint budget and this margin put the issue at now when
    // the target is the deadline 16 ms after now, so the timer fires at once
    // and the manual clock does not move before the issue handler reads it.
    constexpr qint64 deadlineMarginNs = 13'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), deadlineMarginNs);

    qint64 issueTimeNs = 0;
    qint64 deadlineNs = 0;
    QMetaObject::Connection issueMark =
        connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int) {
            issueTimeNs = state->manualNowNs.load();
            deadlineNs = pacer.lastIssuedVBlankNs();
        });

    pacer.requestFrame();
    QElapsedTimer wait;
    wait.start();
    while (issueTimeNs == 0 && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    disconnect(issueMark);

    // The target is the deadline, not the vertical blank 20 ms after now.
    QCOMPARE(deadlineNs, qint64(1'016'000'000));
    QVERIFY(issueTimeNs > 0);
    QVERIFY2(issueTimeNs <= deadlineNs - pacer.paintBudgetNs(),
             qPrintable(QString("issue %1 us after the deadline minus the %2 us paint budget")
                            .arg((issueTimeNs - (deadlineNs - pacer.paintBudgetNs())) / 1000)
                            .arg(pacer.paintBudgetNs() / 1000)));
}

void KisCanvasFramePacerContractTest::projectionArrivingAfterThePullIsPickedUpBeforeTheIssue()
{
    auto state = std::make_shared<TimingState>();
    state->clock.start();
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    KisFramePullClock *clock = KisFramePullClock::instance();

    QStringList order;
    bool projectionReady = false;
    bool pickupSawProjection = false;
    pacer.setProjectionPickupHandler([&] {
        if (!projectionReady) return false;
        projectionReady = false;
        order << QStringLiteral("pickup");
        pickupSawProjection = true;
        return true;
    });
    connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int) {
        order << QStringLiteral("issue");
    });

    // The stroke answers the first pull, but its projection update reaches the
    // canvas after the pull and before the issue. The pacer must take it in
    // that window whether its event loop turn comes before the issue or not.
    int pulls = 0;
    const QMetaObject::Connection answer =
        connect(clock, &KisFramePullClock::pullRequested, this, [&] {
            pulls++;
            if (pulls != 1) return;
            order << QStringLiteral("pull");
            pacer.requestFrame();
            projectionReady = true;
            pacer.requestProjectionPickup();
        });

    clock->strokeStarted();
    QElapsedTimer wait;
    wait.start();
    while (!order.contains(QStringLiteral("issue")) && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    clock->strokeEnded();
    disconnect(answer);

    QVERIFY(!order.isEmpty() && order.first() == QStringLiteral("pull"));
    QVERIFY(pickupSawProjection);
    QCOMPARE(order.count(QStringLiteral("pickup")), 1);
    QVERIFY(order.contains(QStringLiteral("issue")));
    QVERIFY2(order.indexOf(QStringLiteral("pickup")) < order.indexOf(QStringLiteral("issue")),
             qPrintable(order.join(QStringLiteral(", "))));
}

void KisCanvasFramePacerContractTest::projectionArrivingAfterTheZeroDelayPickupIsTakenBeforeTheIssue()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 1'000'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    KisFramePullClock *clock = KisFramePullClock::instance();

    QStringList order;
    QVector<int> reasons;
    int handlerCalls = 0;
    bool updateWaiting = false;
    pacer.setProjectionPickupHandler([&] {
        handlerCalls++;
        if (!updateWaiting) {
            // The update reaches the canvas queue right after this pickup:
            // the notification arrived in time for the issue, not for the
            // zero-delay pickup before it.
            updateWaiting = true;
            state->manualNowNs += 3'000'000;
            return false;
        }
        updateWaiting = false;
        order << QStringLiteral("pickup");
        return true;
    });
    connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int reason) {
        reasons << reason;
        order << QStringLiteral("issue");
    });

    // The pull starts the frame and asks for the pickup that the stroke
    // notification queued for this event loop turn.
    bool pullSeen = false;
    const QMetaObject::Connection answer =
        connect(clock, &KisFramePullClock::pullRequested, &pacer, [&] {
            if (pullSeen) return;
            pullSeen = true;
            pacer.requestFrame();
            pacer.requestProjectionPickup();
        });

    QCOMPARE(pacer.strokeBudgetNs(), qint64(2'000'000));
    clock->strokeStarted();
    QElapsedTimer wait;
    wait.start();
    while (!order.contains(QStringLiteral("issue")) && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    clock->strokeEnded();
    disconnect(answer);

    QVERIFY(pullSeen);
    QCOMPARE(handlerCalls, 2);
    QCOMPARE(order.count(QStringLiteral("pickup")), 1);
    QVERIFY(order.contains(QStringLiteral("issue")));
    QVERIFY2(order.indexOf(QStringLiteral("pickup")) < order.indexOf(QStringLiteral("issue")),
             qPrintable(order.join(QStringLiteral(", "))));
    QCOMPARE(reasons.size(), 1);
    QCOMPARE(reasons.first(), int(KisCanvasFramePacer::DeadlineReached));
    // The late update taken just before the issue ends the pull wait, so its
    // 3 ms raises the stroke budget above the initial 2 ms.
    QCOMPARE(pacer.strokeBudgetNs(), qint64(3'000'000));
}

void KisCanvasFramePacerContractTest::notificationsBeforeTheTurnCauseOnePickup()
{
    auto state = std::make_shared<TimingState>();
    state->clock.start();
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);

    int handlerCalls = 0;
    QEventLoop pickupTurn;
    pacer.setProjectionPickupHandler([&] {
        handlerCalls++;
        // Leave the turn after the pickup, before the issue timer fires: the
        // pre-issue pickup runs the handler a second time by design.
        QTimer::singleShot(0, &pickupTurn, &QEventLoop::quit);
        return true;
    });

    // One stroke update produces several projection notifications; they are
    // coalesced into one pickup at the next event loop turn. A pickup that
    // runs the handler once per notification would call it twice.
    pacer.requestProjectionPickup();
    pacer.requestProjectionPickup();
    pickupTurn.exec();

    QCOMPARE(handlerCalls, 1);
}

void KisCanvasFramePacerContractTest::withoutDisplayTimingTheUpdateIsIssuedAtOnce()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 1'000'000'000;
    state->knowsVBlank = false;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);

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

void KisCanvasFramePacerContractTest::eagerStrokePullsWhenTheProjectionIsIdle()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 2'000'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs, true);
    KisFramePullClock *clock = KisFramePullClock::instance();

    qint64 pullAtNs = -1;
    int pulls = 0;
    const QMetaObject::Connection pullMark =
        connect(clock, &KisFramePullClock::pullRequested, this, [&] {
            pulls++;
            if (pullAtNs < 0) pullAtNs = state->manualNowNs.load();
        });

    // The stroke start arms the timer pull for 2'010 ms. A point at 2'001 ms
    // must start the update at the point instead of waiting for that timer.
    clock->strokeStarted();
    state->manualNowNs = 2'001'000'000;
    clock->requestEagerPull();
    const int pullsAtThePoint = pulls;
    const qint64 eagerPullAtNs = pullAtNs;
    clock->strokeEnded();
    disconnect(pullMark);

    QCOMPARE(pullsAtThePoint, 1);
    QCOMPARE(eagerPullAtNs, qint64(2'001'000'000));
}

void KisCanvasFramePacerContractTest::eagerStrokeCoalescesPointsDuringAProjectionUpdate()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 2'000'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs, true);
    KisFramePullClock *clock = KisFramePullClock::instance();

    int pulls = 0;
    int issues = 0;
    const QMetaObject::Connection pullMark =
        connect(clock, &KisFramePullClock::pullRequested, this, [&] {
            pulls++;
        });
    const QMetaObject::Connection issueMark =
        connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int) {
            issues++;
        });

    clock->strokeStarted();
    state->manualNowNs = 2'001'000'000;
    clock->requestEagerPull();
    QCOMPARE(pulls, 1);

    // Two more points arrive while the pulled projection update runs.
    state->manualNowNs = 2'002'000'000;
    clock->requestEagerPull();
    state->manualNowNs = 2'003'000'000;
    clock->requestEagerPull();
    QCOMPARE(pulls, 1);

    // The update ends; the coalesced update starts after the pickup returns.
    pacer.requestFrame();
    pacer.notifyProjectionUpdated();
    QElapsedTimer wait;
    wait.start();
    while (pulls < 2 && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    clock->strokeEnded();
    disconnect(pullMark);
    disconnect(issueMark);

    QCOMPARE(pulls, 2);
    QCOMPARE(issues, 0);
}

void KisCanvasFramePacerContractTest::eagerStrokeDefersPointsAfterTheIssueDeadline()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 2'000'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs, true);
    KisFramePullClock *clock = KisFramePullClock::instance();

    int pulls = 0;
    const QMetaObject::Connection pullMark =
        connect(clock, &KisFramePullClock::pullRequested, this, [&] {
            pulls++;
        });

    // The stroke start plans the issue for 2'012 ms and its pull for 2'010 ms.
    // The eager deadline is the issue minus the 2 ms stroke budget, 2'010 ms.
    clock->strokeStarted();
    QCOMPARE(pacer.lastPullPlannedNs(), qint64(2'010'000'000));

    state->manualNowNs = 2'011'000'000;
    clock->requestEagerPull();
    const int pullsAfterTheLatePoint = pulls;
    clock->strokeEnded();
    disconnect(pullMark);

    QCOMPARE(pullsAfterTheLatePoint, 0);
}

void KisCanvasFramePacerContractTest::eagerStrokeKeepsOneIssuePerRefresh()
{
    auto state = std::make_shared<TimingState>();
    state->clock.start();
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs, true);
    KisFramePullClock *clock = KisFramePullClock::instance();

    int issues = 0;
    const QMetaObject::Connection issueMark =
        connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int) {
            issues++;
        });

    // The stroke answers every pull with a projection update, as the image
    // does after the stroke writes its dabs.
    const QMetaObject::Connection answer =
        connect(clock, &KisFramePullClock::pullRequested, this, [&] {
            pacer.requestFrame();
            pacer.notifyProjectionUpdated();
        });

    // Points arrive every 2 ms, more often than the display refreshes. The
    // eager pulls must not add issues: one issue per refresh stays.
    QTimer points;
    points.setTimerType(Qt::PreciseTimer);
    connect(&points, &QTimer::timeout, clock, &KisFramePullClock::requestEagerPull);
    clock->strokeStarted();
    points.start(2);
    runEventLoop(300);
    points.stop();
    clock->strokeEnded();
    disconnect(answer);
    disconnect(issueMark);

    QVERIFY2(issues >= 8 && issues <= 16,
             qPrintable(QString("%1 issues in 300 ms at a 20 ms refresh").arg(issues)));
}

void KisCanvasFramePacerContractTest::disabledEagerStrokeKeepsThePullOnTheTimer()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 2'000'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs, false);
    KisFramePullClock *clock = KisFramePullClock::instance();

    int pulls = 0;
    const QMetaObject::Connection pullMark =
        connect(clock, &KisFramePullClock::pullRequested, this, [&] {
            pulls++;
        });

    clock->strokeStarted();
    const qint64 plannedPullNs = pacer.lastPullPlannedNs();
    state->manualNowNs = 2'001'000'000;
    clock->requestEagerPull();
    const int pullsAtThePoint = pulls;
    clock->strokeEnded();
    disconnect(pullMark);

    // The switch off keeps the former rule: the point waits for the timer.
    QCOMPARE(pullsAtThePoint, 0);
    QVERIFY2(plannedPullNs > qint64(2'001'000'000),
             qPrintable(QString("pull planned at %1").arg(plannedPullNs)));

}

void KisCanvasFramePacerContractTest::stillStrokeIssuesAFrameEveryRefreshWithKeepAlive()
{
    auto state = std::make_shared<TimingState>();
    state->clock.start();
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs, true, true);
    KisFramePullClock *clock = KisFramePullClock::instance();

    QVector<Issue> issues;
    FakeTiming timing(state);
    connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int reason) {
        issues.append({timing.nowNs(), pacer.lastIssuedVBlankNs(), reason});
    });

    // The pen rests inside the stroke: no requestFrame() arrives at all, as
    // when the input stream waits for the next pen event.
    clock->strokeStarted();
    runEventLoop(300);
    clock->strokeEnded();
    runEventLoop(60);

    QVERIFY2(issues.size() >= 6 && issues.size() <= 17,
             qPrintable(QString("%1 frames in 300 ms at a %2 ms refresh")
                            .arg(issues.size()).arg(periodNs / 1'000'000)));
    for (int i = 0; i < issues.size(); i++) {
        QCOMPARE(issues[i].reason, int(KisCanvasFramePacer::StrokeKeepAlive));
        if (i > 0) {
            QVERIFY2(issues[i].vblankNs - issues[i - 1].vblankNs >= periodNs,
                     "two keep-alive frames were issued for one refresh");
        }
    }
    // The stroke ended, so the keep-alive stops with it.
    const int afterStroke = issues.size();
    runEventLoop(60);
    QCOMPARE(issues.size(), afterStroke);
}

void KisCanvasFramePacerContractTest::stillStrokeIssuesNoFrameWithoutKeepAlive()
{
    auto state = std::make_shared<TimingState>();
    state->clock.start();
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    KisFramePullClock *clock = KisFramePullClock::instance();

    QVector<Issue> issues;
    connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int reason) {
        issues.append({0, pacer.lastIssuedVBlankNs(), reason});
    });

    // The default keeps the present behavior: a resting pen with no update
    // issues no frame.
    clock->strokeStarted();
    runEventLoop(300);
    clock->strokeEnded();
    runEventLoop(60);

    QVERIFY2(issues.isEmpty(),
             qPrintable(QString("%1 frames without an update").arg(issues.size())));
}

void KisCanvasFramePacerContractTest::frontBufferContactIssuesTheUpdateImmediately()
{
    KisFramePullClock *clock = KisFramePullClock::instance();
    QCOMPARE(clock->brushStrokes(), 0);

    {
        // A move or transform stroke also raises activeStrokes, but it paints
        // no brush line, so it must keep the deadline path.
        auto state = std::make_shared<TimingState>();
        state->manualClock = true;
        state->manualNowNs = 1'000'000'000;
        KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
        pacer.setFrontBufferForTest(true);

        QSignalSpy spy(&pacer, &KisCanvasFramePacer::issueRequested);
        clock->strokeStarted();
        pacer.requestFrame();
        QCOMPARE(spy.count(), 0);
        clock->strokeEnded();
        QCOMPARE(clock->activeStrokes(), 0);
    }

    {
        auto state = std::make_shared<TimingState>();
        state->manualClock = true;
        state->manualNowNs = 1'000'000'000;
        KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
        pacer.setFrontBufferForTest(true);

        QSignalSpy spy(&pacer, &KisCanvasFramePacer::issueRequested);
        clock->brushStrokeStarted();

        // Each update is issued from the requestFrame() call, without arming
        // the deadline timer; a second update in the same refresh is issued
        // too.
        pacer.requestFrame();
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.at(0).at(0).toInt(),
                 int(KisCanvasFramePacer::FrontBufferContact));
        pacer.requestFrame();
        QCOMPARE(spy.count(), 2);

        // With the brush line over, the deadline path issues again.
        clock->brushStrokeEnded();
        QCOMPARE(clock->brushStrokes(), 0);
        pacer.requestFrame();
        QCOMPARE(spy.count(), 2);
        runEventLoop(60);
        QCOMPARE(spy.count(), 3);
        QCOMPARE(spy.at(2).at(0).toInt(),
                 int(KisCanvasFramePacer::DeadlineReached));
    }
}

void KisCanvasFramePacerContractTest::frontBufferContactWaitsForTheDeadlineWithoutTheSwitch()
{
    // A Linux build does not take the Android switch, so the brush line keeps
    // the deadline path even though the switch defaults to on.
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 1'000'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    KisFramePullClock *clock = KisFramePullClock::instance();
    QCOMPARE(clock->brushStrokes(), 0);

    QSignalSpy spy(&pacer, &KisCanvasFramePacer::issueRequested);
    clock->brushStrokeStarted();
    pacer.requestFrame();
    QCOMPARE(spy.count(), 0);

    clock->brushStrokeEnded();
    runEventLoop(60);
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(0).toInt(),
             int(KisCanvasFramePacer::DeadlineReached));
}

void KisCanvasFramePacerContractTest::brushStrokeEndRequestsTheReturnFrame()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 1'000'000'000;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    pacer.setFrontBufferForTest(true);

    QSignalSpy spy(&pacer, &KisCanvasFramePacer::issueRequested);
    KisFramePullClock *clock = KisFramePullClock::instance();

    // The end of a brush line asks for one canvas update even though the
    // stroke left no pending update, so the canvas paints back into the back
    // buffer.
    clock->brushStrokeStarted();
    clock->brushStrokeEnded();
    runEventLoop(60);
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(0).toInt(),
             int(KisCanvasFramePacer::DeadlineReached));
}

void KisCanvasFramePacerContractTest::androidFramePeriodWaitsForEightDifferences()
{
    KisFramePeriodTracker tracker;
    // The 120 Hz panel of the measurement device reports a 8.33 ms period.
    const qint64 periodNs = 8'333'333;
    qint64 frameNs = 1'000'000'000;
    for (int i = 0; i < 8; ++i) {
        tracker.addFrameTimeNs(frameNs);
        frameNs += periodNs;
    }

    // Seven differences are not enough to name a grid.
    QCOMPARE(tracker.sampleCount(), 7);
    qint64 vblankNs = 0;
    qint64 measuredPeriodNs = 0;
    QVERIFY(!tracker.nextVBlankNs(frameNs, &vblankNs, &measuredPeriodNs));

    tracker.addFrameTimeNs(frameNs);
    QCOMPARE(tracker.sampleCount(), 8);
    QVERIFY(tracker.nextVBlankNs(frameNs + 3'000'000, &vblankNs,
                                 &measuredPeriodNs));
    QCOMPARE(measuredPeriodNs, periodNs);
    QCOMPARE(vblankNs, frameNs + periodNs);
}

void KisCanvasFramePacerContractTest::androidFramePeriodIsTheMedianOfTheRecentDifferences()
{
    KisFramePeriodTracker tracker;
    qint64 frameNs = 1'000'000'000;
    tracker.addFrameTimeNs(frameNs);
    // Twenty differences from 8.0 to 9.9 ms. The window keeps the last
    // sixteen, 8.4 to 9.9 ms; their upper median is 9.2 ms.
    for (int i = 0; i < 20; ++i) {
        frameNs += 8'000'000 + qint64(i) * 100'000;
        tracker.addFrameTimeNs(frameNs);
    }
    QCOMPARE(tracker.sampleCount(), KisFramePeriodTracker::SampleWindow);

    qint64 vblankNs = 0;
    qint64 periodNs = 0;
    QVERIFY(tracker.nextVBlankNs(frameNs, &vblankNs, &periodNs));
    QCOMPARE(periodNs, qint64(9'200'000));
    QCOMPARE(vblankNs, frameNs);
}

void KisCanvasFramePacerContractTest::androidFramePeriodSkipsACallbackThatMissedFrames()
{
    KisFramePeriodTracker tracker;
    const qint64 periodNs = 8'000'000;
    qint64 frameNs = 1'000'000'000;
    tracker.addFrameTimeNs(frameNs);
    for (int i = 0; i < 8; ++i) {
        frameNs += periodNs;
        tracker.addFrameTimeNs(frameNs);
    }
    QCOMPARE(tracker.sampleCount(), 8);

    // The callback missed one frame, so its difference is two periods. Its
    // time is still a vertical blank, but the difference must not move the
    // period.
    frameNs += 2 * periodNs;
    tracker.addFrameTimeNs(frameNs);
    QCOMPARE(tracker.sampleCount(), 8);

    qint64 vblankNs = 0;
    qint64 measuredPeriodNs = 0;
    QVERIFY(tracker.nextVBlankNs(frameNs + 1'000'000, &vblankNs,
                                 &measuredPeriodNs));
    QCOMPARE(measuredPeriodNs, periodNs);
    QCOMPARE(vblankNs, frameNs + periodNs);

    // The next normal difference enters the window again.
    frameNs += periodNs;
    tracker.addFrameTimeNs(frameNs);
    QCOMPARE(tracker.sampleCount(), 9);
}

void KisCanvasFramePacerContractTest::earliestDeadlineSkipsTheOnesTheFrameCannotMeet()
{
    // 120 Hz timelines, 8.33 ms apart, with the preferred one in the middle.
    const qint64 deadlines[] = {8'333'333, 16'666'666, 24'999'999};
    // A 4 ms lead leaves the 8.3 ms deadline reachable.
    QCOMPARE(earliestDeadlineIndex(deadlines, 3, 4'000'000, 1), 0);
    // A 10 ms lead makes the first deadline too close; the 16.7 ms one wins
    // even though the preferred timeline is the 25 ms one.
    QCOMPARE(earliestDeadlineIndex(deadlines, 3, 10'000'000, 2), 1);
    // A deadline exactly at the ready time is too close; it must be later.
    QCOMPARE(earliestDeadlineIndex(deadlines, 3, 8'333'333, 2), 1);
    // No deadline is far enough ahead: keep the preferred timeline.
    QCOMPARE(earliestDeadlineIndex(deadlines, 3, 25'000'000, 2), 2);
    // The earliest qualifying deadline wins, not the first qualifying one.
    const qint64 unordered[] = {24'000'000, 9'000'000, 16'000'000};
    QCOMPARE(earliestDeadlineIndex(unordered, 3, 1'000'000, 2), 1);
}

void KisCanvasFramePacerContractTest::latchDelayOverHalfAPeriodShowsBacklog()
{
    const qint64 period = 8'333'333;
    const qint64 deadline = 1'000'000'000;

    // A latch at the deadline keeps the frame on time.
    const LatchBacklogDecision onTime =
        judgeLatchBacklog(deadline, deadline, period);
    QCOMPARE(onTime.delayNs, qint64(0));
    QVERIFY(!onTime.backlog);

    // Half a period late still belongs to the aimed refresh.
    QVERIFY(!judgeLatchBacklog(deadline + period / 2, deadline, period).backlog);

    // One nanosecond over half a period means the frame waited for the next
    // refresh.
    const LatchBacklogDecision late =
        judgeLatchBacklog(deadline + period / 2 + 1, deadline, period);
    QVERIFY(late.backlog);
    QCOMPARE(late.delayNs, period / 2 + 1);

    // An early latch is not a backlog.
    QVERIFY(!judgeLatchBacklog(deadline - 5'000'000, deadline, period).backlog);

    // The threshold follows the current period: 5 ms is over half of 120 Hz
    // and under half of 60 Hz.
    QVERIFY(judgeLatchBacklog(deadline + 5'000'000, deadline, 8'333'333).backlog);
    QVERIFY(!judgeLatchBacklog(deadline + 5'000'000, deadline, 16'666'666).backlog);
}

void KisCanvasFramePacerContractTest::latchedFrameKeepsTheIssue()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 1'000'000'000;
    LatchFeed feed;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    feed.install(pacer);

    QVector<qint64> issuedVBlanks;
    connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int) {
        issuedVBlanks.append(pacer.lastIssuedVBlankNs());
        if (issuedVBlanks.size() == 1) {
            // The first frame swapped and the probe reported its latch time
            // inside the aimed refresh.
            feed.composingFrameId = 41;
            pacer.notifyFrameComposing();
            feed.sample = {41, 1'025'000'000};
            feed.haveSample = true;
        }
    });

    pacer.requestFrame();
    QElapsedTimer wait;
    wait.start();
    while (issuedVBlanks.isEmpty() && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    QCOMPARE(issuedVBlanks.size(), 1);
    QCOMPARE(issuedVBlanks[0], qint64(1'020'000'000));

    // A latch 5 ms after the 1.020 s deadline is under the 10 ms half period,
    // so the next update is issued for the following blank.
    state->manualNowNs = 1'025'000'000;
    pacer.requestFrame();
    wait.restart();
    while (issuedVBlanks.size() < 2 && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    QCOMPARE(issuedVBlanks.size(), 2);
    QCOMPARE(issuedVBlanks[1], qint64(1'040'000'000));
}

void KisCanvasFramePacerContractTest::backloggedLatchHoldsTheNextIssueOnce()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 1'000'000'000;
    LatchFeed feed;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    feed.install(pacer);

    QVector<qint64> issuedVBlanks;
    int issues = 0;
    connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int) {
        ++issues;
        issuedVBlanks.append(pacer.lastIssuedVBlankNs());
        if (issues == 1) {
            feed.composingFrameId = 41;
            pacer.notifyFrameComposing();
            // The latch came 10.001 ms after the aimed deadline, over half of
            // the 20 ms period: the queue still held that frame.
            feed.sample = {41, 1'030'001'000};
            feed.haveSample = true;
        } else if (issues == 2) {
            feed.composingFrameId = 42;
            pacer.notifyFrameComposing();
            feed.sample = {42, 1'070'001'000};
            feed.haveSample = true;
        }
    });

    pacer.requestFrame();
    QElapsedTimer wait;
    wait.start();
    while (issuedVBlanks.size() < 1 && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    QCOMPARE(issuedVBlanks.size(), 1);
    QCOMPARE(issuedVBlanks[0], qint64(1'020'000'000));

    // The next update is held for the blank whose issue the backlog reaches.
    state->manualNowNs = 1'025'000'000;
    pacer.requestFrame();
    runEventLoop(20);
    QCOMPARE(issuedVBlanks.size(), 1);

    // The same latch time cannot hold a second issue: the hold waits for a
    // frame swapped after it. This attempt issues for the following blank.
    state->manualNowNs = 1'055'000'000;
    wait.restart();
    while (issuedVBlanks.size() < 2 && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    QCOMPARE(issuedVBlanks.size(), 2);
    QCOMPARE(issuedVBlanks[1], qint64(1'060'000'000));

    // The frame swapped after the hold reports a latch past its deadline, so
    // the next issue is held again.
    state->manualNowNs = 1'075'000'000;
    pacer.requestFrame();
    runEventLoop(30);
    QCOMPARE(issuedVBlanks.size(), 2);
}

void KisCanvasFramePacerContractTest::latchWithinTwoPeriodsHoldsTheNextIssue()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 1'000'000'000;
    LatchFeed feed;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);
    feed.install(pacer);

    QVector<qint64> issuedVBlanks;
    connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int) {
        issuedVBlanks.append(pacer.lastIssuedVBlankNs());
    });

    // The first frame aims at 1.020 s; its latch arrives 10.001 ms late, over
    // half the period, so the record shows a backlog.
    pacer.requestFrame();
    QElapsedTimer wait;
    wait.start();
    while (issuedVBlanks.size() < 1 && wait.elapsed() < 1000) {
        runEventLoop(5);
    }
    QCOMPARE(issuedVBlanks.size(), 1);
    QCOMPARE(issuedVBlanks[0], qint64(1'020'000'000));
    feed.composingFrameId = 41;
    pacer.notifyFrameComposing();
    feed.sample = {41, 1'030'001'000};
    feed.haveSample = true;

    // The next request comes 5 ms after that target, within two 20 ms periods,
    // so the record describes the queue the issue meets and holds it.
    state->manualNowNs = 1'025'000'000;
    pacer.requestFrame();
    runEventLoop(20);
    QCOMPARE(issuedVBlanks.size(), 1);
}

void KisCanvasFramePacerContractTest::frameWithoutADeadlineKeepsTheIssueTime()
{
    auto state = std::make_shared<TimingState>();
    state->manualClock = true;
    state->manualNowNs = 1'000'000'000;
    state->knowsVBlank = false;
    KisCanvasFramePacer pacer(std::make_unique<FakeTiming>(state), marginNs);

    QVector<qint64> issuedVBlanks;
    connect(&pacer, &KisCanvasFramePacer::issueRequested, this, [&](int) {
        issuedVBlanks.append(pacer.lastIssuedVBlankNs());
        if (issuedVBlanks.size() == 1) {
            // The frame carried no display timing, so its latch has no
            // deadline to judge the next issue by.
            state->manualNowNs = 1'005'000'000;
            pacer.notifyFrameComposing();
        }
    });

    pacer.requestFrame();
    QCOMPARE(issuedVBlanks.size(), 1);
    QCOMPARE(issuedVBlanks[0], qint64(0));

    // A frame without a deadline is not held.
    state->knowsVBlank = true;
    pacer.requestFrame();
    QElapsedTimer wait;
    wait.start();
    while (issuedVBlanks.size() < 2 && wait.elapsed() < 1000) {
        runEventLoop(5);
    }

    QCOMPARE(issuedVBlanks.size(), 2);
    QCOMPARE(issuedVBlanks[1], qint64(1'020'000'000));
}

QTEST_MAIN(KisCanvasFramePacerContractTest)
#include "KisCanvasFramePacerContractTest.moc"
