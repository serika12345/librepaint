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
}

KisDxgiFlipPresenter::~KisDxgiFlipPresenter()
{
    release();
}

std::unique_ptr<KisDxgiFlipPresenter> KisDxgiFlipPresenter::createForWindow(QWindow *window)
{
#ifdef Q_OS_WIN
    if (qEnvironmentVariableIsSet("LIBREPAINT_WINDOWS_DXGI_FLIP")
        && qgetenv("LIBREPAINT_WINDOWS_DXGI_FLIP") == "0") {
        // x = 1 selects the DXGI flip path; extra bit 1 = the switch forced
        // the WGL path and bit 2 = the platform lacked the path.
        KisLatencyProbe::mark("dxgi_present_path", 0, 0, 1);
        qInfo() << "Canvas present path: WGL SwapBuffers (LIBREPAINT_WINDOWS_DXGI_FLIP=0)";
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

KisDxgiFlipPresenter::BeginResult KisDxgiFlipPresenter::beginFrame()
{
    if (!m_backend || m_state == State::Failed) {
        return BeginResult::Fallback;
    }
    if (m_state == State::Frame) {
        return BeginResult::Skip;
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
    KisLatencyProbe::mark("dxgi_lock", double(elapsedUs(timer)));

    m_state = State::Frame;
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
    m_backend->flush();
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

void KisDxgiFlipPresenter::release()
{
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
    // x = the stage that failed: 1 resize, 2 lock, 3 unlock, 4 Present.
    KisLatencyProbe::mark("dxgi_fallback", double(stage));
    qWarning() << "DXGI flip presenter stopped at" << stageName(stage)
               << "; presenting with WGL SwapBuffers for this session";

    if (m_backend) {
        m_backend->release();
        m_backend.reset();
    }
}
