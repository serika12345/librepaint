/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "opengl/KisCanvasSurfaceWindow.h"

#include <QCoreApplication>
#include <QExposeEvent>
#include <QGuiApplication>
#include <QOpenGLContext>
#include <QResizeEvent>
#include <QSurfaceFormat>
#include <QWidget>

#ifdef Q_OS_WIN
#include "opengl/KisDxgiFlipPresenter.h"
#endif

KisCanvasSurfaceWindow::KisCanvasSurfaceWindow()
{
    // Wayland reports update times through the frame callback of the surface
    // (QWindow::requestUpdate()); the canvas draws in that event. The surface
    // keeps swap interval 0 so Qt 6.12 does not wait for a second frame
    // callback in swapBuffers: QWaylandGLContext::swapBuffers() waits only
    // when format().swapInterval() is above zero, and QWaylandWindow commits
    // one frame callback per swap in handleUpdate().
    m_compositorFrameCallbacks =
        QGuiApplication::platformName().startsWith(QLatin1String("wayland"));
    setSurfaceType(QSurface::OpenGLSurface);
    QSurfaceFormat surfaceFormat = QSurfaceFormat::defaultFormat();
    if (m_compositorFrameCallbacks) {
        surfaceFormat.setSwapInterval(0);
    }
    setFormat(surfaceFormat);
    // Without this flag QWindowContainer clears the focus of the canvas widget
    // when the child window is clicked, on macOS and possibly Windows.
    setFlag(Qt::WindowDoesNotAcceptFocus);
#ifdef Q_OS_WIN
    // The pacer polls the GPU completion of the last presented frame here
    // instead of inside the issue. Precise timers fire at whole milliseconds,
    // so the completion is seen up to one millisecond after the GPU finished;
    // the paint budget takes the recent upper quantile of those samples.
    // TODO(perf): measure the GPU query's signal time against PresentMon's
    // MsUntilRenderComplete and replace the 1 ms poll with the cheapest
    // interval that keeps the budget within one millisecond of the completion.
    m_gpuQueryTimer.setTimerType(Qt::PreciseTimer);
    m_gpuQueryTimer.setInterval(1);
    connect(&m_gpuQueryTimer, &QTimer::timeout, this,
            &KisCanvasSurfaceWindow::pollGpuDone);
#endif
}

