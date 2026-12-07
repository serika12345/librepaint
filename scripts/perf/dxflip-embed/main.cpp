/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Probe: a Qt child window that draws with OpenGL and presents through a
 * DXGI flip-model swap chain created on the child HWND, with the GL drawing
 * reaching the swap chain back buffer through WGL_NV_DX_interop2.
 *
 * The probe exists to measure one decision (2026-12-07): whether the canvas
 * on Windows can keep using OpenGL while presenting through a flip-model
 * swap chain. It changes nothing in the application. See
 * build/agent-loop/dxflip0-spec.md.
 *
 * Modes:
 *   --mode flip1   DXGI flip swap chain, Present(1, 0)
 *   --mode flip0   DXGI flip swap chain, Present(0, 0)
 *   --mode wgl     plain WGL SwapBuffers on the same child window
 *
 * Registration paths for the flip modes:
 *   --register auto    try the swap chain back buffer, then a shared texture
 *   --register direct  register the swap chain back buffer
 *   --register copy    draw into a D3D11 shared texture and CopyResource it
 *                      into the back buffer before Present
 *
 * Every frame logs the QueryPerformanceCounter time and the duration of the
 * wait on the frame latency waitable object, the interop lock, the draw, the
 * interop unlock, the copy and Present.
 */

#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <GL/gl.h>

#include <QApplication>
#include <QCommandLineParser>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QHBoxLayout>
#include <QLabel>
#include <QMainWindow>
#include <QOpenGLContext>
#include <QOpenGLExtraFunctions>
#include <QPushButton>
#include <QScreen>
#include <QStatusBar>
#include <QTextStream>
#include <QTimer>
#include <QToolBar>
#include <QVBoxLayout>
#include <QWindow>
#include <QtGui/qopenglcontext_platform.h>

#include <cstring>
#include <iterator>

namespace {

constexpr GLenum kWglAccessWriteDiscard = 0x0002; // WGL_ACCESS_WRITE_DISCARD_NV

using PfnWglDXOpenDeviceNV = HANDLE(WINAPI *)(void *);
using PfnWglDXCloseDeviceNV = BOOL(WINAPI *)(HANDLE);
using PfnWglDXRegisterObjectNV = HANDLE(WINAPI *)(HANDLE, void *, GLuint, GLenum, GLenum);
using PfnWglDXUnregisterObjectNV = BOOL(WINAPI *)(HANDLE, HANDLE);
using PfnWglDXLockObjectsNV = BOOL(WINAPI *)(HANDLE, GLint, HANDLE *);
using PfnWglDXUnlockObjectsNV = BOOL(WINAPI *)(HANDLE, GLint, HANDLE *);
using PfnWglGetExtensionsStringARB = const char *(WINAPI *)(HDC);

qint64 qpcTicks()
{
    LARGE_INTEGER value;
    QueryPerformanceCounter(&value);
    return value.QuadPart;
}

qint64 qpcFrequency()
{
    LARGE_INTEGER value;
    QueryPerformanceFrequency(&value);
    return value.QuadPart;
}

qint64 ticksToUs(qint64 ticks)
{
    static const qint64 frequency = qpcFrequency();
    return ticks * 1000000 / frequency;
}

qint64 msToTicks(qint64 ms)
{
    static const qint64 frequency = qpcFrequency();
    return ms * frequency / 1000;
}

QString hrText(HRESULT hr)
{
    return QStringLiteral("0x%1").arg(static_cast<quint32>(hr), 8, 16, QLatin1Char('0'));
}

QString clean(QString text)
{
    return text.replace(QLatin1Char(','), QLatin1Char(';'))
        .replace(QLatin1Char('\n'), QLatin1Char(' '));
}

class FrameLog
{
public:
    bool open(const QString &path)
    {
        m_file.setFileName(path);
        if (!m_file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
            return false;
        }
        m_stream.setDevice(&m_file);
        return true;
    }

    void line(const QString &text)
    {
        m_stream << text << '\n';
        m_stream.flush();
    }

    bool isOpen() const { return m_file.isOpen(); }

private:
    QFile m_file;
    QTextStream m_stream;
};

struct Options
{
    QString mode = QStringLiteral("flip1");
    QString registration = QStringLiteral("auto");
    int seconds = 60;
    int delayMs = 3000;
    int bursts = 0;
    int burstMs = 2000;
    int idleMs = 1000;
    bool layoutCheck = false;
    QString logPath;
    QString goFile;
};

class FlipCanvas : public QWindow
{
public:
    explicit FlipCanvas(const Options &options)
        : m_options(options)
    {
        // The same surface setup as the application's child canvas window:
        // a native OpenGL surface inside a window container, without focus.
        setSurfaceType(QSurface::OpenGLSurface);
        setFlag(Qt::WindowDoesNotAcceptFocus);
        QSurfaceFormat surfaceFormat = QSurfaceFormat::defaultFormat();
        surfaceFormat.setSwapInterval(1);
        setFormat(surfaceFormat);
    }

