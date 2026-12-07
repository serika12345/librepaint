/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_DXGI_FLIP_PRESENTER_H
#define KIS_DXGI_FLIP_PRESENTER_H

#include "kritaui_export.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QSize>
#include <qopengl.h>

#include <memory>

class QWindow;

/**
 * The device side of the DXGI flip presenter.
 *
 * The Windows implementation creates the D3D11 device, the flip swap chain and
 * the WGL_NV_DX_interop2 registration on the canvas child window. A test
 * replaces it with a fake, so the presenter's frame state machine builds and
 * runs on every platform.
 *
 * Every call except frameSize() and release() runs with the canvas GL context
 * current.
 */
class KRITAUI_EXPORT KisDxgiFlipBackend
{
public:
    virtual ~KisDxgiFlipBackend();

    /// The pixel size of the window client area.
    virtual QSize frameSize() const = 0;
    /// Re-registers the frame target after the swap chain buffers changed.
    virtual bool resize(QSize size) = 0;
    /// True when the frame latency waitable object is signaled; never blocks.
    virtual bool waitReady() = 0;
    virtual bool lock() = 0;
    virtual GLuint framebuffer() const = 0;
    virtual bool unlock() = 0;
    /**
     * Presents the back buffer with sync interval 1. The call returns after
     * the frame is queued; the display happens later.
     */
    virtual bool present() = 0;
    /**
     * Enqueues the GPU completion query after the presented frame. Returns
     * false when the query could not be enqueued, for example because the
     * previous frame's query is still active.
     */
    virtual bool beginGpuQuery() = 0;
    /**
     * True when the GPU finished the frame that beginGpuQuery() follows.
     * Never blocks.
     */
    virtual bool gpuQueryDone() = 0;
    /// Releases the interop and device resources.
    virtual void release() = 0;
};

#ifdef Q_OS_WIN
/**
 * The Windows backend for the presenter, or null when WGL_NV_DX_interop2 or
 * D3D11 is unavailable. The window's GL context must be current.
 */
std::unique_ptr<KisDxgiFlipBackend> createDxgiFlipBackend(QWindow *window);
#endif

/**
 * Presents the child window canvas through a DXGI flip swap chain on Windows.
 *
 * The canvas renders with OpenGL into the FBO that the backend registers as
 * the swap chain back buffer through WGL_NV_DX_interop2. The pacer calls
 * prepareFrame() shortly before a frame is issued: when the frame latency
 * waitable object is signaled, the back buffer is locked there, so the
 * interop lock's wait stays out of the issue to present path. A frame then
 * renders, unlocks and presents; beginFrame() locks as a fallback when the
 * early check did not lock. A frame whose waitable object is not signaled at
 * the issue is skipped and recorded as dxgi_not_ready.
 *
 * Any device failure logs once and returns BeginResult::Fallback for the rest
 * of the session, so the surface presents with WGL SwapBuffers again.
 */
class KRITAUI_EXPORT KisDxgiFlipPresenter
{
public:
    enum class BeginResult {
        /// The frame target is ready; the canvas must draw into it.
        Ready,
        /// The frame latency waitable object was not signaled; draw no frame.
        Skip,
        /// The presenter stopped; draw this frame with the WGL path.
        Fallback
    };

    explicit KisDxgiFlipPresenter(std::unique_ptr<KisDxgiFlipBackend> backend);
    ~KisDxgiFlipPresenter();

    /**
     * A presenter for the window when LIBREPAINT_WINDOWS_DXGI_FLIP=1 selects
     * the DXGI flip path and the platform, the WGL extension and D3D11 allow
     * it, or null. The default is the WGL SwapBuffers path. The GL context of
     * the window must be current.
     */
    static std::unique_ptr<KisDxgiFlipPresenter> createForWindow(QWindow *window);

    /**
     * True when the LIBREPAINT_WINDOWS_DXGI_FLIP value selects the DXGI flip
     * path. Only "1" selects it; an unset value or any other value keeps the
     * WGL path.
     */
    static bool dxgiFlipEnabled(const QByteArray &switchValue);

    /**
     * Locks the back buffer when the frame latency waitable object is already
     * signaled, and does nothing otherwise. The canvas calls this before the
     * issue of the frame so the lock does not delay the present. The size is
     * checked again in beginFrame(), which resizes first when it changed.
     */
    void prepareFrame();
    BeginResult beginFrame();
    GLuint targetFramebuffer() const;
    void endFrame();
    bool isFrameLocked() const;

    /**
     * Starts the GPU completion query after the presented frame. Returns
     * false when the device could not enqueue it.
     */
    bool startGpuQuery();
    /**
     * True when the GPU finished the presented frame. usFromIssue receives
     * the time from beginFrame() until the completion was seen.
     */
    bool pollGpuDone(qint64 *usFromIssue);
    /// True when a device failure stopped the presenter.
    bool hasFailed() const;

    /// Releases the device resources; the caller holds the GL context current.
    void release();

private:
    enum class State {
        Ready,
        Frame,
        Failed
    };

    void fail(int stage);

private:
    std::unique_ptr<KisDxgiFlipBackend> m_backend;
    QSize m_size;
    State m_state = State::Ready;
    QElapsedTimer m_frameTimer;
    bool m_frameTimerRunning = false;
    bool m_gpuQueryPending = false;
};

#endif // KIS_DXGI_FLIP_PRESENTER_H
