/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "canvas/KisAndroidPrediction.h"

#include <KisPlatformPredictionBuffer.h>

#ifdef Q_OS_ANDROID

#include <KisAndroidUtils.h>
#include <KisLatencyProbe.h>

#include <QGuiApplication>
#include <QJniObject>
#include <QScreen>
#include <QWindow>

#include <atomic>
#include <jni.h>
#include <vector>

namespace
{
/// Physical Android pixels divided by this value are Qt logical pixels.
/// The Qt thread writes it when a stroke starts, and the Android UI thread
/// reads it while the stroke pushes predicted points.
std::atomic<qreal> g_screenPixelRatio {1.0};

/// The ratio of the screen of the focused window. The tool calls this on the
/// Qt thread before the stroke's own predicted points arrive, so the UI
/// thread never reads Qt's window state.
qreal readCanvasScreenPixelRatio()
{
    QWindow *window = QGuiApplication::focusWindow();
    QScreen *screen = window ? window->screen() : QGuiApplication::primaryScreen();
    const qreal ratio = screen ? screen->devicePixelRatio() : 1.0;
    return ratio > 0.0 ? ratio : 1.0;
}
}

extern "C" JNIEXPORT void JNICALL
Java_org_krita_android_JNIWrappers_setPredictionAvailable(JNIEnv *env,
                                                          jclass clazz,
                                                          jboolean available)
{
    Q_UNUSED(env);
    Q_UNUSED(clazz);

    KisPlatformPredictionBuffer &buffer = KisPlatformPredictionBuffer::instance();
    // Answering the press means the supplier is active, even when the OS
    // reports no prediction and the stroke uses the app's own predictor.
    buffer.setSupplierInstalled(true);
    buffer.setStrokeAvailable(available != JNI_FALSE);
    KisLatencyProbe::mark("prediction_os_available", 0, 0, available != JNI_FALSE ? 1 : 0);
}

extern "C" JNIEXPORT void JNICALL
Java_org_krita_android_JNIWrappers_pushPredictedPoints(JNIEnv *env,
                                                       jclass clazz,
                                                       jlong keyMs,
                                                       jintArray dxPx,
                                                       jintArray dyPx,
                                                       jfloatArray dtMs)
{
    Q_UNUSED(clazz);

    if (!dxPx || !dyPx || !dtMs) return;

    const jsize count = env->GetArrayLength(dxPx);
    if (count <= 0
        || env->GetArrayLength(dyPx) != count
        || env->GetArrayLength(dtMs) != count) {
        return;
    }

    std::vector<jint> dx(static_cast<std::size_t>(count));
    std::vector<jint> dy(static_cast<std::size_t>(count));
    std::vector<jfloat> dt(static_cast<std::size_t>(count));
    env->GetIntArrayRegion(dxPx, 0, count, dx.data());
    env->GetIntArrayRegion(dyPx, 0, count, dy.data());
    env->GetFloatArrayRegion(dtMs, 0, count, dt.data());

    const qreal ratio = g_screenPixelRatio.load();

    KisPlatformPredictionEntry entry;
    entry.keyMs = quint64(keyMs);
    // Qt's tablet path sends only the latest point of the Android event.
    entry.coalescedCount = 1;
    entry.points.reserve(count);
    for (jsize i = 0; i < count; ++i) {
        KisPlatformPredictedPoint point;
        point.widgetDelta = QPointF(dx[std::size_t(i)] / ratio,
                                    dy[std::size_t(i)] / ratio);
        point.dtMs = dt[std::size_t(i)];
        entry.points.append(point);
    }

    KisPlatformPredictionBuffer::instance().push(entry);
    KisLatencyProbe::mark("prediction_os_entry", 0, 0, count);
}

#endif // Q_OS_ANDROID

namespace KisAndroidPrediction
{
void setHorizonMs(qreal horizonMs)
{
#ifdef Q_OS_ANDROID
    g_screenPixelRatio.store(readCanvasScreenPixelRatio());

    QJniObject::callStaticMethod<void>("org/krita/android/MainActivity",
                                       "setPredictionHorizonMs",
                                       "(D)V",
                                       jdouble(horizonMs));
    KisAndroidUtils::clearJniException(QStringLiteral("setting the Android prediction horizon"));
#else
    Q_UNUSED(horizonMs);
#endif
}
}
