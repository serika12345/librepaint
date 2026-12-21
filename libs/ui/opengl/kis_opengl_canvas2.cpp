/* This file is part of the KDE project
 * SPDX-FileCopyrightText: 2006-2013 Boudewijn Rempt <boud@valdyas.org>
 * SPDX-FileCopyrightText: 2015 Michael Abrahams <miabraha@gmail.com>
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <KisComposedDisplayEstimate.h>
#include <KisLatencyProbe.h>
#include <KisPredictionHorizonEstimator.h>

#include <memory>
#ifdef LIBREPAINT_WAYLAND_PRESENTATION_PROBE
#include "opengl/KisWaylandPresentationProbe.h"
#endif
#include "KisQStringListFwd.h"
#include "KisWraparoundAxis.h"
#include "kis_assert.h"
#include "kis_canvas_widget_base.h"
#include "kis_floating_message.h"
#include "kis_update_info.h"
#include "opengl/kis_opengl.h"
#include <boost/none.hpp>
#include <boost/optional/optional.hpp>
#include <qbitarray.h>
#include <qcolor.h>
#include <qdebug.h>
#include <qlogging.h>
#include <qnamespace.h>
#include <qnumeric.h>
#include <qobjectdefs.h>
#include <qopengl.h>
#if defined(QT_OPENGL_ES_3)
#include <GLES3/gl3.h>
#endif
#include <qopenglwidget.h>
#include <qpainter.h>
#include <qscopedpointer.h>
#include <qsharedpointer.h>
#include <QtGlobal>
#define GL_GLEXT_PROTOTYPES

#include <QEvent>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QOpenGLContext>
#include <QResizeEvent>
#include <QSurface>
#include <QTimer>
#include <QWindow>

#include "opengl/kis_opengl_canvas2.h"
#include "opengl/kis_opengl_image_textures.h"
#include "opengl/KisOpenGLCanvasRenderer.h"
#include "opengl/KisOpenGLSync.h"
#include "opengl/kis_opengl_canvas_debugger.h"

#include "canvas/kis_canvas2.h"
#include "canvas/KisCanvasFramePacer.h"
#include <kis_image.h>
#include <canvas/kis_canvas_resource_provider.h>
#include "application/kis_config.h"
#include "kis_config_notifier.h"
#include "kis_debug.h"
#include <application/ui/workspace/KisViewManager.h>
#include "KisRepaintDebugger.h"

#include "KisOpenGLModeProber.h"
#include "KisOpenGLContextSwitchLock.h"
#ifdef Q_OS_ANDROID
#include "opengl/KisAndroidPresentationProbe.h"
#endif
#include <application/ui/orchestration/KisPlatformPluginInterfaceFactory.h>
#include <canvas/KisDisplayConfig.h>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

static bool OPENGL_SUCCESS = false;

namespace {
constexpr int kMaxContextRetryDelayMs = 1000;
}

class KisOpenGLCanvas2::CanvasBridge
    : public KisOpenGLCanvasRenderer::CanvasBridge
{
    friend class KisOpenGLCanvas2;
    explicit CanvasBridge(KisOpenGLCanvas2 *canvas)
        : m_canvas(canvas)
    {}
    ~CanvasBridge() override = default;
    Q_DISABLE_COPY(CanvasBridge)
    KisOpenGLCanvas2 *m_canvas;
protected:
    KisCanvas2 *canvas() const override {
        return m_canvas->canvas();
    }
    QOpenGLContext *openglContext() const override {
        return m_canvas->context();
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
        return m_canvas->textureFormat();
    }
};

struct KisOpenGLCanvas2::Private
{
public:
    ~Private() {
        delete renderer;
    }

    boost::optional<QRect> updateRect;
    QRect canvasImageDirtyRect;
    KisOpenGLCanvasRenderer *renderer;
    QScopedPointer<KisOpenGLSync> glSyncObject;
    // The fence of the frame before glSyncObject. isBusy() waits for this one,
    // so one frame may still be on the GPU when the next one is painted.
    QScopedPointer<KisOpenGLSync> previousGlSyncObject;
    /// Times the composition and swap between aboutToCompose and frameSwapped.
    QElapsedTimer composeTimer;
#ifdef Q_OS_WIN
    /// The composition timing and the vertical blank that the estimated
    /// prediction horizon reads.
    std::unique_ptr<KisDisplayTiming> predictionTiming;
    /// The newest pen input when paintGL started, in performance-counter
    /// nanoseconds. The swap pairs it with the frame's estimated display.
    qint64 predictionInputNs = -1;
    /// The refreshes from the vertical blank to the display, read once.
    int predictionComposeFrames = -1;
#endif
    KisRepaintDebugger repaintDbg;
#ifdef Q_OS_IOS
    bool applicationActive {true};
    bool foregroundRefreshPending {false};
    bool foregroundRefreshScheduled {false};
    bool resizeDeferred {false};
    bool rendererInitializationDeferred {false};
    bool rendererInitialized {false};
    bool imageRefetchRequired {false};
    bool rendererConfigChangeDeferred {false};
    bool displayFilterChangeDeferred {false};
    bool imageColorSpaceChangeDeferred {false};
    bool contextUnavailableWarningPrinted {false};
    int contextRetryDelayMs {16};
    QSize deferredResizeOldSize;
    QSize deferredImageSize;
    QSharedPointer<KisDisplayFilter> deferredDisplayFilter;
    boost::optional<KisDisplayConfig> deferredDisplayConfig;
#endif
};

KisOpenGLCanvas2::KisOpenGLCanvas2(KisCanvas2 *canvas,
                                   KisCoordinatesConverter *coordinatesConverter,
                                   QWidget *parent,
                                   KisImageWSP image,
                                   const KisDisplayConfig &displayConfig,
                                   QSharedPointer<KisDisplayFilter> displayFilter,
                                   BitDepthMode bitDepthRequest)
    : QOpenGLWidget(parent)
    , KisCanvasWidgetBase(canvas, coordinatesConverter)
    , d(new Private())
{
    setProperty("krita_skip_srgb_surface_manager_assignment", true);

    KisConfig cfg(false);
    cfg.setCanvasState("OPENGL_STARTED");

    d->renderer = new KisOpenGLCanvasRenderer(new CanvasBridge(this), image, displayConfig, displayFilter);
    connect(this, &QOpenGLWidget::frameSwapped, this, [this, canvas] {
#ifdef Q_OS_WIN
        // frameSwapped runs just after the buffer swap, so its time is the
        // submission time of the frame. Windows reports the composition
        // timing but not when a composited frame reaches the screen.
        if (!d->predictionTiming) {
            d->predictionTiming = KisDisplayTiming::createForPlatform();
        }
        const qint64 submitNs = d->predictionTiming ? d->predictionTiming->nowNs() : 0;
        const qint64 predictionInputNs = d->predictionInputNs;
        d->predictionInputNs = -1;
#endif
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
#ifdef Q_OS_WIN
        // DWM composites the swapped frame at a vertical blank and the screen
        // shows the composition after it. The predicted line uses the delay
        // from the input of this frame to that display as an estimated
        // sample.
        {
            qint64 vblankNs = 0;
            qint64 periodNs = 0;
            const std::shared_ptr<KisPredictionHorizonEstimator> horizonEstimator =
                canvas ? canvas->predictionHorizonEstimator() : nullptr;
            if (horizonEstimator && predictionInputNs >= 0 && d->predictionTiming
                && d->predictionTiming->vblank(&vblankNs, &periodNs)) {
                if (d->predictionComposeFrames < 0) {
                    KisConfig cfg(true);
                    d->predictionComposeFrames = cfg.strokePredictionWindowsComposeFrames();
                }
                const qint64 displayNs = estimateComposedDisplayNs(
                    submitNs, vblankNs, periodNs, d->predictionComposeFrames);
                horizonEstimator->addSample(predictionInputNs, displayNs,
                                            KisPredictionHorizonEstimator::Kind::Estimated);
                KisLatencyProbe::mark("dwm_estimate",
                                      double(displayNs - submitNs) / 1000000.0, 0,
                                      d->predictionComposeFrames);
            }
        }
#endif
    });
    connect(this, &QOpenGLWidget::aboutToResize, this, [] { KisLatencyProbe::mark("gpu_fbo_recreate"); });
    // Qt emits this after paintGL and before the backing store is composited.
    // The gap from paintgl_end to here is Qt's composition setup; the gap
    // from here to frame_swapped contains the platform swap (SwapBuffers on
    // desktop OpenGL, the ANGLE exchange).
    // On Wayland the compose ends with the commit of the surface that shows the
    // canvas: its own window when the canvas is native, otherwise the
    // top-level window. The presentation feedback requested here belongs to
    // that commit.
    connect(this, &QOpenGLWidget::aboutToCompose, this, [this, canvas] {
        d->composeTimer.start();
        KisLatencyProbe::mark("canvas_about_to_compose", 0, 0, windowHandle() ? 1 : 0);
#ifdef Q_OS_ANDROID
        KisAndroidPresentationProbe::aboutToCompose();
#endif
#ifdef LIBREPAINT_WAYLAND_PRESENTATION_PROBE
        // No canvas keeps a pacer on Wayland, so only the latency log needs
        // the presented time. The prediction horizon also pairs the reply
        // with the newest pen input of this frame.
        {
            const std::shared_ptr<KisPredictionHorizonEstimator> horizonEstimator =
                canvas ? canvas->predictionHorizonEstimator() : nullptr;
            const qint64 inputNs = horizonEstimator ? horizonEstimator->latestInputNs() : -1;
            if (KisLatencyProbe::enabled() || inputNs >= 0) {
                KisWaylandPresentationProbe::requestFeedback(
                    windowHandle() ? windowHandle() : window()->windowHandle(),
                    inputNs, horizonEstimator);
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

    const bool osManagedSurfacePresent = KisPlatformPluginInterfaceFactory::instance()->surfaceColorManagedByOS();
    bool useNativeSurfaceForCanvas = osManagedSurfacePresent && cfg.enableCanvasSurfaceColorSpaceManagement();
    if (qEnvironmentVariableIsSet("KRITA_USE_NATIVE_CANVAS_SURFACE")) {
        useNativeSurfaceForCanvas = qEnvironmentVariableIntValue("KRITA_USE_NATIVE_CANVAS_SURFACE");
        qDebug() << "FPS-DEBUG: LibrePaint canvas mode is overridden:" << (useNativeSurfaceForCanvas ? "native surface" : "legacy mode") << useNativeSurfaceForCanvas << qEnvironmentVariableIsSet("KRITA_USE_NATIVE_CANVAS_SURFACE");
    }

    if (useNativeSurfaceForCanvas) {
        setAttribute(Qt::WA_NativeWindow, true);
    }

    setUpdateBehavior(PartialUpdate);

    // we should make sure the texture doesn't have alpha channel,
    // otherwise blending will not work correctly.
    if (KisOpenGLModeProber::instance()->useHDRMode()) {
        setTextureFormat(GL_RGBA16F);
    } else {
        if (bitDepthRequest == BitDepthMode::Depth10Bit) {
            if (QSurfaceFormat::defaultFormat().redBufferSize() < 10) {
                warnOpenGL <<
                    "WARNING: KisOpenGLCanvas2 was created with a 10-bit surface, "
                    "while the global surface format is still set to 8-bit. Expect "
                    "color banding to appear";
            }
            setTextureFormat(GL_RGB10_A2);
        } else {
            /**
             * When in pure OpenGL mode, the canvas surface will have alpha
             * channel. Therefore, if our canvas blending algorithm produces
             * semi-transparent pixels (and it does), then Krita window itself
             * will become transparent. Which is not good.
             *
             * In Angle mode, GL_RGB8 is not available (and the transparence effect
             * doesn't exist at all).
             */
            if (!KisOpenGL::hasOpenGLES()) {
                setTextureFormat(GL_RGB8);
            }
        }
    }

    connect(KisConfigNotifier::instance(), SIGNAL(configChanged()), SLOT(slotConfigChanged()));
    connect(KisConfigNotifier::instance(), SIGNAL(pixelGridModeChanged()), SLOT(slotPixelGridModeChanged()));

    connect(canvas->viewManager()->canvasResourceProvider(), SIGNAL(sigEffectiveCompositeOpChanged()), SLOT(slotUpdateCursorColor()));
    connect(canvas->viewManager()->canvasResourceProvider(), SIGNAL(sigPaintOpPresetChanged(KisPaintOpPresetSP)), SLOT(slotUpdateCursorColor()));

