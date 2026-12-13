/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "opengl/KisOpenGLChildWindowCanvas.h"

#include <KisLatencyProbe.h>
#include <KisPredictionHorizonEstimator.h>

#include <memory>
#ifdef LIBREPAINT_WAYLAND_PRESENTATION_PROBE
#include "opengl/KisWaylandPresentationProbe.h"
#endif

#include "KisQStringListFwd.h"
#include "KisWraparoundAxis.h"
#ifdef Q_OS_ANDROID
#include "opengl/KisAndroidPresentationProbe.h"
#include "opengl/KisAndroidFrontBufferInkProbe.h"
#include "opengl/KisAndroidFrontBufferBlitRegion.h"
#include <KisFramePullClock.h>
#include <KisL1Switches.h>
#endif
#include "canvas/KisDisplayConfig.h"
#include "canvas/kis_canvas_resource_provider.h"
#include "kis_assert.h"
#include "kis_canvas_widget_base.h"
#include "kis_debug.h"
#include "kis_floating_message.h"
#include "kis_update_info.h"
#include "opengl/KisDeferredCanvasGlSetup.h"
#include "opengl/KisOpenGLCanvasRenderer.h"
#include "opengl/KisOpenGLContextSwitchLock.h"
#include "opengl/KisOpenGLSync.h"
#include "opengl/KisCanvasSurfaceWindow.h"
#include "opengl/kis_opengl.h"
#include "opengl/kis_opengl_canvas_debugger.h"
#include "opengl/kis_opengl_image_textures.h"

#include "canvas/kis_canvas2.h"
#include "kis_config_notifier.h"
#include "KisRepaintDebugger.h"
#include "application/kis_config.h"
#include "application/ui/workspace/KisViewManager.h"
#include "KisOpenGLModeProber.h"
#include "application/ui/orchestration/KisPlatformPluginInterfaceFactory.h"

#include <kis_image.h>

#include <QEvent>
#include <QByteArray>
#include <QElapsedTimer>
#include <QIcon>
#include <QOpenGLContext>
#include <QOpenGLExtraFunctions>
#include <QOpenGLFramebufferObject>
#include <QOpenGLFramebufferObjectFormat>
#include <QOpenGLPaintDevice>
#include <QMoveEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QSizeF>
#include <QSurface>
#include <QSurfaceFormat>
#include <QVBoxLayout>
#include <QWindow>
#include <QtGlobal>
#include <QtMath>

#ifdef Q_OS_WIN
#include <windows.h>
#endif


#include <qbitarray.h>
#include <qcolor.h>
#include <qdebug.h>
#include <qlogging.h>
#include <qnamespace.h>
#include <qopengl.h>
#if defined(QT_OPENGL_ES_3)
#include <GLES3/gl3.h>
#endif
#ifdef Q_OS_ANDROID
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <cstring>
#endif
#include <qpainter.h>
#include <qscopedpointer.h>
#include <qsharedpointer.h>

#include <optional>

static bool OPENGL_CHILD_SUCCESS = false;

namespace {

class DeferredCanvasGlTarget : public KisDeferredCanvasGlTarget
{
public:
    explicit DeferredCanvasGlTarget(KisOpenGLCanvasRenderer *renderer)
        : m_renderer(renderer)
    {
    }

    void setDisplayConfig(const KisDisplayConfig &config) override
    {
        m_renderer->setDisplayConfig(config);
    }

    void finishResizingImage(qint32 width, qint32 height) override
    {
        m_renderer->finishResizingImage(width, height);
    }

