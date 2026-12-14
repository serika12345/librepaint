/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisL1Switches.h"

#include <QByteArray>
#include <QGuiApplication>
#include <QtGlobal>

namespace
{
constexpr int kWaylandBrushMinUpdatePeriodMs = 1;
constexpr int kOtherBrushMinUpdatePeriodMs = 10;

bool isSet(const char *name)
{
    return qEnvironmentVariableIsSet(name);
}

int integerValue(const char *name, int fallback)
{
    bool ok = false;
    const int value = qEnvironmentVariableIntValue(name, &ok);
    return ok ? value : fallback;
}

bool flagValue(const char *name)
{
    const QByteArray value = qgetenv(name).trimmed().toLower();
    return value == "1" || value == "true" || value == "on" || value == "yes";
}
}

namespace KisL1Switches
{
namespace Detail
{
int readSwapInterval()
{
    if (!isSet("LIBREPAINT_L1_SWAP_INTERVAL")) return -1;
    const int value = integerValue("LIBREPAINT_L1_SWAP_INTERVAL", -1);
    return value == 0 || value == 1 ? value : -1;
}

bool readMaximizeWindow()
{
    return flagValue("LIBREPAINT_L1_MAXIMIZE_WINDOW");
}

bool readDisableMoveCompression()
{
    return flagValue("LIBREPAINT_L1_DISABLE_MOVE_COMPRESSION");
}

QString readOpenGLRenderer()
{
    const QString value = QString::fromLatin1(qgetenv("LIBREPAINT_L1_OPENGL_RENDERER")).trimmed().toLower();
    if (value == "desktop" || value == "angle" || value == "auto") return value;
    return QString();
}

int readBrushMinUpdatePeriodMs()
{
    return readBrushMinUpdatePeriodMs(QGuiApplication::platformName());
}

int readBrushMinUpdatePeriodMs(const QString &platformName)
{
    if (isSet("LIBREPAINT_L1_BRUSH_MIN_UPDATE_MS")) {
        const int value = integerValue("LIBREPAINT_L1_BRUSH_MIN_UPDATE_MS", -1);
        return value >= 1 && value <= 100 ? value : -1;
    }
    // Wayland has no pacer, so the compositor shows an update as soon as it
    // arrives and the brush minimum period is the whole wait.
    return platformName.startsWith(QLatin1String("wayland"))
        ? kWaylandBrushMinUpdatePeriodMs : kOtherBrushMinUpdatePeriodMs;
}

bool readBrushUpdateRestartOnGo()
{
    if (!isSet("LIBREPAINT_L1_BRUSH_UPDATE_RESTART_ON_GO")) return true;
    const QByteArray value = qgetenv("LIBREPAINT_L1_BRUSH_UPDATE_RESTART_ON_GO").trimmed().toLower();
    return !(value == "0" || value == "false" || value == "off" || value == "no");
}

int readFramePacing()
{
    const QByteArray value = qgetenv("LIBREPAINT_FRAME_PACING").trimmed().toLower();
    if (value == "off" || value == "0" || value == "false" || value == "no") return 0;
    if (value == "on" || value == "1" || value == "true" || value == "yes") return 1;
    return -1;
}

int readFramePacingMarginUs()
{
    if (!isSet("LIBREPAINT_FRAME_PACING_MARGIN_US")) return -1;
    const int value = integerValue("LIBREPAINT_FRAME_PACING_MARGIN_US", -1);
    return value >= 0 && value <= 16000 ? value : -1;
}

bool readFramePacingEagerStroke()
{
    const QByteArray value = qgetenv("LIBREPAINT_FRAME_PACING_EAGER_STROKE").trimmed().toLower();
    return value == "1";

}

StrokePredictionSwitch readStrokePredictionSwitch()
{
    const QByteArray value = qgetenv("LIBREPAINT_STROKE_PREDICTION").trimmed().toLower();
    if (value == "1" || value == "true" || value == "on" || value == "yes") {
        return StrokePredictionSwitch::On;
    }
    if (value == "0" || value == "false" || value == "off" || value == "no") {
        return StrokePredictionSwitch::Off;
    }
    return StrokePredictionSwitch::Unset;
}

bool readPredictionHorizonFixed()
{
    return qgetenv("LIBREPAINT_PREDICTION_HORIZON").trimmed().toLower() == "fixed";
}

int readAndroidSwapInterval()
{
    if (!isSet("LIBREPAINT_ANDROID_SWAP_INTERVAL")) return -1;
    const int value = integerValue("LIBREPAINT_ANDROID_SWAP_INTERVAL", -1);
    return value == 0 || value == 1 ? value : -1;
}

int readAndroidFrameRate()
{
    if (!isSet("LIBREPAINT_ANDROID_FRAME_RATE")) return 0;
    const int value = integerValue("LIBREPAINT_ANDROID_FRAME_RATE", 0);
    return value > 0 && value <= 240 ? value : 0;
}

QString readAndroidFrameTimeline()
{
    const QString value = QString::fromLatin1(qgetenv("LIBREPAINT_ANDROID_FRAME_TIMELINE")).trimmed().toLower();
    if (value == "preferred" || value == "earliest") return value;
    return QString();
}

bool readAndroidUnbufferedInput()
{
    // The unbuffered delivery is the measurement default: unset and 1 ask for
    // it, and only 0 turns it off.
    return qgetenv("LIBREPAINT_ANDROID_UNBUFFERED_INPUT").trimmed().toLower() != "0";
}

bool readAndroidLatchGate()
{
    // The latch gate is the measurement default: unset and 1 hold a frame
    // while the previous buffer is unlatched, and only 0 turns it off.
    return qgetenv("LIBREPAINT_ANDROID_LATCH_GATE").trimmed().toLower() != "0";
}

bool readAndroidFrontBufferProbe()
{
    if (!isSet("LIBREPAINT_ANDROID_FRONT_BUFFER_PROBE")) return false;
    return integerValue("LIBREPAINT_ANDROID_FRONT_BUFFER_PROBE", 0) == 1;
}

bool readAndroidFrontBuffer()
{
    // The contact front buffer is the default: unset and 1 select it, and only
    // 0 returns to the back buffer swap path.
    return qgetenv("LIBREPAINT_ANDROID_FRONT_BUFFER").trimmed().toLower() != "0";
}

bool readAndroidFrontBufferPartial()
{
    // The whole copy is the default: unset and 0 copy the whole framebuffer,
    // and 1 copies only the changed part. The andfront8 measurement did not
    // meet the ink criterion, so the default stays on the measured-safe path.
    if (!isSet("LIBREPAINT_ANDROID_FRONT_BUFFER_PARTIAL")) return false;
    return integerValue("LIBREPAINT_ANDROID_FRONT_BUFFER_PARTIAL", 0) == 1;
}

int readCanvasChildWindow()
{
    if (!isSet("LIBREPAINT_CANVAS_CHILD_WINDOW")) return -1;
    const int value = integerValue("LIBREPAINT_CANVAS_CHILD_WINDOW", -1);
    return value == 0 || value == 1 ? value : -1;
}

bool canvasChildWindowFor(const QString &platformName, int switchValue)
{
    if (switchValue >= 0) return switchValue == 1;
    return platformName.startsWith(QLatin1String("wayland"))
        || platformName.startsWith(QLatin1String("android"))
        || platformName.startsWith(QLatin1String("windows"));
}

bool readFreezeWidgetsInStroke()
{
    if (!isSet("LIBREPAINT_STROKE_FREEZE_WIDGETS")) return false;
    return integerValue("LIBREPAINT_STROKE_FREEZE_WIDGETS", 0) == 1;
}

bool readStrokeKeepAlive()
{
    return flagValue("LIBREPAINT_PACER_STROKE_KEEPALIVE");
}

}

// The pen and frame paths call these accessors for every event and every
// frame. Reading the environment there would add the environment lock and a
// string allocation to the measured path, so each value is read once per
// process and kept in the function-local static. The test seam is
// Detail::read*(), which reads the environment again on every call.
int swapInterval()
{
    static const int value = Detail::readSwapInterval();
    return value;
}

bool maximizeWindow()
{
    static const bool value = Detail::readMaximizeWindow();
    return value;
}

bool disableMoveCompression()
{
    static const bool value = Detail::readDisableMoveCompression();
    return value;
}

QString openGLRenderer()
{
    static const QString value = Detail::readOpenGLRenderer();
    return value;
}

int brushMinUpdatePeriodMs()
{
    static const int value = Detail::readBrushMinUpdatePeriodMs();
    return value;
}

bool brushUpdateRestartOnGo()
{
    static const bool value = Detail::readBrushUpdateRestartOnGo();
    return value;
}

int framePacing()
{
    static const int value = Detail::readFramePacing();
    return value;
}

int framePacingMarginUs()
{
    static const int value = Detail::readFramePacingMarginUs();
    return value;
}

bool framePacingEagerStroke()
{
    static const bool value = Detail::readFramePacingEagerStroke();
    return value;
}

int canvasChildWindow()
{
    static const int value = Detail::readCanvasChildWindow();
    return value;
}

bool canvasChildWindowFor(const QString &platformName)
{
    return Detail::canvasChildWindowFor(platformName, canvasChildWindow());
}

bool strokeKeepAlive()
{
    static const bool value = Detail::readStrokeKeepAlive();
    return value;
}
StrokePredictionSwitch strokePredictionSwitch()
{
    static const StrokePredictionSwitch value = Detail::readStrokePredictionSwitch();
    return value;
}

bool resolveStrokePrediction(StrokePredictionSwitch value, bool setting)
{
    if (value == StrokePredictionSwitch::On) return true;
    if (value == StrokePredictionSwitch::Off) return false;
    return setting;
}

bool predictionHorizonFixed()
{
    static const bool value = Detail::readPredictionHorizonFixed();
    return value;
}

int androidSwapInterval()
{
    static const int value = Detail::readAndroidSwapInterval();
    return value;
}

int androidFrameRate()
{
    static const int value = Detail::readAndroidFrameRate();
    return value;
}

QString androidFrameTimeline()
{
    static const QString value = Detail::readAndroidFrameTimeline();
    return value;
}

bool androidUnbufferedInput()
{
    static const bool value = Detail::readAndroidUnbufferedInput();
    return value;
}

bool androidLatchGate()
{
    static const bool value = Detail::readAndroidLatchGate();
    return value;
}

bool androidFrontBufferProbe()
{
    static const bool value = Detail::readAndroidFrontBufferProbe();
    return value;
}

bool androidFrontBuffer()
{
    static const bool value = Detail::readAndroidFrontBuffer();
    return value;
}

bool androidFrontBufferPartial()
{
    static const bool value = Detail::readAndroidFrontBufferPartial();
    return value;
}

bool freezeWidgetsInStroke()
{
    static const bool value = Detail::readFreezeWidgetsInStroke();
    return value;
}

}

#ifdef Q_OS_ANDROID
#include <jni.h>

extern "C" JNIEXPORT jboolean JNICALL
Java_org_krita_android_JNIWrappers_androidUnbufferedInputEnabled(JNIEnv *, jclass)
{
    return KisL1Switches::androidUnbufferedInput() ? JNI_TRUE : JNI_FALSE;
}
#endif