#ifdef Q_OS_IOS
    d->applicationActive = !qGuiApp ||
        QGuiApplication::applicationState() == Qt::ApplicationActive;

    if (qGuiApp) {
        connect(qGuiApp,
                &QGuiApplication::applicationStateChanged,
                this,
                [this](Qt::ApplicationState state) {
                    d->applicationActive = state == Qt::ApplicationActive;

                    if (!d->applicationActive) {
                        d->foregroundRefreshPending = true;
                        d->imageRefetchRequired = true;
                        d->contextRetryDelayMs = 16;
                        d->contextUnavailableWarningPrinted = false;
                        return;
                    }

                    d->foregroundRefreshPending = true;

                    // Qt may emit ApplicationActive before the iOS platform
                    // backing surface is usable again. Defer all FBO work by
                    // at least one event-loop turn and verify makeCurrent()
                    // before replaying it.
                    scheduleIOSForegroundRefresh();
                });
    }
#endif

    slotConfigChanged();
    slotPixelGridModeChanged();
    cfg.writeEntry("canvasState", "OPENGL_SUCCESS");
}

KisOpenGLCanvas2::~KisOpenGLCanvas2()
{
    /**
     * Since we delete openGL resources, we should make sure the
     * context is initialized properly before they are deleted.
     * Otherwise resources from some other (current) context may be
     * deleted due to resource id aliasing.
     *
     * The main symptom of resources being deleted from wrong context,
     * the canvas being locked/backened-out after some other document
     * is closed.
     */

    KisLatencyProbe::mark("gl_make_current", 0, 0, 2);
    makeCurrent();

    delete d;

    KisLatencyProbe::mark("gl_done_current", 0, 0, 1);
    doneCurrent();
}

