/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

/*
 * The Windows device side of KisDxgiFlipPresenter: a D3D11 device, a
 * FLIP_DISCARD swap chain with a frame latency waitable object on the canvas
 * child HWND, and the swap chain back buffer registered as a GL renderbuffer
 * through WGL_NV_DX_interop2. The canvas draws into the FBO that carries the
 * renderbuffer, so GL reaches the flip model without a copy.
 *
 * The prototype that measured this path is scripts/perf/dxflip-embed on
 * work/dxflip-probe (build/agent-loop/dxflip0-result.md).
 */

#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <GL/gl.h>

#include "opengl/KisDxgiFlipPresenter.h"

#include <QDebug>
#include <QOpenGLContext>
#include <QOpenGLExtraFunctions>
#include <QWindow>
#include <QtGui/qopenglcontext_platform.h>

#include <iterator>

namespace
{
constexpr GLenum kWglAccessWriteDiscard = 0x0002; // WGL_ACCESS_WRITE_DISCARD_NV

using PfnWglDXOpenDeviceNV = HANDLE(WINAPI *)(void *);
using PfnWglDXCloseDeviceNV = BOOL(WINAPI *)(HANDLE);
using PfnWglDXRegisterObjectNV = HANDLE(WINAPI *)(HANDLE, void *, GLuint, GLenum, GLenum);
using PfnWglDXUnregisterObjectNV = BOOL(WINAPI *)(HANDLE, HANDLE);
using PfnWglDXLockObjectsNV = BOOL(WINAPI *)(HANDLE, GLint, HANDLE *);
using PfnWglDXUnlockObjectsNV = BOOL(WINAPI *)(HANDLE, GLint, HANDLE *);
using PfnWglGetExtensionsStringARB = const char *(WINAPI *)(HDC);
using PfnWglGetExtensionsStringEXT = const char *(WINAPI *)(void);

QString hrText(HRESULT hr)
{
    return QStringLiteral("0x%1").arg(static_cast<quint32>(hr), 8, 16, QLatin1Char('0'));
}

class DxgiFlipBackend : public KisDxgiFlipBackend
{
public:
    explicit DxgiFlipBackend(QWindow *window);
    ~DxgiFlipBackend() override;

    bool initialize();

    QSize frameSize() const override;
    bool resize(QSize size) override;
    bool waitReady() override;
    bool lock() override;
    GLuint framebuffer() const override;
    bool unlock() override;
    bool present() override;
    bool beginGpuQuery() override;
    bool gpuQueryDone() override;
    void release() override;

private:
    bool resolveInterop();
    bool createDevice();
    bool createSwapChain();
    bool registerBackBuffer();
    void unregisterInterop();
    bool makeCanvasContextCurrent();

    QWindow *m_window = nullptr;
    HWND m_hwnd = nullptr;
    QOpenGLContext *m_glContext = nullptr;
    QOpenGLExtraFunctions *m_gl = nullptr;
    QSize m_size;

    ID3D11Device *m_device = nullptr;
    ID3D11DeviceContext *m_deviceContext = nullptr;
    IDXGISwapChain1 *m_swapChain = nullptr;
    IDXGISwapChain2 *m_swapChain2 = nullptr;
    ID3D11Texture2D *m_backBuffer = nullptr;
    ID3D11Query *m_gpuQuery = nullptr;
    HANDLE m_dxInterop = nullptr;
    HANDLE m_interopObject = nullptr;
    HANDLE m_waitable = nullptr;

    GLenum m_objectTarget = 0;
    GLuint m_glObject = 0;
    GLuint m_fbo = 0;

