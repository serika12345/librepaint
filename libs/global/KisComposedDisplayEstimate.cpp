/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisComposedDisplayEstimate.h"

qint64 estimateComposedDisplayNs(qint64 submitNs, qint64 vblankNs, qint64 periodNs,
                                 int composeFrames)
{
    if (periodNs <= 0) return submitNs;
    if (composeFrames < 0) composeFrames = 0;

    // The number of refreshes from the reported blank to the first one after
    // the submission. The division truncates toward zero, so a distance
    // before the blank that is not a whole number of refreshes needs one
    // more step to round down.
    const qint64 distanceNs = submitNs - vblankNs;
    qint64 refreshes = distanceNs / periodNs + 1;
    if (distanceNs < 0 && distanceNs % periodNs != 0) --refreshes;

    return vblankNs + (refreshes + qint64(composeFrames)) * periodNs;
}