    ~FlipCanvas() override
    {
        if (m_context && m_context->isValid()) {
            m_context->makeCurrent(this);
            if (m_glReady) {
                unregisterInterop();
            }
            m_context->doneCurrent();
        }
        releaseGl();
        releaseD3d();
    }

    bool start();
    void beginMeasurement();
    void noteLayoutStep(const QString &step, const QMainWindow *window);

    bool running() const { return m_running; }
    QString failure() const { return m_failure; }

protected:
    void exposeEvent(QExposeEvent *) override;
    void resizeEvent(QResizeEvent *) override;

private:
    void initGl();
    bool initD3d();
    bool createSwapChain();
    bool registerInterop();
    bool createSharedTexture();
    void unregisterInterop();
    void releaseD3d();
    void releaseGl();
    void frame();
    void drawFrame(qint64 index);
    void resizeSwapChain();
    void waitForGo();
    void logInit(const QString &key, const QString &value);
    void fail(const QString &message);

    HWND windowHandle() const { return reinterpret_cast<HWND>(const_cast<FlipCanvas *>(this)->winId()); }
    QSize pixelSize() const;

    Options m_options;
    FrameLog m_log;
    QOpenGLContext *m_context = nullptr;
    QOpenGLExtraFunctions *m_gl = nullptr;

    ID3D11Device *m_device = nullptr;
    ID3D11DeviceContext *m_deviceContext = nullptr;
    IDXGISwapChain1 *m_swapChain = nullptr;
    IDXGISwapChain2 *m_swapChain2 = nullptr;
    ID3D11Texture2D *m_backBuffer = nullptr;
    ID3D11Texture2D *m_sharedTexture = nullptr;
    HANDLE m_dxInterop = nullptr;
    HANDLE m_interopObject = nullptr;
    HANDLE m_waitable = nullptr;
    GLuint m_glTexture = 0;
    GLuint m_fbo = 0;
    D3D_FEATURE_LEVEL m_featureLevel = D3D_FEATURE_LEVEL_11_0;

    PfnWglDXRegisterObjectNV m_registerObject = nullptr;
    PfnWglDXUnregisterObjectNV m_unregisterObject = nullptr;
    PfnWglDXLockObjectsNV m_lockObjects = nullptr;
    PfnWglDXUnlockObjectsNV m_unlockObjects = nullptr;
    PfnWglDXCloseDeviceNV m_closeDevice = nullptr;

    bool m_glReady = false;
    bool m_d3dReady = false;
    bool m_directRegistration = false;
    bool m_usingCopy = false;
    bool m_allowTearing = false;
    bool m_running = false;
    bool m_started = false;
    bool m_resizePending = false;
    qint64 m_frameIndex = 0;
    qint64 m_measureStart = 0;
    qint64 m_burstStart = 0;
    int m_burstIndex = 0;
    int m_burstFrames = 0;
    bool m_inBurst = false;
    QString m_failure;
};

QSize FlipCanvas::pixelSize() const
{
    RECT rect = {};
    const HWND hwnd = windowHandle();
    if (hwnd && GetClientRect(hwnd, &rect)) {
        return QSize(rect.right - rect.left, rect.bottom - rect.top);
    }
    return size() * devicePixelRatio();
}

void FlipCanvas::logInit(const QString &key, const QString &value)
{
    m_log.line(QStringLiteral("init,%1,%2").arg(clean(key), clean(value)));
}

void FlipCanvas::fail(const QString &message)
{
    m_failure = message;
    logInit(QStringLiteral("error"), message);
    m_running = false;
    QCoreApplication::exit(1);
}

bool FlipCanvas::start()
{
    if (m_started) {
        return m_running;
    }
    m_started = true;
    if (!m_log.open(m_options.logPath)) {
        m_failure = QStringLiteral("cannot open %1").arg(m_options.logPath);
        return false;
    }
    logInit(QStringLiteral("mode"), m_options.mode);
    logInit(QStringLiteral("register_request"), m_options.registration);
    logInit(QStringLiteral("qt_platform"), QApplication::platformName());
    logInit(QStringLiteral("dpr"), QString::number(devicePixelRatio()));
    logInit(QStringLiteral("qpc_frequency"), QString::number(qpcFrequency()));
    logInit(QStringLiteral("requested_size"), QStringLiteral("%1x%2").arg(size().width()).arg(size().height()));

    const HWND hwnd = windowHandle();
    if (!hwnd) {
        fail(QStringLiteral("no native window"));
        return false;
    }
    logInit(QStringLiteral("hwnd"), QStringLiteral("0x%1").arg(reinterpret_cast<quintptr>(hwnd), 0, 16));
    logInit(QStringLiteral("pixel_size"), QStringLiteral("%1x%2").arg(pixelSize().width()).arg(pixelSize().height()));
    logInit(QStringLiteral("swap_interval"), QString::number(format().swapInterval()));

    if (m_options.mode != QStringLiteral("wgl")) {
        if (!initD3d() || !createSwapChain()) {
            return false;
        }
    }

    initGl();
    if (!m_glReady) {
        return false;
    }

    if (m_options.mode != QStringLiteral("wgl") && !registerInterop()) {
        return false;
    }

    m_running = true;
    logInit(QStringLiteral("start_ack"), QString::number(QDateTime::currentMSecsSinceEpoch()));
    return true;
}

bool FlipCanvas::initD3d()
{
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0,
    };
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
                                   levels, UINT(std::size(levels)), D3D11_SDK_VERSION,
                                   &m_device, &m_featureLevel, &m_deviceContext);
    if (FAILED(hr)) {
        fail(QStringLiteral("D3D11CreateDevice %1").arg(hrText(hr)));
        return false;
    }
    logInit(QStringLiteral("d3d_feature_level"), QString::number(int(m_featureLevel), 16));

    IDXGIDevice *dxgiDevice = nullptr;
    if (SUCCEEDED(m_device->QueryInterface(IID_PPV_ARGS(&dxgiDevice)))) {
        IDXGIAdapter *adapter = nullptr;
        if (SUCCEEDED(dxgiDevice->GetAdapter(&adapter))) {
            DXGI_ADAPTER_DESC desc = {};
            if (SUCCEEDED(adapter->GetDesc(&desc))) {
                logInit(QStringLiteral("d3d_adapter"), QString::fromWCharArray(desc.Description));
                logInit(QStringLiteral("d3d_adapter_luid"),
                        QStringLiteral("%1:%2").arg(quint32(desc.AdapterLuid.HighPart)).arg(quint32(desc.AdapterLuid.LowPart)));
            }
            adapter->Release();
        }
        dxgiDevice->Release();
    }
    m_d3dReady = true;
    return true;
}

