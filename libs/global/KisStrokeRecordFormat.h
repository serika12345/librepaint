/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef KIS_STROKE_RECORD_FORMAT_H
#define KIS_STROKE_RECORD_FORMAT_H

#include "kritaglobal_export.h"

#include <QByteArray>
#include <QString>
#include <QVector>

/**
 * One input event of a stroke that a person drew with a pen or a mouse.
 *
 * The record holds the events that the input manager receives, so that the
 * prediction evaluation can replay a curve with the corners and the wobble of
 * a real hand instead of a synthetic straight line. The recorder in
 * KisStrokeRecorder writes the events; scripts/perf/strokes/stroke_record.py
 * summarizes the file.
 */
enum class KisStrokeRecordKind {
    TabletPress = 0,
    TabletMove,
    TabletRelease,
    TabletEnterProximity,
    TabletLeaveProximity,
    MousePress,
    MouseMove,
    MouseRelease,
};

struct KisStrokeRecordSample
{
    /// QInputEvent::timestamp() of the event, in milliseconds.
    qint64 eventMs = 0;
    /// The time of the clock that KisLatencyProbe marks use, in nanoseconds.
    qint64 monotonicNs = 0;
    KisStrokeRecordKind kind = KisStrokeRecordKind::TabletMove;
    double x = 0.0;
    double y = 0.0;
    double pressure = 0.0;
    double xTilt = 0.0;
    double yTilt = 0.0;
    double rotation = 0.0;
    double tangentialPressure = 0.0;
    int buttons = 0;
    int pointerType = 0;
    int deviceType = 0;
};

/**
 * The environment of a recorded stroke. A value that the application cannot
 * read stays 0 or an empty string.
 */
struct KisStrokeRecordInfo
{
    QString os;
    QString commit;
    QString recordedAt;
    double viewWidth = 0.0;
    double viewHeight = 0.0;
    double devicePixelRatio = 0.0;
    double zoom = 0.0;
    double brushSize = 0.0;
};

/// Writes the record as JSON. The rows array holds one sample per line. The
/// fractional columns use 8 significant digits.
KRITAGLOBAL_EXPORT QByteArray toJson(const KisStrokeRecordInfo &info,
                                     const QVector<KisStrokeRecordSample> &samples);

/// Parses a record that toJson wrote. Returns false and the reason in @p error
/// when the format name, the version, the columns or a row length is wrong.
KRITAGLOBAL_EXPORT bool fromJson(const QByteArray &json,
                                 KisStrokeRecordInfo *info,
                                 QVector<KisStrokeRecordSample> *samples,
                                 QString *error);

#endif // KIS_STROKE_RECORD_FORMAT_H
