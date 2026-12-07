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

#include "../canvas/kis_canvas_updates_compressor.h"

namespace
{

class ProjectionUpdateInfo : public KisUpdateInfo
{
public:
    explicit ProjectionUpdateInfo(const QRect &dirtyRect)
        : m_dirtyRect(dirtyRect)
    {
    }

    QRect dirtyImageRect() const override { return m_dirtyRect; }
    int levelOfDetail() const override { return 0; }
    bool canBeCompressed() const override { return true; }

private:
    QRect m_dirtyRect;
};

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
    void coalescesTwoRequestsIntoOneDrawBeforeOneUpdateRequest();
    void skipsAnUpdateRequestWithoutPendingWork();
    void preparesTheProjectionForTheFrameBeforeDrawing();
    void drainsTheProjectionUpdateAtTheUpdateRequest();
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

void KisCanvasSurfaceWindowContractTest::coalescesTwoRequestsIntoOneDrawBeforeOneUpdateRequest()
{
    KisCanvasSurfaceWindow window;
    window.setCompositorFrameCallbacksForTest(true);
    window.setFrameHooksForTest([] { return true; }, [] {});

    // QWindow::requestUpdate() keeps one pending request until the frame
    // callback delivers the UpdateRequest; the fake does the same.
    bool updatePending = false;
    int updateDeliveries = 0;
    window.setRequestUpdateForTest([&] {
        if (updatePending) {
            return;
        }
        updatePending = true;
        updateDeliveries++;
    });

    int paints = 0;
    window.setPaintCallback([&] { paints++; });

    window.resize(120, 80);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    // The expose event asked for a frame through the fake requestUpdate().
    updateDeliveries = 0;
    updatePending = false;

    // Two updates arrive before the compositor's frame callback. The surface
    // must draw only when that callback delivers the UpdateRequest, and the
    // two requests must produce one delivery and one draw.
    window.requestFrame();
    window.requestFrame();
    QCOMPARE(updateDeliveries, 1);
    QCOMPARE(paints, 0);

    updatePending = false;
    QEvent updateRequest(QEvent::UpdateRequest);
    QCoreApplication::sendEvent(&window, &updateRequest);
    QCOMPARE(paints, 1);
}

void KisCanvasSurfaceWindowContractTest::skipsAnUpdateRequestWithoutPendingWork()
{
    KisCanvasSurfaceWindow window;
    window.setCompositorFrameCallbacksForTest(true);
    window.setFrameHooksForTest([] { return true; }, [] {});

    bool updatePending = false;
    int updateDeliveries = 0;
    window.setRequestUpdateForTest([&] {
        if (updatePending) {
            return;
        }
        updatePending = true;
        updateDeliveries++;
    });

    int paints = 0;
    window.setPaintCallback([&] { paints++; });
    window.setPrepareFrameCallback([] { return false; });

    window.resize(120, 80);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    updateDeliveries = 0;
    updatePending = false;
    paints = 0;
    QSignalSpy swapped(&window, &KisCanvasSurfaceWindow::frameSwapped);

    // A frame callback can arrive after the update it was requested for was
    // already drawn by the previous callback. Nothing is pending and no full
    // redraw is wanted, so the surface must neither draw nor ask again.
    QEvent updateRequest(QEvent::UpdateRequest);
    QCoreApplication::sendEvent(&window, &updateRequest);

    QCOMPARE(paints, 0);
    QCOMPARE(swapped.count(), 0);
    QCOMPARE(updateDeliveries, 0);
}

void KisCanvasSurfaceWindowContractTest::preparesTheProjectionForTheFrameBeforeDrawing()
{
    KisCanvasSurfaceWindow window;
    window.setCompositorFrameCallbacksForTest(true);
    window.setFrameHooksForTest([] { return true; }, [] {});
    window.setRequestUpdateForTest([] {});

    QStringList order;
    bool projectionDrained = false;
    bool paintSawProjection = false;
    window.setPrepareFrameCallback([&] {
        order << QStringLiteral("prepare");
        projectionDrained = true;
        return true;
    });
    window.setPaintCallback([&] {
        order << QStringLiteral("paint");
        paintSawProjection = projectionDrained;
    });

    window.resize(120, 80);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    order.clear();

    // A projection update that reached the queue before the frame callback is
    // taken at the start of the UpdateRequest handling, so the drawing of this
    // frame carries it.
    QEvent updateRequest(QEvent::UpdateRequest);
    QCoreApplication::sendEvent(&window, &updateRequest);

    QCOMPARE(order, QStringList({QStringLiteral("prepare"), QStringLiteral("paint")}));
    QVERIFY(paintSawProjection);
}

void KisCanvasSurfaceWindowContractTest::drainsTheProjectionUpdateAtTheUpdateRequest()
{
    // The projection updates wait in KisCanvasUpdatesCompressor until the
    // frame callback. The surface takes them at the start of the UpdateRequest
    // handling, so the frame that draws shows the newest update.
    KisCanvasUpdatesCompressor compressor;
    QRect drainedRect;
    QRect paintedRect;
    bool paintSawTheUpdate = false;

    KisCanvasSurfaceWindow window;
    window.setCompositorFrameCallbacksForTest(true);
    window.setFrameHooksForTest([] { return true; }, [] {});
    window.setRequestUpdateForTest([] {});
    window.setPrepareFrameCallback([&] {
        KisUpdateInfoList updates;
        compressor.takeUpdateInfo(updates);
        for (const KisUpdateInfoSP &info : updates) {
            drainedRect |= info->dirtyImageRect();
        }
        return !drainedRect.isEmpty();
    });
    window.setPaintCallback([&] {
        paintedRect = drainedRect;
        paintSawTheUpdate = !drainedRect.isEmpty();
        drainedRect = QRect();
    });

    window.resize(120, 80);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    drainedRect = QRect();
    paintedRect = QRect();
    const QRect update(8, 10, 24, 18);
    QVERIFY(compressor.putUpdateInfo(new ProjectionUpdateInfo(update)));

    // The update reached the projection path before the frame callback. One
    // UpdateRequest must draw it into that frame.
    QEvent updateRequest(QEvent::UpdateRequest);
    QCoreApplication::sendEvent(&window, &updateRequest);

    QVERIFY(paintSawTheUpdate);
    QCOMPARE(paintedRect, update);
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
