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

class QWindow;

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

    /// The time before the target vertical blank that a frame must be issued
    /// for the compositor to take it for that blank. Zero when the platform
    /// does not learn it.
    virtual qint64 compositorLeadNs() const { return 0; }
    /// The pacer issued a frame meant for targetVBlankNs, or zero when it
    /// issued without display timing. The presentation feedback of that frame
    /// updates compositorLeadNs().
    virtual void frameIssued(qint64 targetVBlankNs) { Q_UNUSED(targetVBlankNs) }

    /// The display timing of this platform, or null where it is unknown.
    /// window resolves the window whose surface the timing follows; it may be
    /// null until the window exists.
    static std::unique_ptr<KisDisplayTiming> createForPlatform(
        std::function<QWindow *()> window = {});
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
 * The pacer issues at most one canvas update per refresh, as late as the
 * measured paint time allows before the vertical blank. While a stroke is
 * active, it first pulls the stroke update (KisFramePullClock) early enough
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
        NoDisplayTiming = 2
    };

    KisCanvasFramePacer(std::unique_ptr<KisDisplayTiming> timing,
                        qint64 marginNs,
                        QObject *parent = nullptr);
    ~KisCanvasFramePacer() override;

    /// A pacer when frame pacing is on for this process and the platform
    /// reports the display timing; null otherwise.
    static std::unique_ptr<KisCanvasFramePacer> createForPlatform(
        std::function<QWindow *()> window = {});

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

    qint64 paintBudgetNs() const;
    qint64 strokeBudgetNs() const;
    /// The vertical blank that the latest issued update was meant for.
    qint64 lastIssuedVBlankNs() const;

Q_SIGNALS:
    /// Issue the saved canvas update now.
    void issueRequested(int reason);

private:
    void schedule();
    void onPullTimer();
    void onIssueTimer();
    void onPickupTimer();
    /// Drain the canvas projection queue once. The probe marks the pickup only
    /// when it took an update; extra says which place took it.
    bool pickupProjection(qint64 markExtra);
    void issue(IssueReason reason);
    void armTimer(QTimer &timer, qint64 atNs, qint64 nowNs);

    static void addSample(QVector<qint64> &samples, qint64 value);
    static qint64 upperSample(const QVector<qint64> &samples, qint64 fallback);

private:
    std::unique_ptr<KisDisplayTiming> m_timing;
    const qint64 m_marginNs;

    QTimer m_pullTimer;
    QTimer m_issueTimer;
    QTimer m_pickupTimer;
    std::function<bool()> m_projectionPickupHandler;

    bool m_pending = false;
    qint64 m_targetVBlankNs = 0;
    qint64 m_periodNs = 0;
    qint64 m_pulledForNs = 0;
    qint64 m_issuedForNs = 0;
    qint64 m_pullTimeNs = 0;
    qint64 m_pullPlannedNs = 0;
    qint64 m_issueTimeNs = 0;

    QVector<qint64> m_paintSamples;
    QVector<qint64> m_strokeSamples;
};

#endif // KIS_CANVAS_FRAME_PACER_H
