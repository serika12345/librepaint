/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "opengl/KisCanvasSurfaceWindow.h"

#include <KisLatencyProbe.h>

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

namespace
{

QSurfaceFormat surfaceFormatForZeroSwapInterval(bool zeroSwapInterval)
{
    QSurfaceFormat surfaceFormat = QSurfaceFormat::defaultFormat();
    if (zeroSwapInterval) {
        surfaceFormat.setSwapInterval(0);
    }
    return surfaceFormat;
}

} // namespace

KisCanvasSurfaceWindow::KisCanvasSurfaceWindow()
{
    // On Wayland the canvas draws as soon as an update is pending and keeps
    // swap interval 0: a commit made when input arrives is the fastest path,
    // because the compositor latches the newest committed buffer before its
    // deadline (Issue #108, 2026-12-07). Android keeps swap interval 0 and
    // lets the frame pacer decide when to draw. Qt 6.12 also waits in
    // swapBuffers only when the swap interval is above zero.
    const QString platformName = QGuiApplication::platformName();
    m_immediateDraw = platformDrawsImmediately(platformName);
    setSurfaceType(QSurface::OpenGLSurface);
    setFormat(surfaceFormatForZeroSwapInterval(
        platformKeepsSwapIntervalZero(platformName)));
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

void KisCanvasSurfaceWindow::setFrameWorkCallback(std::function<bool()> hasWork)
{
    m_frameWork = std::move(hasWork);
}

void KisCanvasSurfaceWindow::setImmediateDrawForTest(bool enabled)
{
    m_immediateDraw = enabled;
    // The contract ties immediate drawing to swap interval 0, so the seam
    // applies the same format that the constructor applies on Wayland.
    setFormat(surfaceFormatForZeroSwapInterval(enabled));
}

bool KisCanvasSurfaceWindow::platformDrawsImmediately(const QString &platformName)
{
    // Wayland: a commit made when input arrives is the fastest path, because
    // mutter latches the newest committed buffer before its deadline. Android
    // draws through the frame pacer, so it does not take this path.
    return platformName.startsWith(QLatin1String("wayland"));
}

bool KisCanvasSurfaceWindow::platformKeepsSwapIntervalZero(const QString &platformName)
{
    // Android keeps the swap interval 0 while the pacer chooses the issue
    // time, so the surface never waits for a vblank inside swapBuffers on the
    // GUI thread. The other pacer platforms (Windows, xcb) leave the interval
    // at the default because their swap path does not pace this way.
    return platformDrawsImmediately(platformName)
        || platformName.startsWith(QLatin1String("android"));
}

bool KisCanvasSurfaceWindow::drawsImmediately() const
{
    return m_immediateDraw;
}

void KisCanvasSurfaceWindow::setFrameHooksForTest(std::function<bool()> beginFrame,
                                                  std::function<void()> endFrame)
{
    m_beginFrameHook = std::move(beginFrame);
    m_endFrameHook = std::move(endFrame);
}

void KisCanvasSurfaceWindow::setSkipSwap(bool skip)
{
    m_skipSwap = skip;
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
    KisLatencyProbe::ScopedInterval interval("surface_make_current_time");
    QOpenGLContext *ctx = context();
    return ctx && ctx->makeCurrent(this);
}

void KisCanvasSurfaceWindow::doneCurrent()
{
    KisLatencyProbe::ScopedInterval interval("surface_done_current_time");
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
    if (m_immediateDraw) {
        // Draw at the end of this event-loop turn: the updates that arrive
        // while the turn runs join the same frame instead of drawing one
        // frame each.
        if (m_frameScheduled) {
            return;
        }
        m_frameScheduled = true;
        QMetaObject::invokeMethod(this, [this] {
            m_frameScheduled = false;
            if (m_frameWork && !m_frameWork()) {
                KisLatencyProbe::mark("canvas_frame_skipped");
                return;
            }
            drawFrame();
        }, Qt::QueuedConnection);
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
    if (m_skipSwap) {
        // andfront6: the single buffer auto refresh shows the paint without a
        // swap, and a swap would hand the compositor another buffer.
        return;
    }
    {
        KisLatencyProbe::ScopedInterval interval("canvas_swap_time");
        m_context->swapBuffers(this);
    }
}

void KisCanvasSurfaceWindow::drawFrame()
{
    while (isExposed() && !size().isEmpty()) {
        if (!beginFrame()) {
            Q_EMIT frameSkipped();
            if (m_immediateDraw && !m_retryingFrame) {
                requestImmediateRetry();
            }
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

void KisCanvasSurfaceWindow::requestImmediateRetry()
{
    if (!isExposed()) {
        return;
    }
    // The failed frame left the canvas update pending. Ask once more in the
    // next event-loop turn for a surface that was not ready yet; a retry that
    // fails does not request another, so a persistent failure does not spin.
    m_retryingFrame = true;
    QMetaObject::invokeMethod(this, [this] {
        if (!isExposed()) {
            m_retryingFrame = false;
            return;
        }
        if (m_frameWork && !m_frameWork()) {
            KisLatencyProbe::mark("canvas_frame_skipped");
            m_retryingFrame = false;
            return;
        }
        drawFrame();
        m_retryingFrame = false;
    }, Qt::QueuedConnection);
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
