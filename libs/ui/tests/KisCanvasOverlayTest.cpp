/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QtTest>
#include <QWidget>

#include "canvas/KisCanvasOverlay.h"

class KisCanvasOverlayTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void mode_data();
    void mode();
    void independentWindowMovesInGlobalCoordinates();
    void childContentMovesInCanvasCoordinates();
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

void KisCanvasOverlayTest::independentWindowMovesInGlobalCoordinates()
{
    QWidget canvas;
    canvas.resize(400, 300);
    canvas.move(40, 50);

    QWidget content;
    content.setWindowFlags(Qt::Popup);

    KisCanvasOverlay overlay(&content, nullptr);
    overlay.attach(&canvas);

    // The overlay keeps an independent window out of the native child window
    // path, and the component passes canvas coordinates only.
    QVERIFY(content.isWindow());
    QVERIFY(!content.testAttribute(Qt::WA_NativeWindow));
    overlay.move(QPoint(5, 7));
    QCOMPARE(content.pos(), canvas.mapToGlobal(QPoint(5, 7)));
}

void KisCanvasOverlayTest::childContentMovesInCanvasCoordinates()
{
    QWidget canvas;
    canvas.resize(400, 300);
    QWidget content(&canvas);

    KisCanvasOverlay overlay(&content, nullptr);
    overlay.attach(&canvas);

    QVERIFY(!content.isWindow());
    overlay.move(QPoint(5, 7));
    QCOMPARE(content.pos(), QPoint(5, 7));
}

int main(int argc, char *argv[])
{
    qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
    QApplication app(argc, argv);

    KisCanvasOverlayTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "KisCanvasOverlayTest.moc"
