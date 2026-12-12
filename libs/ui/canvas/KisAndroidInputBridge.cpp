/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "canvas/KisAndroidInputBridge.h"

#include <QtGlobal>

#ifdef Q_OS_ANDROID

#include <KisLatencyProbe.h>

#include <QApplication>
#include <QCoreApplication>
#include <QHash>
#include <QInputDevice>
#include <QJniObject>
#include <QList>
#include <QMetaObject>
#include <QPointingDevice>
#include <QPointer>
#include <QTabletEvent>
#include <QWidget>
#include <private/qjnihelpers_p.h>

#include <jni.h>

namespace
{
constexpr jint ActionHoverEnter = 9;
constexpr jint ActionHoverExit = 10;
constexpr jint ActionHoverMove = 7;

const QPointingDevice *pointingDeviceById(jint deviceId, QPointingDevice::PointerType pointerType)
{
    // Reuse Qt's own QPointingDevice for this Android input device. The ink
    // path hands the Android device id to QTabletEvent as its unique id, so a
    // hover sent with the same device produces the same KoInputDevice as the
    // ink press. Otherwise every hover switches the tool to a second device
    // and the next press becomes a first press, which Krita ends after one
    // dab.
    qint64 uniqueId = deviceId;
    const QList<const QInputDevice *> devices = QInputDevice::devices();
    for (const QInputDevice *input : devices) {
        const QPointingDevice *device = qobject_cast<const QPointingDevice *>(input);
        if (!device) continue;
        if (device->type() != QInputDevice::DeviceType::Stylus) {
            continue;
        }
        // Qt's fallback devices all report system id 2, so only the unique id
        // identifies the Android device.
        if (device->uniqueId().numericId() != deviceId) {
            continue;
        }
        if (device->pointerType() == pointerType) return device;
        if (device->uniqueId().isValid()) {
            uniqueId = device->uniqueId().numericId();
        }
    }

    // Qt has not registered a device with the pointer type that the Android
    // tablet path uses yet (a hover can arrive before the first ink event).
    // Keep one fallback per device id and pointer type with the Android device
    // id as the unique id, so it is equal to the device Qt registers later.
    static QHash<qint64, QPointingDevice *> fallbacks;
    const qint64 key = (qint64(deviceId) << 8) | qint64(pointerType);
    QPointingDevice *&device = fallbacks[key];
    if (!device) {
        device = new QPointingDevice(
            QStringLiteral("Android stylus hover"),
            deviceId,
            QInputDevice::DeviceType::Stylus,
            pointerType,
            QPointingDevice::Capability::Position | QPointingDevice::Capability::Pressure,
            1, 0, QString(),
            QPointingDeviceUniqueId::fromNumericId(uniqueId));
    }
    return device;
}

class Bridge : public QtAndroidPrivate::GenericMotionEventListener
{
public:
    void addCanvas(QWidget *canvas)
    {
        if (!canvas) return;
        for (int index = m_canvases.size() - 1; index >= 0; --index) {
            if (m_canvases.at(index).isNull()) {
                m_canvases.removeAt(index);
                continue;
            }
            if (m_canvases.at(index).data() == canvas) return;
        }
        m_canvases.append(QPointer<QWidget>(canvas));
    }

    bool handleGenericMotionEvent(jobject event) override
    {
        const QJniObject motion(event);
        const jint action = motion.callMethod<jint>("getActionMasked", "()I");
        const bool exiting = action == ActionHoverExit;
        if (action != ActionHoverMove && action != ActionHoverEnter && !exiting) return false;

        // The uinput stylus reports tool type MOUSE with an empty source on
        // its generic motion events, while its InputDevice carries
        // SOURCE_STYLUS. Detail::isStylusHover accepts that combination only
        // when the device is a stylus by those source bits, so a real mouse
        // never reaches this path. A real pen reports tool type STYLUS or
        // ERASER, or a stylus source, and is accepted directly.
        const jint toolType = motion.callMethod<jint>("getToolType", "(I)I", 0);
        const jint source = motion.callMethod<jint>("getSource", "()I");
        const jint deviceId = motion.callMethod<jint>("getDeviceId", "()I");
        const QJniObject device = QJniObject::callStaticObjectMethod(
            "android/view/InputDevice", "getDevice",
            "(I)Landroid/view/InputDevice;", deviceId);
        const jint deviceSources = device.isValid()
            ? device.callMethod<jint>("getSources", "()I") : 0;

        if (!KisAndroidInputBridge::Detail::isStylusHover(
                toolType, source, deviceSources)) {
            return false;
        }

        const jfloat x = motion.callMethod<jfloat>("getX", "()F");
        const jfloat y = motion.callMethod<jfloat>("getY", "()F");
        const jlong eventTimeNanos = motion.callMethod<jlong>("getEventTimeNanos", "()J");
        if (eventTimeNanos <= 0) return false;

        // Android reports MotionEvent.TOOL_TYPE_STYLUS = 2 and
        // TOOL_TYPE_ERASER = 4. Qt's Java layer maps them to the legacy
        // QTabletEvent pointer values 1 and 3 before the C++ plugin casts the
        // int to QPointingDevice::PointerType, so the ink device is
        // PointerType(1) and not Qt 6's PointerType::Pen (4). Use the value
        // that arrives from the ink path; a hover with a different pointer
        // type is a different KoInputDevice and switches the tool before the
        // press.
        // TODO(perf): The Android plugin should name Qt 6 pointer types.
        // While it passes the legacy values, this bridge must use the same
        // values to keep one device. Revisit when the pinned Qt maps
        // MotionEvent.TOOL_TYPE_STYLUS to QPointingDevice::PointerType::Pen.
        const QPointingDevice::PointerType pointerType =
            static_cast<QPointingDevice::PointerType>(
                KisAndroidInputBridge::Detail::pointerTypeForTool(toolType));

        if (exiting) {
            // Proximity out goes to the canvas that received the last hover.
            // Without a canvas there is nothing to leave, so let Qt handle
            // the event.
            QWidget *canvas = m_lastCanvas.data();
            if (!canvas) return false;
            m_lastCanvas = nullptr;
            deliver(canvas, x, y, eventTimeNanos, deviceId, pointerType,
                    QEvent::TabletLeaveProximity);
            return true;
        }

        QWidget *canvas = canvasAt(x, y);
        if (!canvas) {
            // No canvas is under the pointer in the active window. Return
            // false so Qt's own path handles the event: a real pen hover
            // becomes the 5 px mouseMove fallback, and a hover outside the
            // canvas is not swallowed.
            return false;
        }
        m_lastCanvas = canvas;

        // The mark's own time is the app delivery time; extra is the kernel
        // event time (MotionEvent.getEventTimeNanos, CLOCK_MONOTONIC).
        if (KisLatencyProbe::enabled()) {
            KisLatencyProbe::mark("android_hover_input", x, y, eventTimeNanos);
        }

        deliver(canvas, x, y, eventTimeNanos, deviceId, pointerType,
                QEvent::TabletMove);
        return true;
    }

