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
        qunsetenv("LIBREPAINT_FRAME_PACING_PULL_AT_ONCE");
    }

    void unsetVariablesKeepNormalBehaviour()
    {
        QCOMPARE(KisL1Switches::swapInterval(), -1);
        QCOMPARE(KisL1Switches::maximizeWindow(), false);
        QCOMPARE(KisL1Switches::disableMoveCompression(), false);
        QCOMPARE(KisL1Switches::openGLRenderer(), QString());
        QCOMPARE(KisL1Switches::framePacingPullAtOnce(), 1);
    }

    void accessorsKeepTheFirstValueForTheProcess()
    {
        // The previous slot read every accessor with the variables unset.
        // Changing the environment must not change the cached values: the pen
        // and frame paths call these accessors without reading the environment.
        qputenv("LIBREPAINT_L1_SWAP_INTERVAL", "1");
        qputenv("LIBREPAINT_L1_DISABLE_MOVE_COMPRESSION", "1");
        qputenv("LIBREPAINT_L1_OPENGL_RENDERER", "desktop");
        qputenv("LIBREPAINT_FRAME_PACING_PULL_AT_ONCE", "0");

        QCOMPARE(KisL1Switches::swapInterval(), -1);
        QCOMPARE(KisL1Switches::disableMoveCompression(), false);
        QCOMPARE(KisL1Switches::openGLRenderer(), QString());
        QCOMPARE(KisL1Switches::framePacingPullAtOnce(), 1);
    }

    void framePacingPullAtOnceDefaultsToOneAndAcceptsZeroAndTwo()
    {
        qunsetenv("LIBREPAINT_FRAME_PACING_PULL_AT_ONCE");
        QCOMPARE(KisL1Switches::Detail::readFramePacingPullAtOnce(), 1);
        for (const char *value : {"1", "on", "true", "yes"}) {
            qputenv("LIBREPAINT_FRAME_PACING_PULL_AT_ONCE", value);
            QCOMPARE(KisL1Switches::Detail::readFramePacingPullAtOnce(), 1);
        }
        qputenv("LIBREPAINT_FRAME_PACING_PULL_AT_ONCE", "2");
        QCOMPARE(KisL1Switches::Detail::readFramePacingPullAtOnce(), 2);
        for (const char *value : {"0", "off", "false", "no"}) {
            qputenv("LIBREPAINT_FRAME_PACING_PULL_AT_ONCE", value);
            QCOMPARE(KisL1Switches::Detail::readFramePacingPullAtOnce(), 0);
        }
        for (const char *value : {"3", "", "two"}) {
            qputenv("LIBREPAINT_FRAME_PACING_PULL_AT_ONCE", value);
            QCOMPARE(KisL1Switches::Detail::readFramePacingPullAtOnce(), 1);
        }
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
