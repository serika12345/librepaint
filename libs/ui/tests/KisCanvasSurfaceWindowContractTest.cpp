/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QMenu>
#include <QApplication>
#include <QEnterEvent>
#include <QEvent>
#include <QExposeEvent>
#include <QFile>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPointingDevice>
#include <QResizeEvent>
#include <QSignalSpy>
#include <QSurfaceFormat>
#include <QTabletEvent>
#include <QTest>
#include <QTouchEvent>
#include <QWheelEvent>
#include <QWidget>

#include "opengl/KisCanvasSurfaceWindow.h"

#include "canvas/kis_canvas2.h"

#include <KoPointerEvent.h>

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

/**
 * Records how KoPointerEvent::spontaneous() reports each pointer event the
 * canvas widget receives. The window has delivered the event to the widget.
 */
class SpontaneousRecorder : public QObject
{
public:
    void reset()
    {
        types.clear();
        flags.clear();
    }

    bool eventFilter(QObject *watched, QEvent *event) override
    {
        Q_UNUSED(watched);
        if (!isPointerType(event->type())) {
            return false;
        }

        KoPointerEvent pointerEvent = pointerEventFor(event);
        types.append(event->type());
        flags.append(pointerEvent.spontaneous());
        return false;
    }

    static bool isPointerType(QEvent::Type type)
    {
        switch (type) {
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseButtonDblClick:
        case QEvent::MouseMove:
        case QEvent::TabletPress:
        case QEvent::TabletMove:
        case QEvent::TabletRelease:
            return true;
        default:
            return false;
        }
    }

    static KoPointerEvent pointerEventFor(QEvent *event)
    {
        switch (event->type()) {
        case QEvent::TabletPress:
        case QEvent::TabletMove:
        case QEvent::TabletRelease: {
            QTabletEvent *tabletEvent = static_cast<QTabletEvent *>(event);
            return KoPointerEvent(tabletEvent, tabletEvent->position());
        }
        default: {
            QMouseEvent *mouseEvent = static_cast<QMouseEvent *>(event);
            return KoPointerEvent(mouseEvent, mouseEvent->position());
        }
        }
    }