bool FlipCanvas::createSwapChain()
{
    IDXGIFactory2 *factory = nullptr;
    HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        fail(QStringLiteral("CreateDXGIFactory1 %1").arg(hrText(hr)));
        return false;
    }

    const QSize pixels = pixelSize();
    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Width = UINT(qMax(1, pixels.width()));
    desc.Height = UINT(qMax(1, pixels.height()));
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.Stereo = FALSE;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    desc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT
        | DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;

    hr = factory->CreateSwapChainForHwnd(m_device, windowHandle(), &desc, nullptr, nullptr, &m_swapChain);
    if (FAILED(hr) && desc.Flags != DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT) {
        logInit(QStringLiteral("allow_tearing"), QStringLiteral("swap chain creation failed %1; retrying without").arg(hrText(hr)));
        desc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
        hr = factory->CreateSwapChainForHwnd(m_device, windowHandle(), &desc, nullptr, nullptr, &m_swapChain);
        m_allowTearing = false;
    } else {
        m_allowTearing = SUCCEEDED(hr);
    }
    factory->Release();
    if (FAILED(hr)) {
        fail(QStringLiteral("CreateSwapChainForHwnd %1").arg(hrText(hr)));
        return false;
    }

    hr = m_swapChain->QueryInterface(IID_PPV_ARGS(&m_swapChain2));
    if (FAILED(hr)) {
        fail(QStringLiteral("IDXGISwapChain2 %1").arg(hrText(hr)));
        return false;
    }
    hr = m_swapChain2->SetMaximumFrameLatency(1);
    if (FAILED(hr)) {
        fail(QStringLiteral("SetMaximumFrameLatency %1").arg(hrText(hr)));
        return false;
    }
    m_waitable = m_swapChain2->GetFrameLatencyWaitableObject();
    if (!m_waitable) {
        fail(QStringLiteral("no frame latency waitable object"));
        return false;
    }
    logInit(QStringLiteral("swap_effect"), QStringLiteral("FLIP_DISCARD"));
    logInit(QStringLiteral("swap_buffer_count"), QStringLiteral("2"));
    logInit(QStringLiteral("max_frame_latency"), QStringLiteral("1"));
    logInit(QStringLiteral("allow_tearing"), m_allowTearing ? QStringLiteral("present") : QStringLiteral("absent"));
    logInit(QStringLiteral("swap_size"), QStringLiteral("%1x%2").arg(desc.Width).arg(desc.Height));
    return true;
}