    PfnWglDXOpenDeviceNV m_openDevice = nullptr;
    PfnWglDXRegisterObjectNV m_registerObject = nullptr;
    PfnWglDXUnregisterObjectNV m_unregisterObject = nullptr;
    PfnWglDXLockObjectsNV m_lockObjects = nullptr;
    PfnWglDXUnlockObjectsNV m_unlockObjects = nullptr;
    PfnWglDXCloseDeviceNV m_closeDevice = nullptr;
};

DxgiFlipBackend::DxgiFlipBackend(QWindow *window)
    : m_window(window)
    , m_hwnd(reinterpret_cast<HWND>(window->winId()))
{
}

DxgiFlipBackend::~DxgiFlipBackend()
{
    release();
}

bool DxgiFlipBackend::initialize()
{
    if (!m_hwnd) {
        qWarning() << "DXGI flip unavailable: the window has no native handle";
        return false;
    }

    QOpenGLContext *context = QOpenGLContext::currentContext();
    if (!context || !context->nativeInterface<QNativeInterface::QWGLContext>()) {
        qWarning() << "DXGI flip unavailable: no current WGL context";
        return false;
    }
    m_gl = context->extraFunctions();
    if (!m_gl) {
        qWarning() << "DXGI flip unavailable: no GL extra functions";
        return false;
    }
    m_gl->initializeOpenGLFunctions();
    m_glContext = context;

    m_size = frameSize();
    if (m_size.isEmpty()) {
        qWarning() << "DXGI flip unavailable: the window has no client area";
        return false;
    }

    if (!resolveInterop() || !createDevice() || !createSwapChain()
        || !registerBackBuffer()) {
        release();
        return false;
    }
    return true;
}

bool DxgiFlipBackend::resolveInterop()
{
    auto getExtensionsArb = reinterpret_cast<PfnWglGetExtensionsStringARB>(
        wglGetProcAddress("wglGetExtensionsStringARB"));
    HDC hdc = GetDC(m_hwnd);
    QByteArray extensions;
    if (getExtensionsArb && hdc) {
        extensions = getExtensionsArb(hdc);
    }
    if (hdc) {
        ReleaseDC(m_hwnd, hdc);
    }
    if (!extensions.contains("WGL_NV_DX_interop2")) {
        auto getExtensionsExt = reinterpret_cast<PfnWglGetExtensionsStringEXT>(
            wglGetProcAddress("wglGetExtensionsStringEXT"));
        if (getExtensionsExt) {
            extensions += ' ';
            extensions += getExtensionsExt();
        }
    }
    if (!extensions.contains("WGL_NV_DX_interop2")) {
        qWarning() << "DXGI flip unavailable: WGL_NV_DX_interop2 is absent";
        return false;
    }

    m_openDevice = reinterpret_cast<PfnWglDXOpenDeviceNV>(
        wglGetProcAddress("wglDXOpenDeviceNV"));
    m_registerObject = reinterpret_cast<PfnWglDXRegisterObjectNV>(
        wglGetProcAddress("wglDXRegisterObjectNV"));
    m_unregisterObject = reinterpret_cast<PfnWglDXUnregisterObjectNV>(
        wglGetProcAddress("wglDXUnregisterObjectNV"));
    m_lockObjects = reinterpret_cast<PfnWglDXLockObjectsNV>(
        wglGetProcAddress("wglDXLockObjectsNV"));
    m_unlockObjects = reinterpret_cast<PfnWglDXUnlockObjectsNV>(
        wglGetProcAddress("wglDXUnlockObjectsNV"));
    m_closeDevice = reinterpret_cast<PfnWglDXCloseDeviceNV>(
        wglGetProcAddress("wglDXCloseDeviceNV"));
    if (!m_openDevice || !m_registerObject || !m_unregisterObject
        || !m_lockObjects || !m_unlockObjects || !m_closeDevice) {
        qWarning() << "DXGI flip unavailable: WGL_NV_DX_interop entry points are missing";
        return false;
    }

    return true;
}

bool DxgiFlipBackend::createDevice()
{
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0,
    };
    D3D_FEATURE_LEVEL featureLevel = D3D_FEATURE_LEVEL_11_0;
    const HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
        levels, UINT(std::size(levels)), D3D11_SDK_VERSION,
        &m_device, &featureLevel, &m_deviceContext);
    if (FAILED(hr)) {
        qWarning() << "DXGI flip unavailable: D3D11CreateDevice" << hrText(hr);
        return false;
    }

    m_dxInterop = m_openDevice(m_device);
    if (!m_dxInterop) {
        qWarning() << "DXGI flip unavailable: wglDXOpenDeviceNV failed";
        return false;
    }
    return true;
}

bool DxgiFlipBackend::createSwapChain()
{
    IDXGIFactory2 *factory = nullptr;
    HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr) || !factory) {
        qWarning() << "DXGI flip unavailable: CreateDXGIFactory1" << hrText(hr);
        return false;
    }

    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Width = UINT(qMax(1, m_size.width()));
    desc.Height = UINT(qMax(1, m_size.height()));
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.Stereo = FALSE;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    desc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;

    hr = factory->CreateSwapChainForHwnd(m_device, m_hwnd, &desc, nullptr, nullptr,
                                         &m_swapChain);
    if (FAILED(hr)) {
        qWarning() << "DXGI flip unavailable: CreateSwapChainForHwnd" << hrText(hr);
        factory->Release();
        return false;
    }
    factory->Release();

    hr = m_swapChain->QueryInterface(IID_PPV_ARGS(&m_swapChain2));
    if (FAILED(hr)) {
        qWarning() << "DXGI flip unavailable: IDXGISwapChain2" << hrText(hr);
        return false;
    }
    hr = m_swapChain2->SetMaximumFrameLatency(1);
    if (FAILED(hr)) {
        qWarning() << "DXGI flip unavailable: SetMaximumFrameLatency" << hrText(hr);
        return false;
    }
    m_waitable = m_swapChain2->GetFrameLatencyWaitableObject();
    if (!m_waitable) {
        qWarning() << "DXGI flip unavailable: no frame latency waitable object";
        return false;
    }
    return true;
}

