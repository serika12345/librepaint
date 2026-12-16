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
 * predicted line and never skips a render. Once a render of the stroke took
 * more than 1 / renderTimeShare of the time between two render starts, the
 * later renders of that stroke paint the prediction in limitedSteps pieces
 * and stop at a deadline. A stroke that stays within the budget paints the
 * predicted points unchanged.
 *
 * The functions are pure so the contract test can check the decision without
 * a stroke, an image or a thread.
 */
namespace KisStrokePredictionRenderBudget
{
/// A render may use 1 / renderTimeShare of the time between render starts.
constexpr qint64 renderTimeShare = 4;

/// Number of pieces of a prediction that is painted against a deadline.
constexpr int limitedSteps = 8;

/// The time a render that starts at startNs may use. previousStartNs is
/// negative before the first render of the stroke, which has no limit (0).
inline qint64 budgetNs(qint64 startNs, qint64 previousStartNs)
{
    return previousStartNs < 0 ? 0 : (startNs - previousStartNs) / renderTimeShare;
}

/// Whether a finished render used more than its budget.
inline bool exceeds(qint64 durationNs, qint64 budgetNs)
{
    return budgetNs > 0 && durationNs > budgetNs;
}
}

#endif // KIS_STROKE_PREDICTION_RENDER_BUDGET_H