void FlipCanvas::initGl()
{
    m_context = new QOpenGLContext(this);
    m_context->setFormat(format());
    if (!m_context->create()) {
        fail(QStringLiteral("QOpenGLContext::create failed"));
        return;
    }
    if (!m_context->makeCurrent(this)) {
        fail(QStringLiteral("QOpenGLContext::makeCurrent failed"));
        return;
    }
    m_gl = m_context->extraFunctions();
    m_gl->initializeOpenGLFunctions();

    const char *renderer = reinterpret_cast<const char *>(glGetString(GL_RENDERER));
    const char *version = reinterpret_cast<const char *>(glGetString(GL_VERSION));
    const char *vendor = reinterpret_cast<const char *>(glGetString(GL_VENDOR));
    logInit(QStringLiteral("gl_renderer"), QString::fromLatin1(renderer ? renderer : "null"));
    logInit(QStringLiteral("gl_version"), QString::fromLatin1(version ? version : "null"));
    logInit(QStringLiteral("gl_vendor"), QString::fromLatin1(vendor ? vendor : "null"));

    auto *wgl = m_context->nativeInterface<QNativeInterface::QWGLContext>();
    const HGLRC nativeContext = wgl ? wgl->nativeContext() : nullptr;
    logInit(QStringLiteral("wgl_native_context"), nativeContext ? QStringLiteral("present") : QStringLiteral("absent"));
    if (!nativeContext) {
        fail(QStringLiteral("no native WGL context"));
        return;
    }

    if (m_options.mode != QStringLiteral("wgl")) {
        HDC hdc = GetDC(windowHandle());
        auto getExtensions = reinterpret_cast<PfnWglGetExtensionsStringARB>(wglGetProcAddress("wglGetExtensionsStringARB"));
        const QString extensions = getExtensions && hdc ? QString::fromLatin1(getExtensions(hdc)) : QString();
        logInit(QStringLiteral("wgl_extensions"), extensions);
        logInit(QStringLiteral("wgl_nv_dx_interop2"),
                extensions.contains(QStringLiteral("WGL_NV_DX_interop2")) ? QStringLiteral("present")
                                                                            : QStringLiteral("absent"));
        if (hdc) {
            ReleaseDC(windowHandle(), hdc);
        }

        m_registerObject = reinterpret_cast<PfnWglDXRegisterObjectNV>(wglGetProcAddress("wglDXRegisterObjectNV"));
        m_unregisterObject = reinterpret_cast<PfnWglDXUnregisterObjectNV>(wglGetProcAddress("wglDXUnregisterObjectNV"));
        m_lockObjects = reinterpret_cast<PfnWglDXLockObjectsNV>(wglGetProcAddress("wglDXLockObjectsNV"));
        m_unlockObjects = reinterpret_cast<PfnWglDXUnlockObjectsNV>(wglGetProcAddress("wglDXUnlockObjectsNV"));
        m_closeDevice = reinterpret_cast<PfnWglDXCloseDeviceNV>(wglGetProcAddress("wglDXCloseDeviceNV"));
        auto openDevice = reinterpret_cast<PfnWglDXOpenDeviceNV>(wglGetProcAddress("wglDXOpenDeviceNV"));
        if (!m_registerObject || !m_unregisterObject || !m_lockObjects || !m_unlockObjects || !openDevice) {
            fail(QStringLiteral("WGL_NV_DX_interop entry points missing"));
            return;
        }
        m_dxInterop = openDevice(m_device);
        if (!m_dxInterop) {
            fail(QStringLiteral("wglDXOpenDeviceNV failed"));
            return;
        }
        logInit(QStringLiteral("dx_interop_device"), QStringLiteral("open"));
    }

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    m_glReady = true;
}

bool FlipCanvas::createSharedTexture()
{
    const QSize pixels = pixelSize();
    if (m_sharedTexture) {
        return true;
    }
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = UINT(qMax(1, pixels.width()));
    desc.Height = UINT(qMax(1, pixels.height()));
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
    const HRESULT hr = m_device->CreateTexture2D(&desc, nullptr, &m_sharedTexture);
    if (FAILED(hr)) {
        fail(QStringLiteral("CreateTexture2D shared %1").arg(hrText(hr)));
        return false;
    }
    logInit(QStringLiteral("shared_texture"), QStringLiteral("%1x%2").arg(desc.Width).arg(desc.Height));
    return true;
}