    void refetchImage() override
    {
        m_renderer->openGLImageTextures()->refetchImage();
    }

private:
    KisOpenGLCanvasRenderer *m_renderer;
};

} // namespace
#ifdef Q_OS_ANDROID
namespace
{

// andfront5: reports whether the canvas surface's EGL config can draw into a
// single render buffer, and switches the surface once when the config has the
// bit. The compositor then reads the buffer that the app draws into, without
// the back buffer handoff. The whole probe runs once per process and only
// when LIBREPAINT_ANDROID_FRONT_BUFFER_PROBE is set; the drawing path keeps
// its back buffer behaviour.
void probeAndroidFrontBuffer()
{
    static bool probed = false;
    if (probed) {
        return;
    }
    probed = true;

    if (!KisL1Switches::androidFrontBufferProbe()) {
        return;
    }

    const EGLDisplay display = eglGetCurrentDisplay();
    const EGLContext context = eglGetCurrentContext();
    const EGLSurface surface = eglGetCurrentSurface(EGL_DRAW);
    if (display == EGL_NO_DISPLAY || context == EGL_NO_CONTEXT
        || surface == EGL_NO_SURFACE) {
        KisLatencyProbe::mark("android_front_buffer_context", 0);
        return;
    }

    const char *extensions = eglQueryString(display, EGL_EXTENSIONS);
    const bool mutableRenderBufferExtension =
        extensions && std::strstr(extensions, "EGL_KHR_mutable_render_buffer");
    const bool frontBufferAutoRefreshExtension =
        extensions && std::strstr(extensions, "EGL_ANDROID_front_buffer_auto_refresh");
    KisLatencyProbe::mark("android_front_buffer_extensions",
                          mutableRenderBufferExtension ? 1 : 0,
                          frontBufferAutoRefreshExtension ? 1 : 0);

    EGLint configId = 0;
    if (eglQuerySurface(display, surface, EGL_CONFIG_ID, &configId) != EGL_TRUE) {
        KisLatencyProbe::mark("android_front_buffer_config", -1, 0, eglGetError());
        return;
    }

    // EGL_CONFIG_ID is the one integer attribute that eglChooseConfig matches
    // exactly, so this returns the config of the current surface.
    const EGLint chooseAttributes[] = { EGL_CONFIG_ID, configId, EGL_NONE };
    EGLConfig config = nullptr;
    EGLint configCount = 0;
    EGLint surfaceType = 0;
    const bool configFound =
        eglChooseConfig(display, chooseAttributes, &config, 1, &configCount) == EGL_TRUE
        && configCount == 1
        && eglGetConfigAttrib(display, config, EGL_SURFACE_TYPE, &surfaceType) == EGL_TRUE;
    bool hasMutableRenderBufferBit = false;
#ifdef EGL_MUTABLE_RENDER_BUFFER_BIT_KHR
    hasMutableRenderBufferBit =
        configFound && (surfaceType & EGL_MUTABLE_RENDER_BUFFER_BIT_KHR) != 0;
#else
    Q_UNUSED(surfaceType);
#endif
    KisLatencyProbe::mark("android_front_buffer_config",
                          configFound ? surfaceType : -1,
                          hasMutableRenderBufferBit ? 1 : 0,
                          configId);

    if (!hasMutableRenderBufferBit) {
        return;
    }

    const EGLBoolean setSingle =
        eglSurfaceAttrib(display, surface, EGL_RENDER_BUFFER, EGL_SINGLE_BUFFER);
    KisLatencyProbe::mark("android_front_buffer_single_buffer",
                          setSingle == EGL_TRUE ? 1 : 0, 0, eglGetError());

    const EGLBoolean swapped = eglSwapBuffers(display, surface);
    KisLatencyProbe::mark("android_front_buffer_swap",
                          swapped == EGL_TRUE ? 1 : 0, 0, eglGetError());

    EGLint renderBuffer = -1;
    const EGLBoolean queried =
        eglQueryContext(display, context, EGL_RENDER_BUFFER, &renderBuffer);
    KisLatencyProbe::mark("android_front_buffer_query",
                          queried == EGL_TRUE ? 1 : 0,
                          queried == EGL_TRUE ? renderBuffer : -1,
                          eglGetError());

    const EGLBoolean restored =
        eglSurfaceAttrib(display, surface, EGL_RENDER_BUFFER, EGL_BACK_BUFFER);
    KisLatencyProbe::mark("android_front_buffer_restore",
                          restored == EGL_TRUE ? 1 : 0, 0, eglGetError());
}

// The EGL surface that the current context draws into. The frame is painted
// with that surface current (KisCanvasSurfaceWindow::beginFrame).
struct EglDrawSurface {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLSurface surface = EGL_NO_SURFACE;
};

bool currentDrawSurface(EglDrawSurface *binding)
{
    binding->display = eglGetCurrentDisplay();
    binding->surface = eglGetCurrentSurface(EGL_DRAW);
    return binding->display != EGL_NO_DISPLAY && binding->surface != EGL_NO_SURFACE;
}

// andfront8: compares the contact frame's window with the intermediate
// framebuffer at the end of a contact. A pixel that differs means that the
// partial copy missed changed content. The read covers the app's own surfaces
// only, through glReadPixels, and never the rest of the screen.
void compareAndroidFrontBufferWithWindow(QOpenGLExtraFunctions *gl,
                                         GLuint windowFramebuffer,
                                         GLuint fboHandle,
                                         int width, int height)
{
    if (width <= 0 || height <= 0) {
        return;
    }

    const int byteCount = width * height * 4;
    QByteArray windowPixels(byteCount, Qt::Uninitialized);
    QByteArray fboPixels(byteCount, Qt::Uninitialized);

    gl->glBindFramebuffer(GL_READ_FRAMEBUFFER, windowFramebuffer);
    gl->glReadBuffer(GL_FRONT);
    gl->glPixelStorei(GL_PACK_ALIGNMENT, 1);
    gl->glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE,
                     windowPixels.data());
    GLenum windowError = gl->glGetError();
    if (windowError != GL_NO_ERROR) {
        // Some drivers keep the read buffer on the back buffer in the single
        // buffer mode. Read the back buffer then and record its error.
        gl->glReadBuffer(GL_BACK);
        gl->glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE,
                         windowPixels.data());
        windowError = gl->glGetError();
    }

    gl->glBindFramebuffer(GL_READ_FRAMEBUFFER, fboHandle);
    gl->glReadBuffer(GL_COLOR_ATTACHMENT0);
    gl->glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE,
                     fboPixels.data());
    const GLenum fboError = gl->glGetError();

    gl->glBindFramebuffer(GL_READ_FRAMEBUFFER, windowFramebuffer);
    gl->glReadBuffer(GL_BACK);

    int different = -1;
    if (windowError == GL_NO_ERROR && fboError == GL_NO_ERROR) {
        different = 0;
        const unsigned char *windowData =
            reinterpret_cast<const unsigned char *>(windowPixels.constData());
        const unsigned char *fboData =
            reinterpret_cast<const unsigned char *>(fboPixels.constData());
        const int pixels = width * height;
        for (int i = 0; i < pixels; ++i) {
            if (std::memcmp(windowData + i * 4, fboData + i * 4, 4) != 0) {
                ++different;
            }
        }
    }

    // x = the differing pixels, -1 when a read failed; y/z = the read size.
    KisLatencyProbe::mark("android_front_buffer_diff_pixels", different,
                          width, height);
}

} // namespace
#endif

struct KisOpenGLChildWindowCanvas::Private
{
public:
    ~Private() {
        delete renderer;
    }

    KisCanvasSurfaceWindow *surface = nullptr;
    QWidget *container = nullptr;
    KisOpenGLCanvasRenderer *renderer = nullptr;
    QScopedPointer<QOpenGLFramebufferObject> fbo;
    QScopedPointer<KisOpenGLSync> glSyncObject;
    // The fence of the frame before glSyncObject. isBusy() waits for this one,
    // so one frame may still be on the GPU when the next one is painted.
    QScopedPointer<KisOpenGLSync> previousGlSyncObject;
    /// Times the composition and swap between aboutToCompose and frameSwapped.
    QElapsedTimer composeTimer;
    KisRepaintDebugger repaintDbg;

    GLenum textureFormat = GL_RGBA8;
    QRect canvasImageDirtyRect;
    QRect pendingUpdateRect;
    QRect currentUpdateRect;
    QSize rendererWidgetSize;

    // The display config and the image resize that arrived before GL was
    // initialized. Applying them earlier recreates the texture tiles without
    // a current context, where their texture size is still zero.
    std::optional<KisDisplayConfig> pendingDisplayConfig;
    std::optional<QSize> pendingFinishResize;

    // An empty update rect means a full canvas draw. Keep the wish for one
    // separate from the rect, so an update request with nothing pending does
    // not turn into a full canvas redraw.
    bool fullRedrawWanted = true;

    bool frameScheduled = false;
    bool glInitialized = false;

#ifdef Q_OS_ANDROID
    /// andfront7: draw into the window's single buffer while a brush stroke
    /// touches it, so the compositor reads what the GPU writes without the
    /// back buffer handoff. LIBREPAINT_ANDROID_FRONT_BUFFER=0 turns it off.
    bool frontBufferEnabled = KisL1Switches::androidFrontBuffer();
    /// andfront8: copy only the changed part of the intermediate framebuffer
    /// into the single buffer when LIBREPAINT_ANDROID_FRONT_BUFFER_PARTIAL=1.
    /// The default copies the whole framebuffer.
    bool frontBufferPartialEnabled = KisL1Switches::androidFrontBufferPartial();
    AndroidFrontBufferState frontBufferState = AndroidFrontBufferState::Back;
    /// The EGL surface may still carry the single-buffer attribute after a
    /// transition that did not restore it. A reset then restores it.
    bool frontBufferSurfaceMaybeSingle = false;
#endif
};

class KisOpenGLChildWindowCanvas::CanvasBridge
    : public KisOpenGLCanvasRenderer::CanvasBridge
{
    friend class KisOpenGLChildWindowCanvas;
    explicit CanvasBridge(KisOpenGLChildWindowCanvas *canvas)
        : m_canvas(canvas)
    {}
    ~CanvasBridge() override = default;
    Q_DISABLE_COPY(CanvasBridge)
    KisOpenGLChildWindowCanvas *m_canvas;
protected:
    KisCanvas2 *canvas() const override {
        return m_canvas->canvas();
    }
    QOpenGLContext *openglContext() const override {
        return m_canvas->d->surface->context();
    }
    qreal devicePixelRatioF() const override {
        return m_canvas->devicePixelRatioF();
    }
    KisCoordinatesConverter *coordinatesConverter() const override {
        return m_canvas->coordinatesConverter();
    }
    QColor borderColor() const override {
        return m_canvas->borderColor();
    }
    GLenum internalTextureFormat() const override {
        return m_canvas->d->textureFormat;
    }
    GLuint targetFramebuffer() const override {
        return m_canvas->d->fbo ? m_canvas->d->fbo->handle()
                                : openglContext()->defaultFramebufferObject();
    }
};