void KisOpenGLCanvas2::setDisplayFilter(QSharedPointer<KisDisplayFilter> displayFilter)
{
#ifdef Q_OS_IOS
    if (!iosOpenGLWorkIsAllowed()) {
        d->deferredDisplayFilter = displayFilter;
        d->displayFilterChangeDeferred = true;
        d->imageRefetchRequired = true;
        return;
    }
#endif

    KisOpenGLContextSwitchLockSkipOnQt5 contextLock(this);
    d->renderer->setDisplayFilter(displayFilter);
}

void KisOpenGLCanvas2::notifyImageColorSpaceChanged(const KoColorSpace *cs)
{
#ifdef Q_OS_IOS
    if (!iosOpenGLWorkIsAllowed()) {
        d->imageColorSpaceChangeDeferred = true;
        d->imageRefetchRequired = true;
        return;
    }
#endif

    KisOpenGLContextSwitchLockSkipOnQt5 contextLock(this);
    d->renderer->notifyImageColorSpaceChanged(cs);
}

void KisOpenGLCanvas2::setWrapAroundViewingMode(bool value)
{
    d->renderer->setWrapAroundViewingMode(value);
    update();
}

bool KisOpenGLCanvas2::wrapAroundViewingMode() const
{
    return d->renderer->wrapAroundViewingMode();
}

