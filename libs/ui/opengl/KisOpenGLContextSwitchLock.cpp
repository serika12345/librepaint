/*
 *  SPDX-FileCopyrightText: 2025 Dmitry Kazakov <dimula73@gmail.com>
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisOpenGLContextSwitchLock.h"

#include <KisLatencyProbe.h>

#include <QOpenGLContext>
#include <QOpenGLWidget>
#include <QtGlobal>


namespace {

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
inline bool shouldUseLock()
{
# if defined(Q_OS_MACOS) || defined(Q_OS_ANDROID)
    /**
     * On OSX openGL different (shared) contexts have different execution queues.
     * It means that the textures uploading and their painting can be easily reordered.
     * To overcome the issue, we should ensure that the textures are uploaded in the
     * same openGL context as the painting is done.
     */
    return true;
# else
    static const bool s_shouldUseLock = qEnvironmentVariableIsSet("KRITA_USE_STRICT_OPENGL_CONTEXT_SWITCH");
    return s_shouldUseLock;
# endif
}
#endif
}

KisOpenGLContextSwitchLockAdapter::KisOpenGLContextSwitchLockAdapter(QOpenGLWidget *targetWidget)
    : m_targetWidget(targetWidget)
{
}

KisOpenGLContextSwitchLockAdapter::KisOpenGLContextSwitchLockAdapter(QOpenGLContext *context, QSurface *surface)
    : m_context(context)
    , m_surface(surface)
{
}

QOpenGLContext *KisOpenGLContextSwitchLockAdapter::targetContext() const
{
    return m_targetWidget ? m_targetWidget->context() : m_context;
}

void KisOpenGLContextSwitchLockAdapter::lock() {
    m_oldContext = QOpenGLContext::currentContext();
    m_oldSurface = m_oldContext ? m_oldContext->surface() : nullptr;
    const bool alreadyCurrent =
        m_oldContext && m_oldContext == targetContext();

    // The L1 context probe counts every activation so a frame can be charged
    // for redundant switches.
    KisLatencyProbe::mark("gl_make_current", 0, 0,
                          (alreadyCurrent ? 1 : 0) | 2);
    KisLatencyProbe::ScopedInterval interval("gl_make_current_time");
    if (m_targetWidget) {
        m_targetWidget->makeCurrent();
    } else if (m_context && m_surface) {
        m_context->makeCurrent(m_surface);
    }
}

void KisOpenGLContextSwitchLockAdapter::unlock() {
    if (m_oldContext) {
        KisLatencyProbe::mark("gl_make_current", 0, 0, 4);
        KisLatencyProbe::ScopedInterval interval("gl_context_restore_time");
        m_oldContext->makeCurrent(m_oldSurface);
    } else {
        KisLatencyProbe::mark("gl_done_current", 0, 0, 1);
        KisLatencyProbe::ScopedInterval interval("gl_done_current_time");
        if (m_targetWidget) {
            m_targetWidget->doneCurrent();
        } else if (m_context) {
            m_context->doneCurrent();
        }
    }
}

void KisOpenGLContextSwitchLockAdapterSkipOnQt5::lock()
{
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    if (!shouldUseLock()) return;
#endif
    KisOpenGLContextSwitchLockAdapter::lock();
}

void KisOpenGLContextSwitchLockAdapterSkipOnQt5::unlock()
{
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    if (!shouldUseLock()) return;
#endif
    KisOpenGLContextSwitchLockAdapter::unlock();
}