KisOpenGLChildWindowCanvas::KisOpenGLChildWindowCanvas(KisCanvas2 *canvas,
                                                       KisCoordinatesConverter *coordinatesConverter,
                                                       QWidget *parent,
                                                       KisImageWSP image,
                                                       const KisDisplayConfig &displayConfig,
                                                       QSharedPointer<KisDisplayFilter> displayFilter,
                                                       BitDepthMode bitDepthRequest)
    : QWidget(parent)
    , KisCanvasWidgetBase(canvas, coordinatesConverter)
    , d(new Private())
{
    setProperty("krita_skip_srgb_surface_manager_assignment", true);

    KisConfig cfg(false);
    cfg.setCanvasState("OPENGL_STARTED");

    d->renderer = new KisOpenGLCanvasRenderer(new CanvasBridge(this), image, displayConfig, displayFilter);

    d->surface = new KisCanvasSurfaceWindow();
    d->surface->setInputTarget(this);
    d->surface->setPaintCallback([this] { paintFrame(); });
    d->surface->setResizeCallback([this](QSize, qreal) { handleSurfaceResize(); });
    d->surface->setFrameWorkCallback([this] { return hasPendingFrame(); });

    d->container = QWidget::createWindowContainer(d->surface, this);
    d->container->setFocusPolicy(Qt::NoFocus);
    d->container->setFocusProxy(this);
    d->container->setProperty("librepaintCanvasSurface", true);
#ifdef Q_OS_ANDROID
    // Android has no native child widgets: the container must stay an alien
    // widget so QWindowContainer reparents the surface to the top-level
    // QWindow. Otherwise a QAbstractScrollArea in the parent chain would make
    // the container native and take the native child-widget path, which the
    // Android platform plugin does not implement.
    d->container->setAttribute(Qt::WA_DontCreateNativeAncestors, true);
#endif

    QVBoxLayout *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(d->container);

    d->surface->setCursor(cursor());

    connect(d->surface, &KisCanvasSurfaceWindow::frameSwapped, this, [this] {
        if (d->composeTimer.isValid()) {
            KisLatencyProbe::mark("frame_compose_time",
                                  double(d->composeTimer.nsecsElapsed()) / 1000.0);
            d->composeTimer.invalidate();
        }
        KisLatencyProbe::mark("frame_swapped");
#ifdef Q_OS_ANDROID
        const quint64 frameId = KisAndroidPresentationProbe::frameSwapped();
        if (frameId != 0) {
            KisLatencyProbe::mark("android_frame_id", double(frameId), 0,
                                  KisAndroidPresentationProbe::pendingFrameCount());
        }
#endif
    });
#ifdef Q_OS_ANDROID
    // The brush line ended: request the frame that returns the canvas to the
    // back buffer even when the stroke left no pending update.
    connect(KisFramePullClock::instance(),
            &KisFramePullClock::brushStrokesBecameInactive, this, [this] {
        if (!d->frontBufferEnabled) {
            return;
        }
        d->fullRedrawWanted = true;
        scheduleFrame();
    });
#endif
    connect(d->surface, &KisCanvasSurfaceWindow::frameIssued, this, [this, canvas] {
        d->composeTimer.start();
        KisLatencyProbe::mark("canvas_about_to_compose", 0, 0, 1);
#ifdef Q_OS_ANDROID
        // The probe reserves the frame id on the canvas window's own EGL
        // surface before the swap and reads the timestamps after it.
        KisAndroidPresentationProbe::aboutToCompose();
#endif
#ifdef LIBREPAINT_WAYLAND_PRESENTATION_PROBE
        // This canvas draws in the compositor frame callback and has no
        // pacer, so only the latency log needs the presented time. The
        // prediction horizon also pairs the reply with the newest pen input
        // of this frame.
        {
            const std::shared_ptr<KisPredictionHorizonEstimator> horizonEstimator =
                canvas ? canvas->predictionHorizonEstimator() : nullptr;
            const qint64 inputNs = horizonEstimator ? horizonEstimator->latestInputNs() : -1;
            if (KisLatencyProbe::enabled() || inputNs >= 0) {
                KisWaylandPresentationProbe::requestFeedback(d->surface, inputNs, horizonEstimator);
            }
        }
#endif
    });

    connect(d->renderer->openGLImageTextures().data(),
            SIGNAL(sigShowFloatingMessage(QString, int, bool)),
            SLOT(slotShowFloatingMessage(QString, int, bool)));

    setAcceptDrops(true);
    setAutoFillBackground(false);

    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_NoSystemBackground, true);
#ifdef Q_OS_MACOS
    setAttribute(Qt::WA_AcceptTouchEvents, false);
#else
    setAttribute(Qt::WA_AcceptTouchEvents, true);
#endif
    setAttribute(Qt::WA_InputMethodEnabled, true);
    setAttribute(Qt::WA_DontCreateNativeAncestors, true);

    // we should make sure the texture doesn't have alpha channel,
    // otherwise blending will not work correctly.
    if (KisOpenGLModeProber::instance()->useHDRMode()) {
        d->textureFormat = GL_RGBA16F;
    } else {
        if (bitDepthRequest == BitDepthMode::Depth10Bit) {
            if (QSurfaceFormat::defaultFormat().redBufferSize() < 10) {
                warnOpenGL <<
                    "WARNING: KisOpenGLChildWindowCanvas was created with a 10-bit surface, "
                    "while the global surface format is still set to 8-bit. Expect "
                    "color banding to appear";
            }
            d->textureFormat = GL_RGB10_A2;
        } else if (!KisOpenGL::hasOpenGLES()) {
            /**
             * When in pure OpenGL mode, the canvas surface will have alpha
             * channel. Therefore, if our canvas blending algorithm produces
             * semi-transparent pixels (and it does), then the window itself
             * will become transparent. Which is not good. In Angle mode,
             * GL_RGB8 is not available.
             */
            d->textureFormat = GL_RGB8;
        } else {
            d->textureFormat = GL_RGBA8;
        }
    }

    connect(KisConfigNotifier::instance(), SIGNAL(configChanged()), SLOT(slotConfigChanged()));
    connect(KisConfigNotifier::instance(), SIGNAL(pixelGridModeChanged()), SLOT(slotPixelGridModeChanged()));

    connect(canvas->viewManager()->canvasResourceProvider(), SIGNAL(sigEffectiveCompositeOpChanged()), SLOT(slotUpdateCursorColor()));
    connect(canvas->viewManager()->canvasResourceProvider(), SIGNAL(sigPaintOpPresetChanged(KisPaintOpPresetSP)), SLOT(slotUpdateCursorColor()));

    slotConfigChanged();
    slotPixelGridModeChanged();
    cfg.writeEntry("canvasState", "OPENGL_SUCCESS");
}

