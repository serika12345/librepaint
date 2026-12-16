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
 * A render may therefore start only after the previous render's share of the
 * time since its start has dropped to 1 / renderIntervalFactor. A render of
 * 1 ms allows a new render every 4 ms, which is shorter than a display
 * refresh, so a light brush renders the prediction as before; a render of
 * 12 ms waits 48 ms, and the real points keep three quarters of the time.
 *
 * The functions are pure so the contract test can check the decision without
 * a stroke, an image or a thread.
 */
namespace KisStrokePredictionRenderBudget
{
/// The previous render may use at most 1 / renderIntervalFactor of the time
/// from its start to the start of the next render.
constexpr qint64 renderIntervalFactor = 4;

/// Whether a prediction render may start at nowNs. lastStartNs is negative
/// before the first render of the stroke.
inline bool mayStart(qint64 nowNs, qint64 lastStartNs, qint64 lastDurationNs)
{
    if (lastStartNs < 0) {
        return true;
    }
    return nowNs - lastStartNs >= renderIntervalFactor * lastDurationNs;
}
}

#endif // KIS_STROKE_PREDICTION_RENDER_BUDGET_H
