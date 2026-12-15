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
// 1 ms on Linux Wayland: DECISIONS.md 2026-12-08 (line 284) measured the
// ink7-lin Wayland host; 1 ms shortened the ink median by 4.53 ms and P95 by
// 7.04 ms from 10 ms (commit 1864e6d0c5).
constexpr int kWaylandBrushMinUpdatePeriodMs = 1;
// 10 ms on the other platforms: DECISIONS.md 2026-12-02 (line 253) measured
// Surface Pro 7 on Windows; 1 ms worsened the ink median by 3.3 ms (95% CI
// +2.6 to +4.0 ms). The other platforms were not measured (2026-12-08,
// line 284).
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
    // Wayland has no pacer, so the compositor shows an update as soon as it
    // arrives and the brush minimum period is the whole wait.
    return platformName.startsWith(QLatin1String("wayland"))
        ? kWaylandBrushMinUpdatePeriodMs : kOtherBrushMinUpdatePeriodMs;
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

bool readAndroidUnbufferedInput()
{
    // The unbuffered delivery is the measurement default: unset and 1 ask for
    // it, and only 0 turns it off.
    return qgetenv("LIBREPAINT_ANDROID_UNBUFFERED_INPUT").trimmed().toLower() != "0";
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

int canvasChildWindow()
{
    static const int value = Detail::readCanvasChildWindow();
    return value;
}

bool canvasChildWindowFor(const QString &platformName)
{
    return Detail::canvasChildWindowFor(platformName, canvasChildWindow());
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

bool androidUnbufferedInput()
{
    static const bool value = Detail::readAndroidUnbufferedInput();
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

}

#ifdef Q_OS_ANDROID
#include <jni.h>

extern "C" JNIEXPORT jboolean JNICALL
Java_org_krita_android_JNIWrappers_androidUnbufferedInputEnabled(JNIEnv *, jclass)
{
    return KisL1Switches::androidUnbufferedInput() ? JNI_TRUE : JNI_FALSE;
}
#endif
