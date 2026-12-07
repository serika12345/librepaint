/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "opengl/KisDxgiFlipPresenter.h"

#include <KisLatencyProbe.h>

#include <QDebug>
#include <QElapsedTimer>
#include <QWindow>

namespace
{
enum FailureStage {
    ResizeFailed = 1,
    LockFailed = 2,
    UnlockFailed = 3,
    PresentFailed = 4
};

// extra of dxgi_lock: 0 when beginFrame() locked inside the issue, 1 when
// prepareFrame() locked before it.
constexpr qint64 LockedInIssue = 0;
constexpr qint64 LockedBeforeIssue = 1;

const char *stageName(int stage)
{
    switch (stage) {
    case ResizeFailed:
        return "resize";
    case LockFailed:
        return "interop lock";
    case UnlockFailed:
        return "interop unlock";
    case PresentFailed:
        return "Present";
    default:
        return "unknown";
    }
}

qint64 elapsedUs(const QElapsedTimer &timer)
{
    return timer.nsecsElapsed() / 1000;
}
}

KisDxgiFlipBackend::~KisDxgiFlipBackend() = default;

KisDxgiFlipPresenter::KisDxgiFlipPresenter(std::unique_ptr<KisDxgiFlipBackend> backend)
    : m_backend(std::move(backend))
{
    // The backend created the swap chain at this size, so the first frame
    // does not need a ResizeBuffers.
    if (m_backend) {
        m_size = m_backend->frameSize();
    }
}

KisDxgiFlipPresenter::~KisDxgiFlipPresenter()
{
    release();
}

bool KisDxgiFlipPresenter::dxgiFlipEnabled(const QByteArray &switchValue)
{
    return switchValue == "1";
}

std::unique_ptr<KisDxgiFlipPresenter> KisDxgiFlipPresenter::createForWindow(QWindow *window)
{
#ifdef Q_OS_WIN
    // TODO(perf): The DXGI flip path is a prototype kept behind the switch
    // and the WGL SwapBuffers path is the default: the 2026-12-07 comparison
    // with ac power measured this path 18.5 ms slower in the hover median
    // and 9.0 ms slower in the ink median. Delete the path when no
    // measurement at the end of Windows stage 3 (shortening the ink path)
    // shows it beating WGL in both the median and the P95.
    if (!dxgiFlipEnabled(qgetenv("LIBREPAINT_WINDOWS_DXGI_FLIP"))) {
        // x = 1 selects the DXGI flip path; extra bit 1 = the switch did not
        // select it and bit 2 = the platform lacked the path.
        KisLatencyProbe::mark("dxgi_present_path", 0, 0, 1);
        qInfo() << "Canvas present path: WGL SwapBuffers (LIBREPAINT_WINDOWS_DXGI_FLIP=1 selects the DXGI flip)";
        return {};
    }

    std::unique_ptr<KisDxgiFlipBackend> backend = createDxgiFlipBackend(window);
    if (!backend) {
        KisLatencyProbe::mark("dxgi_present_path", 0, 0, 2);
        qInfo() << "Canvas present path: WGL SwapBuffers (DXGI flip unavailable)";
        return {};
    }

    KisLatencyProbe::mark("dxgi_present_path", 1, 0, 0);
    qInfo() << "Canvas present path: DXGI flip swap chain";
    return std::unique_ptr<KisDxgiFlipPresenter>(
        new KisDxgiFlipPresenter(std::move(backend)));
#else
    Q_UNUSED(window);
    return {};
#endif
}

void KisDxgiFlipPresenter::prepareFrame()
{
    if (!m_backend || m_state != State::Ready) {
        return;
    }
    if (m_backend->frameSize() != m_size) {
        // beginFrame() resizes; the target is not registered for this size.
        return;
    }
    if (!m_backend->waitReady()) {
        return;
    }

    QElapsedTimer timer;
    timer.start();
    if (!m_backend->lock()) {
        fail(LockFailed);
        return;
    }
    KisLatencyProbe::mark("dxgi_lock", double(elapsedUs(timer)), 0,
                          LockedBeforeIssue);
    m_state = State::Frame;
}