KisCanvasSurfaceWindow::~KisCanvasSurfaceWindow()
{
#ifdef Q_OS_WIN
    if (m_presenter) {
        // Unregistering the interop objects needs the canvas context.
        if (m_context && m_context->isValid() && m_context->makeCurrent(this)) {
            m_presenter->release();
        }
        m_presenter.reset();
    }
#endif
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

void KisCanvasSurfaceWindow::setPrepareFrameCallback(std::function<bool()> prepare)
{
    m_prepareFrame = std::move(prepare);
}

void KisCanvasSurfaceWindow::setCompositorFrameCallbacksForTest(bool enabled)
{
    m_compositorFrameCallbacks = enabled;
}

void KisCanvasSurfaceWindow::setRequestUpdateForTest(std::function<void()> requestUpdate)
{
    m_requestUpdate = std::move(requestUpdate);
}

bool KisCanvasSurfaceWindow::usesCompositorFrameCallbacks() const
{
    return m_compositorFrameCallbacks;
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

GLuint KisCanvasSurfaceWindow::frameTargetFramebuffer() const
{
#ifdef Q_OS_WIN
    if (m_presenter && m_presenter->isFrameLocked()) {
        return m_presenter->targetFramebuffer();
    }
#endif
    return m_context ? m_context->defaultFramebufferObject() : 0;
}

bool KisCanvasSurfaceWindow::frameTargetIsFlipped() const
{
#ifdef Q_OS_WIN
    // The DXGI back buffer's first row is the top of the window; the canvas
    // framebuffer's first row is its bottom, so the final blit flips Y.
    return m_presenter && m_presenter->isFrameLocked();
#else
    return false;
#endif
}

void KisCanvasSurfaceWindow::preparePresent()
{
#ifdef Q_OS_WIN
    const bool wasCurrent =
        m_context && QOpenGLContext::currentContext() == m_context;
    if (!makeCurrent()) {
        return;
    }
    ensurePresenter();
    if (m_presenter) {
        m_presenter->prepareFrame();
    }
    if (!wasCurrent) {
        doneCurrent();
    }
#endif
}

#ifdef Q_OS_WIN
void KisCanvasSurfaceWindow::ensurePresenter()
{
    if (!m_presenterChecked) {
        m_presenterChecked = true;
        m_presenter = KisDxgiFlipPresenter::createForWindow(this);
    }
}
#endif

void KisCanvasSurfaceWindow::requestFrame()
{
    if (!isExposed()) {
        return;
    }
    if (m_compositorFrameCallbacks) {
        // QWindow::requestUpdate() coalesces every request until the frame
        // callback arrives, and the drawing happens in the UpdateRequest
        // handler.
        if (m_requestUpdate) {
            m_requestUpdate();
        } else {
            requestUpdate();
        }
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
    if (!makeCurrent()) {
        return false;
    }

#ifdef Q_OS_WIN
    ensurePresenter();
    if (m_presenter) {
        switch (m_presenter->beginFrame()) {
        case KisDxgiFlipPresenter::BeginResult::Ready:
            return true;
        case KisDxgiFlipPresenter::BeginResult::Skip:
            // The previous frame still waits for its display. Draw nothing
            // here; the pacer re-plans this update for the next blank.
            doneCurrent();
            return false;
        case KisDxgiFlipPresenter::BeginResult::Fallback:
            // The presenter stopped and released its device; the rest of the
            // session presents with the WGL SwapBuffers path.
            m_presenter.reset();
            break;
        }
    }
#endif

    return true;
}

void KisCanvasSurfaceWindow::endFrame()
{
    if (m_endFrameHook) {
        m_endFrameHook();
        return;
    }
    if (!m_context || QOpenGLContext::currentContext() != m_context) {
        return;
    }
#ifdef Q_OS_WIN
    if (m_presenter && m_presenter->isFrameLocked()) {
        m_presenter->endFrame();
        if (m_presenter->hasFailed()) {
            // The painted frame was not presented and the presenter released
            // its target. The update belongs to a later blank and is redrawn
            // with the WGL path.
            m_presenter.reset();
            Q_EMIT frameSkipped();
            return;
        }
        if (m_presenter->startGpuQuery()) {
            m_gpuQueryTries = 0;
            m_gpuQueryTimer.start();
        }
        return;
    }
#endif
    m_context->swapBuffers(this);
}

void KisCanvasSurfaceWindow::drawFrame()
{
    if (m_compositorFrameCallbacks) {
        // One UpdateRequest gives one swap. A request made while this frame
        // paints asks for another update instead of another swap here.
        if (!isExposed() || size().isEmpty()) {
            return;
        }
        if (!beginFrame()) {
            Q_EMIT frameSkipped();
            return;
        }

        m_drawing = true;
        if (m_paint) {
            m_paint();
        }

        Q_EMIT frameIssued();
        endFrame();
        Q_EMIT frameSwapped();
        m_drawing = false;

        doneCurrent();
        return;
    }

    while (isExposed() && !size().isEmpty()) {
        if (!beginFrame()) {
            Q_EMIT frameSkipped();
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

#ifdef Q_OS_WIN
void KisCanvasSurfaceWindow::pollGpuDone()
{
    if (!m_presenter) {
        m_gpuQueryTimer.stop();
        return;
    }

    qint64 usFromIssue = 0;
    if (m_presenter->pollGpuDone(&usFromIssue)) {
        m_gpuQueryTimer.stop();
        Q_EMIT frameGpuDone(usFromIssue);
        return;
    }

    // A query that never signals would leave the timer running for the rest of
    // the session. Two refresh periods is long enough for a flip frame even
    // when it missed its display.
    if (++m_gpuQueryTries > 50) {
        m_gpuQueryTimer.stop();
        qWarning() << "DXGI flip: the GPU completion query did not signal;"
                   << "the paint budget keeps the earlier samples";
    }
}
#endif

bool KisCanvasSurfaceWindow::event(QEvent *e)
{
    if (e->type() == QEvent::UpdateRequest && m_compositorFrameCallbacks) {
        // Qt Wayland delivers this only after the frame callback of the
        // previously committed frame. Take the updates that are waiting now,
        // then draw, so the frame carries the newest projection state.
        if (isExposed() && !size().isEmpty()) {
            if (m_drawing) {
                // The frame that is painting cannot swap again. Ask for the
                // next compositor callback instead of drawing a second frame.
                requestFrame();
            } else {
                bool hasWork = true;
                if (m_prepareFrame) {
                    hasWork = m_prepareFrame();
                }
                if (hasWork) {
                    drawFrame();
                }
            }
        }
        e->accept();
        return true;
    }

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
