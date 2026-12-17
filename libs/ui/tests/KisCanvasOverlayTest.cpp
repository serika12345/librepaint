/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QtTest>
#include <QPlatformSurfaceEvent>
#include <QPointer>
#include <QRegion>
#include <QWidget>
#include <QWindow>

#include "canvas/KisCanvasOverlay.h"

class KisCanvasOverlayTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void mode_data();
    void mode();
    void independentWindowMovesInGlobalCoordinates();
    void childContentMovesInCanvasCoordinates();
    void nativeChildContentIsOwnWindowUnderCanvasWindow();
    void childWidgetContentHasNoMask();
    void inputRegionFollowsModeAndPlatform();
    void surfaceRecreationReattachesContent();
    void reattachAndDestroyFollowTheCanvas();
    void switchingToChildWidgetRestoresChildContent();
    void toolWindowIsOwnedWindowInGlobalCoordinates();
    void toolWindowKeepsCanvasParentWhenCanvasChanges();
    void toolWindowFollowsCanvasGeometryAndVisibility();
    void ownedContentOutlivesTheCanvas();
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

void KisCanvasOverlayTest::nativeChildContentIsOwnWindowUnderCanvasWindow()
{
    QWidget canvas;
    canvas.resize(400, 300);
    canvas.winId();

    QWidget holder;
    QWidget content(&holder);
    content.setAttribute(Qt::WA_TranslucentBackground);

    KisCanvasOverlay overlay(&content, nullptr);
    overlay.attach(&canvas);
    overlay.applyMode(KisCanvasOverlayMode::NativeChild);

    QVERIFY(content.isWindow());
    QVERIFY(!content.parentWidget());
    QVERIFY(content.windowHandle());
    QCOMPARE(content.windowHandle()->parent(), canvas.windowHandle());
    QVERIFY(content.testAttribute(Qt::WA_NativeWindow));

    overlay.move(QPoint(5, 7));
    QCOMPARE(content.pos(), QPoint(5, 7));

    overlay.setVisible(true);
    QVERIFY(content.isVisible());
}

void KisCanvasOverlayTest::childWidgetContentHasNoMask()
{
    QWidget canvas;
    canvas.resize(400, 300);
    QWidget content(&canvas);

    KisCanvasOverlay overlay(&content, nullptr);
    overlay.attach(&canvas);

    QCOMPARE(overlay.mode(), KisCanvasOverlayMode::ChildWidget);
    QVERIFY(!content.isWindow());
    QCOMPARE(content.parentWidget(), &canvas);
    QVERIFY(content.mask().isEmpty());
    QVERIFY(!content.testAttribute(Qt::WA_NativeWindow));
}

void KisCanvasOverlayTest::inputRegionFollowsModeAndPlatform()
{
    QVERIFY(canvasOverlayTakesInputRegion(KisCanvasOverlayMode::NativeChild,
                                          QStringLiteral("wayland")));
    QVERIFY(!canvasOverlayTakesInputRegion(KisCanvasOverlayMode::NativeChild,
                                           QStringLiteral("xcb")));
    QVERIFY(!canvasOverlayTakesInputRegion(KisCanvasOverlayMode::ChildWidget,
                                           QStringLiteral("wayland")));
    QVERIFY(!canvasOverlayTakesInputRegion(KisCanvasOverlayMode::ToolWindow,
                                           QStringLiteral("wayland")));

    QWidget canvas;
    canvas.resize(400, 300);
    canvas.winId();

    QWidget holder;
    QWidget content(&holder);
    content.setAttribute(Qt::WA_TranslucentBackground);

    KisCanvasOverlay overlay(&content, nullptr);
    overlay.attach(&canvas);
    overlay.applyMode(KisCanvasOverlayMode::NativeChild);
    overlay.setVisible(true);
    QVERIFY(content.windowHandle());

    const QRegion region(4, 5, 30, 30);
    overlay.setInputRegion(region, QStringLiteral("wayland"));
    QCOMPARE(content.windowHandle()->mask(), region);

    // A platform without a Wayland input region keeps the whole window.
    overlay.setInputRegion(QRegion(0, 0, 10, 10), QStringLiteral("xcb"));
    QCOMPARE(content.windowHandle()->mask(), region);

    overlay.applyMode(KisCanvasOverlayMode::ChildWidget);
    QVERIFY(!content.isWindow());
    QVERIFY(content.windowHandle() == nullptr ||
            content.windowHandle()->mask().isEmpty());
}