KisDxgiFlipPresenter::BeginResult KisDxgiFlipPresenter::beginFrame()
{
    if (!m_backend || m_state == State::Failed) {
        return BeginResult::Fallback;
    }
    if (m_state == State::Frame) {
        if (m_backend->frameSize() == m_size) {
            m_frameTimer.start();
            m_frameTimerRunning = true;
            m_gpuQueryPending = false;
            return BeginResult::Ready;
        }
        // The window changed size while the early lock was held. Release the
        // lock before the swap chain buffers are resized and re-registered.
        m_backend->unlock();
        m_state = State::Ready;
    }

    const QSize size = m_backend->frameSize();
    if (size.isEmpty()) {
        return BeginResult::Skip;
    }
    if (size != m_size) {
        if (!m_backend->resize(size)) {
            m_size = size;
            fail(ResizeFailed);
            return BeginResult::Fallback;
        }
        m_size = size;
    }

    if (!m_backend->waitReady()) {
        // The frame before still waits for its display; skip this update
        // instead of blocking the GUI thread and let the pacer aim the next
        // frame at a later blank.
        KisLatencyProbe::mark("dxgi_not_ready");
        return BeginResult::Skip;
    }

    QElapsedTimer timer;
    timer.start();
    if (!m_backend->lock()) {
        fail(LockFailed);
        return BeginResult::Fallback;
    }
    KisLatencyProbe::mark("dxgi_lock", double(elapsedUs(timer)), 0,
                          LockedInIssue);

    m_state = State::Frame;
    m_frameTimer.start();
    m_frameTimerRunning = true;
    m_gpuQueryPending = false;
    return BeginResult::Ready;
}

GLuint KisDxgiFlipPresenter::targetFramebuffer() const
{
    return m_backend ? m_backend->framebuffer() : 0;
}

void KisDxgiFlipPresenter::endFrame()
{
    if (m_state != State::Frame || !m_backend) {
        return;
    }

    QElapsedTimer timer;
    timer.start();
    const bool unlocked = m_backend->unlock();
    KisLatencyProbe::mark("dxgi_unlock", double(elapsedUs(timer)));
    m_state = State::Ready;

    if (!unlocked) {
        fail(UnlockFailed);
        return;
    }

    timer.restart();
    const bool presented = m_backend->present();
    KisLatencyProbe::mark("dxgi_present", double(elapsedUs(timer)));

    if (!presented) {
        fail(PresentFailed);
    }
}

bool KisDxgiFlipPresenter::isFrameLocked() const
{
    return m_state == State::Frame;
}

bool KisDxgiFlipPresenter::startGpuQuery()
{
    if (!m_backend || !m_frameTimerRunning) {
        return false;
    }
    m_gpuQueryPending = m_backend->beginGpuQuery();
    return m_gpuQueryPending;
}

bool KisDxgiFlipPresenter::pollGpuDone(qint64 *usFromIssue)
{
    if (!m_backend || !m_frameTimerRunning || !m_gpuQueryPending
        || m_state != State::Ready) {
        return false;
    }
    if (!m_backend->gpuQueryDone()) {
        return false;
    }

    const qint64 us = elapsedUs(m_frameTimer);
    m_frameTimerRunning = false;
    m_gpuQueryPending = false;
    // x = microseconds from the issue of this frame to the GPU completion.
    KisLatencyProbe::mark("dxgi_gpu_done", double(us));
    if (usFromIssue) {
        *usFromIssue = us;
    }
    return true;
}

bool KisDxgiFlipPresenter::hasFailed() const
{
    return m_state == State::Failed;
}

void KisDxgiFlipPresenter::release()
{
    m_frameTimerRunning = false;
    m_gpuQueryPending = false;
    if (!m_backend) {
        return;
    }

    if (m_state == State::Frame) {
        m_state = State::Ready;
        m_backend->unlock();
    }
    m_backend->release();
    m_backend.reset();
}

void KisDxgiFlipPresenter::fail(int stage)
{
    m_state = State::Failed;
    m_frameTimerRunning = false;
    m_gpuQueryPending = false;
    // x = the stage that failed: 1 resize, 2 lock, 3 unlock, 4 Present.
    KisLatencyProbe::mark("dxgi_fallback", double(stage));
    qWarning() << "DXGI flip presenter stopped at" << stageName(stage)
               << "; presenting with WGL SwapBuffers for this session";

    if (m_backend) {
        m_backend->release();
        m_backend.reset();
    }
}
