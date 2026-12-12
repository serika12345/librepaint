/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_OVERLAY_DIAG_H
#define KIS_OVERLAY_DIAG_H

/**
 * Opens one overlay component for the child window canvas layer check.
 *
 * The switch LIBREPAINT_UI_OVERLAY_DIAG names the component to open once the
 * first document shows: palette, preset, selection, menu or dialog. Unset
 * keeps the normal startup. The component stays open so that the host can
 * read the layer order from dumpsys.
 *
 * TODO(perf): Remove this diagnostic after the andui1 result decides whether
 * the Android child window canvas hides the overlay components. The better
 * design is a check that runs the components without a diagnostic switch
 * once the application exposes a test entry point.
 */
void startOverlayDiagnostics();

#endif // KIS_OVERLAY_DIAG_H