    QList<QEvent::Type> types;
    QList<bool> flags;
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
    void keepsForwardedOSInputSpontaneous();
    void keepsForwardedSyntheticInputNonSpontaneous();
    void aPressClosesAnOpenPopup();
    void doesNotForwardExposeAndResize();
    void queuesOneExtraFrameForARequestDuringPaint();
    void reportsAFrameThatTheTargetDidNotTake();
    void drawsOneFrameForUpdatesPendingInOneTurn();
    void doesNotDrawWithoutPendingWork();
    void drawsImmediatelyOnWaylandOnly();
    void keepsSwapIntervalZeroForImmediateDraw();
    void pacesTheAndroidChildSurfaceWithSwapIntervalZero();
    void appliesCanvasSwapIntervalFromEnvironment();
    void drawsRequestDuringImmediatePaintAfterIt();
    void doesNotDeferABusyCanvasForImmediateDraw();
    void retriesAFailedFrameOnce();
    void stopsAfterAFailedRetry();
    void doesNotRetryWhileNotExposed();
    void keepsThePendingUpdateForAFailedFrame();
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

void KisCanvasSurfaceWindowContractTest::aPressClosesAnOpenPopup()
{
    QWidget target;
    EventRecorder recorder;
    target.installEventFilter(&recorder);

    KisCanvasSurfaceWindow window;
    window.setInputTarget(&target);

    QMenu menu;
    menu.addAction(QStringLiteral("action"));
    menu.popup(QPoint());
    QCOMPARE(QApplication::activePopupWidget(), &menu);

    recorder.reset();
    for (QEvent::Type type : {QEvent::MouseButtonPress, QEvent::MouseMove, QEvent::MouseButtonRelease}) {
        QMouseEvent event = mouseEvent(type);
        QCoreApplication::sendEvent(&window, &event);
    }
    QVERIFY(!menu.isVisible());
    QVERIFY(recorder.types.isEmpty());

    QMouseEvent press = mouseEvent(QEvent::MouseButtonPress);
    QCoreApplication::sendEvent(&window, &press);
    QCOMPARE(recorder.types.size(), 1);

    // The mouse events that Qt makes from a touch do not end its sequence.
    const QPointingDevice device(QStringLiteral("test finger"), 1,
                                 QInputDevice::DeviceType::TouchScreen,
                                 QPointingDevice::PointerType::Finger,
                                 QInputDevice::Capability::Position, 1, 1);
    menu.popup(QPoint());
    recorder.reset();
    QTouchEvent begin(QEvent::TouchBegin, &device);
    QCoreApplication::sendEvent(&window, &begin);
    QCoreApplication::sendEvent(&window, &press);
    QTouchEvent end(QEvent::TouchEnd, &device);
    QCoreApplication::sendEvent(&window, &end);
    QVERIFY(!menu.isVisible());
    QVERIFY(recorder.types.isEmpty());
}

void KisCanvasSurfaceWindowContractTest::keepsForwardedOSInputSpontaneous()
{
    QWidget target;
    SpontaneousRecorder recorder;
    target.installEventFilter(&recorder);

    KisCanvasSurfaceWindow window;
    window.setInputTarget(&target);
    window.resize(120, 80);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    // QTest sends these events through the window system interface, so the
    // window receives them in the spontaneous state the operating system
    // delivers. The canvas then wraps each forwarded event in a
    // KoPointerEvent, as the tools do.
    QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, QPoint(10, 12));
    QTest::mouseMove(&window, QPoint(20, 18));
    QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, QPoint(30, 26));

    // The platform may also move the pointer into the window, so only the
    // press, a move and the release are required.
    QVERIFY2(recorder.types.contains(QEvent::MouseButtonPress),
             "the press did not reach the canvas");
    QVERIFY2(recorder.types.contains(QEvent::MouseMove),
             "the move did not reach the canvas");
    QVERIFY2(recorder.types.contains(QEvent::MouseButtonRelease),
             "the release did not reach the canvas");
    QCOMPARE(recorder.types.last(), QEvent::MouseButtonRelease);
    for (bool spontaneous : recorder.flags) {
        QVERIFY2(spontaneous, "the canvas saw a forwarded OS input as synthesized");
    }
}