KisOpenGLChildWindowCanvas::~KisOpenGLChildWindowCanvas()
{
    /**
     * Since we delete openGL resources, we should make sure the context is
     * current. Otherwise resources from some other current context may be
     * deleted due to resource id aliasing.
     *
     * Keep the surface in a local, because deleting Private releases the
     * renderer, the framebuffer and the sync objects.
     */
    KisCanvasSurfaceWindow *surface = d->surface;
    KisOpenGLContextSwitchLockSkipOnQt5 contextLock(surface->context(), surface);

    delete d;
}

void KisOpenGLChildWindowCanvas::ensureGlResources()
{
    if (!d->glInitialized) {
        // The deferred display config and image resize recreate the texture
        // tiles with transparent data, so leave the initial upload to the
        // setup below and upload the image once after both are applied.
        d->renderer->initializeGL(false);
        KisOpenGLSync::init(d->surface->context());
        // Counts the canvas initializations and records the context format.
        KisLatencyProbe::mark("canvas_initialize_gl", 0, 0, d->surface->context() ? 1 : 0);
        d->glInitialized = true;
        d->rendererWidgetSize = QSize();
        d->fullRedrawWanted = true;

        DeferredCanvasGlTarget target(d->renderer);
        applyDeferredCanvasGlSetup(target, d->pendingDisplayConfig, d->pendingFinishResize);
    }

    if (d->rendererWidgetSize != size()) {
        d->renderer->resizeGL(width(), height());
        d->rendererWidgetSize = size();
        d->canvasImageDirtyRect = rect();
        d->fullRedrawWanted = true;
    }

    const QSize fboSize = coordinatesConverter()->viewportDevicePixelSize();
    if (!fboSize.isEmpty() && (!d->fbo || d->fbo->size() != fboSize)) {
        QOpenGLFramebufferObjectFormat format;
        format.setInternalTextureFormat(d->textureFormat);
        // QPainter's GL engine uses the stencil for paths and clips.
        format.setAttachment(QOpenGLFramebufferObject::CombinedDepthStencil);
        d->fbo.reset(new QOpenGLFramebufferObject(fboSize, format));
        d->canvasImageDirtyRect = rect();
        d->fullRedrawWanted = true;
        KisLatencyProbe::mark("gpu_fbo_recreate", fboSize.width(), fboSize.height());
    }
}

void KisOpenGLChildWindowCanvas::handleSurfaceResize()
{
    if (!d->surface->isExposed()) {
        return;
    }
    // The surface lost or changed its contents. The next frame draws the
    // whole canvas even when no update rect arrives.
    d->fullRedrawWanted = true;
    if (!d->surface->makeCurrent()) {
        return;
    }

#ifdef Q_OS_ANDROID
    // A recreated or resized surface starts from the back buffer and the
    // normal swap path.
    resetAndroidFrontBuffer();
#endif
    ensureGlResources();

    d->surface->doneCurrent();
}

bool KisOpenGLChildWindowCanvas::hasPendingFrame() const
{
    return !d->glInitialized ||
           d->fullRedrawWanted ||
           !d->pendingUpdateRect.isEmpty();
}

#ifdef Q_OS_ANDROID
void KisOpenGLChildWindowCanvas::updateAndroidFrontBufferMode(bool contact)
{
    if (!d->frontBufferEnabled) {
        return;
    }

    using State = AndroidFrontBufferState;

    if (contact) {
        if (d->frontBufferState != State::Back) {
            return;
        }

        EglDrawSurface binding;
        if (!currentDrawSurface(&binding)) {
            KisLatencyProbe::mark("android_front_buffer_mode_context", 1, 0, 0);
            return;
        }

        // The attributes come first, then the whole canvas is drawn into the
        // single buffer, and the paint end swaps it once. The auto refresh is
        // enabled after that swap and shows the later writes without a swap.
        const EGLBoolean single = eglSurfaceAttrib(
            binding.display, binding.surface, EGL_RENDER_BUFFER, EGL_SINGLE_BUFFER);
        const EGLint singleError = eglGetError();
        // x = 1 for the single buffer, y = 0 until the first swap enables the
        // auto refresh, extra = the eglGetError of the render buffer switch.
        KisLatencyProbe::mark("android_front_buffer_mode", 1, 0, singleError);
        if (single != EGL_TRUE) {
            // A surface without the mutable render buffer keeps the normal
            // path; retrying every frame would repeat the failed switch.
            d->frontBufferEnabled = false;
            d->frontBufferState = State::Back;
            d->frontBufferSurfaceMaybeSingle = false;
            d->surface->setSkipSwap(false);
            d->fullRedrawWanted = true;
            KisLatencyProbe::mark("android_front_buffer_switch_failed", 0, 0,
                                  singleError);
            return;
        }

        d->frontBufferSurfaceMaybeSingle = true;
        d->frontBufferState = State::ToFront;
        d->surface->setSkipSwap(false);
    } else {
        if (d->frontBufferState == State::Back) {
            return;
        }

        EglDrawSurface binding;
        if (!currentDrawSurface(&binding)) {
            KisLatencyProbe::mark("android_front_buffer_mode_context", 0, 0, 0);
            return;
        }

        EGLBoolean autoRefresh = EGL_TRUE;
        EGLint autoRefreshError = EGL_SUCCESS;
#ifdef EGL_FRONT_BUFFER_AUTO_REFRESH_ANDROID
        autoRefresh = eglSurfaceAttrib(binding.display, binding.surface,
                                       EGL_FRONT_BUFFER_AUTO_REFRESH_ANDROID, EGL_FALSE);
        autoRefreshError = eglGetError();
#else
        Q_UNUSED(autoRefresh);
        Q_UNUSED(autoRefreshError);
#endif
        const EGLBoolean back = eglSurfaceAttrib(
            binding.display, binding.surface, EGL_RENDER_BUFFER, EGL_BACK_BUFFER);
        const EGLint backError = eglGetError();
        // x = 0 for the back buffer, y = the auto refresh result, extra = the
        // eglGetError of the render buffer switch.
        KisLatencyProbe::mark("android_front_buffer_mode", 0,
                              autoRefresh == EGL_TRUE ? 1 : 0, backError);
        KisLatencyProbe::mark("android_front_buffer_auto_refresh", 0, 0,
                              autoRefreshError);

        if (back != EGL_TRUE) {
            // The surface cannot return to the back buffer. Recreate it so the
            // next frames start from a defined state.
            d->frontBufferSurfaceMaybeSingle = true;
            recreateAndroidSurface();
            return;
        }

        d->frontBufferSurfaceMaybeSingle = false;
        d->frontBufferState = State::Back;
        d->surface->setSkipSwap(false);
    }

    // The buffer that the switch exposes has no defined content, so the frame
    // that follows draws the whole canvas.
    d->fullRedrawWanted = true;
}

