/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QApplication>
#include <QEnterEvent>
#include <QEvent>
#include <QExposeEvent>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPointingDevice>
#include <QResizeEvent>
#include <QSignalSpy>
#include <QTabletEvent>
#include <QTest>
#include <QTouchEvent>
#include <QWheelEvent>
#include <QWidget>

#include "opengl/KisCanvasSurfaceWindow.h"

#include "canvas/kis_canvas2.h"

namespace
{

class EventRecorder : public QObject
{
public:
    void reset()
    {
        types.clear();
        positions.clear();
    }

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        Q_UNUSED(watched);
        if (!isForwardedType(event->type())) {
            return false;
        }

        types.append(event->type());
        positions.append(localPosition(event));

        // A real canvas widget accepts touch. Without accepting TouchBegin
        // Qt drops the following TouchUpdate and TouchEnd for a widget.
        switch (event->type()) {
        case QEvent::TouchBegin:
        case QEvent::TouchUpdate:
        case QEvent::TouchEnd:
        case QEvent::TouchCancel:
            event->accept();
            return true;
        default:
            return false;
        }
    }

    static bool isForwardedType(QEvent::Type type)
    {
        switch (type) {
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseButtonDblClick:
        case QEvent::MouseMove:
        case QEvent::Wheel:
        case QEvent::TabletPress:
        case QEvent::TabletMove:
        case QEvent::TabletRelease:
        case QEvent::TouchBegin:
        case QEvent::TouchUpdate:
        case QEvent::TouchEnd:
        case QEvent::TouchCancel:
        case QEvent::Enter:
        case QEvent::Leave:
        case QEvent::NativeGesture:
            return true;
        default:
            return false;
        }
    }

    static QPointF localPosition(QEvent *event)
    {
        switch (event->type()) {
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseButtonDblClick:
        case QEvent::MouseMove:
            return static_cast<QMouseEvent *>(event)->position();
        case QEvent::Wheel:
            return static_cast<QWheelEvent *>(event)->position();
        case QEvent::TabletPress:
        case QEvent::TabletMove:
        case QEvent::TabletRelease:
            return static_cast<QTabletEvent *>(event)->position();
        case QEvent::Enter:
            return static_cast<QEnterEvent *>(event)->position();
        case QEvent::NativeGesture:
            return static_cast<QNativeGestureEvent *>(event)->position();
        default:
            return QPointF();
        }
    }

    QList<QEvent::Type> types;
    QList<QPointF> positions;
};

constexpr QPointF position(12, 7);

QMouseEvent mouseEvent(QEvent::Type type)
{
    return QMouseEvent(type, position, position, position,
                       Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
}

QTabletEvent tabletEvent(QEvent::Type type, const QPointingDevice *device)
{
    return QTabletEvent(type, device, position, position,
                        0.5, -10.0, 20.0, 0.0, 0.0, 0.0,
                        Qt::NoModifier, Qt::LeftButton, Qt::LeftButton);
}

} // namespace

class KisCanvasSurfaceWindowContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void forwardsPointerEventsWithTheWidgetLocalPosition();
    void doesNotForwardExposeAndResize();
    void queuesOneExtraFrameForARequestDuringPaint();
    void reportsAFrameThatTheTargetDidNotTake();
    void drawsOneFrameForUpdatesPendingInOneTurn();
    void doesNotDrawWithoutPendingWork();
    void drawsImmediatelyOnWaylandOnly();
    void keepsSwapIntervalZeroForImmediateDraw();
    void pacesTheAndroidChildSurfaceWithSwapIntervalZero();
    void drawsRequestDuringImmediatePaintAfterIt();
    void doesNotDeferABusyCanvasForImmediateDraw();
};

