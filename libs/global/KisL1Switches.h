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
/// Ink in-app delay: the shortest period in milliseconds between two writes
/// of rendered dabs into the layer; 1 ms on Wayland, where the compositor
/// shows an update as soon as it arrives, and 10 ms elsewhere.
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
/// Canvas surface (LIBREPAINT_CANVAS_CHILD_WINDOW): 0 selects the
/// QOpenGLWidget canvas, 1 the native child window canvas on every platform,
/// -1 keeps the platform default. Removal condition: remove when the child
/// window canvas is the default on the platforms it is measured on and the
/// QOpenGLWidget path is deleted.
KRITAGLOBAL_EXPORT int canvasChildWindow();
/// True when the child window canvas is selected on the named platform. The
/// platform default is the child window canvas on Android, Linux Wayland and
/// Windows and the QOpenGLWidget canvas elsewhere; canvasChildWindow()
/// overrides it.
KRITAGLOBAL_EXPORT bool canvasChildWindowFor(const QString &platformName);
/// The display-only stroke prediction switch (LIBREPAINT_STROKE_PREDICTION):
/// On draws the line, Off keeps it off, Unset follows the setting. The
/// environment overrides the setting. The setting is on by default on every
/// platform, so the Android measurement tools toggle the prediction through
/// the environment while a release build cannot edit the settings.
/// Removal condition: remove when the measurement tools can toggle the
/// prediction by writing the setting alone.
enum class StrokePredictionSwitch { Unset, Off, On };
KRITAGLOBAL_EXPORT StrokePredictionSwitch strokePredictionSwitch();
/// Resolve the switch against the setting: On returns true, Off returns
/// false, and Unset returns setting.
KRITAGLOBAL_EXPORT bool resolveStrokePrediction(StrokePredictionSwitch value,
                                                bool setting);
/// Android unbuffered input experiment
/// (LIBREPAINT_ANDROID_UNBUFFERED_INPUT): 0 stops MainActivity from asking for
/// unbuffered dispatch of stylus events; unset and 1 ask for it. Removal
/// condition: remove in L4 after the unbuffered delivery shows a gain on
/// every OS.
KRITAGLOBAL_EXPORT bool androidUnbufferedInput();
/// Android front buffer probe (LIBREPAINT_ANDROID_FRONT_BUFFER_PROBE): 1
/// records the canvas surface's EGL config, its mutable render buffer bit and
/// the single buffer switch in the latency probe; unset keeps the diagnostic
/// off. Removal condition: remove after the andfront5 result shows whether
/// the canvas can draw into a single buffered surface on Android.
KRITAGLOBAL_EXPORT bool androidFrontBufferProbe();
/// Android front buffer contact mode (LIBREPAINT_ANDROID_FRONT_BUFFER): unset
/// and 1 make the child window canvas draw into a single buffered surface
/// while a brush stroke touches it and issue every update without waiting for
/// the frame pacer's deadline; 0 keeps the normal back buffered path. Removal
/// condition: remove the switch when the single-buffer contact mode is the
/// accepted path on Android.
KRITAGLOBAL_EXPORT bool androidFrontBuffer();

namespace Detail
{
/// Read and validate the environment now, without the process cache. The
/// accessors above keep the first result; the contract test uses these
/// functions to check every accepted form in one process.
KRITAGLOBAL_EXPORT int readSwapInterval();
KRITAGLOBAL_EXPORT bool readMaximizeWindow();
KRITAGLOBAL_EXPORT bool readDisableMoveCompression();
KRITAGLOBAL_EXPORT QString readOpenGLRenderer();
KRITAGLOBAL_EXPORT int readBrushMinUpdatePeriodMs();
/// As readBrushMinUpdatePeriodMs(), with the platform name the caller
/// supplies instead of the application's. The contract test uses this form
/// to check the default on every platform in one process.
KRITAGLOBAL_EXPORT int readBrushMinUpdatePeriodMs(const QString &platformName);
KRITAGLOBAL_EXPORT int readFramePacing();
KRITAGLOBAL_EXPORT int readFramePacingMarginUs();
KRITAGLOBAL_EXPORT int readCanvasChildWindow();
KRITAGLOBAL_EXPORT bool canvasChildWindowFor(const QString &platformName,
                                             int switchValue);
KRITAGLOBAL_EXPORT StrokePredictionSwitch readStrokePredictionSwitch();
KRITAGLOBAL_EXPORT bool readAndroidUnbufferedInput();
KRITAGLOBAL_EXPORT bool readAndroidFrontBufferProbe();
KRITAGLOBAL_EXPORT bool readAndroidFrontBuffer();
}
}

#endif // KIS_L1_SWITCHES_H
