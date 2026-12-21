/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_STROKE_PREDICTION_RENDER_BUDGET_H
#define KIS_STROKE_PREDICTION_RENDER_BUDGET_H

#include <QtGlobal>

/**
 * The time budget of the prediction render of FreehandStrokeStrategy.
 *
 * The prediction render runs as a stroke job, and the next point of the real
 * stroke starts only after it. A brush with dense dabs makes one render long:
 * c) Pencil-3 Large 4B at 10 px places a dab every 0.5 px, and one render of
 * about 180 predicted dabs took 12 to 14 ms on SM-T970. About 80 renders per
 * second then filled the stroke's job order, the real points waited behind
 * them, and the drawn point lag grew to 57 to 101 ms within one second of a
 * stroke (prediction off: 10 to 13 ms, Issue #108, 2026-12-16).
 *
 * The prediction image replaces the layer in its whole rectangle, so every
 * update has to render it again: an old image hides the real dabs that were
 * written inside the rectangle since. The budget therefore shortens the
 * predicted line and never skips a render.
 *
 * The budget collects 1 / renderTimeShare of the time between render starts,
 * up to maximumCreditNs, and every render spends its duration. The start
 * interval varies between updates, so a budget taken from one interval alone
 * shortened the prediction of light brushes as well. The collected time covers
 * that variation, and the renders still leave the rest of the time to the real
 * points. Once a render of the stroke took more than its budget, the later
 * renders of that stroke paint the prediction in limitedSteps pieces and stop
 * at a deadline. A stroke that stays within the budget paints the predicted
 * points unchanged.
 *
 * The class reads no clock, so the contract test can check the decision
 * without a stroke, an image or a thread.
 */
class KisStrokePredictionRenderBudget
{
public:
    /// The renders may use 1 / renderTimeShare of the time of the stroke.
    static constexpr qint64 renderTimeShare = 2;

    /// The longest time one render may use after a pause of the updates.
    static constexpr qint64 maximumCreditNs = 8'000'000;

    /// Number of pieces of a prediction that is painted against a deadline.
    static constexpr int limitedSteps = 8;

    /// Starts a render and returns the time when it has to stop, or 0 when it
    /// paints the whole prediction.
    qint64 start(qint64 nowNs)
    {
        if (m_startNs >= 0) {
            m_creditNs = qMin(maximumCreditNs, m_creditNs + (nowNs - m_startNs) / renderTimeShare);
        }
        m_startNs = nowNs;
        return m_limited ? nowNs + qMax(qint64(0), m_creditNs) : 0;
    }

    /// Finishes the render of the last start(). Returns whether this render
    /// is the one that limits the later renders of the stroke.
    bool finish(qint64 nowNs)
    {
        m_creditNs = qMax(-maximumCreditNs, m_creditNs - (nowNs - m_startNs));
        if (m_limited || m_creditNs >= 0) return false;
        m_limited = true;
        return true;
    }

private:
    qint64 m_startNs {-1};
    qint64 m_creditNs {maximumCreditNs};
    bool m_limited {false};
};

#endif // KIS_STROKE_PREDICTION_RENDER_BUDGET_H
