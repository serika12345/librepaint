/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QtTest>

#include "canvas/KisCanvasOverlay.h"

class KisCanvasOverlayTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void mode_data();
    void mode();
};

void KisCanvasOverlayTest::mode_data()
{
    QTest::addColumn<bool>("nativeCanvas");
    QTest::addColumn<QString>("platformName");
    QTest::addColumn<int>("mode");

    // A canvas that draws through the widget hierarchy keeps the component a
    // child widget on every platform.
    QTest::newRow("widget/wayland") << false << QStringLiteral("wayland")
                                    << int(KisCanvasOverlayMode::ChildWidget);
    QTest::newRow("widget/xcb") << false << QStringLiteral("xcb")
                                << int(KisCanvasOverlayMode::ChildWidget);
    QTest::newRow("widget/windows") << false << QStringLiteral("windows")
                                    << int(KisCanvasOverlayMode::ChildWidget);
    QTest::newRow("widget/android") << false << QStringLiteral("android")
                                    << int(KisCanvasOverlayMode::ChildWidget);
    QTest::newRow("widget/unknown") << false << QStringLiteral("unknown")
                                    << int(KisCanvasOverlayMode::ChildWidget);

    QTest::newRow("native/wayland") << true << QStringLiteral("wayland")
                                    << int(KisCanvasOverlayMode::NativeChild);
    QTest::newRow("native/windows") << true << QStringLiteral("windows")
                                    << int(KisCanvasOverlayMode::ToolWindow);
    QTest::newRow("native/android") << true << QStringLiteral("android")
                                    << int(KisCanvasOverlayMode::ToolWindow);

    // Native canvases on the other platforms keep the previous behavior. The
    // table marks them as unverified: no UI check has run on xcb, cocoa or an
    // unknown platform since the overlay was added.
    QTest::newRow("native/xcb unverified") << true << QStringLiteral("xcb")
                                           << int(KisCanvasOverlayMode::NativeChild);
    QTest::newRow("native/cocoa unverified") << true << QStringLiteral("cocoa")
                                             << int(KisCanvasOverlayMode::NativeChild);
    QTest::newRow("native/unknown unverified") << true << QStringLiteral("unknown")
                                               << int(KisCanvasOverlayMode::NativeChild);
}

void KisCanvasOverlayTest::mode()
{
    QFETCH(bool, nativeCanvas);
    QFETCH(QString, platformName);
    QFETCH(int, mode);

    QCOMPARE(int(canvasOverlayModeFor(nativeCanvas, platformName)), mode);
}

QTEST_MAIN(KisCanvasOverlayTest)
#include "KisCanvasOverlayTest.moc"
