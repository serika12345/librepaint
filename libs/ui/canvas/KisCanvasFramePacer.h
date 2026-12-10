/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef KIS_CANVAS_FRAME_PACER_H
#define KIS_CANVAS_FRAME_PACER_H

#include "kritaui_export.h"

#include <QObject>
#include <QTimer>
#include <QVector>

#include <functional>
#include <memory>

/**
 * The display refresh as the platform reports it. Times are nanoseconds on
 * one monotonic clock.
 */
class KRITAUI_EXPORT KisDisplayTiming
{
public:
    virtual ~KisDisplayTiming();
    virtual qint64 nowNs() const = 0;
    /// A vertical blank on the refresh grid, before or after now, and the
    /// refresh period; false when the platform cannot tell them now.
    virtual bool vblank(qint64 *vblankNs, qint64 *periodNs) const = 0;
    /// Whether the platform can present several frames within one refresh
    /// without blocking the GUI thread. On Windows the second present in one
    /// refresh blocked it for about 11 ms, so the pacer keeps one issue per
    /// refresh there; on macOS and iOS it presents each update at once.
    virtual bool allowsMultiplePresentsPerVBlank() const;

    /// The display timing of this platform, or null where it is unknown.
    static std::unique_ptr<KisDisplayTiming> createForPlatform();
};

/**
 * Paces the canvas frames to the display refresh (Issue #108, 2026-12-03).
 *
 * The canvas used to present a frame for every update request. On Windows
 * the canvas painted about every 10.6 ms against a 16.7 ms refresh, and the
 * second present within one refresh blocked the GUI thread for about 11 ms
 * in 57% of the frames. A stroke update that arrived meanwhile waited until
 * the block ended.
 *
 * The pacer issues at most one canvas update per refresh where the platform
 * blocks on a second present within one refresh, and issues a stroke-less
 * update at once where it does not (KisDisplayTiming, mac21). While a stroke
 * is active, it first pulls the stroke update (KisFramePullClock) early enough
 * for the measured time from the pull to the projection update, so the
 * newest dabs reach the frame that the compositor takes next. The period and
 * the phase come from the platform; no frame period is assumed.
 */
class KRITAUI_EXPORT KisCanvasFramePacer : public QObject
{
    Q_OBJECT
public:
    enum IssueReason {
        DeadlineReached = 0,
        ProjectionAfterPull = 1,
        NoDisplayTiming = 2,
        NoActiveStroke = 3
    };

    /// An input that arrives after the armed pull's deadline pulls at once
    /// for the armed blank.
    KisCanvasFramePacer(std::unique_ptr<KisDisplayTiming> timing,
                        qint64 marginNs,
                        QObject *parent = nullptr);
    ~KisCanvasFramePacer() override;

    /// A pacer when frame pacing is on for this process and the platform
    /// reports the display timing; null otherwise.
    static std::unique_ptr<KisCanvasFramePacer> createForPlatform();

    /// The canvas has an update to show; it is issued with the next frame.
    void requestFrame();
    /// A projection notification arrived. The canvas handler is called once
    /// at the next event loop turn for all notifications until then, and
    /// again before the next issued frame.
    void requestProjectionPickup();
    /// The canvas drains the projection updates that are waiting in its
    /// queue. It runs on the GUI thread. It returns true when it took at
    /// least one update that the next frame must show.
    void setProjectionPickupHandler(std::function<bool()> handler);
    /// The canvas projection received image data.
    void notifyProjectionUpdated();
    /// The canvas finished painting a frame and hands it to the window
    /// composition (QOpenGLWidget::aboutToCompose). The swap after it can
    /// block until a vertical blank, so it does not measure the paint.
    void notifyFrameComposing();
    /**
     * The canvas did not present the issued frame: the flip waitable object
     * was not ready at the issue, or the present failed and the path fell
     * back to WGL. The update stays pending and is planned for a later blank.
     */
    void notifyFrameSkipped();
    /**
     * The GPU finished the frame that the latest issue started; ns is the
     * time from the issue to the completion. Once these samples exist they
     * replace the composing samples as the paint budget.
     */
    void notifyFrameGpuDone(qint64 ns);
    /**
     * Called shortly before a frame is issued, so the canvas can lock its
     * present target and keep that wait out of the issue to present path.
     * No handler means no preparation timer.
     */
    void setIssuePreparationHandler(std::function<void()> handler);

    qint64 paintBudgetNs() const;
    qint64 strokeBudgetNs() const;
    /// The recent time from an onset pull to its projection update: the first
    /// pull after a pull that brought no stroke update. These samples are kept
    /// apart from the mid-stroke ones when LIBREPAINT_PACER_ONSET_BUDGET=1.
    qint64 onsetBudgetNs() const;
    /// The recent timer-only pull wake lateness (now minus the pull's timer
    /// deadline) that the next pull is planned before, capped at 2 ms. A wake
    /// where the GUI thread was busy at the deadline measures that work, not
    /// the timer, and does not raise the lead (Issue #108, 2026-12-07).
    qint64 pullLeadNs() const;
    /// The timer-only wake samples in the window that pullLeadNs() reads;
    /// this is the y of pacer_pull_lead.
    int pullLeadSamples() const;
    /// The timer deadline that the latest schedule planned for the pull, on
    /// the timing clock, or 0 when it planned no pull.
    qint64 lastPullPlannedNs() const;
    /// The vertical blank that the latest issued update was meant for.
    qint64 lastIssuedVBlankNs() const;

Q_SIGNALS:
    /// Issue the saved canvas update now.
    void issueRequested(int reason);

private:
    /// One pull wake: the lateness against the timer deadline and whether the
    /// GUI thread was idle in the event loop at the deadline. Only the
    /// timer-only samples feed the lead.
    struct PullWakeSample {
        qint64 latenessNs;
        bool timerOnly;
    };