void KisOpenGLChildWindowCanvas::resetAndroidFrontBuffer()
{
    const bool needsReset =
        d->frontBufferState != AndroidFrontBufferState::Back
        || d->frontBufferSurfaceMaybeSingle;
    if (!needsReset) {
        return;
    }

    if (d->frontBufferSurfaceMaybeSingle) {
        EglDrawSurface binding;
        if (currentDrawSurface(&binding)) {
            EGLBoolean autoRefresh = EGL_TRUE;
#ifdef EGL_FRONT_BUFFER_AUTO_REFRESH_ANDROID
            autoRefresh = eglSurfaceAttrib(binding.display, binding.surface,
                                           EGL_FRONT_BUFFER_AUTO_REFRESH_ANDROID,
                                           EGL_FALSE);
#endif
            const EGLBoolean back = eglSurfaceAttrib(
                binding.display, binding.surface, EGL_RENDER_BUFFER, EGL_BACK_BUFFER);
            const EGLint backError = eglGetError();
            KisLatencyProbe::mark("android_front_buffer_reset",
                                  back == EGL_TRUE ? 1 : 0,
                                  autoRefresh == EGL_TRUE ? 1 : 0, backError);
            if (back != EGL_TRUE) {
                // A surface that cannot return to the back buffer is recreated.
                recreateAndroidSurface();
                return;
            }
        }
    }

    d->frontBufferState = AndroidFrontBufferState::Back;
    d->frontBufferSurfaceMaybeSingle = false;
    d->surface->setSkipSwap(false);
    d->fullRedrawWanted = true;
}

void KisOpenGLChildWindowCanvas::recreateAndroidSurface()
{
    KisLatencyProbe::mark("android_front_buffer_recreate", 0, 0, 1);
    d->frontBufferState = AndroidFrontBufferState::Back;
    d->frontBufferSurfaceMaybeSingle = false;
    d->frontBufferEnabled = false;
    d->surface->setSkipSwap(false);
    d->fullRedrawWanted = true;
    d->surface->destroy();
    d->surface->create();
    scheduleFrame();
}

void KisOpenGLChildWindowCanvas::recordAndroidContactFrame(bool finished)
{
    KisLatencyProbe::AndroidInkContactInput input;
    if (!KisLatencyProbe::lastAndroidInkContactInput(&input)) {
        return;
    }

    // The input positions are in this widget's logical coordinates; the layer
    // that SurfaceFlinger composes is the top-level window in device pixels,
    // the space that the panel transform of dumpsys SurfaceFlinger maps.
    const QPoint canvasOrigin = mapTo(window(), QPoint(0, 0));
    const qreal dpr = devicePixelRatioF();
    KisLatencyProbe::mark(
        finished ? "android_front_buffer_finish" : "android_contact_frame",
        (canvasOrigin.x() + input.x) * dpr, (canvasOrigin.y() + input.y) * dpr,
        input.kernelTimeNanos);
}
#endif