void KisOpenGLCanvas2::setWrapAroundViewingModeAxis(WrapAroundAxis value)
{
    d->renderer->setWrapAroundViewingModeAxis(value);
    update();
}

WrapAroundAxis KisOpenGLCanvas2::wrapAroundViewingModeAxis() const
{
    return d->renderer->wrapAroundViewingModeAxis();
}

bool KisOpenGLCanvas2::event(QEvent *e)
{
#ifdef Q_OS_IOS
    if (!iosOpenGLWorkIsAllowed()) {
        switch (e->type()) {
        case QEvent::Show:
        case QEvent::DevicePixelRatioChange:
            // QOpenGLWidget::event() may initialize or recreate FBOs for
            // these events before the virtual show/resize handlers run.
            // Preserve QWidget's non-GL state transition and fold the GL
            // portion into the verified foreground resize replay.
            d->resizeDeferred = true;
            d->foregroundRefreshPending = true;
            d->imageRefetchRequired = true;
            return QWidget::event(e);
        default:
            break;
        }
    }
#endif

    return QOpenGLWidget::event(e);
}

void KisOpenGLCanvas2::initializeGL()
{
#ifdef Q_OS_IOS
    if (!iosApplicationIsActive()) {
        d->rendererInitializationDeferred = true;
        d->foregroundRefreshPending = true;
        return;
    }

    // updateConfig() normally runs before the first initializeGL(). Preserve
    // that ordering when the canvas was constructed while iOS was inactive.
    applyIOSDeferredRendererChanges();
#endif

    d->renderer->initializeGL();
    KisOpenGLSync::init(context());
    // Counts the canvas initializations and records the context format. The
    // official Qt Windows run painted a few frames and then stopped; a second
    // initialization would mean the canvas was recreated.
    KisLatencyProbe::mark("canvas_initialize_gl", 0, 0, context() ? 1 : 0);

#ifdef Q_OS_IOS
    d->rendererInitialized = true;
    d->rendererInitializationDeferred = false;
    // initializeGL() uploads the complete current projection, including any
    // CPU-side changes whose individual uploads were skipped while inactive.
    d->imageRefetchRequired = false;
#endif
}

void KisOpenGLCanvas2::resizeGL(int width, int height)
{
#ifdef Q_OS_IOS
    if (!iosOpenGLWorkIsAllowed()) {
        d->resizeDeferred = true;
        d->foregroundRefreshPending = true;
        return;
    }
#endif

    d->renderer->resizeGL(width, height);
    d->canvasImageDirtyRect = QRect(0, 0, width, height);
    KisLatencyProbe::mark("canvas_resize_gl", width, height);
}

