/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "canvas/KisAndroidInputBridge.h"

#include <QtGlobal>

#ifdef Q_OS_ANDROID

#include <KisLatencyProbe.h>

#include <QCoreApplication>
#include <QHash>
#include <QInputDevice>
#include <QJniObject>
#include <QMetaObject>
#include <QPointingDevice>
#include <QPointer>
#include <QTabletEvent>
#include <QWidget>
#include <private/qjnihelpers_p.h>

#include <jni.h>

namespace
{
// android.view.MotionEvent constants.
constexpr jint ActionHoverEnter = 9;
constexpr jint ActionHoverMove = 7;
constexpr jint ToolTypeMouse = 3;
constexpr jint ToolTypeStylus = 2;
constexpr jint ToolTypeEraser = 4;
constexpr jint SourceStylus = 0x00004002;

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
        if (device->systemId() != deviceId
            && device->uniqueId().numericId() != deviceId) {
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
    void setCanvas(QWidget *canvas) { m_canvas = canvas; }

    bool handleGenericMotionEvent(jobject event) override
    {
        const QJniObject motion(event);
        const jint action = motion.callMethod<jint>("getActionMasked", "()I");
        if (action != ActionHoverMove && action != ActionHoverEnter) return false;

        // The uinput stylus reports tool type MOUSE with an empty source on
        // its generic motion events, while its InputDevice carries
        // SOURCE_STYLUS. Accept that combination only when the device is a
        // stylus by those source bits, so a real mouse never reaches this
        // path. A real pen reports tool type STYLUS or ERASER, or a stylus
        // source, and is accepted directly.
        const jint toolType = motion.callMethod<jint>("getToolType", "(I)I", 0);
        const jint source = motion.callMethod<jint>("getSource", "()I");
        const jint deviceId = motion.callMethod<jint>("getDeviceId", "()I");
        const QJniObject device = QJniObject::callStaticObjectMethod(
            "android/view/InputDevice", "getDevice",
            "(I)Landroid/view/InputDevice;", deviceId);
        const jint deviceSources = device.isValid()
            ? device.callMethod<jint>("getSources", "()I") : 0;

        const bool stylusTool = toolType == ToolTypeStylus || toolType == ToolTypeEraser;
        const bool stylusSource = (source & SourceStylus) == SourceStylus
            || (deviceSources & SourceStylus) == SourceStylus;
        const bool syntheticStylus = toolType == ToolTypeMouse && source == 0
            && (deviceSources & SourceStylus) == SourceStylus;
        if (!stylusTool && !stylusSource && !syntheticStylus) return false;

        const jfloat x = motion.callMethod<jfloat>("getX", "()F");
        const jfloat y = motion.callMethod<jfloat>("getY", "()F");
        const jlong eventTimeNanos = motion.callMethod<jlong>("getEventTimeNanos", "()J");
        if (eventTimeNanos <= 0) return false;

        // Android Qt's tablet path passes the raw MotionEvent tool type (1 for
        // a stylus, 3 for an eraser) as QPointingDevice::PointerType, so the
        // ink device is PointerType(1) and not PointerType::Pen. Use the same
        // values here; a hover with a different pointer type is a different
        // KoInputDevice and switches the tool before the press.
        // TODO(perf): The Android plugin should map the tool type to the
        // pointer enum. While it passes the raw value, this bridge must use
        // the same value to keep one device. Revisit when the pinned Qt maps
        // MotionEvent.TOOL_TYPE_STYLUS to QPointingDevice::PointerType::Pen.
        const QPointingDevice::PointerType pointerType =
            static_cast<QPointingDevice::PointerType>(
                toolType == ToolTypeEraser ? 3 : 1);

        // The mark's own time is the app delivery time; extra is the kernel
        // event time (MotionEvent.getEventTimeNanos, CLOCK_MONOTONIC).
        if (KisLatencyProbe::enabled()) {
            KisLatencyProbe::mark("android_hover_input", x, y, eventTimeNanos);
        }

        const ulong timestampMs = ulong(eventTimeNanos / 1000000);
        QMetaObject::invokeMethod(qApp, [x, y, timestampMs, deviceId, pointerType] {
            QWidget *canvas = instance().m_canvas;
            if (!canvas) return;

            const QPointingDevice *device = pointingDeviceById(deviceId, pointerType);
            if (KisLatencyProbe::enabled() && device) {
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
            auto *hover = new QTabletEvent(QEvent::TabletMove, device, local, global,
                                           0.0, 0.0, 0.0, 0.0, 0.0, 0.0, Qt::NoModifier,
                                           Qt::NoButton, Qt::NoButton);
            hover->setTimestamp(timestampMs);
            QCoreApplication::sendEvent(canvas, hover);
            delete hover;
        }, Qt::QueuedConnection);

        // Consume the hover so neither Qt's 5 px mouseMove path nor another
        // listener delivers the same hover to the canvas.
        return true;
    }

    static Bridge &instance()
    {
        static Bridge bridge;
        return bridge;
    }

    QPointer<QWidget> m_canvas;
};
} // namespace

namespace KisAndroidInputBridge
{
void install(QWidget *canvasWidget)
{
    if (!canvasWidget) return;

    Bridge &bridge = Bridge::instance();
    bridge.setCanvas(canvasWidget);
    if (KisLatencyProbe::enabled()) {
        KisLatencyProbe::mark("android_bridge_installed", 0, 0, 1);
    }

    static bool registered = false;
    if (!registered) {
        QtAndroidPrivate::registerGenericMotionEventListener(&bridge);
        registered = true;
    }
}
} // namespace KisAndroidInputBridge

#endif // Q_OS_ANDROID
