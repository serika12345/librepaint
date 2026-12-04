/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisL1Switches.h"

#include <QTest>

// The Windows wgpu canvas is off unless LIBREPAINT_WGPU_CANVAS is exactly
// "1". The switch is read on every call, so the construction path follows the
// environment of the process without a cached first value.
class KisWgpuCanvasSwitchContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init()
    {
        qunsetenv("LIBREPAINT_WGPU_CANVAS");
    }

    void unsetKeepsTheNormalCanvas()
    {
        QCOMPARE(KisL1Switches::wgpuCanvas(), false);
    }

    void oneSelectsTheWgpuCanvas()
    {
        qputenv("LIBREPAINT_WGPU_CANVAS", "1");
        QCOMPARE(KisL1Switches::wgpuCanvas(), true);
    }

    void otherValuesKeepTheNormalCanvas()
    {
        for (const char *value : {"0", "true", " 1", "1 ", "yes"}) {
            qputenv("LIBREPAINT_WGPU_CANVAS", value);
            QCOMPARE(KisL1Switches::wgpuCanvas(), false);
        }
    }
};

QTEST_MAIN(KisWgpuCanvasSwitchContractTest)

#include "KisWgpuCanvasSwitchContractTest.moc"