void KisOpenGLCanvas2::paintGL()
{
#ifdef Q_OS_IOS
    if (!iosOpenGLWorkIsAllowed()) {
        d->foregroundRefreshPending = true;
        return;
    }
#endif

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
#ifdef Q_OS_WIN
    // The newest pen input when the drawing of this frame starts is the input
    // that this frame shows; frameSwapped pairs it with the display time.
    {
        const std::shared_ptr<KisPredictionHorizonEstimator> horizonEstimator =
            canvas() ? canvas()->predictionHorizonEstimator() : nullptr;
        d->predictionInputNs = horizonEstimator ? horizonEstimator->latestInputNs() : -1;
    }
#endif
    struct ProbePaintEnd {
        QElapsedTimer timer;
        ProbePaintEnd() { timer.start(); }
        ~ProbePaintEnd()
        {
            KisLatencyProbe::mark("paintgl_end",
                                  double(timer.nsecsElapsed()) / 1000.0);
        }
    } probePaintEnd;

    const QRect updateRect = d->updateRect ? *d->updateRect : QRect();

    if (!OPENGL_SUCCESS) {
        KisConfig cfg(false);
        cfg.writeEntry("canvasState", "OPENGL_PAINT_STARTED");
    }

    KisOpenglCanvasDebugger::instance()->notifyPaintRequested();
    QRect canvasImageDirtyRect = d->canvasImageDirtyRect & rect();
    d->canvasImageDirtyRect = QRect();
    d->renderer->paintCanvasOnly(canvasImageDirtyRect, updateRect);
    {
        QPainter gc(this);
        if (!updateRect.isEmpty()) {
            gc.setClipRect(updateRect);
        }

        QRect decorationsBoundingRect = coordinatesConverter()->imageRectInWidgetPixels().toAlignedRect();

        if (!updateRect.isEmpty()) {
            decorationsBoundingRect &= updateRect;
        }

        drawDecorations(gc, decorationsBoundingRect);
    }

    d->repaintDbg.paint(this, updateRect.isEmpty() ? rect() : updateRect);

    // We create the glFenceSync object here instead of in KisOpenGLRenderer,
    // because the glFenceSync object should be created after all render
    // commands in a frame, not just the OpenGL canvas itself. Putting it
    // outside of KisOpenGLRenderer allows the canvas widget to do extra
    // rendering, which a QtQuick2-based canvas will need.
    d->previousGlSyncObject.reset(d->glSyncObject.take());
    d->glSyncObject.reset(new KisOpenGLSync());

    if (!OPENGL_SUCCESS) {
        KisConfig cfg(false);
        cfg.writeEntry("canvasState", "OPENGL_SUCCESS");
        OPENGL_SUCCESS = true;
    }
}

void KisOpenGLCanvas2::paintEvent(QPaintEvent *e)
{
#ifdef Q_OS_IOS
    if (!iosOpenGLWorkIsAllowed()) {
        d->foregroundRefreshPending = true;
        e->accept();
        return;
    }
#endif

    // x/y = the paint event rect, extra bit 1 = the widget is visible, bit 2 =
    // the widget is minimized, bit 4 = the previous updateRect was still set
    // (the assert below drops the paint in that case). Together with
    // canvas_update_issued this separates "Qt never delivered a paint event"
    // from "a paint event arrived but painted nothing".
    KisLatencyProbe::mark("canvas_paint_event", e->rect().width(), e->rect().height(),
                          (isVisible() ? 1 : 0) | (isMinimized() ? 2 : 0) |
                          (d->updateRect ? 4 : 0));

    KIS_SAFE_ASSERT_RECOVER_RETURN(!d->updateRect);

    if (qFuzzyCompare(devicePixelRatioF(), qRound(devicePixelRatioF()))) {
        /**
         * Enable partial updates **only** for the case when we have
         * integer scaling. There is a bug in Qt that causes artifacts
         * otherwise:
         *
         * See https://bugs.kde.org/show_bug.cgi?id=441216
         */
        d->updateRect = e->rect();
    } else {
        d->updateRect = this->rect();
    }

    {
        KisLatencyProbe::ScopedInterval interval("canvas_paint_time");
        QOpenGLWidget::paintEvent(e);
    }

    d->updateRect = boost::none;
}

void KisOpenGLCanvas2::resizeEvent(QResizeEvent *e)
{
#ifdef Q_OS_IOS
    if (!iosOpenGLWorkIsAllowed()) {
        if (!d->resizeDeferred) {
            d->deferredResizeOldSize = e->oldSize();
        }
        d->resizeDeferred = true;
        d->foregroundRefreshPending = true;
        e->accept();
        return;
    }
#endif

    QOpenGLWidget::resizeEvent(e);
}

#ifdef Q_OS_IOS
bool KisOpenGLCanvas2::iosApplicationIsActive() const
{
    return d->applicationActive &&
        (!qGuiApp || QGuiApplication::applicationState() == Qt::ApplicationActive);
}

bool KisOpenGLCanvas2::iosOpenGLWorkIsAllowed() const
{
    return iosApplicationIsActive() && !d->foregroundRefreshPending;
}

void KisOpenGLCanvas2::scheduleIOSForegroundRefresh(int delayMs)
{
    if (!iosApplicationIsActive() || d->foregroundRefreshScheduled) {
        return;
    }

    d->foregroundRefreshScheduled = true;
    QTimer::singleShot(delayMs, this, [this] {
        d->foregroundRefreshScheduled = false;
        replayIOSDeferredOpenGLWork();
    });
}

