/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "opengl/KisCanvasSurfaceWindow.h"

#include <KisLatencyProbe.h>
#include <KoPointerEvent.h>

#include <QApplication>
#include <QCoreApplication>
#include <QExposeEvent>
#include <QGuiApplication>
#include <QOpenGLContext>
#include <QResizeEvent>
#include <QSurfaceFormat>
#include <QWidget>

#include <optional>
#include <utility>

namespace
{

int canvasSwapIntervalOverride()
{
    if (!qEnvironmentVariableIsSet("LIBREPAINT_CANVAS_SWAP_INTERVAL")) {
        return -1;
    }
    bool ok = false;
    const int value = qEnvironmentVariableIntValue("LIBREPAINT_CANVAS_SWAP_INTERVAL", &ok);
    return ok && value == 0 ? 0 : -1;
}

QSurfaceFormat surfaceFormatForZeroSwapInterval(bool zeroSwapInterval,
                                                int swapIntervalOverride = -1)
{
    QSurfaceFormat surfaceFormat = QSurfaceFormat::defaultFormat();
    if (zeroSwapInterval || swapIntervalOverride == 0) {
        surfaceFormat.setSwapInterval(0);
    }
    return surfaceFormat;
}

} // namespace

KisCanvasSurfaceWindow::KisCanvasSurfaceWindow(const QString &platformName)
{
    // On Wayland the canvas draws as soon as an update is pending and keeps
    // swap interval 0: a commit made when input arrives is the fastest path,
    // because the compositor latches the newest committed buffer before its
    // deadline (Issue #108, 2026-12-07). Android keeps swap interval 0 and
    // lets the frame pacer decide when to draw. Qt 6.12 also waits in
    // swapBuffers only when the swap interval is above zero.
    m_immediateDraw = platformDrawsImmediately(
        platformName.isEmpty() ? QGuiApplication::platformName() : platformName);
    m_swapIntervalOverride = canvasSwapIntervalOverride();
    setSurfaceType(QSurface::OpenGLSurface);
    setFormat(surfaceFormatForZeroSwapInterval(
        platformKeepsSwapIntervalZero(platformName), m_swapIntervalOverride));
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

void KisCanvasSurfaceWindow::setFrameWorkCallback(std::function<bool()> hasWork)
{
    m_frameWork = std::move(hasWork);
}

void KisCanvasSurfaceWindow::setImmediateDrawForTest(bool enabled)
{
    m_immediateDraw = enabled;
    // The contract ties immediate drawing to swap interval 0, so the seam
    // applies the same format that the constructor applies on Wayland.
    setFormat(surfaceFormatForZeroSwapInterval(enabled, m_swapIntervalOverride));
}

bool KisCanvasSurfaceWindow::retryScheduledForTest() const
{
    return m_retryingFrame;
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
    // Record the interval the driver reports for this context, not only the
    // requested one: the Windows driver decides whether it applies interval 0.
    int swapInterval = m_context->format().swapInterval();
#ifdef Q_OS_WIN
    if (m_context->makeCurrent(this)) {
        using GetSwapInterval = int (*)();
        const auto getSwapInterval = reinterpret_cast<GetSwapInterval>(
            m_context->getProcAddress("wglGetSwapIntervalEXT"));
        swapInterval = getSwapInterval ? getSwapInterval() : -1;
        m_context->doneCurrent();
    } else {
        swapInterval = -1;
    }
#endif
    KisLatencyProbe::mark("canvas_swap_interval", 0, 0, swapInterval);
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
    return m_context ? m_context->defaultFramebufferObject() : 0;
}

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
    return makeCurrent();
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

bool KisCanvasSurfaceWindow::takeEventForPopup(QEvent *e)
{
    using Kind = PopupClosingPress;
    Kind kind = Kind::None;
    bool isPress = false;
    bool isRelease = false;

    switch (e->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::MouseMove:
    case QEvent::MouseButtonRelease:
        kind = Kind::Mouse;
        isPress = e->type() == QEvent::MouseButtonPress;
        isRelease = e->type() == QEvent::MouseButtonRelease;
        break;
    case QEvent::TabletPress:
    case QEvent::TabletMove:
    case QEvent::TabletRelease:
        kind = Kind::Tablet;
        isPress = e->type() == QEvent::TabletPress;
        isRelease = e->type() == QEvent::TabletRelease;
        break;
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate:
    case QEvent::TouchEnd:
    case QEvent::TouchCancel:
        kind = Kind::Touch;
        isPress = e->type() == QEvent::TouchBegin;
        isRelease = e->type() == QEvent::TouchEnd || e->type() == QEvent::TouchCancel;
        break;
    default:
        return false;
    }

    // Qt can add mouse events to the touch or the pen that closed the popup.
    if (kind == Kind::Mouse && m_popupClosingPress != Kind::None && m_popupClosingPress != Kind::Mouse) {
        return true;
    }

    if (isPress) {
        m_popupClosingPress = Kind::None;
        // Closing a popup can open the one below it, so the loop is bounded.
        for (int i = 0; i < 16; ++i) {
            QWidget *popup = QApplication::activePopupWidget();
            if (!popup || !popup->close()) {
                break;
            }
            m_popupClosingPress = kind;
        }
    }

    if (m_popupClosingPress != kind) {
        return false;
    }
    if (isRelease) {
        m_popupClosingPress = Kind::None;
    }
    return true;
}

bool KisCanvasSurfaceWindow::event(QEvent *e)
{
    // A press outside a popup closes it and does nothing else. Qt does that
    // for the windows of widgets, but this window is not one.
    if (takeEventForPopup(e)) {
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
            // The event is spontaneous when the operating system delivered
            // it, but sendEvent() clears that flag before the canvas sees
            // it, and the shape tools cancel a stroke for a release that is
            // not spontaneous. Keep the flag visible for the transfer.
            std::optional<KoPointerEvent::SpontaneousEventRegistration> registration;
            if (e->spontaneous()) {
                registration.emplace(e);
            }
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
