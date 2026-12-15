/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef KIS_STROKE_RECORDER_H
#define KIS_STROKE_RECORDER_H

#include "kritaglobal_export.h"

#include "KisStrokeRecordFormat.h"

/**
 * Records the input events of one stroke into a JSON file for replay in the
 * prediction evaluation.
 *
 * The recorder is enabled when the LIBREPAINT_STROKE_RECORD environment
 * variable names an output file at the first call. Otherwise every function
 * returns after one check and nothing is recorded. Only the GUI thread calls
 * these functions.
 *
 * The file is written 2 seconds after a release and when the application
 * quits. The write goes to a temporary file in the same directory and
 * replaces the output file, so a reader never sees a half-written record.
 */
namespace KisStrokeRecorder
{
KRITAGLOBAL_EXPORT bool enabled();
/// The size and the device pixel ratio of the widget that receives the input.
KRITAGLOBAL_EXPORT void setViewInfo(double width, double height, double devicePixelRatio);
/// The canvas zoom and the brush size; both stay 0 when the caller cannot
/// read them.
KRITAGLOBAL_EXPORT void setCanvasInfo(double zoom, double brushSize);
/// Appends one input event. The write is scheduled by a release event.
KRITAGLOBAL_EXPORT void record(const KisStrokeRecordSample &sample);
}

#endif // KIS_STROKE_RECORDER_H
