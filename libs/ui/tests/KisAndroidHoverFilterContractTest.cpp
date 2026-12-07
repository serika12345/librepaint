/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisAndroidInputBridge.h"

#include <QTest>

// The Android bridge is compiled only for Android, but the decision whether a
// generic motion event is a stylus hover is plain code. The contract keeps the
// synthetic uinput stylus on the tablet path while a mouse or touch event
// stays on Qt's own path.
class KisAndroidHoverFilterContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void stylusToolIsHover()
    {
        QVERIFY(KisAndroidInputBridge::Detail::isStylusHover(
            KisAndroidInputBridge::Detail::ToolTypeStylus,
            KisAndroidInputBridge::Detail::SourceStylus, 0));
        QVERIFY(KisAndroidInputBridge::Detail::isStylusHover(
            KisAndroidInputBridge::Detail::ToolTypeStylus, 0, 0));
    }

    void eraserToolIsHoverWithEraserPointerType()
    {
        QVERIFY(KisAndroidInputBridge::Detail::isStylusHover(
            KisAndroidInputBridge::Detail::ToolTypeEraser, 0, 0));
        QCOMPARE(KisAndroidInputBridge::Detail::pointerTypeForTool(
                     KisAndroidInputBridge::Detail::ToolTypeEraser), 3);
        QCOMPARE(KisAndroidInputBridge::Detail::pointerTypeForTool(
                     KisAndroidInputBridge::Detail::ToolTypeStylus), 1);
    }

    void syntheticStylusWithEmptySourceIsHover()
    {
        // The uinput device reports tool type MOUSE and an empty event source
        // while its InputDevice carries SOURCE_STYLUS.
        QVERIFY(KisAndroidInputBridge::Detail::isStylusHover(
            KisAndroidInputBridge::Detail::ToolTypeMouse, 0,
            KisAndroidInputBridge::Detail::SourceStylus));
    }

    void mouseOnAStylusCapableDeviceStaysAMouse()
    {
        constexpr int SourceMouse = 0x00002002;
        QVERIFY(!KisAndroidInputBridge::Detail::isStylusHover(
            KisAndroidInputBridge::Detail::ToolTypeMouse, SourceMouse,
            KisAndroidInputBridge::Detail::SourceStylus));
        QVERIFY(!KisAndroidInputBridge::Detail::isStylusHover(
            KisAndroidInputBridge::Detail::ToolTypeMouse, 0, 0));
    }

    void touchIsNotHover()
    {
        constexpr int ToolTypeFinger = 1;
        constexpr int SourceTouchscreen = 0x00001002;
        QVERIFY(!KisAndroidInputBridge::Detail::isStylusHover(
            ToolTypeFinger, SourceTouchscreen, SourceTouchscreen));
    }
};

QTEST_GUILESS_MAIN(KisAndroidHoverFilterContractTest)

#include "KisAndroidHoverFilterContractTest.moc"
