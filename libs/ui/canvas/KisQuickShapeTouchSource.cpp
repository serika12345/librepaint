/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "canvas/KisQuickShapeTouchSource.h"

#include <KisFingerHoldDetector.h>

#include <QCoreApplication>

#ifdef Q_OS_ANDROID

#include <QJniObject>
#include <QPointer>

#include <jni.h>

namespace
{
// Only the Qt GUI thread touches these. The serial number drops the contacts
// that were queued for an earlier shape.
QPointer<QObject> g_receiver;
std::function<void(const KisTouchContact &)> g_handler;
int g_serial {0};
}

extern "C" JNIEXPORT void JNICALL
Java_org_krita_android_JNIWrappers_quickShapeContact(JNIEnv *env,
                                                     jclass clazz,
                                                     jint serial,
                                                     jint phase,
                                                     jint id,
                                                     jfloat x,
                                                     jfloat y,
                                                     jfloat majorAxis,
                                                     jlong timeMs)
{
    Q_UNUSED(env);
    Q_UNUSED(clazz);

    KisTouchContact contact;
    contact.phase = KisTouchContact::Phase(phase);
    contact.id = id;
    contact.position = QPointF(x, y);
    contact.majorAxis = majorAxis;
    contact.timeMs = timeMs;
    QMetaObject::invokeMethod(qApp, [serial, contact] {
        if (serial == g_serial && g_receiver && g_handler) {
            g_handler(contact);
        }
    }, Qt::QueuedConnection);
}

#endif // Q_OS_ANDROID

bool KisQuickShapeTouchSource::fingersReachShape()
{
    static const bool result = [] {
        if (qgetenv("LIBREPAINT_QUICK_SHAPE_BUTTON") == "1") return false;
#ifdef Q_OS_ANDROID
        // MainActivity.showQuickShapeTouchOverlay() has the same limit.
        return QNativeInterface::QAndroidApplication::sdkVersion() >= 35;
#else
        return true;
#endif
    }();
    return result;
}

// KisQuickShapeTouchSource.mm implements the other functions for iOS.
#ifndef Q_OS_IOS
namespace KisQuickShapeTouchSource
{
bool start(QObject *receiver, std::function<void(const KisTouchContact &)> handler)
{
#ifdef Q_OS_ANDROID
    g_receiver = receiver;
    g_handler = std::move(handler);
    ++g_serial;
    QJniObject::callStaticMethod<void>("org/krita/android/MainActivity",
                                       "showQuickShapeTouchOverlay", "(I)V", jint(g_serial));
    return true;
#else
    Q_UNUSED(receiver);
    Q_UNUSED(handler);
    return false;
#endif
}

void stop()
{
#ifdef Q_OS_ANDROID
    ++g_serial;
    g_receiver = nullptr;
    g_handler = nullptr;
    QJniObject::callStaticMethod<void>("org/krita/android/MainActivity",
                                       "hideQuickShapeTouchOverlay", "()V");
#endif
}

qreal maxFingerSize()
{
    return KisFingerHoldDetector::MaxFingerSize;
}
}
#endif // Q_OS_IOS
