/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef KIS_COMPOSED_DISPLAY_ESTIMATE_H
#define KIS_COMPOSED_DISPLAY_ESTIMATE_H

#include "kritaglobal_export.h"

#include <QtGlobal>

/**
 * The time when the display shows a frame that the Windows compositor, DWM,
 * composites.
 *
 * Windows reports the vertical blank and the refresh period of the desktop
 * composition but not when a composited frame reaches the screen. DWM
 * composites a submitted frame at the first vertical blank after the buffer
 * swap; the display shows that composition one or more refreshes later, and
 * the default of one refresh comes from the presentation mode "Composed:
 * Copy with GPU GDI".
 *
 * The estimate takes the first vertical blank strictly after the submission,
 * so a frame submitted exactly on a blank joins the next one. @p submitNs,
 * @p vblankNs and @p periodNs are nanoseconds of one monotonic clock;
 * @p vblankNs is a blank at or before the submission.
 *
 * A frame submitted on a clock whose refresh period is not positive returns
 * @p submitNs, so the caller takes no delay from it.
 */
KRITAGLOBAL_EXPORT qint64 estimateComposedDisplayNs(qint64 submitNs, qint64 vblankNs,
                                                   qint64 periodNs, int composeFrames);

#endif // KIS_COMPOSED_DISPLAY_ESTIMATE_H