void KisCanvasOverlayTest::surfaceRecreationReattachesContent()
{
    QWidget canvas;
    canvas.resize(400, 300);
    canvas.winId();

    QWidget holder;
    QWidget content(&holder);
    content.setAttribute(Qt::WA_TranslucentBackground);

    KisCanvasOverlay overlay(&content, nullptr);
    overlay.attach(&canvas);
    overlay.applyMode(KisCanvasOverlayMode::NativeChild);
    overlay.setVisible(true);

    QWindow *canvasWindow = canvas.windowHandle();
    QVERIFY(canvasWindow);
    QVERIFY(content.windowHandle());
    QCOMPARE(content.windowHandle()->parent(), canvasWindow);

    // The platform drops the parent surface of the own window when it
    // recreates the drawing surface below it.
    content.windowHandle()->setParent(nullptr);
    QVERIFY(!content.windowHandle()->parent());

    QPlatformSurfaceEvent event(QPlatformSurfaceEvent::SurfaceCreated);
    QCoreApplication::sendEvent(canvasWindow, &event);

    // The overlay replaces the parent after the recreation instead of waiting
    // a fixed time for the new surface to exist.
    QVERIFY(content.isWindow());
    QVERIFY(content.isVisible());
    QVERIFY(content.windowHandle());
    QCOMPARE(content.windowHandle()->parent(), canvasWindow);
}

void KisCanvasOverlayTest::reattachAndDestroyFollowTheCanvas()
{
    QWidget first;
    first.resize(400, 300);
    first.winId();
    QWidget second;
    second.resize(420, 320);
    second.winId();

    QWidget holder;
    QWidget content(&holder);
    content.setAttribute(Qt::WA_TranslucentBackground);

    KisCanvasOverlay overlay(&content, nullptr);
    overlay.attach(&first);
    overlay.applyMode(KisCanvasOverlayMode::NativeChild);
    QCOMPARE(content.windowHandle()->parent(), first.windowHandle());

    overlay.attach(&second);
    overlay.applyMode(KisCanvasOverlayMode::NativeChild);
    QCOMPARE(content.windowHandle()->parent(), second.windowHandle());

    auto *third = new QWidget;
    third->resize(440, 340);
    third->winId();
    overlay.attach(third);
    overlay.applyMode(KisCanvasOverlayMode::NativeChild);
    QCOMPARE(content.windowHandle()->parent(), third->windowHandle());

    delete third;

    QVERIFY(content.windowHandle());
    QVERIFY(!content.windowHandle()->parent());
    QVERIFY(!content.isVisible());
}

void KisCanvasOverlayTest::switchingToChildWidgetRestoresChildContent()
{
    QWidget canvas;
    canvas.resize(400, 300);
    canvas.winId();

    QWidget holder;
    QWidget content(&holder);
    content.setAttribute(Qt::WA_TranslucentBackground);

    KisCanvasOverlay overlay(&content, nullptr);
    overlay.attach(&canvas);
    overlay.applyMode(KisCanvasOverlayMode::NativeChild);
    QVERIFY(content.isWindow());

    overlay.applyMode(KisCanvasOverlayMode::ChildWidget);

    QVERIFY(!content.isWindow());
    QCOMPARE(content.parentWidget(), &canvas);
    QVERIFY(!content.testAttribute(Qt::WA_NativeWindow));
    QVERIFY(content.mask().isEmpty());
}

void KisCanvasOverlayTest::toolWindowIsOwnedWindowInGlobalCoordinates()
{
    QWidget main;
    main.resize(600, 500);
    main.move(30, 40);
    main.show();

    QWidget canvas(&main);
    canvas.resize(400, 300);
    canvas.move(10, 20);
    canvas.show();

    QWidget content(&canvas);
    content.setAttribute(Qt::WA_TranslucentBackground);
    content.setGeometry(0, 0, 120, 40);

    KisCanvasOverlay overlay(&content, nullptr);
    overlay.attach(&canvas);
    overlay.applyMode(KisCanvasOverlayMode::ToolWindow);

    // The tool window is a separate top-level window owned by the main window.
    // It keeps the canvas as its widget parent, so a component that places
    // itself with parentWidget() finds the canvas it belongs to.
    QVERIFY(content.isWindow());
    QCOMPARE(content.parentWidget(), &canvas);
    QVERIFY(content.windowFlags().testFlag(Qt::Tool));
    QVERIFY(content.windowFlags().testFlag(Qt::FramelessWindowHint));
    QVERIFY(content.testAttribute(Qt::WA_TranslucentBackground));
    QVERIFY(content.testAttribute(Qt::WA_ShowWithoutActivating));
    QVERIFY(content.windowHandle());
    QCOMPARE(content.windowHandle()->transientParent(), main.windowHandle());

    // The component still passes canvas coordinates.
    overlay.setVisible(true);
    overlay.move(QPoint(5, 7));
    QCOMPARE(content.pos(), canvas.mapToGlobal(QPoint(5, 7)));
    QVERIFY(content.isVisible());

    overlay.setVisible(false);
    QVERIFY(!content.isVisible());
}