void KisOpenGLCanvas2::applyIOSDeferredRendererChanges()
{
    if (d->rendererConfigChangeDeferred) {
        d->rendererConfigChangeDeferred = false;
        d->renderer->updateConfig();
    }

    if (d->deferredDisplayConfig) {
        const KisDisplayConfig config = *d->deferredDisplayConfig;
        d->deferredDisplayConfig = boost::none;
        d->renderer->setDisplayConfig(config);
    }

    if (d->displayFilterChangeDeferred) {
        const QSharedPointer<KisDisplayFilter> displayFilter = d->deferredDisplayFilter;
        d->deferredDisplayFilter.clear();
        d->displayFilterChangeDeferred = false;
        d->renderer->setDisplayFilter(displayFilter);
    }

    if (d->imageColorSpaceChangeDeferred) {
        d->imageColorSpaceChangeDeferred = false;
        const KisImageSP image = canvas()->image();
        if (image) {
            d->renderer->notifyImageColorSpaceChanged(image->colorSpace());
        }
    }

    if (d->deferredImageSize.isValid()) {
        const QSize imageSize = d->deferredImageSize;
        d->deferredImageSize = QSize();
        d->renderer->finishResizingImage(imageSize.width(), imageSize.height());
    }
}

void KisOpenGLCanvas2::replayIOSDeferredOpenGLWork()
{
    if (!iosApplicationIsActive()) {
        return;
    }

    // Keep all normal paint and projection paths closed until the context
    // preflight and any deferred resize have finished.
    d->foregroundRefreshPending = true;

    QOpenGLContext * const widgetContext = context();
    QOpenGLContext * const previousContext = QOpenGLContext::currentContext();
    QSurface * const previousSurface = previousContext ? previousContext->surface() : nullptr;

    if (widgetContext) {
        if (!widgetContext->isValid()) {
            if (!d->contextUnavailableWarningPrinted) {
                qWarning() << "iPadOS canvas foreground restore is waiting for a valid OpenGL context";
                d->contextUnavailableWarningPrinted = true;
            }

            const int retryDelayMs = d->contextRetryDelayMs;
            d->contextRetryDelayMs = qMin(d->contextRetryDelayMs * 2, kMaxContextRetryDelayMs);
            scheduleIOSForegroundRefresh(retryDelayMs);
            return;
        }

        makeCurrent();
        if (QOpenGLContext::currentContext() != widgetContext) {
            if (previousContext && previousSurface &&
                QOpenGLContext::currentContext() != previousContext) {
                previousContext->makeCurrent(previousSurface);
            }

            if (!d->contextUnavailableWarningPrinted) {
                qWarning() << "iPadOS canvas foreground restore is waiting for its OpenGL surface";
                d->contextUnavailableWarningPrinted = true;
            }

            const int retryDelayMs = d->contextRetryDelayMs;
            d->contextRetryDelayMs = qMin(d->contextRetryDelayMs * 2, kMaxContextRetryDelayMs);
            scheduleIOSForegroundRefresh(retryDelayMs);
            return;
        }
    } else if (d->rendererInitialized) {
        if (!d->contextUnavailableWarningPrinted) {
            qWarning() << "iPadOS canvas foreground restore is waiting for its OpenGL context";
            d->contextUnavailableWarningPrinted = true;
        }

        const int retryDelayMs = d->contextRetryDelayMs;
        d->contextRetryDelayMs = qMin(d->contextRetryDelayMs * 2, kMaxContextRetryDelayMs);
        scheduleIOSForegroundRefresh(retryDelayMs);
        return;
    }

    d->contextRetryDelayMs = 16;
    d->contextUnavailableWarningPrinted = false;
    d->foregroundRefreshPending = false;

    if (widgetContext) {
        // QOpenGLWidget may have called initializeGL() while the application
        // was transitioning out of Active. Its internal initialization has
        // completed, so finish Krita's renderer initialization explicitly now
        // that the context is current and legal to use.
        if (d->rendererInitializationDeferred && !d->rendererInitialized) {
            applyIOSDeferredRendererChanges();
            d->renderer->initializeGL();
            KisOpenGLSync::init(widgetContext);
            d->rendererInitialized = true;
            d->rendererInitializationDeferred = false;
        } else {
            applyIOSDeferredRendererChanges();
        }
    }

    if (d->resizeDeferred) {
        const QSize oldSize = d->deferredResizeOldSize;
        d->deferredResizeOldSize = QSize();
        d->resizeDeferred = false;

        QResizeEvent deferredEvent(size(), oldSize);
        QOpenGLWidget::resizeEvent(&deferredEvent);
    }

    if (widgetContext && previousContext != widgetContext) {
        if (previousContext && previousSurface) {
            previousContext->makeCurrent(previousSurface);
        } else if (QOpenGLContext::currentContext() == widgetContext) {
            doneCurrent();
        }
    }

    d->canvasImageDirtyRect = rect();

    if (d->imageRefetchRequired) {
        d->imageRefetchRequired = false;
        canvas()->refetchDataFromImage();
    }

    canvas()->updateCanvas();
    update();
}
#endif

