/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_CANVAS_SURFACE_WINDOW_H
#define KIS_CANVAS_SURFACE_WINDOW_H

#include <QTimer>
#include <QWindow>
#include <qopengl.h>

#include <functional>
#include <memory>

#include "kritaui_export.h"

class QOpenGLContext;
class QWidget;
class KisDxgiFlipPresenter;

/**
 * The native child window that shows the canvas with OpenGL.
 *
 * The window is embedded with QWidget::createWindowContainer(). It draws
 * into its own OpenGL surface instead of Qt's backing store, and forwards the
 * input that the canvas widget handles to that widget. Keyboard input stays on
 * the canvas widget.
 */
class KRITAUI_EXPORT KisCanvasSurfaceWindow : public QWindow
{
    Q_OBJECT

public:
    explicit KisCanvasSurfaceWindow();
    ~KisCanvasSurfaceWindow() override;

    void setInputTarget(QWidget *target);
    QWidget *inputTarget() const;

    void setPaintCallback(std::function<void()> paint);
    void setResizeCallback(std::function<void(QSize logicalSize, qreal dpr)> onResize);

    /**
     * Replaces the context activation and the buffer swap. The frame signals
     * stay around the replacement, so a test can observe them without a GL
     * context.
     */
    void setFrameHooksForTest(std::function<bool()> beginFrame,
                              std::function<void()> endFrame);

    QOpenGLContext *context();
    bool makeCurrent();
    void doneCurrent();

    /**
     * The framebuffer that the canvas draws this frame into. On Windows this
     * is the DXGI flip swap chain's interop framebuffer while that presents,
     * and the window's default framebuffer otherwise.
     */
    GLuint frameTargetFramebuffer() const;

    /**
     * True when the frame target stores its first row at the top, as the DXGI
     * flip back buffer does, so the canvas must flip the final blit.
     */
    bool frameTargetIsFlipped() const;

    /**
     * Locks the DXGI flip back buffer when the frame latency waitable object
     * is signaled. The pacer calls this shortly before the issue of a frame,
     * so the interop lock's wait stays out of the issue to present path.
     * No-op when the window presents with WGL.
     */
    void preparePresent();

    void requestFrame();

    /**
     * True when the compositor decides when this window draws: requestFrame()
     * then asks for an update and the drawing runs in the UpdateRequest event
     * that Qt delivers after the surface's frame callback (Wayland).
     */
    bool usesCompositorFrameCallbacks() const;

    /**
     * Runs at the start of the UpdateRequest handling, before the frame is
     * painted, so the canvas can take its newest projection updates into it.
     * Returns true when the frame has work to draw; false skips the frame
     * without a swap and without another update request.
     */
    void setPrepareFrameCallback(std::function<bool()> prepare);

    /// Test seams: force the compositor pacing and replace requestUpdate().
    void setCompositorFrameCallbacksForTest(bool enabled);
    void setRequestUpdateForTest(std::function<void()> requestUpdate);

Q_SIGNALS:
    void frameIssued();
    void frameSwapped();
    /**
     * A frame that the canvas asked for was not drawn or not presented: the
     * flip waitable object was not ready, or the presenter failed after the
     * paint. The update is still pending and belongs to a later blank.
     */
    void frameSkipped();
    /**
     * The GPU finished the frame that the latest issue started. usFromIssue
     * is the time from the issue until the completion was seen.
     */
    void frameGpuDone(qint64 usFromIssue);

protected:
    bool event(QEvent *e) override;
    void exposeEvent(QExposeEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;

private:
    bool beginFrame();
    void endFrame();
    void drawFrame();
#ifdef Q_OS_WIN
    void ensurePresenter();
    void pollGpuDone();
#endif

private:
    QWidget *m_inputTarget = nullptr;
    QOpenGLContext *m_context = nullptr;
    std::function<void()> m_paint;
    std::function<void(QSize, qreal)> m_onResize;
    std::function<bool()> m_prepareFrame;
    std::function<void()> m_requestUpdate;
    std::function<bool()> m_beginFrameHook;
    std::function<void()> m_endFrameHook;
    bool m_compositorFrameCallbacks = false;
    bool m_drawing = false;
    bool m_pending = false;
#ifdef Q_OS_WIN
    std::unique_ptr<KisDxgiFlipPresenter> m_presenter;
    bool m_presenterChecked = false;
    QTimer m_gpuQueryTimer;
    int m_gpuQueryTries = 0;
#endif
};

#endif // KIS_CANVAS_SURFACE_WINDOW_H