bool DxgiFlipBackend::registerBackBuffer()
{
    HRESULT hr = m_swapChain->GetBuffer(0, IID_PPV_ARGS(&m_backBuffer));
    if (FAILED(hr)) {
        qWarning() << "DXGI flip: GetBuffer" << hrText(hr);
        return false;
    }

    m_gl->glGenFramebuffers(1, &m_fbo);

    // A renderbuffer is the direct target for drawing; a driver that refuses
    // the renderbuffer form still usually registers the texture form.
    m_objectTarget = GL_RENDERBUFFER;
    m_gl->glGenRenderbuffers(1, &m_glObject);
    m_interopObject = m_registerObject(m_dxInterop, m_backBuffer, m_glObject,
                                       GL_RENDERBUFFER, kWglAccessWriteDiscard);
    if (!m_interopObject) {
        m_gl->glDeleteRenderbuffers(1, &m_glObject);
        m_glObject = 0;
        m_objectTarget = GL_TEXTURE_2D;
        m_gl->glGenTextures(1, &m_glObject);
        m_interopObject = m_registerObject(m_dxInterop, m_backBuffer, m_glObject,
                                           GL_TEXTURE_2D, kWglAccessWriteDiscard);
        if (!m_interopObject) {
            qWarning() << "DXGI flip: wglDXRegisterObjectNV failed, GetLastError="
                       << GetLastError();
            m_gl->glDeleteTextures(1, &m_glObject);
            m_glObject = 0;
            m_gl->glDeleteFramebuffers(1, &m_fbo);
            m_fbo = 0;
            m_backBuffer->Release();
            m_backBuffer = nullptr;
            return false;
        }
    }

    m_gl->glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
    if (m_objectTarget == GL_RENDERBUFFER) {
        m_gl->glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                        GL_RENDERBUFFER, m_glObject);
    } else {
        m_gl->glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                     GL_TEXTURE_2D, m_glObject, 0);
    }
    const GLenum status = m_gl->glCheckFramebufferStatus(GL_FRAMEBUFFER);
    m_gl->glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        qWarning() << "DXGI flip: framebuffer incomplete 0x"
                   << Qt::hex << status << Qt::dec;
        unregisterInterop();
        return false;
    }
    return true;
}

void DxgiFlipBackend::unregisterInterop()
{
    if (m_gl) {
        m_gl->glBindFramebuffer(GL_FRAMEBUFFER, 0);
        if (m_fbo) {
            m_gl->glDeleteFramebuffers(1, &m_fbo);
            m_fbo = 0;
        }
        if (m_interopObject) {
            m_unregisterObject(m_dxInterop, m_interopObject);
            m_interopObject = nullptr;
        }
        if (m_glObject) {
            if (m_objectTarget == GL_RENDERBUFFER) {
                m_gl->glDeleteRenderbuffers(1, &m_glObject);
            } else if (m_objectTarget == GL_TEXTURE_2D) {
                m_gl->glDeleteTextures(1, &m_glObject);
            }
            m_glObject = 0;
        }
    }
    if (m_backBuffer) {
        m_backBuffer->Release();
        m_backBuffer = nullptr;
    }
    m_objectTarget = 0;
}

QSize DxgiFlipBackend::frameSize() const
{
    RECT rect = {};
    if (!m_hwnd || !GetClientRect(m_hwnd, &rect)) {
        return QSize();
    }
    return QSize(rect.right - rect.left, rect.bottom - rect.top);
}

bool DxgiFlipBackend::resize(QSize size)
{
    if (size.isEmpty()) {
        return false;
    }

    unregisterInterop();
    const HRESULT hr = m_swapChain->ResizeBuffers(
        2, UINT(size.width()), UINT(size.height()), DXGI_FORMAT_UNKNOWN,
        DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT);
    if (FAILED(hr)) {
        qWarning() << "DXGI flip: ResizeBuffers" << hrText(hr);
        return false;
    }
    m_size = size;
    return registerBackBuffer();
}

bool DxgiFlipBackend::waitReady()
{
    return WaitForSingleObjectEx(m_waitable, 0, FALSE) == WAIT_OBJECT_0;
}

bool DxgiFlipBackend::lock()
{
    return m_lockObjects(m_dxInterop, 1, &m_interopObject) != FALSE;
}