bool FlipCanvas::registerInterop()
{
    if (!m_glReady || !m_d3dReady) {
        return false;
    }
    m_directRegistration = false;
    m_usingCopy = false;

    const bool wantDirect = m_options.registration == QStringLiteral("direct")
        || m_options.registration == QStringLiteral("auto");
    bool directFailed = false;
    if (wantDirect) {
        HRESULT hr = m_swapChain->GetBuffer(0, IID_PPV_ARGS(&m_backBuffer));
        if (FAILED(hr)) {
            fail(QStringLiteral("GetBuffer %1").arg(hrText(hr)));
            return false;
        }
        m_gl->glGenTextures(1, &m_glTexture);
        m_interopObject = m_registerObject(m_dxInterop, m_backBuffer, m_glTexture, GL_TEXTURE_2D,
                                           kWglAccessWriteDiscard);
        if (m_interopObject) {
            m_directRegistration = true;
            m_usingCopy = false;
            logInit(QStringLiteral("registration"), QStringLiteral("direct swap chain back buffer"));
        } else {
            directFailed = true;
            logInit(QStringLiteral("registration_direct"),
                    QStringLiteral("failed, GetLastError=%1").arg(GetLastError()));
            m_gl->glDeleteTextures(1, &m_glTexture);
            m_glTexture = 0;
            m_backBuffer->Release();
            m_backBuffer = nullptr;
        }
    }

    if (!m_directRegistration) {
        if (m_options.registration == QStringLiteral("direct")) {
            fail(QStringLiteral("direct registration of the swap chain back buffer failed"));
            return false;
        }
        if (!createSharedTexture()) {
            return false;
        }
        HRESULT bufferResult = m_swapChain->GetBuffer(0, IID_PPV_ARGS(&m_backBuffer));
        if (FAILED(bufferResult)) {
            fail(QStringLiteral("GetBuffer for the copy %1").arg(hrText(bufferResult)));
            return false;
        }
        m_gl->glGenTextures(1, &m_glTexture);
        m_interopObject = m_registerObject(m_dxInterop, m_sharedTexture, m_glTexture, GL_TEXTURE_2D,
                                           kWglAccessWriteDiscard);
        if (!m_interopObject) {
            fail(QStringLiteral("wglDXRegisterObjectNV shared texture failed, GetLastError=%1")
                     .arg(GetLastError()));
            return false;
        }
        m_usingCopy = true;
        logInit(QStringLiteral("registration"),
                directFailed ? QStringLiteral("copy through shared texture (direct failed)")
                             : QStringLiteral("copy through shared texture"));
    }

    m_gl->glGenFramebuffers(1, &m_fbo);
    m_gl->glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
    m_gl->glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_glTexture, 0);
    const GLenum status = m_gl->glCheckFramebufferStatus(GL_FRAMEBUFFER);
    m_gl->glBindFramebuffer(GL_FRAMEBUFFER, 0);
    logInit(QStringLiteral("fbo_status"),
            status == GL_FRAMEBUFFER_COMPLETE ? QStringLiteral("complete")
            : QStringLiteral("incomplete 0x%1").arg(status, 0, 16));
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        fail(QStringLiteral("framebuffer incomplete"));
        return false;
    }
    return true;
}

void FlipCanvas::unregisterInterop()
{
    if (m_fbo) {
        m_gl->glDeleteFramebuffers(1, &m_fbo);
        m_fbo = 0;
    }
    if (m_interopObject) {
        m_unregisterObject(m_dxInterop, m_interopObject);
        m_interopObject = nullptr;
    }
    if (m_glTexture) {
        m_gl->glDeleteTextures(1, &m_glTexture);
        m_glTexture = 0;
    }
    if (m_backBuffer) {
        m_backBuffer->Release();
        m_backBuffer = nullptr;
    }
    m_directRegistration = false;
    m_usingCopy = false;
}

void FlipCanvas::releaseGl()
{
    if (m_context && m_context->surface() == this
        && QOpenGLContext::currentContext() == m_context) {
        m_context->doneCurrent();
    }
    delete m_context;
    m_context = nullptr;
}

void FlipCanvas::releaseD3d()
{
    if (m_waitable) {
        CloseHandle(m_waitable);
        m_waitable = nullptr;
    }
    if (m_sharedTexture) {
        m_sharedTexture->Release();
        m_sharedTexture = nullptr;
    }
    if (m_swapChain2) {
        m_swapChain2->Release();
        m_swapChain2 = nullptr;
    }
    if (m_swapChain) {
        m_swapChain->Release();
        m_swapChain = nullptr;
    }
    if (m_dxInterop && m_closeDevice) {
        m_closeDevice(m_dxInterop);
        m_dxInterop = nullptr;
    }
    if (m_deviceContext) {
        m_deviceContext->Release();
        m_deviceContext = nullptr;
    }
    if (m_device) {
        m_device->Release();
        m_device = nullptr;
    }
}

void FlipCanvas::exposeEvent(QExposeEvent *)
{
    if (isExposed() && !m_started) {
        start();
        if (m_running) {
            m_measureStart = qpcTicks();
            if (!m_options.goFile.isEmpty()) {
                m_log.line(QStringLiteral("wait,go_file,%1").arg(clean(m_options.goFile)));
                waitForGo();
            } else {
                beginMeasurement();
            }
        }
    }
}

void FlipCanvas::beginMeasurement()
{
    m_measureStart = qpcTicks();
    m_burstIndex = 0;
    m_burstStart = m_measureStart;
    m_inBurst = true;
    m_burstFrames = 0;
    m_log.line(QStringLiteral("measure,start,%1,%2").arg(m_burstIndex).arg(m_measureStart));
    QTimer::singleShot(0, this, [this] { frame(); });
}

void FlipCanvas::resizeEvent(QResizeEvent *)
{
    if (m_options.mode != QStringLiteral("wgl") && m_glReady) {
        m_resizePending = true;
    }
}

