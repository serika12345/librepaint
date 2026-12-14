/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisStrokeRecorder.h"

#include "KisLatencyProbe.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QSaveFile>
#include <QTimer>
#include <QVector>

#include <kritagitversion.h>

namespace
{

struct RecorderState
{
    bool initialized = false;
    QString path;
    QVector<KisStrokeRecordSample> samples;
    KisStrokeRecordInfo info;
};

RecorderState &state()
{
    static RecorderState recorder;
    return recorder;
}

QString osName()
{
#if defined(Q_OS_MACOS)
    return QStringLiteral("macOS");
#elif defined(Q_OS_IOS)
    return QStringLiteral("iOS");
#elif defined(Q_OS_WIN)
    return QStringLiteral("Windows");
#elif defined(Q_OS_ANDROID)
    return QStringLiteral("Android");
#elif defined(Q_OS_LINUX)
    return QStringLiteral("Linux");
#else
    return QStringLiteral("unknown");
#endif
}

void writeFile()
{
    RecorderState &recorder = state();
    if (recorder.path.isEmpty()) return;

    recorder.info.recordedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    const QByteArray json = toJson(recorder.info, recorder.samples);

    // QSaveFile writes a temporary file beside the output and renames it, so
    // the replacement is one step.
    QSaveFile file(recorder.path);
    if (!file.open(QIODevice::WriteOnly)) return;
    file.write(json);
    file.commit();
}

void initialize()
{
    RecorderState &recorder = state();
    recorder.initialized = true;

    const QByteArray path = qgetenv("LIBREPAINT_STROKE_RECORD");
    if (path.isEmpty()) return;

    recorder.path = QString::fromLocal8Bit(path);
    recorder.info.os = osName();
#ifdef KRITA_GIT_SHA1_STRING
    recorder.info.commit = QStringLiteral(KRITA_GIT_SHA1_STRING);
#endif
    // A stroke of a person stays below this count; the reserve keeps the
    // append from moving the samples during the stroke.
    recorder.samples.reserve(100000);

    if (QCoreApplication *app = QCoreApplication::instance()) {
        QObject::connect(app, &QCoreApplication::aboutToQuit, app, []() { writeFile(); });
    }
}

bool isRelease(KisStrokeRecordKind kind)
{
    return kind == KisStrokeRecordKind::TabletRelease ||
           kind == KisStrokeRecordKind::MouseRelease;
}

} // namespace

namespace KisStrokeRecorder
{

bool enabled()
{
    RecorderState &recorder = state();
    if (!recorder.initialized) initialize();
    return !recorder.path.isEmpty();
}

void setViewInfo(double width, double height, double devicePixelRatio)
{
    if (!enabled()) return;
    RecorderState &recorder = state();
    recorder.info.viewWidth = width;
    recorder.info.viewHeight = height;
    recorder.info.devicePixelRatio = devicePixelRatio;
}

void setCanvasInfo(double zoom, double brushSize)
{
    if (!enabled()) return;
    RecorderState &recorder = state();
    recorder.info.zoom = zoom;
    recorder.info.brushSize = brushSize;
}

void record(const KisStrokeRecordSample &sample)
{
    if (!enabled()) return;

    RecorderState &recorder = state();
    recorder.samples.append(sample);

    if (isRelease(sample.kind)) {
        QTimer::singleShot(2000, QCoreApplication::instance(), []() { writeFile(); });
    }
}

} // namespace KisStrokeRecorder