GLuint DxgiFlipBackend::framebuffer() const
{
    return m_fbo;
}

bool DxgiFlipBackend::unlock()
{
    // The unlock completes the GL rendering into the interop object, so no
    // separate glFlush() is needed before it.
    return m_unlockObjects(m_dxInterop, 1, &m_interopObject) != FALSE;
}

bool DxgiFlipBackend::present()
{
    // Sync interval 1 queues the frame for the next vertical blank and
    // returns; it does not wait for the display (MsInPresentAPI P50 0.15 ms on
    // the Surface). The frame latency waitable object keeps a second frame
    // from queueing behind it.
    const HRESULT hr = m_swapChain->Present(1, 0);
    if (hr == DXGI_STATUS_OCCLUDED) {
        return true;
    }
    if (FAILED(hr)) {
        qWarning() << "DXGI flip: Present" << hrText(hr);
        return false;
    }
    return true;
}

bool DxgiFlipBackend::beginGpuQuery()
{
    if (!m_deviceContext) {
        return false;
    }
    if (!m_gpuQuery) {
        D3D11_QUERY_DESC desc = {};
        desc.Query = D3D11_QUERY_EVENT;
        const HRESULT hr = m_device->CreateQuery(&desc, &m_gpuQuery);
        if (FAILED(hr)) {
            qWarning() << "DXGI flip: CreateQuery" << hrText(hr);
            return false;
        }
    } else if (m_deviceContext->GetData(m_gpuQuery, nullptr, 0, 0) == S_FALSE) {
        // An event query holds one End at a time; the previous frame's
        // completion has not been seen yet.
        return false;
    }
    // The event query completes when the GPU has finished the commands that
    // lead to the presented frame.
    m_deviceContext->End(m_gpuQuery);
    return true;
}

bool DxgiFlipBackend::gpuQueryDone()
{
    if (!m_deviceContext || !m_gpuQuery) {
        return false;
    }
    // GetData with no flags never blocks; S_FALSE means the GPU is still busy.
    return m_deviceContext->GetData(m_gpuQuery, nullptr, 0, 0) == S_OK;
}

bool DxgiFlipBackend::makeCanvasContextCurrent()
{
    if (!m_glContext) {
        return false;
    }
    if (QOpenGLContext::currentContext() == m_glContext) {
        return true;
    }
    return m_window && m_glContext->makeCurrent(m_window);
}

void DxgiFlipBackend::release()
{
    bool leakedInterop = false;
    if (m_interopObject) {
        if (makeCanvasContextCurrent()) {
            unregisterInterop();
        } else {
            // Unregistering without the GL context would leave a dangling
            // object in the driver. Leak the interop object and everything
            // that holds it; process exit reclaims them.
            qWarning() << "DXGI flip: the canvas context is unavailable; leaking"
                       << "the interop object instead of unregistering it";
            leakedInterop = true;
        }
    }

    if (leakedInterop) {
        m_interopObject = nullptr;
        m_glObject = 0;
        m_fbo = 0;
        m_backBuffer = nullptr;
        m_dxInterop = nullptr;
        m_waitable = nullptr;
        m_swapChain2 = nullptr;
        m_swapChain = nullptr;
        m_gpuQuery = nullptr;
        m_deviceContext = nullptr;
        m_device = nullptr;
        m_gl = nullptr;
        m_glContext = nullptr;
        m_hwnd = nullptr;
        m_window = nullptr;
        return;
    }

    if (m_gpuQuery) {
        m_gpuQuery->Release();
        m_gpuQuery = nullptr;
    }
    if (m_dxInterop) {
        if (m_closeDevice) {
            m_closeDevice(m_dxInterop);
        }
        m_dxInterop = nullptr;
    }
    if (m_waitable) {
        CloseHandle(m_waitable);
        m_waitable = nullptr;
    }
    if (m_swapChain2) {
        m_swapChain2->Release();
        m_swapChain2 = nullptr;
    }
    if (m_swapChain) {
        m_swapChain->Release();
        m_swapChain = nullptr;
    }
    if (m_deviceContext) {
        m_deviceContext->Release();
        m_deviceContext = nullptr;
    }
    if (m_device) {
        m_device->Release();
        m_device = nullptr;
    }
    m_gl = nullptr;
    m_glContext = nullptr;
    m_hwnd = nullptr;
    m_window = nullptr;
}
}

std::unique_ptr<KisDxgiFlipBackend> createDxgiFlipBackend(QWindow *window)
{
    std::unique_ptr<DxgiFlipBackend> backend(new DxgiFlipBackend(window));
    if (!backend->initialize()) {
        return {};
    }
    return backend;
}