    static Bridge &instance()
    {
        static Bridge bridge;
        return bridge;
    }

private:
    /// Route to the canvas under the pointer in the active window. The list
    /// is walked newest first so the active view wins when two canvases
    /// overlap.
    QWidget *canvasAt(qreal x, qreal y) const
    {
        const QWidget *activeWindow = QApplication::activeWindow();
        for (int index = m_canvases.size() - 1; index >= 0; --index) {
            QWidget *canvas = m_canvases.at(index).data();
            if (!canvas || !canvas->isVisible()) continue;
            QWidget *window = canvas->window();
            if (activeWindow ? window != activeWindow
                             : !window->isActiveWindow()) {
                continue;
            }
            const qreal ratio = canvas->devicePixelRatioF();
            if (ratio <= 0) continue;
            const QPoint global = QPointF(x / ratio, y / ratio).toPoint();
            if (canvas->rect().contains(canvas->mapFromGlobal(global))) {
                return canvas;
            }
        }
        return nullptr;
    }

    void deliver(QWidget *canvas, qreal x, qreal y, qint64 eventTimeNanos,
                 jint deviceId, QPointingDevice::PointerType pointerType,
                 QEvent::Type type)
    {
        // The event coordinates are physical pixels of the Android view;
        // Qt's widget geometry is in device-independent pixels.
        const ulong timestampMs = ulong(eventTimeNanos / 1000000);
        QPointer<QWidget> target(canvas);
        QMetaObject::invokeMethod(qApp, [target, x, y, timestampMs, deviceId,
                                         pointerType, type] {
            QWidget *canvas = target.data();
            if (!canvas) return;

            const QPointingDevice *device = pointingDeviceById(deviceId, pointerType);
            if (KisLatencyProbe::enabled() && device && type == QEvent::TabletMove) {
                KisLatencyProbe::mark("android_hover_device", deviceId,
                                      device->uniqueId().numericId(),
                                      int(device->pointerType()));
            }
            const qreal ratio = canvas->devicePixelRatioF();
            const QPointF global(x / ratio, y / ratio);
            const QPointF local = canvas->mapFromGlobal(global.toPoint());
            // A QTabletEvent, not a mouse event: the input manager suppresses
            // mouse events while a stylus is in proximity, and the brush
            // outline path is the tablet hover path.
            auto *hover = new QTabletEvent(type, device, local, global,
                                           0.0, 0.0, 0.0, 0.0, 0.0, 0.0, Qt::NoModifier,
                                           Qt::NoButton, Qt::NoButton);
            hover->setTimestamp(timestampMs);
            QCoreApplication::sendEvent(canvas, hover);
            delete hover;
        }, Qt::QueuedConnection);
    }

    QList<QPointer<QWidget>> m_canvases;
    QPointer<QWidget> m_lastCanvas;
};
} // namespace

namespace KisAndroidInputBridge
{
void install(QWidget *canvasWidget)
{
    if (!canvasWidget) return;

    Bridge &bridge = Bridge::instance();
    bridge.addCanvas(canvasWidget);
    if (KisLatencyProbe::enabled()) {
        KisLatencyProbe::mark("android_bridge_installed", 0, 0, 1);
        KisLatencyProbe::installAndroidInputProbe();
    }

    static bool registered = false;
    if (!registered) {
        QtAndroidPrivate::registerGenericMotionEventListener(&bridge);
        registered = true;
    }
}
} // namespace KisAndroidInputBridge

#endif // Q_OS_ANDROID
