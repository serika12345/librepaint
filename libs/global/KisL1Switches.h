/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef KIS_L1_SWITCHES_H
#define KIS_L1_SWITCHES_H

#include "kritaglobal_export.h"

#include <QString>

/**
 * Environment switches for the L1 experiments of Issue #108.
 *
 * L1 (the cause of the about 50 ms delay on Windows) compares one hypothesis
 * at a time on the same build. Every variable below is read once per process,
 * when the application first asks for the value, so unset or an empty value
 * keeps the normal behaviour. The pen and frame paths call the accessors
 * repeatedly; the environment is not read there. These switches are for the
 * L1 measurements only.
 *
 * Removal condition: when L2 (fixing the Windows delay) makes a switch the
 * default, fold it into the normal path and remove the variable. Delete the
 * others after the L1 comparison is finished.
 */
namespace KisL1Switches
{
/// H3 (vertical sync): 0 or 1; -1 keeps the normal surface setting.
KRITAGLOBAL_EXPORT int swapInterval();
/// L3 (display path per session type): maximize the main window so the X11
/// and Wayland paths show the canvas at the same size and zoom, and so the
/// KWin display path check (scripts/perf/ui-check) clicks a known spot. The
/// switch is removed when Issue #108 closes L3 and no display path check or
/// measurement starts the application with it.
KRITAGLOBAL_EXPORT bool maximizeWindow();
/// H5 (hover event decimation): dispatch every movable event immediately.
KRITAGLOBAL_EXPORT bool disableMoveCompression();
/// H7 (no ANGLE): "desktop", "angle" or "auto"; empty keeps the kritarc value.
KRITAGLOBAL_EXPORT QString openGLRenderer();
/// Ink in-app delay: frame pacing of the canvas (LIBREPAINT_FRAME_PACING);
/// 0 turns it off, 1 turns it on, -1 keeps the platform default (on where
/// the display timing is known). Removal condition: when the ink
/// measurement settles the default on every platform, remove the variable.
KRITAGLOBAL_EXPORT int framePacing();
/// The time in microseconds that the frame pacing keeps between the end of
/// the expected paint and the display deadline
/// (LIBREPAINT_FRAME_PACING_MARGIN_US, 0 to 16000); -1 keeps the default.
/// Removal condition: as framePacing().
KRITAGLOBAL_EXPORT int framePacingMarginUs();
/// How the frame pacing handles an input that runs schedule() after the armed
/// pull's deadline (LIBREPAINT_FRAME_PACING_PULL_AT_ONCE): 1, the default,
/// pulls at once for the armed blank; 0 moves the target on every such input
/// as before the change c9cd64cae2; 2 keeps both timers and the target and
/// lets the armed pull timer pull. Removal condition: after the ipadstall5
/// measurement, delete the paths the result rejects and this variable.
KRITAGLOBAL_EXPORT int framePacingPullAtOnce();

namespace Detail
{
/// Read and validate the environment now, without the process cache. The
/// accessors above keep the first result; the contract test uses these
/// functions to check every accepted form in one process.
KRITAGLOBAL_EXPORT int readSwapInterval();
KRITAGLOBAL_EXPORT bool readMaximizeWindow();
KRITAGLOBAL_EXPORT bool readDisableMoveCompression();
KRITAGLOBAL_EXPORT QString readOpenGLRenderer();
KRITAGLOBAL_EXPORT int readFramePacing();
KRITAGLOBAL_EXPORT int readFramePacingMarginUs();
KRITAGLOBAL_EXPORT int readFramePacingPullAtOnce();
}
}

#endif // KIS_L1_SWITCHES_H
