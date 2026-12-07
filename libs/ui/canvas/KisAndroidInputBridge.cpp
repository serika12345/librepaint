/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "canvas/KisAndroidInputBridge.h"

#include <QtGlobal>

#ifdef Q_OS_ANDROID

#include <KisLatencyProbe.h>

#include <QCoreApplication>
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
constexpr jint SourceStylus = 0x00004002;

const QPointingDevice *stylusDevice()
{
    static const QPointingDevice device(
        QStringLiteral("Android stylus hover"), 1,
        QInputDevice::DeviceType::Stylus, QPointingDevice::PointerType::Pen,
        QPointingDevice::Capability::Position | QPointingDevice::Capability::Pressure,
        1, 0);
    return &device;
}

class Bridge : public QtAndroidPrivate::GenericMotionEventListener
{
public:
    void setCanvas(QWidget *canvas) { m_canvas = canvas; }

    bool handleGenericMotionEvent(jobject event) override
    {
        if (!KisLatencyProbe::enabled()) return false;

        const QJniObject motion(event);
        const jint action = motion.callMethod<jint>("getActionMasked", "()I");
        if (action != ActionHoverMove && action != ActionHoverEnter) return false;

        // The generic motion event of a hovering stylus reports tool type
        // MOUSE and an empty source; the input device carries SOURCE_STYLUS.
        const jint deviceId = motion.callMethod<jint>("getDeviceId", "()I");
        const QJniObject device = QJniObject::callStaticObjectMethod(
            "android/view/InputDevice", "getDevice",
            "(I)Landroid/view/InputDevice;", deviceId);
        const jint deviceSources = device.isValid()
            ? device.callMethod<jint>("getSources", "()I") : 0;
        if ((deviceSources & SourceStylus) != SourceStylus) return false;

        const jfloat x = motion.callMethod<jfloat>("getX", "()F");
        const jfloat y = motion.callMethod<jfloat>("getY", "()F");
        const jlong eventTimeNanos = motion.callMethod<jlong>("getEventTimeNanos", "()J");
        if (eventTimeNanos <= 0) return false;

        // The mark's own time is the app delivery time; extra is the kernel
        // event time (MotionEvent.getEventTimeNanos, CLOCK_MONOTONIC).
        KisLatencyProbe::mark("android_hover_input", x, y, eventTimeNanos);

        const ulong timestampMs = ulong(eventTimeNanos / 1000000);
        QMetaObject::invokeMethod(qApp, [x, y, timestampMs] {
            QWidget *canvas = instance().m_canvas;
            if (!canvas) return;

            const qreal ratio = canvas->devicePixelRatioF();
            const QPointF global(x / ratio, y / ratio);
            const QPointF local = canvas->mapFromGlobal(global.toPoint());
            // A QTabletEvent, not a mouse event: the input manager suppresses
            // mouse events while a stylus is in proximity, and the brush
            // outline path is the tablet hover path.
            auto *hover = new QTabletEvent(QEvent::TabletMove, stylusDevice(), local, global,
                                           0.0, 0.0, 0.0, 0.0, 0.0, 0.0, Qt::NoModifier,
                                           Qt::NoButton, Qt::NoButton);
            hover->setTimestamp(timestampMs);
            QCoreApplication::sendEvent(canvas, hover);
            delete hover;
        }, Qt::QueuedConnection);

        // Consume the hover so the view does not also try to deliver it.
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
    if (!KisLatencyProbe::enabled()) return;
    if (!canvasWidget) return;

    Bridge &bridge = Bridge::instance();
    bridge.setCanvas(canvasWidget);
    KisLatencyProbe::mark("android_bridge_installed", 0, 0, 1);

    static bool registered = false;
    if (!registered) {
        QtAndroidPrivate::registerGenericMotionEventListener(&bridge);
        registered = true;
    }
}
} // namespace KisAndroidInputBridge

#endif // Q_OS_ANDROID
