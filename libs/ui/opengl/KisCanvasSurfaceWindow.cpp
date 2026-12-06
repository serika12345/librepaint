/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "opengl/KisCanvasSurfaceWindow.h"

#include <QCoreApplication>
#include <QExposeEvent>
#include <QOpenGLContext>
#include <QResizeEvent>
#include <QSurfaceFormat>
#include <QWidget>

KisCanvasSurfaceWindow::KisCanvasSurfaceWindow()
{
    setSurfaceType(QSurface::OpenGLSurface);
    setFormat(QSurfaceFormat::defaultFormat());
    // Without this flag QWindowContainer clears the focus of the canvas widget
    // when the child window is clicked, on macOS and possibly Windows.
    setFlag(Qt::WindowDoesNotAcceptFocus);
}

KisCanvasSurfaceWindow::~KisCanvasSurfaceWindow()
{
    if (m_context) {
        if (m_context->surface() == this && QOpenGLContext::currentContext() == m_context) {
            m_context->doneCurrent();
        }
        delete m_context;
    }
}

void KisCanvasSurfaceWindow::setInputTarget(QWidget *target)
{
    m_inputTarget = target;
}

QWidget *KisCanvasSurfaceWindow::inputTarget() const
{
    return m_inputTarget;
}

void KisCanvasSurfaceWindow::setPaintCallback(std::function<void()> paint)
{
    m_paint = std::move(paint);
}

void KisCanvasSurfaceWindow::setResizeCallback(std::function<void(QSize, qreal)> onResize)
{
    m_onResize = std::move(onResize);
}

void KisCanvasSurfaceWindow::setFrameHooksForTest(std::function<bool()> beginFrame,
                                                  std::function<void()> endFrame)
{
    m_beginFrameHook = std::move(beginFrame);
    m_endFrameHook = std::move(endFrame);
}

QOpenGLContext *KisCanvasSurfaceWindow::context()
{
    if (m_context) {
        return m_context->isValid() ? m_context : nullptr;
    }

    m_context = new QOpenGLContext(this);
    m_context->setFormat(format());
    m_context->setShareContext(QOpenGLContext::globalShareContext());
    if (!m_context->create()) {
        delete m_context;
        m_context = nullptr;
        return nullptr;
    }
    return m_context;
}

bool KisCanvasSurfaceWindow::makeCurrent()
{
    QOpenGLContext *ctx = context();
    return ctx && ctx->makeCurrent(this);
}

void KisCanvasSurfaceWindow::doneCurrent()
{
    if (m_context && QOpenGLContext::currentContext() == m_context) {
        m_context->doneCurrent();
    }
}

void KisCanvasSurfaceWindow::requestFrame()
{
    if (!isExposed()) {
        return;
    }
    if (m_drawing) {
        m_pending = true;
        return;
    }
    drawFrame();
}

bool KisCanvasSurfaceWindow::beginFrame()
{
    if (m_beginFrameHook) {
        return m_beginFrameHook();
    }
    return makeCurrent();
}

void KisCanvasSurfaceWindow::endFrame()
{
    if (m_endFrameHook) {
        m_endFrameHook();
    } else if (m_context && QOpenGLContext::currentContext() == m_context) {
        m_context->swapBuffers(this);
    }
}

void KisCanvasSurfaceWindow::drawFrame()
{
    while (isExposed() && !size().isEmpty()) {
        if (!beginFrame()) {
            break;
        }

        m_drawing = true;
        if (m_paint) {
            m_paint();
        }

        Q_EMIT frameIssued();
        endFrame();
        Q_EMIT frameSwapped();

        if (!m_pending) {
            m_drawing = false;
            break;
        }
        m_pending = false;
    }
    m_drawing = false;

    doneCurrent();
}

bool KisCanvasSurfaceWindow::event(QEvent *e)
{
    switch (e->type()) {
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
        // The window sits at (0, 0) of the canvas widget and has the same
        // size, so the local positions are already those of the widget.
        if (m_inputTarget) {
            return QCoreApplication::sendEvent(m_inputTarget, e);
        }
        break;
    default:
        break;
    }

    return QWindow::event(e);
}

void KisCanvasSurfaceWindow::exposeEvent(QExposeEvent *e)
{
    Q_UNUSED(e);
    if (!isExposed()) {
        return;
    }

    if (m_onResize) {
        m_onResize(size(), devicePixelRatio());
    }
    requestFrame();
}

void KisCanvasSurfaceWindow::resizeEvent(QResizeEvent *e)
{
    QWindow::resizeEvent(e);

    if (m_onResize) {
        m_onResize(size(), devicePixelRatio());
    }
    requestFrame();
}