void KisOpenGLChildWindowCanvas::paintFrame()
{
    ensureGlResources();

#ifdef Q_OS_ANDROID
    // paintFrame runs with the surface current (KisCanvasSurfaceWindow's
    // beginFrame), which the EGL queries of the probe require.
    probeAndroidFrontBuffer();

    // andfront7: while a brush line touches the canvas, draw into the window's
    // single buffer and mark each finished frame; on release switch back to
    // the back buffer and redraw the whole canvas.
    const bool contact = KisFramePullClock::instance()->brushStrokes() > 0;

    // andfront8: the window keeps the previous frame, so compare it with the
    // intermediate framebuffer while the release frame still draws into the
    // single buffer, before the switch back to the back buffer.
    if (KisL1Switches::androidFrontBufferProbe()
        && !contact
        && d->frontBufferState == AndroidFrontBufferState::Front
        && d->fbo) {
        compareAndroidFrontBufferWithWindow(
            d->surface->context()->extraFunctions(),
            d->surface->frameTargetFramebuffer(), d->fbo->handle(),
            d->fbo->width(), d->fbo->height());
    }

    // The diagnostic reads the canvas surface at the newest contact input and
    // at points away from the stroke. It runs only with the probe switch on.
    const qreal dpr = devicePixelRatioF();
    KisLatencyProbe::AndroidInkContactInput inkInput;
    const bool hasInkInput =
        contact && KisLatencyProbe::lastAndroidInkContactInput(&inkInput);
    const QPoint inkDevice(hasInkInput ? qRound(inkInput.x * dpr) : 0,
                           hasInkInput ? qRound(inkInput.y * dpr) : 0);
    const QSize surfaceDevice =
        (QSizeF(d->surface->size()) * dpr).toSize();
    KisAndroidFrontBufferInkProbe::prepare(surfaceDevice);
    KisAndroidFrontBufferInkProbe::beginFrame(inkDevice, hasInkInput, contact);

    if (d->frontBufferEnabled) {
        updateAndroidFrontBufferMode(contact);
    }
#endif

    if (!d->fbo) {
        return;
    }

#ifdef Q_OS_WIN
    // Record the thread that paints once per process, so thread_cpu.csv can
    // separate the GUI thread from driver threads.
    static bool paintThreadMarked = false;
    if (!paintThreadMarked) {
        paintThreadMarked = true;
        KisLatencyProbe::mark("paintgl_thread", static_cast<qint64>(GetCurrentThreadId()));
    }
#endif

    KisLatencyProbe::mark("paintgl_begin");
    struct ProbePaintEnd {
        QElapsedTimer timer;
        ProbePaintEnd() { timer.start(); }
        ~ProbePaintEnd()
        {
            KisLatencyProbe::mark("paintgl_end",
                                  double(timer.nsecsElapsed()) / 1000.0);
        }
    } probePaintEnd;

#ifdef Q_OS_ANDROID
    // andfront8: the partial copy needs the widget update before
    // takeUpdateRect() widens it for a fractional device pixel ratio, and
    // whether this frame redraws the whole canvas.
    const bool fullRedraw = d->fullRedrawWanted;
    const QRect rawUpdateRect = d->pendingUpdateRect;
#endif
    const QRect updateRect = takeUpdateRect();

    if (!OPENGL_CHILD_SUCCESS) {
        KisConfig cfg(false);
        cfg.writeEntry("canvasState", "OPENGL_PAINT_STARTED");
    }

    KisOpenglCanvasDebugger::instance()->notifyPaintRequested();

    QOpenGLContext *context = d->surface->context();
    QOpenGLExtraFunctions *gl = context->extraFunctions();

    gl->glBindFramebuffer(GL_FRAMEBUFFER, d->fbo->handle());
    gl->glViewport(0, 0, d->fbo->width(), d->fbo->height());

    QRect canvasImageDirtyRect = d->canvasImageDirtyRect & rect();
    d->canvasImageDirtyRect = QRect();
    d->renderer->paintCanvasOnly(canvasImageDirtyRect, updateRect);

    {
        QOpenGLPaintDevice paintDevice(d->fbo->size());
        paintDevice.setDevicePixelRatio(devicePixelRatioF());

        QPainter gc(&paintDevice);
        if (!updateRect.isEmpty()) {
            gc.setClipRect(updateRect);
        }

        QRect decorationsBoundingRect = coordinatesConverter()->imageRectInWidgetPixels().toAlignedRect();

        if (!updateRect.isEmpty()) {
            decorationsBoundingRect &= updateRect;
        }

        d->currentUpdateRect = updateRect;
        drawDecorations(gc, decorationsBoundingRect);
        d->currentUpdateRect = QRect();
        gc.end();

        d->repaintDbg.paint(&paintDevice, updateRect.isEmpty() ? rect() : updateRect);
    }

    // The glFenceSync object is created after all render commands in the frame,
    // including the canvas decorations, but before the final blit.
    d->previousGlSyncObject.reset(d->glSyncObject.take());
    d->glSyncObject.reset(new KisOpenGLSync());

    const QSize fboSize = d->fbo->size();
    const QSize windowSize = (QSizeF(d->surface->size()) * devicePixelRatioF()).toSize();
    gl->glViewport(0, 0, windowSize.width(), windowSize.height());

    const GLuint frameTarget = d->surface->frameTargetFramebuffer();
    // The canvas framebuffer's first row is the bottom of the canvas. The
    // window target keeps the same row order after the DXGI flip path was
    // removed, so the blit does not swap the rows.
    const bool flipY = false;

    QRect blitSource(QPoint(0, 0), fboSize);
    QRect blitTarget(QPoint(0, 0), windowSize);
    bool partialBlit = false;
#ifdef Q_OS_ANDROID
    // andfront8: while the contact front buffer is active, the window keeps
    // its previous content, so only the part this frame changed needs the
    // copy. Entering and leaving, a full redraw, a resize and a recreated
    // surface keep the whole copy.
    if (d->frontBufferEnabled && d->frontBufferPartialEnabled
        && d->frontBufferState == AndroidFrontBufferState::Front) {
        const auto region = KisAndroidFrontBufferBlitRegion::region(
            rawUpdateRect, canvasImageDirtyRect, rect(), fboSize,
            devicePixelRatioF(), fullRedraw);
        if (!region.full) {
            const QRect source = KisAndroidFrontBufferBlitRegion::framebufferRect(
                region.deviceRect, fboSize.height(), false);
            const QRect target = KisAndroidFrontBufferBlitRegion::framebufferRect(
                region.deviceRect, windowSize.height(), flipY);
            if (!source.isEmpty() && !target.isEmpty()) {
                blitSource = source;
                blitTarget = target;
                partialBlit = true;
            }
        }
    }
    // x/y = the copied size, extra bit 1 = the partial copy.
    KisLatencyProbe::mark("android_front_buffer_blit",
                          blitSource.width(), blitSource.height(),
                          partialBlit ? 1 : 0);
#endif

#if defined(GL_READ_FRAMEBUFFER) && defined(GL_DRAW_FRAMEBUFFER)
    gl->glBindFramebuffer(GL_READ_FRAMEBUFFER, d->fbo->handle());
    gl->glBindFramebuffer(GL_DRAW_FRAMEBUFFER, frameTarget);
    gl->glBlitFramebuffer(blitSource.x(), blitSource.y(),
                          blitSource.x() + blitSource.width(),
                          blitSource.y() + blitSource.height(),
                          blitTarget.x(), blitTarget.y(),
                          blitTarget.x() + blitTarget.width(),
                          blitTarget.y() + blitTarget.height(),
                          GL_COLOR_BUFFER_BIT, GL_NEAREST);
    gl->glBindFramebuffer(GL_FRAMEBUFFER, frameTarget);
#else
    // The path without framebuffer blit support has no mutable single
    // buffered surface, so it keeps the whole copy.
    Q_UNUSED(blitSource);
    Q_UNUSED(blitTarget);
    Q_UNUSED(partialBlit);
    QOpenGLFramebufferObject::blitFramebuffer(nullptr, QRect(QPoint(), fboSize),
                                              d->fbo.data(), QRect(QPoint(), fboSize),
                                              GL_COLOR_BUFFER_BIT, GL_NEAREST);
    QOpenGLFramebufferObject::bindDefault();
#endif
    if (!OPENGL_CHILD_SUCCESS) {
        KisConfig cfg(false);
        cfg.writeEntry("canvasState", "OPENGL_SUCCESS");
        OPENGL_CHILD_SUCCESS = true;
    }

#ifdef Q_OS_ANDROID
    if (d->frontBufferEnabled
        && d->frontBufferState == AndroidFrontBufferState::ToFront) {
        // The whole canvas is now drawn into the single buffer. Hand it over
        // once, then let the auto refresh show the later writes.
        gl->glFinish();
        EglDrawSurface binding;
        EGLBoolean swapped = EGL_FALSE;
        EGLint swapError = EGL_SUCCESS;
        if (currentDrawSurface(&binding)) {
            swapped = eglSwapBuffers(binding.display, binding.surface);
            swapError = eglGetError();
        }
        if (swapped == EGL_TRUE) {
            EGLBoolean autoRefresh = EGL_TRUE;
            EGLint autoRefreshError = EGL_SUCCESS;
#ifdef EGL_FRONT_BUFFER_AUTO_REFRESH_ANDROID
            autoRefresh = eglSurfaceAttrib(
                binding.display, binding.surface,
                EGL_FRONT_BUFFER_AUTO_REFRESH_ANDROID, EGL_TRUE);
            autoRefreshError = eglGetError();
#endif
            d->frontBufferState = AndroidFrontBufferState::Front;
            d->surface->setSkipSwap(true);
            KisLatencyProbe::mark("android_front_buffer_swap", 1, 0, swapError);
            KisLatencyProbe::mark("android_front_buffer_auto_refresh",
                                  autoRefresh == EGL_TRUE ? 1 : 0, 0,
                                  autoRefreshError);
            recordAndroidContactFrame(true);
        } else {
            // The switch failed. Keep the normal path, record it, and redraw
            // the whole canvas into the back buffer in the next frame.
            KisLatencyProbe::mark("android_front_buffer_swap", 0, 0, swapError);
            EGLint restoreError = EGL_SUCCESS;
            if (currentDrawSurface(&binding)) {
                const EGLBoolean back = eglSurfaceAttrib(
                    binding.display, binding.surface, EGL_RENDER_BUFFER,
                    EGL_BACK_BUFFER);
                restoreError = eglGetError();
                KisLatencyProbe::mark("android_front_buffer_restore",
                                      back == EGL_TRUE ? 1 : 0, 0, restoreError);
            }
            d->frontBufferEnabled = false;
            d->frontBufferState = AndroidFrontBufferState::Back;
            d->frontBufferSurfaceMaybeSingle = false;
            d->surface->setSkipSwap(false);
            d->fullRedrawWanted = true;
            scheduleFrame();
        }
    } else if (d->frontBufferEnabled
               && d->frontBufferState == AndroidFrontBufferState::Front) {
        // The single buffer is the front buffer itself, so wait until the GPU
        // wrote the blit into it before the mark names that time.
        gl->glFinish();
        recordAndroidContactFrame(true);
    } else if (contact) {
        recordAndroidContactFrame(false);
    }

    KisAndroidFrontBufferInkProbe::endFrame(
        inkDevice, hasInkInput, contact,
        d->frontBufferEnabled
            && d->frontBufferState == AndroidFrontBufferState::Front);
#endif
}

QRect KisOpenGLChildWindowCanvas::takeUpdateRect()
{
    QRect rect = d->pendingUpdateRect;
    d->pendingUpdateRect = QRect();

    const bool fullRedraw = d->fullRedrawWanted;
    d->fullRedrawWanted = false;

    if (fullRedraw) {
        // An empty update rect asks the renderer for the whole canvas.
        return QRect();
    }

    if (!qFuzzyCompare(devicePixelRatioF(), qRound(devicePixelRatioF()))) {
        // Enable partial updates only for integer scaling, as
        // KisOpenGLCanvas2::paintEvent() does for the same Qt bug.
        return this->rect();
    }

    return rect;
}

