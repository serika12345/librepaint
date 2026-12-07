/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_DXGI_FLIP_PRESENTER_H
#define KIS_DXGI_FLIP_PRESENTER_H

#include "kritaui_export.h"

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
    virtual void flush() = 0;
    virtual bool unlock() = 0;
    /// Presents the back buffer and waits for the vertical blank.
    virtual bool present() = 0;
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
 * the swap chain back buffer through WGL_NV_DX_interop2. A frame waits for the
 * frame latency waitable object without blocking the GUI thread, then locks,
 * renders, flushes, unlocks and presents. A frame whose waitable object is not
 * signaled is skipped and recorded as dxgi_not_ready; the canvas draws it with
 * the next frame.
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
     * A presenter for the window when the platform, the WGL extension and
     * D3D11 allow it, or null. The GL context of the window must be current.
     * LIBREPAINT_WINDOWS_DXGI_FLIP=0 forces the WGL path.
     */
    static std::unique_ptr<KisDxgiFlipPresenter> createForWindow(QWindow *window);

    BeginResult beginFrame();
    GLuint targetFramebuffer() const;
    void endFrame();
    bool isFrameLocked() const;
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
};

#endif // KIS_DXGI_FLIP_PRESENTER_H