void KisOpenGLCanvas2::paintToolOutline(const KisOptimizedBrushOutline &path, int thickness)
{
#ifdef Q_OS_IOS
    if (!iosOpenGLWorkIsAllowed()) {
        return;
    }
#endif

    /**
     * paintToolOutline() is called from drawDecorations(), which has clipping
     * set only for QPainter-based painting; here we paint in native mode, so we
     * should care about clipping manually
     *
     * `d->updateRect` might be empty in case the fractional DPI workaround
     * is active.
     */
    const QRect updateRect = d->updateRect ? *d->updateRect : QRect();

    d->renderer->paintToolOutline(path, updateRect, thickness);
}

bool KisOpenGLCanvas2::isBusy() const
{
#ifdef Q_OS_IOS
    if (!iosOpenGLWorkIsAllowed()) {
        return false;
    }
#endif

    KisLatencyProbe::ScopedInterval interval("canvas_busy_time");
    // One frame may be in flight. Waiting for the newest fence deferred about
    // 75 % of the stroke updates on GNOME Wayland by about 3 ms, because a
    // stroke update usually arrives within 1.5 ms after the previous paint
    // (Issue #108, 2026-12-02). The fence of the frame before still keeps the
    // GPU queue from growing beyond two frames.
    const bool isBusyStatus = d->previousGlSyncObject && !d->previousGlSyncObject->isSignaled();
    KisOpenglCanvasDebugger::instance()->notifySyncStatus(isBusyStatus);
    return isBusyStatus;
}

void KisOpenGLCanvas2::setLodResetInProgress(bool value)
{
    d->renderer->setLodResetInProgress(value);
}

void KisOpenGLCanvas2::slotConfigChanged()
{
#ifdef Q_OS_IOS
    if (!iosOpenGLWorkIsAllowed()) {
        d->rendererConfigChangeDeferred = true;
        notifyConfigChanged();
        return;
    }
#endif

    d->renderer->updateConfig();

    notifyConfigChanged();
}

void KisOpenGLCanvas2::slotPixelGridModeChanged()
{
    d->renderer->updatePixelGridMode();

    update();
}

void KisOpenGLCanvas2::slotUpdateCursorColor()
{
    d->renderer->updateCursorColor();
}

void KisOpenGLCanvas2::slotShowFloatingMessage(const QString &message, int timeout, bool priority)
{
    canvas()->imageView()->showFloatingMessage(message, QIcon(), timeout, priority ? KisFloatingMessage::High : KisFloatingMessage::Medium);
}

QVariant KisOpenGLCanvas2::inputMethodQuery(Qt::InputMethodQuery query) const
{
    return processInputMethodQuery(query);
}

void KisOpenGLCanvas2::inputMethodEvent(QInputMethodEvent *event)
{
    processInputMethodEvent(event);
}

void KisOpenGLCanvas2::focusInEvent(QFocusEvent *event)
{
    processFocusInEvent(event);
}

void KisOpenGLCanvas2::focusOutEvent(QFocusEvent *event)
{
    processFocusOutEvent(event);
}

void KisOpenGLCanvas2::hideEvent(QHideEvent *e)
{
    QOpenGLWidget::hideEvent(e);
    notifyDecorationsWindowMinimized(true);
}

void KisOpenGLCanvas2::showEvent(QShowEvent *e)
{
    QOpenGLWidget::showEvent(e);
    notifyDecorationsWindowMinimized(false);
}

void KisOpenGLCanvas2::setDisplayConfig(const KisDisplayConfig &config)
{
#ifdef Q_OS_IOS
    if (!iosOpenGLWorkIsAllowed()) {
        d->deferredDisplayConfig = config;
        d->imageRefetchRequired = true;
        return;
    }
#endif

    KisOpenGLContextSwitchLockSkipOnQt5 contextLock(this);
    d->renderer->setDisplayConfig(config);
}

void KisOpenGLCanvas2::channelSelectionChanged(const QBitArray &channelFlags)
{
    d->renderer->channelSelectionChanged(channelFlags);
}


void KisOpenGLCanvas2::finishResizingImage(qint32 w, qint32 h)
{
#ifdef Q_OS_IOS
    if (!iosOpenGLWorkIsAllowed()) {
        d->deferredImageSize = QSize(w, h);
        d->imageRefetchRequired = true;
        return;
    }
#endif

    KisOpenGLContextSwitchLockSkipOnQt5 contextLock(this);
    d->renderer->finishResizingImage(w, h);
}

KisUpdateInfoSP KisOpenGLCanvas2::startUpdateCanvasProjection(const QRect & rc)
{
    return d->renderer->startUpdateCanvasProjection(rc);
}