void KisOpenGLChildWindowCanvas::addUpdateRect(const QRect &rect)
{
    if (!rect.isEmpty()) {
        d->pendingUpdateRect |= rect;
    }
}

void KisOpenGLChildWindowCanvas::scheduleFrame()
{
    if (d->surface->drawsImmediately()) {
        // The surface draws once per event-loop turn and coalesces the
        // requests of that turn.
        d->surface->requestFrame();
        return;
    }

    if (d->frameScheduled) {
        return;
    }

    d->frameScheduled = true;
    QMetaObject::invokeMethod(this, [this] {
        d->frameScheduled = false;
        d->surface->requestFrame();
    }, Qt::QueuedConnection);
}

bool KisOpenGLChildWindowCanvas::event(QEvent *e)
{
    if (e->type() == QEvent::CursorChange) {
        d->surface->setCursor(cursor());
    }
    return QWidget::event(e);
}

void KisOpenGLChildWindowCanvas::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);

    d->rendererWidgetSize = QSize();
    d->canvasImageDirtyRect = rect();
    d->fullRedrawWanted = true;
    KisLatencyProbe::mark("canvas_resize_gl", width(), height());
    scheduleFrame();
}

void KisOpenGLChildWindowCanvas::paintEvent(QPaintEvent *e)
{
    // x/y = the paint event rect, extra bit 1 = the widget is visible, bit 2 =
    // the widget is minimized. Together with canvas_update_issued this
    // separates "Qt never delivered a paint event" from "a paint event
    // arrived but painted nothing".
    KisLatencyProbe::mark("canvas_paint_event", e->rect().width(), e->rect().height(),
                          (isVisible() ? 1 : 0) | (isMinimized() ? 2 : 0));

    addUpdateRect(e->rect());
    scheduleFrame();
    e->accept();
}

void KisOpenGLChildWindowCanvas::paintToolOutline(const KisOptimizedBrushOutline &path, int thickness)
{
    d->renderer->paintToolOutline(path, d->currentUpdateRect, thickness);
}

bool KisOpenGLChildWindowCanvas::isBusy() const
{
    KisLatencyProbe::ScopedInterval interval("canvas_busy_time");
    // One frame may be in flight. Waiting for the newest fence deferred about
    // 75 % of the stroke updates on GNOME Wayland by about 3 ms, because a
    // stroke update usually arrives within 1.5 ms after the previous paint
    // (Issue #108, 2026-12-02). The fence of the frame before still keeps the
    // GPU queue from growing beyond two frames.
    //
    // drawFrame() ends with doneCurrent(), so this query usually runs without
    // a current context. The sync status is only defined for a context, so
    // activate the surface context for the query and restore the previous
    // state afterwards through the lock. When some context is already
    // current, query in it instead: every canvas context shares the global
    // share context, and sync objects are shared within a share group.
    bool isBusyStatus = false;
    if (d->previousGlSyncObject) {
        QOpenGLContext *context = d->surface->context();
        if (!QOpenGLContext::currentContext() && context) {
            KisOpenGLContextSwitchLock contextLock(context, d->surface);
            isBusyStatus = !d->previousGlSyncObject->isSignaled();
        } else {
            isBusyStatus = !d->previousGlSyncObject->isSignaled();
        }
    }
    KisOpenglCanvasDebugger::instance()->notifySyncStatus(isBusyStatus);
    return isBusyStatus;
}

void KisOpenGLChildWindowCanvas::setLodResetInProgress(bool value)
{
    d->renderer->setLodResetInProgress(value);
}

void KisOpenGLChildWindowCanvas::slotConfigChanged()
{
    // updateConfig() uploads the checker texture once the GL resources exist.
    // Before initializeGL() it only records settings, so the constructor call
    // stays without a context and does not create one on a hidden surface.
    if (d->glInitialized) {
        KisOpenGLContextSwitchLockSkipOnQt5 contextLock(d->surface->context(), d->surface);
        d->renderer->updateConfig();
    } else {
        d->renderer->updateConfig();
    }

    notifyConfigChanged();
}

void KisOpenGLChildWindowCanvas::slotPixelGridModeChanged()
{
    d->renderer->updatePixelGridMode();

    d->canvasImageDirtyRect = rect();
    addUpdateRect(rect());
    scheduleFrame();
}

void KisOpenGLChildWindowCanvas::slotUpdateCursorColor()
{
    d->renderer->updateCursorColor();
}

void KisOpenGLChildWindowCanvas::slotShowFloatingMessage(const QString &message, int timeout, bool priority)
{
    canvas()->imageView()->showFloatingMessage(message, QIcon(), timeout, priority ? KisFloatingMessage::High : KisFloatingMessage::Medium);
}

void KisOpenGLChildWindowCanvas::setDisplayFilter(QSharedPointer<KisDisplayFilter> displayFilter)
{
    KisOpenGLContextSwitchLockSkipOnQt5 contextLock(d->surface->context(), d->surface);
    d->renderer->setDisplayFilter(displayFilter);
}

void KisOpenGLChildWindowCanvas::notifyImageColorSpaceChanged(const KoColorSpace *cs)
{
    KisOpenGLContextSwitchLockSkipOnQt5 contextLock(d->surface->context(), d->surface);
    d->renderer->notifyImageColorSpaceChanged(cs);
}

void KisOpenGLChildWindowCanvas::setWrapAroundViewingMode(bool value)
{
    d->renderer->setWrapAroundViewingMode(value);
    d->canvasImageDirtyRect = rect();
    addUpdateRect(rect());
    scheduleFrame();
}

bool KisOpenGLChildWindowCanvas::wrapAroundViewingMode() const
{
    return d->renderer->wrapAroundViewingMode();
}

void KisOpenGLChildWindowCanvas::setWrapAroundViewingModeAxis(WrapAroundAxis value)
{
    d->renderer->setWrapAroundViewingModeAxis(value);
    d->canvasImageDirtyRect = rect();
    addUpdateRect(rect());
    scheduleFrame();
}

WrapAroundAxis KisOpenGLChildWindowCanvas::wrapAroundViewingModeAxis() const
{
    return d->renderer->wrapAroundViewingModeAxis();
}

void KisOpenGLChildWindowCanvas::channelSelectionChanged(const QBitArray &channelFlags)
{
    d->renderer->channelSelectionChanged(channelFlags);
}

void KisOpenGLChildWindowCanvas::setDisplayConfig(const KisDisplayConfig &config)
{
    if (!d->glInitialized) {
        // Recreating the texture tiles without a current context leaves their
        // size at zero, and the buffer storage asserts on a zero size.
        d->pendingDisplayConfig = config;
        return;
    }

    KisOpenGLContextSwitchLockSkipOnQt5 contextLock(d->surface->context(), d->surface);
    d->renderer->setDisplayConfig(config);
}

void KisOpenGLChildWindowCanvas::finishResizingImage(qint32 w, qint32 h)
{
    if (!d->glInitialized) {
        d->pendingFinishResize = QSize(w, h);
        return;
    }

    KisOpenGLContextSwitchLockSkipOnQt5 contextLock(d->surface->context(), d->surface);
    d->renderer->finishResizingImage(w, h);
}

