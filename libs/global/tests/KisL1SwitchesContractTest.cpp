/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisL1Switches.h"

#include <QTest>

// The L1 experiments switch one hypothesis at a time on the same build.
// Unset or invalid values must leave the normal behaviour untouched, and each
// variable must keep the documented range (KisL1Switches.h).
class KisL1SwitchesContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init()
    {
        qunsetenv("LIBREPAINT_L1_SWAP_INTERVAL");
        qunsetenv("LIBREPAINT_L1_MAXIMIZE_WINDOW");
        qunsetenv("LIBREPAINT_L1_DISABLE_MOVE_COMPRESSION");
        qunsetenv("LIBREPAINT_L1_OPENGL_RENDERER");
        qunsetenv("LIBREPAINT_L1_BRUSH_MIN_UPDATE_MS");
        qunsetenv("LIBREPAINT_L1_BRUSH_UPDATE_RESTART_ON_GO");
        qunsetenv("LIBREPAINT_FRAME_PACING_EAGER_STROKE");
    }

    void unsetVariablesKeepNormalBehaviour()
    {
        QCOMPARE(KisL1Switches::swapInterval(), -1);
        QCOMPARE(KisL1Switches::maximizeWindow(), false);
        QCOMPARE(KisL1Switches::disableMoveCompression(), false);
        QCOMPARE(KisL1Switches::openGLRenderer(), QString());
        QCOMPARE(KisL1Switches::brushUpdateRestartOnGo(), true);
        QCOMPARE(KisL1Switches::framePacingEagerStroke(), true);
    }

    void accessorsKeepTheFirstValueForTheProcess()
    {
        // The previous slot read every accessor with the variables unset.
        // Changing the environment must not change the cached values: the pen
        // and frame paths call these accessors without reading the environment.
        qputenv("LIBREPAINT_L1_SWAP_INTERVAL", "1");
        qputenv("LIBREPAINT_L1_DISABLE_MOVE_COMPRESSION", "1");
        qputenv("LIBREPAINT_L1_OPENGL_RENDERER", "desktop");

        QCOMPARE(KisL1Switches::swapInterval(), -1);
        QCOMPARE(KisL1Switches::disableMoveCompression(), false);
        QCOMPARE(KisL1Switches::openGLRenderer(), QString());
    }

    void swapIntervalAcceptsZeroAndOne()
    {
        qputenv("LIBREPAINT_L1_SWAP_INTERVAL", "0");
        QCOMPARE(KisL1Switches::Detail::readSwapInterval(), 0);
        qputenv("LIBREPAINT_L1_SWAP_INTERVAL", "1");
        QCOMPARE(KisL1Switches::Detail::readSwapInterval(), 1);
        for (const char *value : {"2", "-1", "on", ""}) {
            qputenv("LIBREPAINT_L1_SWAP_INTERVAL", value);
            QCOMPARE(KisL1Switches::Detail::readSwapInterval(), -1);
        }
    }

    void flagsAcceptTheDocumentedForms()
    {
        for (const char *value : {"1", "true", "on", "yes"}) {
            qputenv("LIBREPAINT_L1_DISABLE_MOVE_COMPRESSION", value);
            QCOMPARE(KisL1Switches::Detail::readDisableMoveCompression(), true);
            qputenv("LIBREPAINT_L1_MAXIMIZE_WINDOW", value);
            QCOMPARE(KisL1Switches::Detail::readMaximizeWindow(), true);
        }
    }

    void brushMinUpdatePeriodAcceptsOneToHundred()
    {
        qputenv("LIBREPAINT_L1_BRUSH_MIN_UPDATE_MS", "1");
        QCOMPARE(KisL1Switches::Detail::readBrushMinUpdatePeriodMs(), 1);
        qputenv("LIBREPAINT_L1_BRUSH_MIN_UPDATE_MS", "100");
        QCOMPARE(KisL1Switches::Detail::readBrushMinUpdatePeriodMs(), 100);
        for (const char *value : {"0", "101", "-1", "fast", ""}) {
            qputenv("LIBREPAINT_L1_BRUSH_MIN_UPDATE_MS", value);
            QCOMPARE(KisL1Switches::Detail::readBrushMinUpdatePeriodMs(), -1);
        }
        qunsetenv("LIBREPAINT_L1_BRUSH_MIN_UPDATE_MS");
        QCOMPARE(KisL1Switches::Detail::readBrushMinUpdatePeriodMs(QStringLiteral("xcb")), 10);
    }

    void brushMinUpdatePeriodDefaultsByPlatform()
    {
        // Wayland has no pacer, so the brush minimum period is the default
        // wait there; every other platform keeps the previous 10 ms. The
        // guiless test application has no platform name of its own.
        QCOMPARE(KisL1Switches::Detail::readBrushMinUpdatePeriodMs(), 10);
        for (const char *name : {"wayland", "wayland-egl"}) {
            QCOMPARE(KisL1Switches::Detail::readBrushMinUpdatePeriodMs(QString::fromLatin1(name)), 1);
        }
        for (const char *name : {"xcb", "cocoa", "windows", ""}) {
            QCOMPARE(KisL1Switches::Detail::readBrushMinUpdatePeriodMs(QString::fromLatin1(name)), 10);
        }
    }

    void brushMinUpdatePeriodPrefersTheEnvironment()
    {
        for (const char *name : {"wayland", "xcb"}) {
            const QString platform = QString::fromLatin1(name);
            qputenv("LIBREPAINT_L1_BRUSH_MIN_UPDATE_MS", "4");
            QCOMPARE(KisL1Switches::Detail::readBrushMinUpdatePeriodMs(platform), 4);
            qputenv("LIBREPAINT_L1_BRUSH_MIN_UPDATE_MS", "0");
            QCOMPARE(KisL1Switches::Detail::readBrushMinUpdatePeriodMs(platform), -1);
            qputenv("LIBREPAINT_L1_BRUSH_MIN_UPDATE_MS", "fast");
            QCOMPARE(KisL1Switches::Detail::readBrushMinUpdatePeriodMs(platform), -1);
        }
        qunsetenv("LIBREPAINT_L1_BRUSH_MIN_UPDATE_MS");
    }

    void brushUpdateRestartOnGoDefaultsOn()
    {
        qunsetenv("LIBREPAINT_L1_BRUSH_UPDATE_RESTART_ON_GO");
        QCOMPARE(KisL1Switches::Detail::readBrushUpdateRestartOnGo(), true);
        for (const char *value : {"0", "false", "off", "no"}) {
            qputenv("LIBREPAINT_L1_BRUSH_UPDATE_RESTART_ON_GO", value);
            QCOMPARE(KisL1Switches::Detail::readBrushUpdateRestartOnGo(), false);
        }
        for (const char *value : {"1", "true", "on", "yes", "", "other"}) {
            qputenv("LIBREPAINT_L1_BRUSH_UPDATE_RESTART_ON_GO", value);
            QCOMPARE(KisL1Switches::Detail::readBrushUpdateRestartOnGo(), true);
        }
        qunsetenv("LIBREPAINT_L1_BRUSH_UPDATE_RESTART_ON_GO");
    }

    void framePacingEagerStrokeDefaultsOn()
    {
        qunsetenv("LIBREPAINT_FRAME_PACING_EAGER_STROKE");
        QCOMPARE(KisL1Switches::Detail::readFramePacingEagerStroke(), true);
        for (const char *value : {"0", "false", "off", "no"}) {
            qputenv("LIBREPAINT_FRAME_PACING_EAGER_STROKE", value);
            QCOMPARE(KisL1Switches::Detail::readFramePacingEagerStroke(), false);
        }
        for (const char *value : {"1", "true", "on", "yes", "", "other"}) {
            qputenv("LIBREPAINT_FRAME_PACING_EAGER_STROKE", value);
            QCOMPARE(KisL1Switches::Detail::readFramePacingEagerStroke(), true);
        }
        qunsetenv("LIBREPAINT_FRAME_PACING_EAGER_STROKE");
    }

    void openGLRendererAcceptsTheThreeConfigNames()
    {
        qputenv("LIBREPAINT_L1_OPENGL_RENDERER", " DESKTOP ");
        QCOMPARE(KisL1Switches::Detail::readOpenGLRenderer(), QStringLiteral("desktop"));
        qputenv("LIBREPAINT_L1_OPENGL_RENDERER", "angle");
        QCOMPARE(KisL1Switches::Detail::readOpenGLRenderer(), QStringLiteral("angle"));
        qputenv("LIBREPAINT_L1_OPENGL_RENDERER", "auto");
        QCOMPARE(KisL1Switches::Detail::readOpenGLRenderer(), QStringLiteral("auto"));
        qputenv("LIBREPAINT_L1_OPENGL_RENDERER", "opengl");
        QCOMPARE(KisL1Switches::Detail::readOpenGLRenderer(), QString());
    }
};

QTEST_GUILESS_MAIN(KisL1SwitchesContractTest)

#include "KisL1SwitchesContractTest.moc"