void KisCanvasOverlayTest::toolWindowKeepsCanvasParentWhenCanvasChanges()
{
    QWidget main;
    main.resize(600, 500);
    main.show();

    QWidget firstCanvas(&main);
    firstCanvas.resize(400, 300);
    firstCanvas.move(10, 20);
    firstCanvas.show();

    // The second canvas comes before the content, so the content is destroyed
    // before the parent that would delete it as a child.
    QWidget secondCanvas(&main);
    secondCanvas.resize(400, 300);
    secondCanvas.move(20, 30);
    secondCanvas.show();

    QWidget content(&firstCanvas);
    content.setAttribute(Qt::WA_TranslucentBackground);
    content.setGeometry(0, 0, 120, 40);

    KisCanvasOverlay overlay(&content, nullptr);
    overlay.attach(&firstCanvas);
    overlay.applyMode(KisCanvasOverlayMode::ToolWindow);
    QCOMPARE(content.parentWidget(), &firstCanvas);

    // The canvas widget is replaced, as KisCanvas2::setCanvasWidget does when
    // the canvas type changes. The tool window follows the new canvas and keeps
    // a parent, so the canvas popup palette can place itself on it.
    overlay.attach(&secondCanvas);
    overlay.applyMode(KisCanvasOverlayMode::ToolWindow);

    QVERIFY(content.isWindow());
    QCOMPARE(content.parentWidget(), &secondCanvas);
    QVERIFY(content.windowFlags().testFlag(Qt::Tool));
    QCOMPARE(content.windowHandle()->transientParent(), main.windowHandle());
}

void KisCanvasOverlayTest::toolWindowFollowsCanvasGeometryAndVisibility()
{
    QWidget main;
    main.resize(600, 500);
    main.show();

    QWidget canvas(&main);
    canvas.resize(400, 300);
    canvas.move(10, 20);
    canvas.show();

    QWidget content(&canvas);
    content.setAttribute(Qt::WA_TranslucentBackground);
    content.setGeometry(0, 0, 120, 40);

    KisCanvasOverlay overlay(&content, nullptr);
    overlay.attach(&canvas);
    overlay.applyMode(KisCanvasOverlayMode::ToolWindow);
    overlay.setVisible(true);
    overlay.move(QPoint(5, 7));

    canvas.move(40, 50);
    QCOMPARE(content.pos(), canvas.mapToGlobal(QPoint(5, 7)));

    // The component hands over the new canvas position through its geometry.
    const QPoint newCanvasPos(60, 70);
    content.setGeometry(QRect(newCanvasPos, content.size()));
    QCOMPARE(content.pos(), canvas.mapToGlobal(newCanvasPos));

    // A hidden canvas hides its overlay, and showing the canvas again returns
    // the overlay to the same place. The component's own visibility request is
    // kept while the canvas is hidden.
    canvas.hide();
    QVERIFY(!content.isVisible());
    canvas.show();
    QVERIFY(content.isVisible());
    QCOMPARE(content.pos(), canvas.mapToGlobal(newCanvasPos));

    overlay.setVisible(false);
    canvas.hide();
    canvas.show();
    QVERIFY(!content.isVisible());
}

void KisCanvasOverlayTest::ownedContentOutlivesTheCanvas()
{
    for (const KisCanvasOverlayMode mode :
         {KisCanvasOverlayMode::ChildWidget, KisCanvasOverlayMode::ToolWindow}) {
        QWidget owner;
        auto *canvas = new QWidget(&owner);
        QPointer<QWidget> content = new QWidget(&owner);
        KisCanvasOverlay overlay(content, nullptr);
        overlay.setContentOwner(&owner);
        overlay.attach(canvas);
        overlay.applyMode(mode);
        QCOMPARE(content->parentWidget(), canvas);

        delete canvas;
        QVERIFY(content);
        QCOMPARE(content->parentWidget(), &owner);
        QVERIFY(!content->isVisible());

        QWidget next(&owner);
        overlay.attach(&next);
        QCOMPARE(content->parentWidget(), &next);
    }
}

int main(int argc, char *argv[])
{
    qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
    QApplication app(argc, argv);

    KisCanvasOverlayTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "KisCanvasOverlayTest.moc"