void KisCanvasSurfaceWindowContractTest::keepsForwardedSyntheticInputNonSpontaneous()
{
    QWidget target;
    SpontaneousRecorder recorder;
    target.installEventFilter(&recorder);

    KisCanvasSurfaceWindow window;
    window.setInputTarget(&target);

    // An event that no operating system delivered stays synthesized after
    // the transfer, so the tools still cancel a stroke for it.
    QMouseEvent release = mouseEvent(QEvent::MouseButtonRelease);
    QVERIFY(!release.spontaneous());
    QCoreApplication::sendEvent(&window, &release);

    QCOMPARE(recorder.types, (QList<QEvent::Type>{QEvent::MouseButtonRelease}));
    QCOMPARE(recorder.flags, (QList<bool>{false}));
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
    // The offscreen platform never draws immediately, so the window takes the
    // platform name that Wayland reports. The production constructor turns it
    // into the immediate draw and applies the format along that path.
    KisCanvasSurfaceWindow waylandWindow(QStringLiteral("wayland"));
    QVERIFY(waylandWindow.drawsImmediately());
    QCOMPARE(waylandWindow.format().swapInterval(), 0);

    KisCanvasSurfaceWindow xcbWindow(QStringLiteral("xcb"));
    QVERIFY(!xcbWindow.drawsImmediately());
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

void KisCanvasSurfaceWindowContractTest::appliesCanvasSwapIntervalFromEnvironment()
{
    // The switch is for the Windows child window, whose default interval is
    // 1. It applies to a window that does not draw immediately, so the xcb
    // name stands in for Windows on the offscreen platform.
    qputenv("LIBREPAINT_CANVAS_SWAP_INTERVAL", "0");
    KisCanvasSurfaceWindow zeroWindow(QStringLiteral("xcb"));
    QVERIFY(!zeroWindow.drawsImmediately());
    QCOMPARE(zeroWindow.format().swapInterval(), 0);
    qunsetenv("LIBREPAINT_CANVAS_SWAP_INTERVAL");

    KisCanvasSurfaceWindow defaultWindow(QStringLiteral("xcb"));
    QCOMPARE(defaultWindow.format().swapInterval(),
             QSurfaceFormat::defaultFormat().swapInterval());
}

void KisCanvasSurfaceWindowContractTest::drawsRequestDuringImmediatePaintAfterIt()
{
    KisCanvasSurfaceWindow window;
    window.setImmediateDrawForTest(true);
    window.setFrameHooksForTest([] { return true; }, [] {});
    window.setFrameWorkCallback([] { return true; });

    QList<int> frames;
    int paints = 0;
    int paintDepth = 0;
    bool drewInsidePaint = false;
    window.setPaintCallback([&] {
        paintDepth++;
        if (paintDepth > 1) {
            drewInsidePaint = true;
        }
        frames.append(++paints);
        if (paints == 1) {
            window.requestFrame();
        }
        paintDepth--;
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

    // The request made during the first paint drew once, after that paint
    // returned, instead of re-entering it.
    QVERIFY2(!drewInsidePaint, "the request during paint drew inside that paint");
    QCOMPARE(swapped.count(), 2);
    QCOMPARE(frames, (QList<int>{1, 2}));
}

void KisCanvasSurfaceWindowContractTest::doesNotDeferABusyCanvasForImmediateDraw()
{
    QVERIFY(!KisCanvas2::defersCanvasUpdateForBusyWidget(true, true));
    QVERIFY(!KisCanvas2::defersCanvasUpdateForBusyWidget(true, false));
    QVERIFY(KisCanvas2::defersCanvasUpdateForBusyWidget(false, true));
    QVERIFY(!KisCanvas2::defersCanvasUpdateForBusyWidget(false, false));

    // The decision is only as good as the argument at its call site. Building
    // a KisCanvas2 needs a full view, so inspect the dispatch function and pin
    // that it passes the canvas's own immediate-draw flag.
    QFile source(QStringLiteral(LIBREPAINT_SOURCE_DIR "/libs/ui/canvas/kis_canvas2.cpp"));
    QVERIFY2(source.open(QIODevice::ReadOnly | QIODevice::Text),
             qPrintable(source.fileName()));
    const QString text = QString::fromUtf8(source.readAll());
    const int start = text.indexOf(QStringLiteral("void KisCanvas2::slotDoCanvasUpdate()"));
    QVERIFY2(start >= 0, "slotDoCanvasUpdate() is missing");
    const int end = text.indexOf(QStringLiteral("\nvoid KisCanvas2::"), start + 1);
    const QString body = text.mid(start, end < 0 ? -1 : end - start);
    QVERIFY2(body.contains(QStringLiteral(
                 "defersCanvasUpdateForBusyWidget(m_d->canvasDrawsImmediately")),
             "slotDoCanvasUpdate() does not pass canvasDrawsImmediately");
}

void KisCanvasSurfaceWindowContractTest::retriesAFailedFrameOnce()
{
    KisCanvasSurfaceWindow window;
    window.setImmediateDrawForTest(true);

    int beginCalls = 0;
    bool failBegin = false;
    window.setFrameHooksForTest([&] { ++beginCalls; return !failBegin; }, [] {});
    window.setFrameWorkCallback([] { return true; });

    int paints = 0;
    window.setPaintCallback([&] { paints++; });

    window.resize(120, 80);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QCoreApplication::processEvents();

    beginCalls = 0;
    paints = 0;
    QSignalSpy skipped(&window, &KisCanvasSurfaceWindow::frameSkipped);

    // The first frame fails and asks for one redraw in the next event-loop
    // turn. That redraw then draws the update that is still pending.
    failBegin = true;
    QMetaObject::Connection succeedOnSkip =
        connect(&window, &KisCanvasSurfaceWindow::frameSkipped,
                [&] { failBegin = false; });
    window.requestFrame();
    QTRY_COMPARE(paints, 1);
    disconnect(succeedOnSkip);

    QCOMPARE(beginCalls, 2);
    QCOMPARE(skipped.count(), 1);
}

void KisCanvasSurfaceWindowContractTest::stopsAfterAFailedRetry()
{
    KisCanvasSurfaceWindow window;
    window.setImmediateDrawForTest(true);

    int beginCalls = 0;
    bool failBegin = false;
    window.setFrameHooksForTest([&] { ++beginCalls; return !failBegin; }, [] {});
    window.setFrameWorkCallback([] { return true; });

    int paints = 0;
    window.setPaintCallback([&] { paints++; });

    window.resize(120, 80);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QCoreApplication::processEvents();

    beginCalls = 0;
    paints = 0;
    QSignalSpy skipped(&window, &KisCanvasSurfaceWindow::frameSkipped);

    // The retry fails too. A persistent failure must not schedule another
    // retry, or the surface would spin.
    failBegin = true;
    window.requestFrame();
    QTRY_COMPARE(skipped.count(), 2);
    QCOMPARE(beginCalls, 2);
    QCOMPARE(paints, 0);

    QTest::qWait(20);
    QCOMPARE(beginCalls, 2);
    QCOMPARE(skipped.count(), 2);
}

void KisCanvasSurfaceWindowContractTest::doesNotRetryWhileNotExposed()
{
    KisCanvasSurfaceWindow window;
    window.setImmediateDrawForTest(true);

    int beginCalls = 0;
    bool failBegin = false;
    bool hideInBegin = false;
    window.setFrameHooksForTest([&] {
        ++beginCalls;
        if (hideInBegin) {
            // A compositor can withdraw the surface while the frame is being
            // prepared. Process the lost exposure before the failure returns,
            // so requestImmediateRetry() sees the hidden surface.
            window.hide();
            QCoreApplication::processEvents();
        }
        return !failBegin;
    }, [] {});
    window.setFrameWorkCallback([] { return true; });

    window.resize(120, 80);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QCoreApplication::processEvents();

    beginCalls = 0;
    bool retryWasQueued = true;
    bool checked = false;

    failBegin = true;
    hideInBegin = true;

    // Runs after requestImmediateRetry() decided whether to queue the retry.
    connect(&window, &KisCanvasSurfaceWindow::frameSkipped,
            &window, [&] {
                retryWasQueued = window.retryScheduledForTest();
                checked = true;
            }, Qt::QueuedConnection);

    window.requestFrame();
    QTRY_VERIFY(checked);
    QVERIFY2(!retryWasQueued, "a hidden surface queued a retry");
    QCOMPARE(beginCalls, 1);
}

void KisCanvasSurfaceWindowContractTest::keepsThePendingUpdateForAFailedFrame()
{
    KisCanvasSurfaceWindow window;
    window.setImmediateDrawForTest(true);

    bool failBegin = false;
    window.setFrameHooksForTest([&] { return !failBegin; }, [] {});

    bool updatePending = false;
    int paints = 0;
    // The canvas consumes its pending update inside the paint, as
    // KisOpenGLChildWindowCanvas::paintFrame() does with takeUpdateRect().
    window.setPaintCallback([&] {
        paints++;
        updatePending = false;
    });
    window.setFrameWorkCallback([&] { return updatePending; });

    window.resize(120, 80);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QCoreApplication::processEvents();

    paints = 0;
    updatePending = true;
    failBegin = true;
    QSignalSpy skipped(&window, &KisCanvasSurfaceWindow::frameSkipped);
    QSignalSpy swapped(&window, &KisCanvasSurfaceWindow::frameSwapped);

    // A frame that fails before the paint leaves the update pending, so the
    // one retry still has work to draw. KisCanvas2 connects frameSkipped only
    // while a pacer exists, so on Wayland that handler is absent; the pending
    // update must survive the failure without it.
    QMetaObject::Connection succeedOnSkip =
        connect(&window, &KisCanvasSurfaceWindow::frameSkipped,
                [&] { failBegin = false; });
    window.requestFrame();
    QTRY_COMPARE(paints, 1);
    disconnect(succeedOnSkip);

    QVERIFY2(!updatePending, "the failed frame consumed the pending update");
    QCOMPARE(skipped.count(), 1);
    QCOMPARE(swapped.count(), 1);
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