    void schedule();
    void onPullTimer();
    /// Pulls the stroke update now. fromSchedule marks a pull that schedule()
    /// takes after the pull deadline instead of a timer wake.
    void pullFrame(bool fromSchedule);
    void onIssueTimer();
    void onPickupTimer();
    void onPrepareTimer();
    /// Arms the preparation wake shortly before @p issueAtNs, or stops it
    /// when there is no handler or the time has already passed.
    void armPrepareTimer(qint64 issueAtNs, qint64 nowNs);
    /// The budget for the next pull. After a pull that brought no stroke
    /// update, the onset window's upper sample replaces the stroke budget when
    /// the onset budget switch is on; the larger of the two wins.
    qint64 nextPullBudgetNs(qint64 periodNs) const;
    /// Drain the canvas projection queue once. The probe marks the pickup only
    /// when it took an update; extra says which place took it.
    bool pickupProjection(qint64 markExtra);
    void issue(IssueReason reason);
    /// Record the planned issue and target; steps is the refresh count from
    /// the latest vertical blank, or -1 for a re-plan of an armed issue.
    void markArm(qint64 nowNs, qint64 steps);
    void armTimer(QTimer &timer, qint64 atNs, qint64 nowNs);
    /// The event dispatcher started waiting for events at this time.
    void noteEventLoopBlocked();
    /// The event dispatcher woke from that wait at this time.
    void noteEventLoopWoke();
    /// True when the GUI thread was idle in the event loop at @p deadlineNs:
    /// it had started waiting before the deadline and no event processing ran
    /// between the deadline and the wake.
    bool eventLoopIdleAt(qint64 deadlineNs) const;
    void addPullWakeSample(qint64 latenessNs, bool timerOnly);
    int timerOnlySampleCount() const;
    /// The pull's whole-millisecond timer delay: as many milliseconds before
    /// the issue's real fire time as the stroke budget and the pull lead need,
    /// rounded down. A negative delay means the issue has too few whole
    /// milliseconds left for them, so the target must move instead.
    static qint64 planPullDelayMs(qint64 issueFireNs, qint64 nowNs,
                                  qint64 strokeBudgetNs, qint64 leadNs);
    /// The whole-millisecond timer deadline for the pull: Qt drops the
    /// sub-millisecond remainder, so keep the budget and the lead their whole
    /// milliseconds before the issue's fire time.
    static qint64 planPullNs(qint64 issueFireNs, qint64 nowNs,
                             qint64 strokeBudgetNs, qint64 leadNs);

    static void addSample(QVector<qint64> &samples, qint64 value);
    static qint64 upperSample(const QVector<qint64> &samples, qint64 fallback,
                              qint64 minimum);

private:
    std::unique_ptr<KisDisplayTiming> m_timing;
    const qint64 m_marginNs;

    QTimer m_pullTimer;
    QTimer m_issueTimer;
    QTimer m_pickupTimer;
    QTimer m_prepareTimer;
    std::function<bool()> m_projectionPickupHandler;
    std::function<void()> m_issuePreparationHandler;

    bool m_pending = false;
    /// True while issueRequested() reaches the canvas, so a skip reported
    /// from that handler leaves the re-plan to issue() instead of arming
    /// the timers twice.
    bool m_issuing = false;
    qint64 m_targetVBlankNs = 0;
    qint64 m_periodNs = 0;
    qint64 m_pulledForNs = 0;
    qint64 m_issuedForNs = 0;
    qint64 m_pullTimeNs = 0;
    qint64 m_pullPlannedNs = 0;
    qint64 m_pullDeadlineNs = 0;
    qint64 m_pullLeadAppliedNs = 0;
    qint64 m_issueAtNs = 0;
    /// When the issue timer really fires: the issue time rounded down to the
    /// timer's whole-millisecond grid.
    qint64 m_issueFireNs = 0;
    qint64 m_issueTimeNs = 0;
    /// When the event dispatcher started waiting for events, 0 when the
    /// dispatcher reports no wait yet.
    qint64 m_loopBlockedAtNs = 0;
    /// When the event dispatcher woke from the last wait, 0 while it is
    /// waiting.
    qint64 m_loopWokeAtNs = 0;

    QVector<qint64> m_paintSamples;
    QVector<qint64> m_gpuSamples;
    /// The onset pulls' time to their projection update, kept apart from
    /// m_strokeSamples while the onset budget switch is on.
    QVector<qint64> m_onsetSamples;
    /// LIBREPAINT_PACER_ONSET_BUDGET=1: plan the pull after an unanswered pull
    /// with the onset window's budget.
    const bool m_onsetBudgetEnabled;
    /// True while the latest pull's update has arrived. A pull that runs with
    /// this false is the first pull after an unanswered one.
    bool m_pullUpdated = true;
    /// True when the latest pull came after a pull without an update: this
    /// pull may be the stroke's onset.
    bool m_pullPendingOnset = false;
    /// The budget that planned the latest pull, for pacer_pull_onset.
    qint64 m_pullBudgetAppliedNs = 0;
    /// Composing samples seen since the latest GPU completion. Two of them
    /// mean the GPU completion stopped arriving (the WGL fallback), so the
    /// flip path's samples no longer describe the paint.
    int m_composingSinceGpu = 0;
    QVector<qint64> m_strokeSamples;
    QVector<PullWakeSample> m_pullWakeSamples;
};

#endif // KIS_CANVAS_FRAME_PACER_H