QRect KisOpenGLCanvas2::updateCanvasProjection(KisUpdateInfoSP info)
{
#ifdef Q_OS_IOS
    if (!iosOpenGLWorkIsAllowed()) {
        // The projection itself remains authoritative. Drop only this GPU
        // upload and rebuild all texture data once foreground GL is legal.
        d->imageRefetchRequired = true;
        return rect();
    }
#endif

    KisLatencyProbe::ScopedInterval interval("projection_upload_time");
    return d->renderer->updateCanvasProjection(info);
}

QVector<QRect> KisOpenGLCanvas2::updateCanvasProjection(const QVector<KisUpdateInfoSP> &infoObjects)
{
#ifdef Q_OS_IOS
    if (!iosOpenGLWorkIsAllowed()) {
        // Do not construct the context-switch lock while inactive; it calls
        // QOpenGLWidget::makeCurrent() before dispatching individual updates.
        return KisCanvasWidgetBase::updateCanvasProjection(infoObjects);
    }
#endif

    KisLatencyProbe::ScopedInterval interval("projection_upload_time");
    KisOpenGLContextSwitchLockSkipOnQt5 contextLock(this);
    return KisCanvasWidgetBase::updateCanvasProjection(infoObjects);
}

void KisOpenGLCanvas2::updateCanvasImage(const QRect &imageUpdateRect)
{
    d->canvasImageDirtyRect |= imageUpdateRect;
    // x/y = the requested region. The count is the number of QWidget::update
    // calls the canvas makes; a desktop path that issues more of them than
    // the ANGLE path is a candidate for its extra CPU time.
    KisLatencyProbe::mark("canvas_widget_update_request", imageUpdateRect.width(),
                          imageUpdateRect.height(), 1);
    update(imageUpdateRect);
}

void KisOpenGLCanvas2::updateCanvasDecorations(const QRect &decoUpdateRect)
{
    KisLatencyProbe::mark("canvas_widget_update_request", decoUpdateRect.width(),
                          decoUpdateRect.height(), 2);
    update(decoUpdateRect);
}
bool KisOpenGLCanvas2::callFocusNextPrevChild(bool next)
{
    return focusNextPrevChild(next);
}

KisOpenGLImageTexturesSP KisOpenGLCanvas2::openGLImageTextures() const
{
    return d->renderer->openGLImageTextures();
}

KisOpenGLCanvas2::BitDepthMode KisOpenGLCanvas2::currentBitDepthMode() const 
{
    return
        textureFormat() == GL_RGB10_A2 &&
        format().redBufferSize() == 10 &&
        format().greenBufferSize() == 10 &&
        format().blueBufferSize() == 10 ?
            BitDepthMode::Depth10Bit :
            BitDepthMode::Depth8Bit;
}

QString KisOpenGLCanvas2::currentBitDepthUserReport() const {
    QString report;
    QDebug str(&report);

    str << "Texture Format: " << Qt::hex << Qt::showbase << textureFormat() << Qt::reset;

    switch (textureFormat()) {
        case GL_RGB10_A2:
            str << " (" << "GL_RGB10_A2" << ")";
            break;
// not available in openGLES
#ifdef GL_RGB10
            case GL_RGB10:
            str << " (" << "GL_RGB10" << ")";
            break;
#endif /* GL_RGB10 */
// not available in openGLES
#ifdef GL_RGB12
        case GL_RGB12:
            str << " (" << "GL_RGB12" << ")";
            break;
#endif /* GL_RGB12 */
// not available in openGLES
#ifdef GL_RGBA16
        case GL_RGBA16:
            str << " (" << "GL_RGBA16" << ")";
            break;
#endif /* GL_RGBA16 */
// not available in openGLES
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
        << "R: " << format().redBufferSize() << " "
        << "G: " << format().greenBufferSize() << " "
        << "B: " << format().blueBufferSize() << " "
        << "A: " << format().alphaBufferSize() << Qt::endl;

    QWindow *win = windowHandle();
    if (win) {
        str << "Window Buffer Size: "
        << "R: " << win->format().redBufferSize() << " "
        << "G: " << win->format().greenBufferSize() << " "
        << "B: " << win->format().blueBufferSize() << " "
        << "A: " << win->format().alphaBufferSize() << Qt::endl;
    }

    if (win) {
        str << "Global Buffer Size: "
        << "R: " << QSurfaceFormat::defaultFormat().redBufferSize() << " "
        << "G: " << QSurfaceFormat::defaultFormat().greenBufferSize() << " "
        << "B: " << QSurfaceFormat::defaultFormat().blueBufferSize() << " "
        << "A: " << QSurfaceFormat::defaultFormat().alphaBufferSize() << Qt::endl;
    }

    return report;
}