void KisCanvasSurfaceWindowContractTest::forwardsPointerEventsWithTheWidgetLocalPosition()
{
    QWidget target;
    target.setAttribute(Qt::WA_AcceptTouchEvents, true);
    EventRecorder recorder;
    target.installEventFilter(&recorder);

    KisCanvasSurfaceWindow window;
    window.setInputTarget(&target);

    const QPointingDevice tabletDevice(QStringLiteral("test pen"), 1,
                                       QInputDevice::DeviceType::Stylus,
                                       QPointingDevice::PointerType::Pen,
                                       QInputDevice::Capability::Position, 1, 1);

    const auto checkForwarded = [&](QEvent &event, bool hasPosition) {
        recorder.reset();
        QCoreApplication::sendEvent(&window, &event);
        QVERIFY2(recorder.types.size() == 1,
                 qPrintable(QStringLiteral("event type %1 reached the widget %2 times")
                                .arg(event.type()).arg(recorder.types.size())));
        QCOMPARE(recorder.types.first(), event.type());
        if (hasPosition) {
            QCOMPARE(recorder.positions.first(), position);
        }
    };

    QMouseEvent press = mouseEvent(QEvent::MouseButtonPress);
    checkForwarded(press, true);
    QMouseEvent release = mouseEvent(QEvent::MouseButtonRelease);
    checkForwarded(release, true);
    QMouseEvent dblClick = mouseEvent(QEvent::MouseButtonDblClick);
    checkForwarded(dblClick, true);
    QMouseEvent move = mouseEvent(QEvent::MouseMove);
    checkForwarded(move, true);

    QWheelEvent wheel(position, position, QPoint(), QPoint(0, 120),
                      Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    checkForwarded(wheel, true);

    QTabletEvent tabletPress = tabletEvent(QEvent::TabletPress, &tabletDevice);
    checkForwarded(tabletPress, true);
    QTabletEvent tabletMove = tabletEvent(QEvent::TabletMove, &tabletDevice);
    checkForwarded(tabletMove, true);
    QTabletEvent tabletRelease = tabletEvent(QEvent::TabletRelease, &tabletDevice);
    checkForwarded(tabletRelease, true);

    for (QEvent::Type type : {QEvent::TouchBegin, QEvent::TouchUpdate,
                              QEvent::TouchEnd, QEvent::TouchCancel}) {
        QTouchEvent touch(type, &tabletDevice);
        checkForwarded(touch, false);
    }

    QEnterEvent enter(position, position, position);
    checkForwarded(enter, true);
    QEvent leave(QEvent::Leave);
    checkForwarded(leave, false);

    QNativeGestureEvent gesture(Qt::ZoomNativeGesture, &tabletDevice, 1,
                                position, position, position,
                                0.5, QPointF(1.0, 1.0), 1);
    checkForwarded(gesture, true);
}

void KisCanvasSurfaceWindowContractTest::doesNotForwardExposeAndResize()
{
    QWidget target;
    EventRecorder recorder;
    target.installEventFilter(&recorder);

    KisCanvasSurfaceWindow window;
    window.setInputTarget(&target);

    QExposeEvent expose(QRect(0, 0, 20, 10));
    QCoreApplication::sendEvent(&window, &expose);
    QResizeEvent resize(QSize(20, 10), QSize(10, 10));
    QCoreApplication::sendEvent(&window, &resize);

    QVERIFY2(recorder.types.isEmpty(), "expose or resize reached the canvas widget");
}

void KisCanvasSurfaceWindowContractTest::queuesOneExtraFrameForARequestDuringPaint()
{
    KisCanvasSurfaceWindow window;
    window.setFrameHooksForTest([] { return true; }, [] {});

    int paints = 0;
    window.setPaintCallback([&] {
        if (paints++ == 0) {
            window.requestFrame();
        }
    });

    window.resize(120, 80);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    // The expose event already painted. Count only the requested frame.
    paints = 0;
    QSignalSpy swapped(&window, &KisCanvasSurfaceWindow::frameSwapped);
    window.requestFrame();

    QCOMPARE(paints, 2);
    QCOMPARE(swapped.count(), 2);
}

void KisCanvasSurfaceWindowContractTest::reportsAFrameThatTheTargetDidNotTake()
{
    KisCanvasSurfaceWindow window;
    bool canDraw = false;
    window.setFrameHooksForTest([&] { return canDraw; }, [] {});

    int paints = 0;
    window.setPaintCallback([&] { paints++; });

    window.resize(120, 80);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    paints = 0;
    QSignalSpy skipped(&window, &KisCanvasSurfaceWindow::frameSkipped);
    window.requestFrame();
    QCOMPARE(skipped.count(), 1);
    QCOMPARE(paints, 0);

    // The update still belongs to the canvas: the next request draws it.
    canDraw = true;
    window.requestFrame();
    QCOMPARE(paints, 1);
}

void KisCanvasSurfaceWindowContractTest::drawsOneFrameForUpdatesPendingInOneTurn()
{
    KisCanvasSurfaceWindow window;
    window.setImmediateDrawForTest(true);
    window.setFrameHooksForTest([] { return true; }, [] {});
    window.setFrameWorkCallback([] { return true; });

    int paints = 0;
    window.setPaintCallback([&] { paints++; });

    window.resize(120, 80);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QCoreApplication::processEvents();

    paints = 0;
    QSignalSpy swapped(&window, &KisCanvasSurfaceWindow::frameSwapped);

    // Two requests in one event-loop turn join one frame, and that frame is
    // drawn in the same turn instead of in a later compositor callback.
    window.requestFrame();
    window.requestFrame();
    QCOMPARE(paints, 0);
    QCoreApplication::processEvents();

    QCOMPARE(paints, 1);
    QCOMPARE(swapped.count(), 1);
}

void KisCanvasSurfaceWindowContractTest::doesNotDrawWithoutPendingWork()
{
    KisCanvasSurfaceWindow window;
    window.setImmediateDrawForTest(true);
    window.setFrameHooksForTest([] { return true; }, [] {});
    window.setFrameWorkCallback([] { return false; });

    int paints = 0;
    window.setPaintCallback([&] { paints++; });

    window.resize(120, 80);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QCoreApplication::processEvents();

    // A framework update request alone no longer drives a frame: only a
    // canvas update that leaves work for the frame does.
    paints = 0;
    QSignalSpy swapped(&window, &KisCanvasSurfaceWindow::frameSwapped);
    QEvent updateRequest(QEvent::UpdateRequest);
    QCoreApplication::sendEvent(&window, &updateRequest);
    window.requestFrame();
    QCoreApplication::processEvents();

    QCOMPARE(paints, 0);
    QCOMPARE(swapped.count(), 0);
}

void KisCanvasSurfaceWindowContractTest::drawsImmediatelyOnWaylandOnly()
{
    QVERIFY(KisCanvasSurfaceWindow::platformDrawsImmediately(QStringLiteral("wayland")));
    // Android draws through the frame pacer, like Windows.
    QVERIFY(!KisCanvasSurfaceWindow::platformDrawsImmediately(QStringLiteral("android")));
    QVERIFY(!KisCanvasSurfaceWindow::platformDrawsImmediately(QStringLiteral("xcb")));
    QVERIFY(!KisCanvasSurfaceWindow::platformDrawsImmediately(QStringLiteral("windows")));
}

void KisCanvasSurfaceWindowContractTest::keepsSwapIntervalZeroForImmediateDraw()
{
    KisCanvasSurfaceWindow window;
    window.setImmediateDrawForTest(true);

    QVERIFY(window.drawsImmediately());
    QCOMPARE(window.format().swapInterval(), 0);
}

void KisCanvasSurfaceWindowContractTest::pacesTheAndroidChildSurfaceWithSwapIntervalZero()
{
    // Android hands the frame timing to the pacer and keeps swap interval 0,
    // so the surface does not wait for a vblank inside swapBuffers on the GUI
    // thread. The canvas reads drawsImmediately() to decide that it has a
    // pacer, and the pacer's issue, latch judgement and GPU budget only run
    // on a paced canvas.
    QVERIFY(!KisCanvasSurfaceWindow::platformDrawsImmediately(
        QStringLiteral("android")));
    QVERIFY(KisCanvasSurfaceWindow::platformKeepsSwapIntervalZero(
        QStringLiteral("android")));

    QVERIFY(KisCanvasSurfaceWindow::platformDrawsImmediately(
        QStringLiteral("wayland")));
    QVERIFY(KisCanvasSurfaceWindow::platformKeepsSwapIntervalZero(
        QStringLiteral("wayland")));

    QVERIFY(!KisCanvasSurfaceWindow::platformKeepsSwapIntervalZero(
        QStringLiteral("xcb")));
    QVERIFY(!KisCanvasSurfaceWindow::platformKeepsSwapIntervalZero(
        QStringLiteral("windows")));
}

void KisCanvasSurfaceWindowContractTest::drawsRequestDuringImmediatePaintAfterIt()
{
    KisCanvasSurfaceWindow window;
    window.setImmediateDrawForTest(true);
    window.setFrameHooksForTest([] { return true; }, [] {});
    window.setFrameWorkCallback([] { return true; });

    QList<int> frames;
    int paints = 0;
    bool paintedDuringPaint = false;
    window.setPaintCallback([&] {
        frames.append(++paints);
        if (paints == 1) {
            window.requestFrame();
            paintedDuringPaint = paints != 1;
        }
    });

    window.resize(120, 80);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QCoreApplication::processEvents();

    paints = 0;
    frames.clear();
    QSignalSpy swapped(&window, &KisCanvasSurfaceWindow::frameSwapped);

    window.requestFrame();
    QCOMPARE(paints, 0);
    QTRY_COMPARE(paints, 2);

    QVERIFY(!paintedDuringPaint);
    QCOMPARE(swapped.count(), 2);
    QCOMPARE(frames, (QList<int>{1, 2}));
}

void KisCanvasSurfaceWindowContractTest::doesNotDeferABusyCanvasForImmediateDraw()
{
    QVERIFY(!KisCanvas2::defersCanvasUpdateForBusyWidget(true, true));
    QVERIFY(!KisCanvas2::defersCanvasUpdateForBusyWidget(true, false));
    QVERIFY(KisCanvas2::defersCanvasUpdateForBusyWidget(false, true));
    QVERIFY(!KisCanvas2::defersCanvasUpdateForBusyWidget(false, false));
}

int main(int argc, char *argv[])
{
    // The test needs no OpenGL, and the offscreen platform has no GL
    // implementation to create a context for.
    qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
    QApplication app(argc, argv);

    KisCanvasSurfaceWindowContractTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "KisCanvasSurfaceWindowContractTest.moc"
