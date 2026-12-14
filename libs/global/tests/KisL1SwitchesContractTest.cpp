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
        qunsetenv("LIBREPAINT_STROKE_PREDICTION");
        qunsetenv("LIBREPAINT_PREDICTION_HORIZON");
        qunsetenv("LIBREPAINT_ANDROID_SWAP_INTERVAL");
        qunsetenv("LIBREPAINT_ANDROID_FRAME_RATE");
        qunsetenv("LIBREPAINT_ANDROID_FRAME_TIMELINE");
        qunsetenv("LIBREPAINT_ANDROID_UNBUFFERED_INPUT");
        qunsetenv("LIBREPAINT_ANDROID_LATCH_GATE");
        qunsetenv("LIBREPAINT_ANDROID_FRONT_BUFFER_PROBE");
        qunsetenv("LIBREPAINT_ANDROID_FRONT_BUFFER");
        qunsetenv("LIBREPAINT_ANDROID_FRONT_BUFFER_PARTIAL");
        qunsetenv("LIBREPAINT_CANVAS_CHILD_WINDOW");
    }

    void unsetVariablesKeepNormalBehaviour()
    {
        QCOMPARE(KisL1Switches::swapInterval(), -1);
        QCOMPARE(KisL1Switches::maximizeWindow(), false);
        QCOMPARE(KisL1Switches::disableMoveCompression(), false);
        QCOMPARE(KisL1Switches::openGLRenderer(), QString());
        QCOMPARE(KisL1Switches::brushUpdateRestartOnGo(), true);
        QCOMPARE(KisL1Switches::framePacingEagerStroke(), false);
        QCOMPARE(static_cast<int>(KisL1Switches::strokePredictionSwitch()),
                 static_cast<int>(KisL1Switches::StrokePredictionSwitch::Unset));
        QCOMPARE(KisL1Switches::predictionHorizonFixed(), false);
        QCOMPARE(KisL1Switches::androidFrameTimeline(), QString());
        QCOMPARE(KisL1Switches::androidLatchGate(), true);
        QCOMPARE(KisL1Switches::androidFrontBufferProbe(), false);
        QCOMPARE(KisL1Switches::androidFrontBuffer(), true);
        QCOMPARE(KisL1Switches::androidFrontBufferPartial(), false);
        QCOMPARE(KisL1Switches::canvasChildWindow(), -1);
        QCOMPARE(KisL1Switches::canvasChildWindowFor(QStringLiteral("wayland")),
                 true);
        QCOMPARE(KisL1Switches::canvasChildWindowFor(QStringLiteral("android")),
                 true);
        QCOMPARE(KisL1Switches::canvasChildWindowFor(QStringLiteral("xcb")),
                 false);
    }

    void accessorsKeepTheFirstValueForTheProcess()
    {
        // The previous slot read every accessor with the variables unset.
        // Changing the environment must not change the cached values: the pen
        // and frame paths call these accessors without reading the environment.
        qputenv("LIBREPAINT_L1_SWAP_INTERVAL", "1");
        qputenv("LIBREPAINT_L1_DISABLE_MOVE_COMPRESSION", "1");
        qputenv("LIBREPAINT_L1_OPENGL_RENDERER", "desktop");
        qputenv("LIBREPAINT_ANDROID_FRAME_TIMELINE", "earliest");
        qputenv("LIBREPAINT_PREDICTION_HORIZON", "fixed");

        QCOMPARE(KisL1Switches::swapInterval(), -1);
        QCOMPARE(KisL1Switches::disableMoveCompression(), false);
        QCOMPARE(KisL1Switches::openGLRenderer(), QString());
        QCOMPARE(KisL1Switches::androidFrameTimeline(), QString());
        QCOMPARE(KisL1Switches::predictionHorizonFixed(), false);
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

    void strokePredictionSwitchReadsTheDocumentedForms()
    {
        using Switch = KisL1Switches::StrokePredictionSwitch;
        qunsetenv("LIBREPAINT_STROKE_PREDICTION");
        QCOMPARE(static_cast<int>(KisL1Switches::Detail::readStrokePredictionSwitch()),
                 static_cast<int>(Switch::Unset));
        for (const char *value : {"1", "true", "on", "yes", "  ON  ", "Yes"}) {
            qputenv("LIBREPAINT_STROKE_PREDICTION", value);
            QCOMPARE(static_cast<int>(KisL1Switches::Detail::readStrokePredictionSwitch()),
                     static_cast<int>(Switch::On));
        }
        for (const char *value : {"0", "false", "off", "no", " Off "}) {
            qputenv("LIBREPAINT_STROKE_PREDICTION", value);
            QCOMPARE(static_cast<int>(KisL1Switches::Detail::readStrokePredictionSwitch()),
                     static_cast<int>(Switch::Off));
        }
        for (const char *value : {"maybe", "", "2", "enabled"}) {
            qputenv("LIBREPAINT_STROKE_PREDICTION", value);
            QCOMPARE(static_cast<int>(KisL1Switches::Detail::readStrokePredictionSwitch()),
                     static_cast<int>(Switch::Unset));
        }
        qunsetenv("LIBREPAINT_STROKE_PREDICTION");
    }

    void resolveStrokePredictionFollowsTheSwitch()
    {
        using Switch = KisL1Switches::StrokePredictionSwitch;
        for (bool setting : {false, true}) {
            QCOMPARE(KisL1Switches::resolveStrokePrediction(Switch::On, setting), true);
            QCOMPARE(KisL1Switches::resolveStrokePrediction(Switch::Off, setting), false);
            QCOMPARE(KisL1Switches::resolveStrokePrediction(Switch::Unset, setting), setting);
        }
    }

    void predictionHorizonTakesOnlyFixed()
    {
        QCOMPARE(KisL1Switches::Detail::readPredictionHorizonFixed(), false);
        for (const char *value : {"fixed", "FIXED", " fixed "}) {
            qputenv("LIBREPAINT_PREDICTION_HORIZON", value);
            QCOMPARE(KisL1Switches::Detail::readPredictionHorizonFixed(), true);
        }
        qputenv("LIBREPAINT_PREDICTION_HORIZON", "measured");
        QCOMPARE(KisL1Switches::Detail::readPredictionHorizonFixed(), false);
        qputenv("LIBREPAINT_PREDICTION_HORIZON", "1");
        QCOMPARE(KisL1Switches::Detail::readPredictionHorizonFixed(), false);
    }

    void androidExperimentValuesAcceptTheirDocumentedRanges()
    {
        QCOMPARE(KisL1Switches::Detail::readAndroidSwapInterval(), -1);
        QCOMPARE(KisL1Switches::Detail::readAndroidFrameRate(), 0);
        for (const char *value : {"0", "1"}) {
            qputenv("LIBREPAINT_ANDROID_SWAP_INTERVAL", value);
            QCOMPARE(KisL1Switches::Detail::readAndroidSwapInterval(), value[0] - '0');
        }
        for (const char *value : {"2", "-1", "on", ""}) {
            qputenv("LIBREPAINT_ANDROID_SWAP_INTERVAL", value);
            QCOMPARE(KisL1Switches::Detail::readAndroidSwapInterval(), -1);
        }
        qputenv("LIBREPAINT_ANDROID_FRAME_RATE", "120");
        QCOMPARE(KisL1Switches::Detail::readAndroidFrameRate(), 120);
        for (const char *value : {"0", "241", "-60", "fixed", ""}) {
            qputenv("LIBREPAINT_ANDROID_FRAME_RATE", value);
            QCOMPARE(KisL1Switches::Detail::readAndroidFrameRate(), 0);
        }
    }

    void androidFrameTimelineAcceptsTheTwoNames()
    {
        qputenv("LIBREPAINT_ANDROID_FRAME_TIMELINE", " EARLIEST ");
        QCOMPARE(KisL1Switches::Detail::readAndroidFrameTimeline(),
                 QStringLiteral("earliest"));
        qputenv("LIBREPAINT_ANDROID_FRAME_TIMELINE", "preferred");
        QCOMPARE(KisL1Switches::Detail::readAndroidFrameTimeline(),
                 QStringLiteral("preferred"));
        for (const char *value : {"", "earlier", "latest", "1"}) {
            qputenv("LIBREPAINT_ANDROID_FRAME_TIMELINE", value);
            QCOMPARE(KisL1Switches::Detail::readAndroidFrameTimeline(), QString());
        }
        qunsetenv("LIBREPAINT_ANDROID_FRAME_TIMELINE");
        QCOMPARE(KisL1Switches::Detail::readAndroidFrameTimeline(), QString());
    }

    void androidUnbufferedInputIsOnUnlessZero()
    {
        qunsetenv("LIBREPAINT_ANDROID_UNBUFFERED_INPUT");
        QCOMPARE(KisL1Switches::Detail::readAndroidUnbufferedInput(), true);
        qputenv("LIBREPAINT_ANDROID_UNBUFFERED_INPUT", "0");
        QCOMPARE(KisL1Switches::Detail::readAndroidUnbufferedInput(), false);
        qputenv("LIBREPAINT_ANDROID_UNBUFFERED_INPUT", " 0 ");
        QCOMPARE(KisL1Switches::Detail::readAndroidUnbufferedInput(), false);
        qputenv("LIBREPAINT_ANDROID_UNBUFFERED_INPUT", "1");
        QCOMPARE(KisL1Switches::Detail::readAndroidUnbufferedInput(), true);
    }

    void androidLatchGateIsOnUnlessZero()
    {
        qunsetenv("LIBREPAINT_ANDROID_LATCH_GATE");
        QCOMPARE(KisL1Switches::Detail::readAndroidLatchGate(), true);
        qputenv("LIBREPAINT_ANDROID_LATCH_GATE", "0");
        QCOMPARE(KisL1Switches::Detail::readAndroidLatchGate(), false);
        qputenv("LIBREPAINT_ANDROID_LATCH_GATE", " 0 ");
        QCOMPARE(KisL1Switches::Detail::readAndroidLatchGate(), false);
        qputenv("LIBREPAINT_ANDROID_LATCH_GATE", "1");
        QCOMPARE(KisL1Switches::Detail::readAndroidLatchGate(), true);
    }

    void androidFrontBufferProbeReadsOne()
    {
        qunsetenv("LIBREPAINT_ANDROID_FRONT_BUFFER_PROBE");
        QCOMPARE(KisL1Switches::Detail::readAndroidFrontBufferProbe(), false);
        qputenv("LIBREPAINT_ANDROID_FRONT_BUFFER_PROBE", "1");
        QCOMPARE(KisL1Switches::Detail::readAndroidFrontBufferProbe(), true);
        for (const char *value : {"0", "2", "-1", "on", ""}) {
            qputenv("LIBREPAINT_ANDROID_FRONT_BUFFER_PROBE", value);
            QCOMPARE(KisL1Switches::Detail::readAndroidFrontBufferProbe(), false);
        }
    }

    void androidFrontBufferDefaultsToOne()
    {
        qunsetenv("LIBREPAINT_ANDROID_FRONT_BUFFER");
        QCOMPARE(KisL1Switches::Detail::readAndroidFrontBuffer(), true);
        qputenv("LIBREPAINT_ANDROID_FRONT_BUFFER", "1");
        QCOMPARE(KisL1Switches::Detail::readAndroidFrontBuffer(), true);
        qputenv("LIBREPAINT_ANDROID_FRONT_BUFFER", "0");
        QCOMPARE(KisL1Switches::Detail::readAndroidFrontBuffer(), false);
        for (const char *value : {"2", "-1", "on", ""}) {
            qputenv("LIBREPAINT_ANDROID_FRONT_BUFFER", value);
            QCOMPARE(KisL1Switches::Detail::readAndroidFrontBuffer(), true);
        }
    }

    void androidFrontBufferPartialDefaultsToOff()
    {
        qunsetenv("LIBREPAINT_ANDROID_FRONT_BUFFER_PARTIAL");
        QCOMPARE(KisL1Switches::Detail::readAndroidFrontBufferPartial(), false);
        qputenv("LIBREPAINT_ANDROID_FRONT_BUFFER_PARTIAL", "1");
        QCOMPARE(KisL1Switches::Detail::readAndroidFrontBufferPartial(), true);
        for (const char *value : {"0", "2", "-1", "on", ""}) {
            qputenv("LIBREPAINT_ANDROID_FRONT_BUFFER_PARTIAL", value);
            QCOMPARE(KisL1Switches::Detail::readAndroidFrontBufferPartial(), false);
        }
    }

    void canvasChildWindowReadsZeroAndOne()
    {
        qunsetenv("LIBREPAINT_CANVAS_CHILD_WINDOW");
        QCOMPARE(KisL1Switches::Detail::readCanvasChildWindow(), -1);
        qputenv("LIBREPAINT_CANVAS_CHILD_WINDOW", "0");
        QCOMPARE(KisL1Switches::Detail::readCanvasChildWindow(), 0);
        qputenv("LIBREPAINT_CANVAS_CHILD_WINDOW", "1");
        QCOMPARE(KisL1Switches::Detail::readCanvasChildWindow(), 1);
        for (const char *value : {"2", "on", "false"}) {
            qputenv("LIBREPAINT_CANVAS_CHILD_WINDOW", value);
            QCOMPARE(KisL1Switches::Detail::readCanvasChildWindow(), -1);
        }
        qunsetenv("LIBREPAINT_CANVAS_CHILD_WINDOW");
    }

    void canvasChildWindowIsTheDefaultOnWaylandAndroidAndWindows()
    {
        // Linux Wayland, Android and Windows use the child window canvas when
        // the switch is unset; the other platforms keep the QOpenGLWidget
        // canvas. The switch overrides the default on every platform.
        QCOMPARE(KisL1Switches::Detail::canvasChildWindowFor(
                     QStringLiteral("wayland"), -1), true);
        QCOMPARE(KisL1Switches::Detail::canvasChildWindowFor(
                     QStringLiteral("android"), -1), true);
        QCOMPARE(KisL1Switches::Detail::canvasChildWindowFor(
                     QStringLiteral("xcb"), -1), false);
        QCOMPARE(KisL1Switches::Detail::canvasChildWindowFor(
                     QStringLiteral("windows"), -1), true);
        QCOMPARE(KisL1Switches::Detail::canvasChildWindowFor(
                     QStringLiteral("wayland"), 0), false);
        QCOMPARE(KisL1Switches::Detail::canvasChildWindowFor(
                     QStringLiteral("android"), 0), false);
        QCOMPARE(KisL1Switches::Detail::canvasChildWindowFor(
                     QStringLiteral("windows"), 0), false);
        QCOMPARE(KisL1Switches::Detail::canvasChildWindowFor(
                     QStringLiteral("xcb"), 1), true);
        QCOMPARE(KisL1Switches::Detail::canvasChildWindowFor(
                     QStringLiteral("windows"), 1), true);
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

    void framePacingEagerStrokeDefaultsOff()
    {
        qunsetenv("LIBREPAINT_FRAME_PACING_EAGER_STROKE");
        QCOMPARE(KisL1Switches::Detail::readFramePacingEagerStroke(), false);
        qputenv("LIBREPAINT_FRAME_PACING_EAGER_STROKE", "1");
        QCOMPARE(KisL1Switches::Detail::readFramePacingEagerStroke(), true);
        for (const char *value : {"0", "false", "off", "no", "", "other"}) {
            qputenv("LIBREPAINT_FRAME_PACING_EAGER_STROKE", value);
            QCOMPARE(KisL1Switches::Detail::readFramePacingEagerStroke(), false);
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