KisUpdateInfoSP KisOpenGLChildWindowCanvas::startUpdateCanvasProjection(const QRect &rc)
{
    return d->renderer->startUpdateCanvasProjection(rc);
}

QRect KisOpenGLChildWindowCanvas::updateCanvasProjection(KisUpdateInfoSP info)
{
    // The vector overload holds the surface context lock around this texture
    // upload.
    KisLatencyProbe::ScopedInterval interval("projection_upload_time");
    return d->renderer->updateCanvasProjection(info);
}

QVector<QRect> KisOpenGLChildWindowCanvas::updateCanvasProjection(const QVector<KisUpdateInfoSP> &infoObjects)
{
    KisLatencyProbe::ScopedInterval interval("projection_upload_time");
    KisOpenGLContextSwitchLockSkipOnQt5 contextLock(d->surface->context(), d->surface);
    return KisCanvasWidgetBase::updateCanvasProjection(infoObjects);
}

void KisOpenGLChildWindowCanvas::updateCanvasImage(const QRect &imageUpdateRect)
{
    d->canvasImageDirtyRect |= imageUpdateRect;
    // x/y = the requested region. The count is the number of QWidget::update
    // calls the canvas makes; a desktop path that issues more of them than
    // the ANGLE path is a candidate for its extra CPU time.
    KisLatencyProbe::mark("canvas_widget_update_request", imageUpdateRect.width(),
                          imageUpdateRect.height(), 1);
    addUpdateRect(imageUpdateRect);
    scheduleFrame();
}

void KisOpenGLChildWindowCanvas::updateCanvasDecorations(const QRect &decoUpdateRect)
{
    KisLatencyProbe::mark("canvas_widget_update_request", decoUpdateRect.width(),
                          decoUpdateRect.height(), 2);
    addUpdateRect(decoUpdateRect);
    scheduleFrame();
}

bool KisOpenGLChildWindowCanvas::callFocusNextPrevChild(bool next)
{
    return focusNextPrevChild(next);
}

KisOpenGLImageTexturesSP KisOpenGLChildWindowCanvas::openGLImageTextures() const
{
    return d->renderer->openGLImageTextures();
}

QWindow *KisOpenGLChildWindowCanvas::surfaceWindow() const
{
    return d->surface;
}

QVariant KisOpenGLChildWindowCanvas::inputMethodQuery(Qt::InputMethodQuery query) const
{
    return processInputMethodQuery(query);
}

void KisOpenGLChildWindowCanvas::inputMethodEvent(QInputMethodEvent *event)
{
    processInputMethodEvent(event);
}

void KisOpenGLChildWindowCanvas::focusInEvent(QFocusEvent *event)
{
    processFocusInEvent(event);
}

void KisOpenGLChildWindowCanvas::focusOutEvent(QFocusEvent *event)
{
    processFocusOutEvent(event);
}

void KisOpenGLChildWindowCanvas::hideEvent(QHideEvent *e)
{
    QWidget::hideEvent(e);
#ifdef Q_OS_ANDROID
    // A hidden canvas starts from the back buffer when it returns, like a
    // recreated surface.
    if (d->frontBufferState != AndroidFrontBufferState::Back
        || d->frontBufferSurfaceMaybeSingle) {
        if (d->surface->makeCurrent()) {
            resetAndroidFrontBuffer();
            d->surface->doneCurrent();
        }
    }
#endif
    notifyDecorationsWindowMinimized(true);
}

void KisOpenGLChildWindowCanvas::moveEvent(QMoveEvent *e)
{
    QWidget::moveEvent(e);
#ifdef Q_OS_MACOS
    // The canvas viewport places this widget at its own origin. The window
    // container makes the widget native, and macOS then positions that native
    // window against the frame of the MDI subwindow instead of its content
    // view, so Qt reports the widget at the subwindow frame margins (4x24
    // logical pixels) below and right of the slot and the canvas lands below
    // the QOpenGLWidget path. Restore the slot position; Qt does not move the
    // native window back after the platform reports the shifted position.
    if (parentWidget() && pos() != QPoint(0, 0))
        move(0, 0);
#endif
}

void KisOpenGLChildWindowCanvas::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
    notifyDecorationsWindowMinimized(false);
}

KisOpenGLChildWindowCanvas::BitDepthMode KisOpenGLChildWindowCanvas::currentBitDepthMode() const
{
    return
        d->textureFormat == GL_RGB10_A2 &&
        d->surface->format().redBufferSize() == 10 &&
        d->surface->format().greenBufferSize() == 10 &&
        d->surface->format().blueBufferSize() == 10 ?
            BitDepthMode::Depth10Bit :
            BitDepthMode::Depth8Bit;
}

bool KisOpenGLChildWindowCanvas::drawsOnNativeSurface() const
{
    return true;
}

QString KisOpenGLChildWindowCanvas::currentBitDepthUserReport() const
{
    QString report;
    QDebug str(&report);

    str << "Texture Format: " << Qt::hex << Qt::showbase << d->textureFormat << Qt::reset;

    switch (d->textureFormat) {
        case GL_RGB10_A2:
            str << " (" << "GL_RGB10_A2" << ")";
            break;
#ifdef GL_RGB10
        case GL_RGB10:
            str << " (" << "GL_RGB10" << ")";
            break;
#endif /* GL_RGB10 */
#ifdef GL_RGB12
        case GL_RGB12:
            str << " (" << "GL_RGB12" << ")";
            break;
#endif /* GL_RGB12 */
#ifdef GL_RGBA16
        case GL_RGBA16:
            str << " (" << "GL_RGBA16" << ")";
            break;
#endif /* GL_RGBA16 */
#ifdef GL_RGB16
        case GL_RGB16:
            str << " (" << "GL_RGB16" << ")";
            break;
#endif /* GL_RGB16 */
        case GL_RGBA16F:
            str << " (" << "GL_RGBA16F" << ")";
            break;
        case GL_RGB8:
            str << " (" << "GL_RGB8" << ")";
            break;
        case GL_RGBA8:
            str << " (" << "GL_RGBA8" << ")";
            break;
        default:
            str << " (" << "<unknown>" << ")";
            break;
    }
    str << Qt::endl;

    str << "FBO Buffer Size: "
        << "R: " << d->surface->format().redBufferSize() << " "
        << "G: " << d->surface->format().greenBufferSize() << " "
        << "B: " << d->surface->format().blueBufferSize() << " "
        << "A: " << d->surface->format().alphaBufferSize() << Qt::endl;

    str << "Window Buffer Size: "
        << "R: " << d->surface->format().redBufferSize() << " "
        << "G: " << d->surface->format().greenBufferSize() << " "
        << "B: " << d->surface->format().blueBufferSize() << " "
        << "A: " << d->surface->format().alphaBufferSize() << Qt::endl;

    str << "Global Buffer Size: "
        << "R: " << QSurfaceFormat::defaultFormat().redBufferSize() << " "
        << "G: " << QSurfaceFormat::defaultFormat().greenBufferSize() << " "
        << "B: " << QSurfaceFormat::defaultFormat().blueBufferSize() << " "
        << "A: " << QSurfaceFormat::defaultFormat().alphaBufferSize() << Qt::endl;

    return report;
}