void FlipCanvas::resizeSwapChain()
{
    m_resizePending = false;
    const QSize pixels = pixelSize();
    if (pixels.isEmpty()) {
        return;
    }
    m_log.line(QStringLiteral("resize,%1,%2,%3").arg(pixels.width()).arg(pixels.height()).arg(qpcTicks()));
    unregisterInterop();
    if (m_sharedTexture) {
        m_sharedTexture->Release();
        m_sharedTexture = nullptr;
    }
    HRESULT hr = m_swapChain->ResizeBuffers(2, UINT(pixels.width()), UINT(pixels.height()),
                                            DXGI_FORMAT_UNKNOWN,
                                            DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT
                                                | (m_allowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0));
    if (FAILED(hr)) {
        fail(QStringLiteral("ResizeBuffers %1").arg(hrText(hr)));
        return;
    }
    if (!registerInterop()) {
        return;
    }
}

void FlipCanvas::drawFrame(qint64 index)
{
    RECT rect = {};
    GetClientRect(windowHandle(), &rect);
    const int width = qMax(1, int(rect.right - rect.left));
    const int height = qMax(1, int(rect.bottom - rect.top));
    const int barWidth = qMin(240, qMax(1, width / 4));
    const int x = int(index % qMax(1, width - barWidth));

    const bool flip = m_options.mode != QStringLiteral("wgl");
    if (flip) {
        m_gl->glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
    } else {
        m_gl->glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    m_gl->glViewport(0, 0, width, height);
    glClearColor(0.07f, 0.09f, 0.12f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0.0, width, 0.0, height, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();

    // One pixel column per frame.
    glColor3f(0.95f, 0.45f, 0.10f);
    glBegin(GL_QUADS);
    glVertex2f(float(x), 100.0f);
    glVertex2f(float(x + barWidth), 100.0f);
    glVertex2f(float(x + barWidth), 340.0f);
    glVertex2f(float(x), 340.0f);
    glEnd();

    glColor3f(0.20f, 0.75f, 0.55f);
    glBegin(GL_QUADS);
    glVertex2f(40.0f, float(height) - 120.0f);
    glVertex2f(360.0f, float(height) - 120.0f);
    glVertex2f(360.0f, float(height) - 40.0f);
    glVertex2f(40.0f, float(height) - 40.0f);
    glEnd();
    glFlush();

    if (m_options.mode != QStringLiteral("wgl")) {
        m_gl->glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
}

void FlipCanvas::frame()
{
    if (!m_running) {
        return;
    }
    if (!m_context->makeCurrent(this)) {
        fail(QStringLiteral("makeCurrent failed in the frame loop"));
        return;
    }
    if (m_resizePending) {
        resizeSwapChain();
        if (!m_running) {
            return;
        }
    }

    const bool flip = m_options.mode != QStringLiteral("wgl");
    qint64 wait = 0;
    qint64 lock = 0;
    qint64 draw = 0;
    qint64 unlock = 0;
    qint64 copy = 0;
    qint64 present = 0;
    HRESULT presentResult = S_OK;
    const qint64 frameQpc = qpcTicks();

    if (flip) {
        const qint64 t0 = qpcTicks();
        const DWORD result = WaitForSingleObjectEx(m_waitable, 1000, FALSE);
        wait = ticksToUs(qpcTicks() - t0);
        if (result != WAIT_OBJECT_0) {
            fail(QStringLiteral("frame latency wait %1").arg(result));
            return;
        }
        const qint64 l0 = qpcTicks();
        if (!m_lockObjects(m_dxInterop, 1, &m_interopObject)) {
            fail(QStringLiteral("wglDXLockObjectsNV failed, GetLastError=%1").arg(GetLastError()));
            return;
        }
        lock = ticksToUs(qpcTicks() - l0);

        const qint64 d0 = qpcTicks();
        drawFrame(m_frameIndex);
        draw = ticksToUs(qpcTicks() - d0);

        const qint64 u0 = qpcTicks();
        if (!m_unlockObjects(m_dxInterop, 1, &m_interopObject)) {
            fail(QStringLiteral("wglDXUnlockObjectsNV failed, GetLastError=%1").arg(GetLastError()));
            return;
        }
        unlock = ticksToUs(qpcTicks() - u0);

        const qint64 p0 = qpcTicks();
        if (m_usingCopy) {
            m_deviceContext->CopyResource(m_backBuffer, m_sharedTexture);
        }
        const qint64 c0 = qpcTicks();
        copy = ticksToUs(c0 - p0);
        const int syncInterval = m_options.mode == QStringLiteral("flip0") ? 0 : 1;
        const UINT presentFlags = syncInterval == 0 && m_allowTearing ? DXGI_PRESENT_ALLOW_TEARING : 0;
        presentResult = m_swapChain->Present(UINT(syncInterval), presentFlags);
        present = ticksToUs(qpcTicks() - c0);
        if (presentResult == DXGI_STATUS_OCCLUDED) {
            m_log.line(QStringLiteral("occluded,%1").arg(qpcTicks()));
        } else if (FAILED(presentResult)) {
            fail(QStringLiteral("Present %1").arg(hrText(presentResult)));
            return;
        }
    } else {
        const qint64 d0 = qpcTicks();
        drawFrame(m_frameIndex);
        draw = ticksToUs(qpcTicks() - d0);
        const qint64 p0 = qpcTicks();
        m_context->swapBuffers(this);
        present = ticksToUs(qpcTicks() - p0);
    }

    m_log.line(QStringLiteral("frame,%1,%2,%3,%4,%5,%6,%7,%8,%9,%10,%11")
                   .arg(m_frameIndex)
                   .arg(m_burstIndex)
                   .arg(m_burstFrames)
                   .arg(frameQpc)
                   .arg(wait)
                   .arg(lock)
                   .arg(draw)
                   .arg(unlock)
                   .arg(copy)
                   .arg(present)
                   .arg(quint32(presentResult)));

    ++m_frameIndex;
    ++m_burstFrames;

    const qint64 now = qpcTicks();
    if (m_options.bursts > 0) {
        const qint64 burstTicks = msToTicks(m_options.burstMs);
        if (m_inBurst && now - m_burstStart >= burstTicks) {
            m_inBurst = false;
            m_log.line(QStringLiteral("burst,end,%1,%2").arg(m_burstIndex).arg(now));
            const int idleMs = m_options.idleMs;
            const int next = m_burstIndex + 1;
            QTimer::singleShot(idleMs, this, [this, next] {
                if (!m_running) {
                    return;
                }
                if (next >= m_options.bursts) {
                    m_log.line(QStringLiteral("measure,end,%1").arg(qpcTicks()));
                    m_running = false;
                    QCoreApplication::quit();
                    return;
                }
                m_burstIndex = next;
                m_burstFrames = 0;
                m_burstStart = qpcTicks();
                m_inBurst = true;
                m_log.line(QStringLiteral("burst,start,%1,%2").arg(m_burstIndex).arg(m_burstStart));
                frame();
            });
            return;
        }
        if (!m_inBurst) {
            return;
        }
        if (m_burstIndex >= m_options.bursts) {
            m_log.line(QStringLiteral("measure,end,%1").arg(now));
            m_running = false;
            QCoreApplication::quit();
            return;
        }
    } else if (now - m_measureStart >= qint64(m_options.seconds) * qpcFrequency()) {
        m_log.line(QStringLiteral("measure,end,%1").arg(now));
        m_running = false;
        QCoreApplication::quit();
        return;
    }

    QTimer::singleShot(0, this, [this] { frame(); });
}

void FlipCanvas::waitForGo()
{
    // The runner starts PresentMon first and creates the go file (or the
    // delay expires) so the measurement covers the whole run.
    if (!m_running) {
        return;
    }
    QFile go(m_options.goFile);
    if (go.exists()) {
        m_log.line(QStringLiteral("go,%1").arg(qpcTicks()));
        beginMeasurement();
        return;
    }
    if (m_measureStart && qpcTicks() - m_measureStart > msToTicks(m_options.delayMs)) {
        m_log.line(QStringLiteral("go,timeout,%1").arg(qpcTicks()));
        beginMeasurement();
        return;
    }
    QTimer::singleShot(50, this, [this] { waitForGo(); });
}

void FlipCanvas::noteLayoutStep(const QString &step, const QMainWindow *window)
{
    if (!m_log.isOpen()) {
        return;
    }
    const HWND child = windowHandle();
    const HWND top = reinterpret_cast<HWND>(window->winId());
    const HWND parent = GetParent(child);
    const HWND root = GetAncestor(child, GA_ROOT);
    RECT childRect = {};
    GetWindowRect(child, &childRect);
    m_log.line(QStringLiteral("layout,%1,w=%2,h=%3,child=0x%4,parent=0x%5,root_is_top=%6,is_child=%7,rect=%8,%9,%10,%11")
                   .arg(step)
                   .arg(window->width())
                   .arg(window->height())
                   .arg(reinterpret_cast<quintptr>(child), 0, 16)
                   .arg(reinterpret_cast<quintptr>(parent), 0, 16)
                   .arg(root == top ? 1 : 0)
                   .arg(IsChild(top, child) ? 1 : 0)
                   .arg(childRect.left)
                   .arg(childRect.top)
                   .arg(childRect.right)
                   .arg(childRect.bottom));
}

} // namespace

int main(int argc, char **argv)
{
    QApplication application(argc, argv);
    QApplication::setApplicationName(QStringLiteral("dxflip_embed"));

    QCommandLineParser parser;
    parser.addHelpOption();
    const QCommandLineOption modeOption(QStringLiteral("mode"),
                                        QStringLiteral("flip1, flip0 or wgl"),
                                        QStringLiteral("mode"), QStringLiteral("flip1"));
    const QCommandLineOption registerOption(QStringLiteral("register"),
                                            QStringLiteral("auto, direct or copy"),
                                            QStringLiteral("path"), QStringLiteral("auto"));
    const QCommandLineOption secondsOption(QStringLiteral("seconds"),
                                           QStringLiteral("measurement seconds"),
                                           QStringLiteral("seconds"), QStringLiteral("60"));
    const QCommandLineOption delayOption(QStringLiteral("delay"),
                                         QStringLiteral("milliseconds before drawing starts"),
                                         QStringLiteral("ms"), QStringLiteral("3000"));
    const QCommandLineOption goOption(QStringLiteral("go-file"),
                                      QStringLiteral("wait for this file before drawing"),
                                      QStringLiteral("path"));
    const QCommandLineOption burstsOption(QStringLiteral("bursts"),
                                          QStringLiteral("number of burst/idle cycles"),
                                          QStringLiteral("count"), QStringLiteral("0"));
    const QCommandLineOption burstOption(QStringLiteral("burst-ms"),
                                         QStringLiteral("drawing time per burst"),
                                         QStringLiteral("ms"), QStringLiteral("2000"));
    const QCommandLineOption idleOption(QStringLiteral("idle-ms"),
                                        QStringLiteral("idle time between bursts"),
                                        QStringLiteral("ms"), QStringLiteral("1000"));
    const QCommandLineOption layoutOption(QStringLiteral("layout-check"),
                                          QStringLiteral("move and resize the window, then quit"));
    const QCommandLineOption logOption(QStringLiteral("log"),
                                       QStringLiteral("CSV log path"),
                                       QStringLiteral("path"));
    parser.addOptions({modeOption, registerOption, secondsOption, delayOption, goOption,
                       burstsOption, burstOption, idleOption, layoutOption, logOption});
    parser.process(application);

    Options options;
    options.mode = parser.value(modeOption);
    options.registration = parser.value(registerOption);
    options.seconds = parser.value(secondsOption).toInt();
    options.delayMs = parser.value(delayOption).toInt();
    options.goFile = parser.value(goOption);
    options.bursts = parser.value(burstsOption).toInt();
    options.burstMs = parser.value(burstOption).toInt();
    options.idleMs = parser.value(idleOption).toInt();
    options.layoutCheck = parser.isSet(layoutOption);
    options.logPath = parser.value(logOption);
    if (options.logPath.isEmpty()) {
        options.logPath = QStringLiteral("dxflip.log");
    }
    if (options.mode != QStringLiteral("flip1") && options.mode != QStringLiteral("flip0")
        && options.mode != QStringLiteral("wgl")) {
        qFatal("unknown mode %s", qPrintable(options.mode));
    }
    if (options.registration != QStringLiteral("auto") && options.registration != QStringLiteral("direct")
        && options.registration != QStringLiteral("copy")) {
        qFatal("unknown registration %s", qPrintable(options.registration));
    }

    QMainWindow window;
    window.setWindowTitle(QStringLiteral("dxflip embed probe - %1").arg(options.mode));
    auto *central = new QWidget(&window);
    auto *layout = new QVBoxLayout(central);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(6);

    auto *toolbar = new QToolBar(central);
    toolbar->setMovable(false);
    toolbar->addWidget(new QLabel(QStringLiteral(" hover the widgets around the canvas "), toolbar));
    auto *first = new QPushButton(QStringLiteral("button one"), toolbar);
    auto *second = new QPushButton(QStringLiteral("button two"), toolbar);
    toolbar->addWidget(first);
    toolbar->addWidget(second);
    layout->addWidget(toolbar);

    auto *canvas = new FlipCanvas(options);
    canvas->setFlag(Qt::WindowDoesNotAcceptFocus);
    QWidget *container = QWidget::createWindowContainer(canvas, central);
    container->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    container->setMinimumSize(320, 200);
    layout->addWidget(container, 1);

    auto *bottom = new QHBoxLayout;
    bottom->addWidget(new QLabel(QStringLiteral("left label"), central));
    bottom->addWidget(new QPushButton(QStringLiteral("bottom button"), central));
    bottom->addStretch(1);
    bottom->addWidget(new QLabel(QStringLiteral("right label"), central));
    layout->addLayout(bottom);

    window.setCentralWidget(central);
    window.statusBar()->showMessage(QStringLiteral("mode %1, register %2")
                                        .arg(options.mode, options.registration));

    const QRect screen = window.screen()->availableGeometry();
    window.resize(screen.size() * 0.8);
    window.move(screen.center() - window.rect().center());
    window.show();
    window.raise();
    window.activateWindow();

    if (options.layoutCheck) {
        const QRect initial = window.geometry();
        QTimer::singleShot(1400, &window, [&window, canvas] {
            window.move(window.pos() + QPoint(-120, -40));
            canvas->noteLayoutStep(QStringLiteral("moved"), &window);
        });
        QTimer::singleShot(2800, &window, [&window, canvas, initial] {
            window.resize(qMax(700, initial.width() * 9 / 10), qMax(500, initial.height() * 9 / 10));
            canvas->noteLayoutStep(QStringLiteral("resized"), &window);
        });
        QTimer::singleShot(4200, &window, [&window, canvas, initial] {
            window.setGeometry(initial);
            canvas->noteLayoutStep(QStringLiteral("restored"), &window);
        });
        QTimer::singleShot(6000, &application, [] { QCoreApplication::quit(); });
    }

    const int result = application.exec();
    return result;
}
