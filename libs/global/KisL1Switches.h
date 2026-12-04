/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef KIS_L1_SWITCHES_H
#define KIS_L1_SWITCHES_H

#include "kritaglobal_export.h"

#include <QSize>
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
/// H1 (frames queued ahead): 1, 2 or 3; 0 keeps the normal default, which
/// is 1 on the ANGLE path unless the hidden kritarc option turns it off.
KRITAGLOBAL_EXPORT int maxFrameLatency();
/// H3 (vertical sync): 0 or 1; -1 keeps the normal surface setting.
KRITAGLOBAL_EXPORT int swapInterval();
/// H2 (waiting for display handoff): wait for the previous frame before paint.
KRITAGLOBAL_EXPORT bool waitForGpuBeforeNextFrame();
/// H4 (GPU load of one frame): window size; an invalid size keeps the normal one.
KRITAGLOBAL_EXPORT QSize windowSize();
/// L3 (display path per session type): maximize the main window so the X11
/// and Wayland paths show the canvas at the same size and zoom, and so the
/// KWin display path check (scripts/perf/ui-check) clicks a known spot. The
/// switch is removed when Issue #108 closes L3 and no display path check or
/// measurement starts the application with it.
KRITAGLOBAL_EXPORT bool maximizeWindow();
/// H5 (hover event decimation): dispatch every movable event immediately.
KRITAGLOBAL_EXPORT bool disableMoveCompression();
/// H6 (frame update throttle): do not defer paint until the last frame completes.
KRITAGLOBAL_EXPORT bool disableUpdateThrottle();
/// H7 (no ANGLE): "desktop", "angle" or "auto"; empty keeps the kritarc value.
KRITAGLOBAL_EXPORT QString openGLRenderer();
/// Windows wgpu canvas: exactly "1" switches the canvas to the wgpu surface;
/// every other value keeps the OpenGL or QPainter canvas. The value is read on
/// every call because the canvas is created once per image and may follow a
/// changed environment without a cached first value.
KRITAGLOBAL_EXPORT bool wgpuCanvas();
/// L2 CPU cause: texture buffer (PBO) uploads; -1 keeps the renderer default,
/// 0 disables them (the ANGLE default) and 1 enables them on every renderer.
KRITAGLOBAL_EXPORT int textureBuffers();
/// Ink in-app delay: the shortest period in milliseconds between two writes
/// of rendered dabs into the layer (LIBREPAINT_L1_BRUSH_MIN_UPDATE_MS, 1 to
/// 100); -1 keeps the normal 10 ms of the pixel brush and the 40 ms of the
/// first update of a stroke. Removal condition: when the ink measurement
/// makes a value the default, fold it into the brush and remove the variable.
KRITAGLOBAL_EXPORT int brushMinUpdatePeriodMs();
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

namespace Detail
{
/// Read and validate the environment now, without the process cache. The
/// accessors above keep the first result; the contract test uses these
/// functions to check every accepted form in one process.
KRITAGLOBAL_EXPORT int readMaxFrameLatency();
/// Combine the L1 switch with the normal default: a switch value wins,
/// otherwise the ANGLE path asks for one frame unless it is disabled.
KRITAGLOBAL_EXPORT int resolveMaxFrameLatency(int switchedValue,
                                             bool useLowLatencyByDefault);
KRITAGLOBAL_EXPORT int readSwapInterval();
KRITAGLOBAL_EXPORT bool readWaitForGpuBeforeNextFrame();
KRITAGLOBAL_EXPORT QSize readWindowSize();
KRITAGLOBAL_EXPORT bool readMaximizeWindow();
KRITAGLOBAL_EXPORT bool readDisableMoveCompression();
KRITAGLOBAL_EXPORT bool readDisableUpdateThrottle();
KRITAGLOBAL_EXPORT QString readOpenGLRenderer();
KRITAGLOBAL_EXPORT bool readWgpuCanvas();
KRITAGLOBAL_EXPORT int readTextureBuffers();
KRITAGLOBAL_EXPORT int readBrushMinUpdatePeriodMs();
KRITAGLOBAL_EXPORT int readFramePacing();
KRITAGLOBAL_EXPORT int readFramePacingMarginUs();
}
}

#endif // KIS_L1_SWITCHES_H
