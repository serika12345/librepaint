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
 * The pacer issues at most one canvas update per refresh, as late as the
 * measured paint time allows before the vertical blank. While a stroke is
 * active, it first pulls the stroke update (KisFramePullClock) early enough
 * for the measured time from the pull to the projection update, so the
 * newest dabs reach the frame that the compositor takes next. The period and
 * the phase come from the platform; no frame period is assumed.
 *
 * The compositor takes a frame some time before the vertical blank, and that
 * time differs between devices. On the 2026-12-04 Surface records, frames
 * whose paint ended less than about 1.5 ms before the vertical blank were
 * shown one refresh late, and a fixed 1 ms margin left 11% of the frames
 * late. The margin is therefore learned: a frame whose swap finished more
 * than half a refresh after its vertical blank counts as late, and the
 * margin moves until about 2% of the frames are late.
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

    enum MarginMode {
        LearnedMargin,
        FixedMargin
    };

    /// marginNs is the fixed margin, or the start of the learned one.
    KisCanvasFramePacer(std::unique_ptr<KisDisplayTiming> timing,
                        qint64 marginNs,
                        MarginMode marginMode,
                        QObject *parent = nullptr);
    ~KisCanvasFramePacer() override;

    /// A pacer when frame pacing is on for this process and the platform
    /// reports the display timing; null otherwise.
    static std::unique_ptr<KisCanvasFramePacer> createForPlatform();

    /// The canvas has an update to show; it is issued with the next frame.
    void requestFrame();
    /// The canvas projection received image data.
    void notifyProjectionUpdated();
    /// The canvas finished painting a frame and hands it to the window
    /// composition (QOpenGLWidget::aboutToCompose). The swap after it can
    /// block until a vertical blank, so it does not measure the paint.
    void notifyFrameComposing();
    /// The window swapped the frame (QOpenGLWidget::frameSwapped). The swap
    /// waits for the compositor, so a frame that missed its vertical blank
    /// finishes its swap about one refresh later.
    void notifyFrameSwapped();

    qint64 paintBudgetNs() const;
    qint64 strokeBudgetNs() const;
    /// The time kept between the expected end of the paint and the vertical
    /// blank.
    qint64 marginNs() const;
    /// The vertical blank that the latest issued update was meant for.
    qint64 lastIssuedVBlankNs() const;

Q_SIGNALS:
    /// Issue the saved canvas update now.
    void issueRequested(int reason);

private:
    void schedule();
    void onPullTimer();
    void onIssueTimer();
    void issue(IssueReason reason);
    void armTimer(QTimer &timer, qint64 atNs, qint64 nowNs);

    static void addSample(QVector<qint64> &samples, qint64 value);
    static qint64 upperSample(const QVector<qint64> &samples, qint64 fallback);

private:
    std::unique_ptr<KisDisplayTiming> m_timing;
    qint64 m_marginNs;
    const MarginMode m_marginMode;

    QTimer m_pullTimer;
    QTimer m_issueTimer;

    bool m_pending = false;
    qint64 m_targetVBlankNs = 0;
    qint64 m_periodNs = 0;
    qint64 m_pulledForNs = 0;
    qint64 m_issuedForNs = 0;
    qint64 m_pullTimeNs = 0;
    qint64 m_issueTimeNs = 0;
    qint64 m_presentForNs = 0;

    QVector<qint64> m_paintSamples;
    QVector<qint64> m_strokeSamples;
};

#endif // KIS_CANVAS_FRAME_PACER_H
