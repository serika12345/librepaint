/* This file is part of the KDE project
 *
 * SPDX-FileCopyrightText: 2006, 2010 Boudewijn Rempt <boud@valdyas.org>
 * SPDX-FileCopyrightText: 2010 Lukáš Tvrdý <lukast.dev@gmail.com>
 * SPDX-FileCopyrightText: 2011 Silvio Heinrich <plassy@web.de>
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <KisLatencyProbe.h>
#include <KisL1Switches.h>
#include <KisPredictionHorizonEstimator.h>
#include <KisScreenMigrationTracker.h>
#include "canvas/KisAndroidPrediction.h"
#ifdef Q_OS_ANDROID
#include "canvas/KisAndroidInputBridge.h"
#endif
#include "kis_canvas2.h"

#include <QThread>
#include <QMetaMethod>
#include <klocalizedstring.h>

#include <functional>
#include <numeric>

#include <QApplication>
#include <QPointer>
#include <QWidget>
#include <QVBoxLayout>
#include <QTime>
#include <QMouseEvent>
#include <QScreen>
#include <QWindow>

#include <kis_debug.h>

#include <KoUnit.h>
#include <KoShapeManager.h>
#include <flake/KisSelectedShapesProxy.h>
#include <KoCanvasControllerWidget.h>
#include <document/KisDocument.h>
#include <KoSelection.h>
#include <KoShapeController.h>
#include <KisReferenceImagesLayer.h>
#include <KoSvgTextShape.h>


#include <kis_lod_transform.h>
#include <input/ui/kis_tool_proxy.h>
#include "KisInputActionGroup.h"
#include "KisQStringListFwd.h"
#include "KisReferenceImagesDecoration.h"
#include "KisWraparoundAxis.h"
#include "KoCanvasController.h"
#include "KoZoomMode.h"
#include "animation/kis_animation_frame_cache_fwd.h"
#include "kis_assert.h"
#include "kis_coordinates_converter.h"
#include "kis_prescaled_projection.h"
#include "kis_qpainter_projection_factory.h"
#include "kis_image.h"
#include "KisImageBarrierLock.h"
#include "kis_undo_adapter.h"
#include "flake/kis_shape_layer.h"
#include "canvas/kis_canvas_resource_provider.h"
#include "application/ui/workspace/KisViewManager.h"
#include "application/kis_config.h"
#include "kis_config_notifier.h"
#include "kis_abstract_canvas_widget.h"
#include "kis_qpainter_canvas.h"
#include "kis_group_layer.h"
#include "flake/kis_shape_controller.h"
#include "kis_update_info.h"
#include "nodes/kis_node_manager.h"
#include "kis_selection.h"
#include "kis_selection_component.h"
#include "flake/kis_shape_selection.h"
#include "kis_selection_mask.h"
#include "kis_image_config.h"
#include <KisImageConfigNotifier.h>
#include "kis_infinity_manager.h"
#include "kis_signal_compressor.h"
#include "kis_display_color_converter.h"
#include "kis_exposure_gamma_correction_interface.h"
#include "application/ui/workspace/KisView.h"
#include "kis_canvas_controller.h"
#include "kis_grid_config.h"
#include "application/ui/workspace/KisMainWindow.h"

#include "KisCanvasAnimationState.h"
#include <animation/kis_animation_frame_cache.h>
#include "opengl/kis_opengl_canvas2.h"
#include "opengl/KisOpenGLChildWindowCanvas.h"
#include "opengl/KisCanvasSurfaceWindow.h"
#include "opengl/kis_opengl_image_textures.h"
#include "opengl/kis_opengl.h"
#include "canvas/kis_fps_decoration.h"

#include "KoColorConversionTransformation.h"
#include "KisProofingConfiguration.h"

#include <optional>
#include <QtGlobal>
#include <qcursor.h>
#include <QDebug>
#include <qlogging.h>
#include <qnamespace.h>
#include <qnumeric.h>
#include <qobject.h>
#include <qobjectdefs.h>
#include <qscopedpointer.h>
#include <qsharedpointer.h>
#include <resources/kis_favorite_resource_manager.h>
#include <resources/kis_popup_palette.h>

#include "canvas/kis_painting_assistants_decoration.h"

#include "kis_canvas_updates_compressor.h"
#include "KisCanvasFramePacer.h"

#include <KisStrokeSpeedMonitor.h>

#include "kis_wrapped_rect.h"
#include "kis_algebra_2d.h"
#include "kis_image_signal_router.h"

#include "KisSnapPixelStrategy.h"
#include "canvas/KisDisplayConfig.h"
#include <KoIcon.h>

#include <config-use-surface-color-management-api.h>
#if KRITA_USE_SURFACE_COLOR_MANAGEMENT_API

#include <surfacecolormanagement/KisSurfaceColorManagerInterface.h>
#include <canvas/KisCanvasSurfaceColorSpaceManager.h>
#include <canvas/KisRootSurfaceInfoProxy.h>

#endif /* KRITA_USE_SURFACE_COLOR_MANAGEMENT_API */

#include <application/ui/orchestration/KisPlatformPluginInterfaceFactory.h>
#include <canvas/KisMultiSurfaceStateManager.h>
#include <KisCanvasState.h>

namespace {
    struct ShapeLifetimeWrapper : KoShape::ShapeChangeListener
    {
        ShapeLifetimeWrapper(KoShape *shape, std::function<void()> destructionHandler)
            : m_shape(shape),
              m_destructionHandler(destructionHandler)
        {
            KIS_SAFE_ASSERT_RECOVER_RETURN(destructionHandler);
            KIS_SAFE_ASSERT_RECOVER_RETURN(shape);

            shape->addShapeChangeListener(this);
        }

        void notifyShapeChanged(KoShape::ChangeType type, KoShape *) override {
            if (type == KoShape::Deleted) {
                m_destructionHandler();
                m_shape = nullptr;
            }
        }

        KoShape* shape() const {
            return m_shape;
        }

    private:
        KoShape *m_shape = nullptr;
        std::function<void()> m_destructionHandler;
    };
}

class Q_DECL_HIDDEN KisCanvas2::KisCanvas2Private
{
    struct CanvasInputActionGroupsMaskInterface : public KisInputActionGroupsMaskInterface
    {
        KisCanvas2Private *canvasPrivate = nullptr;

        explicit CanvasInputActionGroupsMaskInterface(KisCanvas2Private *canvasPrivate)
            : canvasPrivate(canvasPrivate)
        {
        }

        KisInputActionGroupsMask inputActionGroupsMask() const override
        {
            Q_ASSERT(canvasPrivate);
            return canvasPrivate->inputActionGroupsMask;
        }

        void setInputActionGroupsMask(KisInputActionGroupsMask mask) override
        {
            if (canvasPrivate) {
                canvasPrivate->inputActionGroupsMask = mask;
            }
        }
    };

public:
    KisCanvas2Private(KisCanvas2 *parent,
                      KisCoordinatesConverter *coordConverter,
                      QPointer<KisView> view,
                      KoCanvasResourceProvider *resourceManager)
        : q(parent)
        , coordinatesConverter(coordConverter)
        , view(view)
        , shapeManager(parent)
        , selectedShapesProxy(&shapeManager)
        , toolProxy(parent)
        , proofingConfig(new KisProofingConfiguration)
        , displayColorConverter(resourceManager, view)
        , inputActionGroupsMaskInterface(new CanvasInputActionGroupsMaskInterface(this))
        , regionOfInterestUpdateCompressor(100, KisSignalCompressor::FIRST_INACTIVE)
        , referencesBoundsUpdateCompressor(100, KisSignalCompressor::FIRST_INACTIVE)
    {
#if KRITA_USE_SURFACE_COLOR_MANAGEMENT_API
        if (KisPlatformPluginInterfaceFactory::instance()->surfaceColorManagedByOS()) {
            rootSurfaceInfoProxy = new KisRootSurfaceInfoProxy(view, q);
            multiSurfaceSetupManager.setRootSurfaceInfoProxy(rootSurfaceInfoProxy);
            connect(rootSurfaceInfoProxy,
                    &KisRootSurfaceInfoProxy::sigRootSurfaceProfileChanged,
                    parent,
                    [this](const KoColorProfile *profile) {
                        if (!multiSurfaceState)
                            return;
                        auto newState = multiSurfaceSetupManager.onGuiSurfaceFormatChanged(*multiSurfaceState, profile);
                        assignChangedMultiSurfaceState(newState);
                    });
        }
#endif
    }

    ~KisCanvas2Private()
    {
        inputActionGroupsMaskInterface->canvasPrivate = nullptr;

        // We need to make sure that the QScopedPointer gets freed within the scope
        // of KisCanvas2Private's lifespan. For some reason, this isn't guaranteed
        // and was causing a crash when closing a file when playback is happening
        // and there are multiple images. See Bug: 499658
        animationPlayer.reset();
    }

    KisCanvas2 *q = 0;
    KisCoordinatesConverter *coordinatesConverter = 0;
    QPointer<KisView>view;
    KisAbstractCanvasWidget *canvasWidget = 0;
    KoShapeManager shapeManager;
    KisSelectedShapesProxy selectedShapesProxy;
    bool currentCanvasIsOpenGL = true;
    std::optional<ShapeLifetimeWrapper> groupModeShapeWrapper;

    int openGLFilterMode = 0;
    KisToolProxy toolProxy;
    KisPrescaledProjectionSP prescaledProjection;
    std::shared_ptr<KisPredictionHorizonEstimator> predictionHorizonEstimator;

    KisSignalCompressor canvasUpdateCompressor;
    QRect savedCanvasProjectionUpdateRect;
    QRect savedOverlayUpdateRect;
    bool updateSceneRequested = false;

    QBitArray channelFlags;
    KisProofingConfigurationSP proofingConfig;
    bool proofingConfigUpdated = false;

    KisPopupPalette *popupPalette = 0;
    KisDisplayColorConverter displayColorConverter;

    KisCanvasUpdatesCompressor projectionUpdatesCompressor;
    QScopedPointer<KisCanvasAnimationState> animationPlayer;
    KisAnimationFrameCacheSP frameCache;
    bool lodPreferredInImage = false;
    bool bootstrapLodBlocked = false;
    QPointer<KoShapeManager> currentlyActiveShapeManager;
    KisInputActionGroupsMask inputActionGroupsMask = AllActionGroup;
    QSharedPointer<CanvasInputActionGroupsMaskInterface> inputActionGroupsMaskInterface;

    KisSignalCompressor frameRenderStartCompressor;

    // Issues canvas updates once per display refresh where the platform
    // reports the refresh (Issue #108); null keeps an update per request.
    std::unique_ptr<KisCanvasFramePacer> framePacer;
    bool issuingPacedUpdate = false;

    // Follows the screen of the canvas on Android, where the prediction
    // supplier needs its device pixel ratio.
    QScopedPointer<KisScreenMigrationTracker> screenMigrationTracker;

    // The Wayland child window canvas draws as soon as an update is pending.
    // No pacer and no rate-limiting compressor delays its frames.
    bool canvasDrawsImmediately = false;

    KisSignalCompressor regionOfInterestUpdateCompressor;
    KisSignalCompressor referencesBoundsUpdateCompressor;
    QRect regionOfInterest;
    qreal regionOfInterestMargin = 0.25;

    QRect renderingLimit;
    int isBatchUpdateActive = 0;

#if KRITA_USE_SURFACE_COLOR_MANAGEMENT_API
    QScopedPointer<KisCanvasSurfaceColorSpaceManager> surfaceColorManager;
    KisRootSurfaceInfoProxy *rootSurfaceInfoProxy;
#endif
    KisMultiSurfaceStateManager multiSurfaceSetupManager;
    std::optional<KisMultiSurfaceStateManager::State> multiSurfaceState;

    bool effectiveLodAllowedInImage() const {
        return lodPreferredInImage && !bootstrapLodBlocked;
    }

    bool lodIsSupported() const {
        return currentCanvasIsOpenGL &&
                KisOpenGL::supportsLoD() &&
                (openGLFilterMode == KisOpenGL::TrilinearFilterMode ||
                 openGLFilterMode == KisOpenGL::HighQualityFiltering);
    }

    void setActiveShapeManager(KoShapeManager *shapeManager);

    QRect docUpdateRectToWidget(const QRectF &docRect);

    int currentScreenId() const {
        int canvasScreenNumber = qApp->screens().indexOf(view->currentScreen());

        if (canvasScreenNumber < 0) {
            warnKrita << "Couldn't detect the screen that LibrePaint belongs to..." << ppVar(view->currentScreen());
            canvasScreenNumber = 0;
        }
        return canvasScreenNumber;
    }

    void assignChangedMultiSurfaceStateSkipCanvasSurface(const KisMultiSurfaceStateManager::State &newState);
    void assignChangedMultiSurfaceState(const KisMultiSurfaceStateManager::State &newState);
};

namespace {
KoShapeManager* fetchShapeManagerFromNode(KisNodeSP node)
{
    KoShapeManager *shapeManager = 0;
    KisSelectionSP selection;

    if (KisLayer *layer = dynamic_cast<KisLayer*>(node.data())) {
        KisShapeLayer *shapeLayer = dynamic_cast<KisShapeLayer*>(layer);
        if (shapeLayer) {
            shapeManager = shapeLayer->shapeManager();

        }
    } else if (KisSelectionMask *mask = dynamic_cast<KisSelectionMask*>(node.data())) {
        selection = mask->selection();
    }

    if (!shapeManager && selection && selection->hasShapeSelection()) {
        KisShapeSelection *shapeSelection = dynamic_cast<KisShapeSelection*>(selection->shapeSelection());
        KIS_ASSERT_RECOVER_RETURN_VALUE(shapeSelection, 0);

        shapeManager = shapeSelection->shapeManager();
    }

    return shapeManager;
}
}

KisCanvas2::KisCanvas2(KisCoordinatesConverter *coordConverter, KoCanvasResourceProvider *resourceManager, KisMainWindow *mainWindow, KisView *view, KoShapeControllerBase *sc)
    : KoCanvasBase(sc, resourceManager)
    , m_d(new KisCanvas2Private(this, coordConverter, view, resourceManager))
{
    /**
     * While loading LoD should be blocked. Only when GUI has finished
     * loading and zoom level settled down, LoD is given a green
     * light.
     */
    m_d->bootstrapLodBlocked = true;
    connect(mainWindow, SIGNAL(guiLoadingFinished()), SLOT(bootstrapFinished()));

    KisImageConfig config(false);

    m_d->canvasUpdateCompressor.setDelay(1000 / config.fpsLimit());
    m_d->canvasUpdateCompressor.setMode(KisSignalCompressor::FIRST_ACTIVE);

    m_d->frameRenderStartCompressor.setDelay(1000 / config.fpsLimit());
    m_d->frameRenderStartCompressor.setMode(KisSignalCompressor::FIRST_ACTIVE);
    snapGuide()->overrideSnapStrategy(KoSnapGuide::PixelSnapping, new KisSnapPixelStrategy());
}

void KisCanvas2::setup()
{
    // a bit of duplication from slotConfigChanged()
    KisConfig cfg(true);
    m_d->predictionHorizonEstimator =
        std::make_shared<KisPredictionHorizonEstimator>(cfg.strokePredictionHorizonQuantile());
    m_d->coordinatesConverter->setVastScrolling(cfg.vastScrolling());
    m_d->lodPreferredInImage = cfg.levelOfDetailEnabled();
    m_d->regionOfInterestMargin = KisImageConfig(true).animationCacheRegionOfInterestMargin();

    createCanvas(cfg.useOpenGL());

    setLodPreferredInCanvas(m_d->lodPreferredInImage);

    connect(m_d->view->canvasController()->proxyObject, SIGNAL(effectiveZoomChanged(qreal)), SLOT(slotEffectiveZoomChanged(qreal)));
    connect(m_d->view->canvasController()->proxyObject, &KoCanvasControllerProxyObject::canvasStateChanged, this, &KisCanvas2::slotCanvasStateChanged);

    connect(KisConfigNotifier::instance(), SIGNAL(configChanged()), SLOT(slotConfigChanged()));
    connect(KisImageConfigNotifier::instance(), &KisImageConfigNotifier::globalProofingConfigChanged,
            this, &KisCanvas2::slotChangeGlobalProofingConfig);

    /**
     * We switch the shape manager every time vector layer or
     * shape selection is activated. Flake does not expect this
     * and connects all the signals of the global shape manager
     * to the clients in the constructor. To workaround this we
     * forward the signals of local shape managers stored in the
     * vector layers to the signals of global shape manager. So the
     * sequence of signal deliveries is the following:
     *
     * shapeLayer.m_d.canvas.m_shapeManager.selection() ->
     * shapeLayer ->
     * shapeController ->
     * globalShapeManager.selection()
     */

    KisShapeController *kritaShapeController = static_cast<KisShapeController*>(shapeController()->documentBase());
    connect(kritaShapeController, SIGNAL(selectionChanged()),
            this, SLOT(slotSelectionChanged()));
    connect(kritaShapeController, SIGNAL(selectionContentChanged()),
            selectedShapesProxy(), SIGNAL(selectionContentChanged()));
    connect(kritaShapeController, SIGNAL(currentLayerChanged(const KoShapeLayer*)),
            selectedShapesProxy(), SIGNAL(currentLayerChanged(const KoShapeLayer*)));

    connect(&m_d->canvasUpdateCompressor, SIGNAL(timeout()), SLOT(slotDoCanvasUpdate()));

    connect(this, SIGNAL(sigCanvasCacheUpdated()), SLOT(slotCanvasCacheUpdated()));
    connect(&m_d->frameRenderStartCompressor, SIGNAL(timeout()), SLOT(updateCanvasProjection()));

    connect(this, SIGNAL(sigContinueResizeImage(qint32,qint32)), SLOT(finishResizingImage(qint32,qint32)));

    connect(&m_d->regionOfInterestUpdateCompressor, SIGNAL(timeout()), SLOT(slotUpdateRegionOfInterest()));
    connect(&m_d->referencesBoundsUpdateCompressor, SIGNAL(timeout()), SLOT(slotUpdateReferencesBounds()));

    connect(m_d->view->document(), SIGNAL(sigReferenceImagesChanged()), &m_d->referencesBoundsUpdateCompressor, SLOT(start()));

    initializeFpsDecoration();

    m_d->animationPlayer.reset(new KisCanvasAnimationState(this));
}

void KisCanvas2::initializeFpsDecoration()
{
    KisConfig cfg(true);
    KisStrokeSpeedMonitor *monitor = KisStrokeSpeedMonitor::instance();
    connect(monitor, SIGNAL(sigStatsUpdated()), this, SLOT(updateCanvas()), Qt::UniqueConnection);
    monitor->setHaveStrokeSpeedMeasurement(cfg.enableBrushSpeedLogging());

    const bool shouldShowDebugOverlay =
        (canvasIsOpenGL() && cfg.enableOpenGLFramerateLogging()) ||
        cfg.enableBrushSpeedLogging();

    if (shouldShowDebugOverlay && !decoration(KisFpsDecoration::idTag)) {
        addDecoration(new KisFpsDecoration(imageView()));
    } else if (!shouldShowDebugOverlay && decoration(KisFpsDecoration::idTag)) {
        m_d->canvasWidget->removeDecoration(KisFpsDecoration::idTag);
    }
}

std::shared_ptr<KisPredictionHorizonEstimator> KisCanvas2::predictionHorizonEstimator() const
{
    return m_d->predictionHorizonEstimator;
}

KisCanvas2::~KisCanvas2()
{
    delete m_d;
}

void KisCanvas2::setCanvasWidget(KisAbstractCanvasWidget *widget)
{
    if (m_d->popupPalette) {
        m_d->popupPalette->setParent(widget->widget());
    }

    if (m_d->canvasWidget) {
        /**
         * We are switching the canvas type. We should reinitialize our
         * connections to decorations and input manager
         */

        widget->setDecorations(m_d->canvasWidget->decorations());

        m_d->canvasWidget = widget;
        if (m_inputCanvasWidgetChangedCallback) {
            m_inputCanvasWidgetChangedCallback();
        }
    } else {
        m_d->canvasWidget = widget;
    }

    if (!m_d->canvasWidget->decoration(INFINITY_DECORATION_ID)) {
        KisInfinityManager *manager = new KisInfinityManager(m_d->view, this);
        manager->setVisible(true);
        m_d->canvasWidget->addDecoration(manager);
    }

    widget->widget()->setAutoFillBackground(false);
    widget->widget()->setAttribute(Qt::WA_OpaquePaintEvent);
    widget->widget()->setMouseTracking(true);
    widget->widget()->setAcceptDrops(true);

    KoCanvasControllerWidget *controller = dynamic_cast<KoCanvasControllerWidget*>(canvasController());
    if (controller && controller->canvas() == this) {
        controller->changeCanvasWidget(widget->widget());
    }

#ifdef Q_OS_ANDROID
    // The Android prediction supplier divides the physical predicted pixels
    // by the ratio of the screen that holds the canvas. Read the ratio before
    // a stroke can push a point, and follow the canvas when it moves to
    // another screen or the screen density changes.
    m_d->screenMigrationTracker.reset(new KisScreenMigrationTracker(widget->widget()));
    connect(m_d->screenMigrationTracker.data(),
            &KisScreenMigrationTracker::sigScreenOrResolutionChanged,
            this,
            [](QScreen *screen) { KisAndroidPrediction::setCanvasScreen(screen); });
    KisAndroidPrediction::setCanvasScreen(m_d->screenMigrationTracker->currentScreenSafe());
    // Qt 6.12's Android view turns a real-pen hover into a 5 px mouseMove and
    // a synthetic stylus hover into no Qt event at all. The bridge forwards
    // the hover as a tablet event to the canvas under the pointer.
    KisAndroidInputBridge::install(widget->widget());
#endif


#if KRITA_USE_SURFACE_COLOR_MANAGEMENT_API
    /**
     * Load platform plugin for surface color management and set
     * the surface color space to sRGB exactly
     */
    if (KisPlatformPluginInterfaceFactory::instance()->surfaceColorManagedByOS()) {
        m_d->surfaceColorManager.reset();

        QWindow *mainWindowNativeWindow = m_d->view->mainWindow()->windowHandle();
        QWindow *nativeWindow = nullptr;
        if (KisOpenGLChildWindowCanvas *childCanvas =
                dynamic_cast<KisOpenGLChildWindowCanvas *>(widget)) {
            nativeWindow = childCanvas->surfaceWindow();
        } else {
            nativeWindow = widget->widget()->windowHandle();
        }

        if (nativeWindow && nativeWindow != mainWindowNativeWindow) {
            std::unique_ptr<KisSurfaceColorManagerInterface> iface(
                KisPlatformPluginInterfaceFactory::instance()->createSurfaceColorManager(nativeWindow));

            // if surfaceColorManagedByOS() is true, then interface is guaranteed to
            // be present
            KIS_SAFE_ASSERT_RECOVER_NOOP(iface);

            if (iface) {
                m_d->surfaceColorManager.reset(
                    new KisCanvasSurfaceColorSpaceManager(iface.release(),
                                                          m_d->multiSurfaceState->surfaceMode,
                                                          m_d->multiSurfaceState->multiConfig.options(),
                                                          this));

                connect(m_d->surfaceColorManager.data(),
                        &KisCanvasSurfaceColorSpaceManager::sigDisplayConfigChanged,
                        this,
                        &KisCanvas2::slotSurfaceFormatChanged);
            }
        } else {
            qWarning() << "WARNING: created non-native LibrePaint canvas on managed platform,"
                       << "its color space will be limited to sRGB";
        }
    }
#endif
}

bool KisCanvas2::canvasIsOpenGL() const
{
    return m_d->currentCanvasIsOpenGL;
}

KisOpenGL::FilterMode KisCanvas2::openGLFilterMode() const
{
    return KisOpenGL::FilterMode(m_d->openGLFilterMode);
}

void KisCanvas2::gridSize(QPointF *offset, QSizeF *spacing) const
{
    QTransform transform = coordinatesConverter()->imageToDocumentTransform();

    const QPoint intSpacing = m_d->view->document()->gridConfig().spacing();
    const QPoint intOffset = m_d->view->document()->gridConfig().offset();

    QPointF size = transform.map(QPointF(intSpacing));
    spacing->rwidth() = size.x();
    spacing->rheight() = size.y();

    *offset = transform.map(QPointF(intOffset));
}

bool KisCanvas2::snapToGrid() const
{
    return m_d->view->document()->gridConfig().snapToGrid();
}

qreal KisCanvas2::rotationAngle() const
{
    return m_d->coordinatesConverter->rotationAngle();
}

bool KisCanvas2::xAxisMirrored() const
{
    return m_d->coordinatesConverter->xAxisMirrored();
}

bool KisCanvas2::yAxisMirrored() const
{
    return m_d->coordinatesConverter->yAxisMirrored();
}

void KisCanvas2::channelSelectionChanged()
{
    KisImageSP image = this->image();
    m_d->channelFlags = image->rootLayer()->channelFlags();

    m_d->view->viewManager()->blockUntilOperationsFinishedForced(image);

    image->barrierLock();
    m_d->canvasWidget->channelSelectionChanged(m_d->channelFlags);
    startUpdateInPatches(image->bounds());
    image->unlock();
}

void KisCanvas2::addCommand(KUndo2Command *command)
{
    // This method exists to support flake-related operations
    m_d->view->image()->undoAdapter()->addCommand(command);
}

void KisCanvas2::KisCanvas2Private::setActiveShapeManager(KoShapeManager *shapeManager)
{
    if (shapeManager != currentlyActiveShapeManager) {
        currentlyActiveShapeManager = shapeManager;
        selectedShapesProxy.setShapeManager(shapeManager);
    }
}

KoShapeManager* KisCanvas2::shapeManager() const
{
    KoShapeManager *localShapeManager = this->localShapeManager();

    // sanity check for consistency of the local shape manager
    KIS_SAFE_ASSERT_RECOVER (localShapeManager == m_d->currentlyActiveShapeManager) {
        localShapeManager = globalShapeManager();
    }

    return localShapeManager ? localShapeManager : globalShapeManager();
}

KoSelectedShapesProxy* KisCanvas2::selectedShapesProxy() const
{
    return &m_d->selectedShapesProxy;
}

KoShapeManager* KisCanvas2::globalShapeManager() const
{
    return &m_d->shapeManager;
}

KoShape *KisCanvas2::currentShapeManagerOwnerShape() const
{
    return m_d->groupModeShapeWrapper ? m_d->groupModeShapeWrapper->shape() : nullptr;
}

void KisCanvas2::setCurrentShapeManagerOwnerShape(KoShape *source)
{
    if (currentShapeManagerOwnerShape() == source) return;

    m_d->groupModeShapeWrapper = std::nullopt;

    // we currently support entering text shapes only
    if (source && dynamic_cast<KoSvgTextShape*>(source)) {
        m_d->groupModeShapeWrapper.emplace(source, [this] () {
            this->setCurrentShapeManagerOwnerShape(nullptr);
        });
    }

    /// recalculate the local shape manager and make sure
    /// that selected shapes proxy emits all the necessary
    /// signals
    (void) localShapeManager();
}

KoShapeManager *KisCanvas2::localShapeManager() const
{
    KisNodeSP node = m_d->view->currentNode();
    KoShapeManager *localShapeManager = fetchShapeManagerFromNode(node);

    /**
     * The group shape should be manually reset by the external code
     * when the active layer is switched.
     */
    KIS_SAFE_ASSERT_RECOVER(
        !m_d->groupModeShapeWrapper ||
        !localShapeManager ||
        localShapeManager->shapes().contains(m_d->groupModeShapeWrapper->shape())) {

        m_d->groupModeShapeWrapper = std::nullopt;
    }

    if (m_d->groupModeShapeWrapper) {
        auto textShape = dynamic_cast<KoSvgTextShape*>(m_d->groupModeShapeWrapper->shape());

        // we currently support entering text shapes only
        KIS_SAFE_ASSERT_RECOVER(textShape) {
            m_d->groupModeShapeWrapper = std::nullopt;
        }

        if (textShape) {
            localShapeManager = textShape->internalShapeManager();
        }
    }

    if (localShapeManager != m_d->currentlyActiveShapeManager) {
        m_d->setActiveShapeManager(localShapeManager);
    }

    return localShapeManager;
}

const KisCoordinatesConverter* KisCanvas2::coordinatesConverter() const
{
    return m_d->coordinatesConverter;
}

const KoViewConverter *KisCanvas2::viewConverter() const
{
    return m_d->coordinatesConverter;
}

KoViewConverter *KisCanvas2::viewConverter()
{
    return m_d->coordinatesConverter;
}

KoColorDisplayRendererInterface* KisCanvas2::displayRendererInterface() const
{
    return m_d->displayColorConverter.displayRendererInterface();
}

KisInputManager* KisCanvas2::globalInputManager() const
{
    return m_d->view->globalInputManager();
}

QWidget* KisCanvas2::canvasWidget()
{
    return m_d->canvasWidget->widget();
}

const QWidget* KisCanvas2::canvasWidget() const
{
    return m_d->canvasWidget->widget();
}


KoUnit KisCanvas2::unit() const
{
    KoUnit unit(KoUnit::Pixel);

    KisImageWSP image = m_d->view->image();
    if (image) {
        if (!qFuzzyCompare(image->xRes(), image->yRes())) {
            warnKrita << "WARNING: resolution of the image is anisotropic"
                       << ppVar(image->xRes())
                       << ppVar(image->yRes());
        }

        const qreal resolution = image->xRes();
        unit.setFactor(resolution);
    }

    return unit;
}

KoToolProxy * KisCanvas2::toolProxy() const
{
    return &m_d->toolProxy;
}

void KisCanvas2::createQPainterCanvas()
{
    KisLatencyProbe::mark("canvas_backend", 3);
    m_d->currentCanvasIsOpenGL = false;
    m_d->framePacer.reset();
    m_d->multiSurfaceState =
        m_d->multiSurfaceSetupManager.createInitializingConfig(false, m_d->currentScreenId(), m_d->proofingConfig);

    KisQPainterCanvas * canvasWidget = new KisQPainterCanvas(this, m_d->coordinatesConverter, m_d->view);
    m_d->prescaledProjection = new KisPrescaledProjection(createQPainterProjectionBackend(), qPainterProjectionUpdatePatchSize());
    m_d->prescaledProjection->setCoordinatesConverter(m_d->coordinatesConverter);
    const KisDisplayConfig displayConfig = m_d->multiSurfaceState->multiConfig.canvasDisplayConfig();
    m_d->prescaledProjection->setMonitorProfile(displayConfig.profile, displayConfig.intent, displayConfig.conversionFlags);
    m_d->prescaledProjection->setDisplayFilter(m_d->displayColorConverter.displayFilter());
    canvasWidget->setPrescaledProjection(m_d->prescaledProjection);
    setCanvasWidget(canvasWidget);
}

void KisCanvas2::createOpenGLCanvas()
{
    KisConfig cfg(true);
    m_d->openGLFilterMode = cfg.openGLFilteringMode();
    m_d->currentCanvasIsOpenGL = true;

    m_d->multiSurfaceState =
        m_d->multiSurfaceSetupManager.createInitializingConfig(true, m_d->currentScreenId(), m_d->proofingConfig);

    auto bitDepthMode =
        cfg.effectiveCanvasSurfaceBitDepthMode(QSurfaceFormat::defaultFormat())
            == KisConfig::CanvasSurfaceBitDepthMode::Depth10Bit ?
        KisOpenGLCanvas2::BitDepthMode::Depth10Bit :
        KisOpenGLCanvas2::BitDepthMode::Depth8Bit;

    KisAbstractCanvasWidget *canvasWidget = nullptr;
    KisOpenGLCanvas2 *openGLCanvas = nullptr;
    KisOpenGLChildWindowCanvas *childCanvas = nullptr;
    // TODO(perf): Remove this switch and the QOpenGLWidget path when the
    // child window canvas is measured on Windows, macOS, iPadOS, Android and
    // Linux Wayland; it is the default on Android, Windows and Linux Wayland.
    if (KisL1Switches::canvasChildWindowFor(QGuiApplication::platformName())) {
        childCanvas = new KisOpenGLChildWindowCanvas(this,
                                                     m_d->coordinatesConverter,
                                                     0,
                                                     m_d->view->image(),
                                                     m_d->multiSurfaceState->multiConfig.canvasDisplayConfig(),
                                                     m_d->displayColorConverter.displayFilter(),
                                                     bitDepthMode);
    }

    KisOpenGLImageTexturesSP imageTextures;
    if (childCanvas) {
        canvasWidget = childCanvas;
        imageTextures = childCanvas->openGLImageTextures();
    } else {
        openGLCanvas = new KisOpenGLCanvas2(this,
                                            m_d->coordinatesConverter,
                                            0,
                                            m_d->view->image(),
                                            m_d->multiSurfaceState->multiConfig.canvasDisplayConfig(),
                                            m_d->displayColorConverter.displayFilter(),
                                            bitDepthMode);
        canvasWidget = openGLCanvas;
        imageTextures = openGLCanvas->openGLImageTextures();
    }

    if (childCanvas) {
        KisLatencyProbe::mark("canvas_backend", 2);
    } else {
        KisLatencyProbe::mark("canvas_backend", 1);
    }

    if (childCanvas) {
        qInfo() << "Canvas widget: child window";
    } else {
        qInfo() << "Canvas widget: QOpenGLWidget";
    }

    m_d->frameCache = KisAnimationFrameCache::getFrameCache(imageTextures);

    setCanvasWidget(canvasWidget);

    if (childCanvas) {
        if (QWindow *window = childCanvas->surfaceWindow()) {
            if (KisCanvasSurfaceWindow *surface =
                    qobject_cast<KisCanvasSurfaceWindow *>(window)) {
                m_d->canvasDrawsImmediately = surface->drawsImmediately();
            }
        }
    }

    if (!m_d->canvasDrawsImmediately) {
        m_d->framePacer = KisCanvasFramePacer::createForPlatform(
            [child = QPointer<KisOpenGLChildWindowCanvas>(childCanvas),
             glCanvas = QPointer<KisOpenGLCanvas2>(openGLCanvas)]() -> QWindow * {
                if (glCanvas) {
                    if (QWindow *handle = glCanvas->windowHandle()) return handle;
                    return glCanvas->window() ? glCanvas->window()->windowHandle() : nullptr;
                }
                return child ? child->surfaceWindow() : nullptr;
            });
    }
    if (m_d->framePacer) {
        m_d->framePacer->setProjectionPickupHandler([this] {
            return pickupPendingProjectionUpdates();
        });

        connect(m_d->framePacer.get(), &KisCanvasFramePacer::issueRequested, this, [this](int reason) {
            // A keep-alive frame carries no new update, so nothing is pending
            // to repaint; repaint the whole canvas so the display path still
            // presents a frame for this refresh.
            if (reason == KisCanvasFramePacer::StrokeKeepAlive) {
                m_d->updateSceneRequested = true;
            }
            m_d->issuingPacedUpdate = true;
            slotDoCanvasUpdate();
            m_d->issuingPacedUpdate = false;
        });

        if (openGLCanvas) {
            connect(openGLCanvas, &QOpenGLWidget::aboutToCompose,
                    m_d->framePacer.get(), &KisCanvasFramePacer::notifyFrameComposing);
        }
        else if (childCanvas) {
            KisCanvasSurfaceWindow *surface =
                qobject_cast<KisCanvasSurfaceWindow *>(childCanvas->surfaceWindow());
            if (surface) {
                connect(surface, &KisCanvasSurfaceWindow::frameIssued,
                        m_d->framePacer.get(), &KisCanvasFramePacer::notifyFrameComposing);
                // A frame that the canvas did not draw keeps its update. Repaint the whole canvas with the next issue, which
                // shows it at a later blank.
                connect(surface, &KisCanvasSurfaceWindow::frameSkipped, this, [this] {
                    m_d->updateSceneRequested = true;
                    if (m_d->framePacer) {
                        m_d->framePacer->notifyFrameSkipped();
                    }
                });
            }
        }
    }
}

void KisCanvas2::createCanvas(bool useOpenGL)
{
    // deinitialize previous canvas structures
    m_d->prescaledProjection = 0;
    m_d->frameCache = 0;
    m_d->framePacer.reset();
    m_d->canvasDrawsImmediately = false;

    KisConfig cfg(true);

    if (useOpenGL && !KisOpenGL::hasOpenGL()) {
        warnKrita << "Tried to create OpenGL widget when system doesn't have OpenGL\n";
        KisLatencyProbe::mark("canvas_backend_fallback", 1);
        useOpenGL = false;
    }

    if (useOpenGL) {
        createOpenGLCanvas();
        if (cfg.canvasState() == "OPENGL_FAILED") {
            // Creating the opengl canvas failed, fall back
            warnKrita << "OpenGL Canvas initialization returned OPENGL_FAILED. Falling back to QPainter.";
            KisLatencyProbe::mark("canvas_backend_fallback", 2);
            createQPainterCanvas();
        }
    } else {
        createQPainterCanvas();
    }

    KIS_SAFE_ASSERT_RECOVER_RETURN(m_d->multiSurfaceState);
    m_d->displayColorConverter.setMultiSurfaceDisplayConfig(m_d->multiSurfaceState->multiConfig);

    if (m_d->popupPalette) {
        m_d->popupPalette->setParent(m_d->canvasWidget->widget());
    }

}

void KisCanvas2::initializeImage()
{
    KisImageSP image = m_d->view->image();

    m_d->displayColorConverter.setImageColorSpace(image->colorSpace());
    m_d->coordinatesConverter->setImage(image);
    m_d->toolProxy.initializeImage(image);

    connect(image, SIGNAL(sigImageUpdated(QRect)), SLOT(startUpdateCanvasProjection(QRect)), Qt::DirectConnection);
    connect(image->signalRouter(), SIGNAL(sigNotifyBatchUpdateStarted()), SLOT(slotBeginUpdatesBatch()), Qt::DirectConnection);
    connect(image->signalRouter(), SIGNAL(sigNotifyBatchUpdateEnded()), SLOT(slotEndUpdatesBatch()), Qt::DirectConnection);
    connect(image->signalRouter(), SIGNAL(sigRequestLodPlanesSyncBlocked(bool)), SLOT(slotSetLodUpdatesBlocked(bool)), Qt::DirectConnection);

    connect(image, SIGNAL(sigProofingConfigChanged()), SLOT(slotChangeProofingConfig()));
    connect(image, SIGNAL(sigSizeChanged(QPointF,QPointF)), SLOT(startResizingImage()), Qt::DirectConnection);
    connect(image->undoAdapter(), SIGNAL(selectionChanged()), SLOT(slotTrySwitchShapeManager()));

    connect(image, SIGNAL(sigColorSpaceChanged(const KoColorSpace*)), SLOT(slotImageColorSpaceChanged()));
    connect(image, SIGNAL(sigProfileChanged(const KoColorProfile*)), SLOT(slotImageColorSpaceChanged()));

    connectCurrentCanvas();
    fetchProofingOptions();
}

void KisCanvas2::disconnectImage()
{
    KisImageSP image = m_d->view->image();

    /**
     * We explicitly don't use barrierLock() here, because we don't care about
     * all the updates completed (we don't use image's content). We only need to
     * guarantee that the image will not try to access us in a multithreaded way,
     * while we are being destroyed.
     */

    image->immediateLockForReadOnly();
    disconnect(image.data(), 0, this, 0);
    image->unlock();
}

void KisCanvas2::connectCurrentCanvas()
{
    KisImageWSP image = m_d->view->image();

    if (!m_d->currentCanvasIsOpenGL) {
        Q_ASSERT(m_d->prescaledProjection);
        m_d->prescaledProjection->setImage(image);
    }

    startResizingImage();
    setLodPreferredInCanvas(m_d->lodPreferredInImage);

    Q_EMIT sigCanvasEngineChanged();
}

void KisCanvas2::resetCanvas(bool useOpenGL)
{
    // we cannot reset the canvas before it's created, but this method might be called,
    // for instance when setting the monitor profile.
    if (!m_d->canvasWidget) {
        return;
    }

    KisConfig cfg(true);

    bool canvasHasNativeSurface = bool(m_d->canvasWidget->widget()->windowHandle());
    const bool canvasNeedsNativeSurface =
        cfg.enableCanvasSurfaceColorSpaceManagement() &&
        KisPlatformPluginInterfaceFactory::instance()->surfaceColorManagedByOS();

    // The child window canvas always has a native surface. It does not take
    // part in the native canvas surface switch, so it must not make resetCanvas()
    // recreate it on every call.
    if (dynamic_cast<KisOpenGLChildWindowCanvas *>(m_d->canvasWidget)) {
        canvasHasNativeSurface = canvasNeedsNativeSurface;
    }

    bool needReset = (m_d->currentCanvasIsOpenGL != useOpenGL) ||
        (m_d->currentCanvasIsOpenGL &&
         m_d->openGLFilterMode != cfg.openGLFilteringMode()) ||
         canvasHasNativeSurface != canvasNeedsNativeSurface;

    if (needReset) {
        createCanvas(useOpenGL);
        connectCurrentCanvas();
        slotEffectiveZoomChanged(m_d->coordinatesConverter->effectiveZoom());
    }
    updateCanvasWidgetImpl();
}

void KisCanvas2::startUpdateInPatches(const QRect &imageRect)
{
    /**
     * We don't do patched loading for openGL canvas, because it loads
     * the tiles, which are basically "patches". Therefore, big chunks
     * of memory are never allocated.
     */
    if (m_d->currentCanvasIsOpenGL) {
        startUpdateCanvasProjection(imageRect);
    } else {
        KisImageConfig imageConfig(true);
        int patchWidth = imageConfig.updatePatchWidth();
        int patchHeight = imageConfig.updatePatchHeight();

        for (int y = 0; y < imageRect.height(); y += patchHeight) {
            for (int x = 0; x < imageRect.width(); x += patchWidth) {
                QRect patchRect(x, y, patchWidth, patchHeight);
                startUpdateCanvasProjection(patchRect);
            }
        }
    }
}

void KisCanvas2::setDisplayFilter(QSharedPointer<KisDisplayFilter> displayFilter)
{
    m_d->displayColorConverter.setDisplayFilter(displayFilter);
    KisImageSP image = this->image();

    m_d->view->viewManager()->blockUntilOperationsFinishedForced(image);

    image->barrierLock();
    m_d->canvasWidget->setDisplayFilter(displayFilter);
    image->unlock();
}

QSharedPointer<KisDisplayFilter> KisCanvas2::displayFilter() const
{
    return m_d->displayColorConverter.displayFilter();
}

void KisCanvas2::slotImageColorSpaceChanged()
{
    KisImageSP image = this->image();

    m_d->view->viewManager()->blockUntilOperationsFinishedForced(image);

    m_d->displayColorConverter.setImageColorSpace(image->colorSpace());
    m_d->channelFlags = image->rootLayer()->channelFlags();
    m_d->canvasWidget->channelSelectionChanged(m_d->channelFlags);

    // Not all color spaces are supported by soft-proofing, so update state
    if (imageView()->softProofing()) {
        updateProofingState();
    }

    image->barrierLock();
    m_d->canvasWidget->notifyImageColorSpaceChanged(image->colorSpace());
    image->unlock();
}

KisDisplayColorConverter* KisCanvas2::displayColorConverter() const
{
    return &m_d->displayColorConverter;
}

KisExposureGammaCorrectionInterface* KisCanvas2::exposureGammaCorrectionInterface() const
{
    QSharedPointer<KisDisplayFilter> displayFilter = m_d->displayColorConverter.displayFilter();

    return displayFilter ?
        displayFilter->correctionInterface() :
        KisDumbExposureGammaCorrectionInterface::instance();
}

void KisCanvas2::fetchProofingOptions()
{
    KisProofingConfigurationSP baseConfig = image()->proofingConfiguration();
    if (!baseConfig) {
        baseConfig = KisImageConfig(true).defaultProofingconfiguration();
    }
    *m_d->proofingConfig = *baseConfig;

    updateProofingState();
}

void KisCanvas2::updateProofingState()
{
    KoColorConversionTransformation::ConversionFlags displayFlags = m_d->proofingConfig->displayFlags;
    displayFlags.setFlag(KoColorConversionTransformation::SoftProofing, false);

    if (image()->colorSpace()->colorDepthId().id().contains("U")) {
        displayFlags.setFlag(KoColorConversionTransformation::SoftProofing, imageView()->softProofing());
        displayFlags.setFlag(KoColorConversionTransformation::GamutCheck, imageView()->gamutCheck());
    }
    m_d->proofingConfig->displayFlags = displayFlags;
    m_d->proofingConfigUpdated = true;

    KIS_SAFE_ASSERT_RECOVER_RETURN(m_d->multiSurfaceState);
    auto newState = m_d->multiSurfaceSetupManager.onProofingChanged(*m_d->multiSurfaceState, m_d->proofingConfig);
    m_d->assignChangedMultiSurfaceState(newState);
}

void KisCanvas2::slotSoftProofing()
{
    updateProofingState();
    refetchDataFromImage();
}

void KisCanvas2::slotGamutCheck()
{
    updateProofingState();
    if (imageView()->softProofing()) {
        refetchDataFromImage();
    }
}

void KisCanvas2::slotChangeGlobalProofingConfig()
{
    if (image() && !image()->proofingConfiguration()) {
        // global config should be updated only when
        // the image doesn't have its own config
        slotChangeProofingConfig();
    }
}

void KisCanvas2::slotChangeProofingConfig()
{
    fetchProofingOptions();
    if (imageView()->softProofing()) {
        refetchDataFromImage();
    }
}

void KisCanvas2::setProofingConfigUpdated(bool updated)
{
    m_d->proofingConfigUpdated = updated;
}

bool KisCanvas2::proofingConfigUpdated()
{
    return m_d->proofingConfigUpdated;
}

KisProofingConfigurationSP KisCanvas2::proofingConfiguration() const
{
    return m_d->proofingConfig;
}

void KisCanvas2::startResizingImage()
{
    KisImageWSP image = this->image();
    qint32 w = image->width();
    qint32 h = image->height();

    const QRect imageBounds(0, 0, w, h);

    if (QThread::currentThread() == thread()) {
        Q_EMIT sigContinueResizeImage(w, h);
        startUpdateInPatches(imageBounds);
        return;
    }

    /**
     * The GUI thread can take the pending updates at any moment, e.g. when the
     * frame pacer issues a frame. Put the new size into the same queue as the
     * updates, so the canvas storage is always resized right before it gets the
     * first update of the new size.
     */
    m_d->projectionUpdatesCompressor.putUpdateInfo(
        new KisMarkerUpdateInfo(KisMarkerUpdateInfo::ResizeImage, imageBounds));
    startUpdateInPatches(imageBounds);
    notifyCanvasCacheUpdated();
}

void KisCanvas2::finishResizingImage(qint32 w, qint32 h)
{
    m_d->canvasWidget->finishResizingImage(w, h);
}

void KisCanvas2::startUpdateCanvasProjection(const QRect & rc)
{
    KisLatencyProbe::mark("canvas_update_signal");
    KisUpdateInfoSP info = m_d->canvasWidget->startUpdateCanvasProjection(rc);
    if (m_d->projectionUpdatesCompressor.putUpdateInfo(info)) {
        notifyCanvasCacheUpdated();
    }
}

void KisCanvas2::notifyCanvasCacheUpdated()
{
    Q_EMIT sigCanvasCacheUpdated();
}

void KisCanvas2::slotCanvasCacheUpdated()
{
    // The Wayland child window canvas draws as soon as an update is pending.
    // Upload the waiting projection updates now, so the queued frame carries
    // them; the 10 ms frameRenderStartCompressor would only delay it
    // (Issue #108).
    if (m_d->canvasDrawsImmediately) {
        // This canvas takes the updates in the turn the stroke asks for a
        // frame, without the compressor or the pacer. Record the pickup here,
        // where the other two paths record theirs, so the ink intervals exist
        // on this canvas as well.
        const bool tookUpdates = uploadPendingProjectionUpdates(true);
        if (tookUpdates) {
            KisLatencyProbe::mark("projection_update", 0, 0, 1);
        }
        return;
    }

    // A paced canvas already limits the frames to one per refresh, so the
    // compressor's 10 ms rate limit would only add delay (Issue #108).
    if (m_d->framePacer) {
        m_d->framePacer->requestProjectionPickup();
        return;
    }

    m_d->frameRenderStartCompressor.start();
}

void KisCanvas2::updateCanvasProjection()
{
    // Reached from the frameRenderStartCompressor. slotCanvasCacheUpdated()
    // starts it only while no pacer exists, so a paced canvas takes its
    // updates through pickupPendingProjectionUpdates(); a timer armed just
    // before the canvas became paced can still fire here.
    KisLatencyProbe::mark("projection_update", 0, 0, 0);
    uploadPendingProjectionUpdates(true);
}

bool KisCanvas2::pickupPendingProjectionUpdates()
{
    const bool tookUpdates = uploadPendingProjectionUpdates(false);
    if (tookUpdates) {
        KisLatencyProbe::mark("projection_update", 0, 0, 2);
    }
    return tookUpdates;
}

bool KisCanvas2::uploadPendingProjectionUpdates(bool dispatch)
{
    bool tookUpdates = false;
    auto tryIssueCanvasUpdates = [this, dispatch, &tookUpdates](const QRect &vRect) {
        if (!m_d->isBatchUpdateActive) {
            // TODO: Implement info->dirtyViewportRect() for KisOpenGLCanvas2 to avoid updating whole canvas
            if (m_d->currentCanvasIsOpenGL) {
                m_d->savedCanvasProjectionUpdateRect |= vRect;
                tookUpdates = true;

                if (dispatch) slotDoCanvasUpdate();
            } else if (/* !m_d->currentCanvasIsOpenGL && */ !vRect.isEmpty()) {
                m_d->savedCanvasProjectionUpdateRect |= m_d->coordinatesConverter->viewportToWidget(vRect).toAlignedRect();
                tookUpdates = true;

                if (dispatch) slotDoCanvasUpdate();
            }
        }
    };

    auto uploadData = [this, tryIssueCanvasUpdates](const QVector<KisUpdateInfoSP> &infoObjects) {
        QVector<QRect> viewportRects = m_d->canvasWidget->updateCanvasProjection(infoObjects);
        const QRect vRect = std::accumulate(viewportRects.constBegin(), viewportRects.constEnd(),
                                            QRect(), std::bit_or<QRect>());
        if (m_d->framePacer) {
            // x/y = the combined dirty viewport rect; extra = the number of
            // updates uploaded in this call, so a paced canvas shows how many
            // projection uploads each frame carries.
            KisLatencyProbe::mark("canvas_projection_upload", vRect.width(), vRect.height(),
                                  infoObjects.size());
        }

        static const QMetaMethod rectsUploaded =
            QMetaMethod::fromSignal(&KisCanvas2::sigProjectionRectsUploaded);
        if (isSignalConnected(rectsUploaded)) {
            QVector<QRect> imageRects;
            for (const KisUpdateInfoSP &info : infoObjects) {
                imageRects << info->dirtyImageRect();
            }
            Q_EMIT sigProjectionRectsUploaded(imageRects);
        }

        tryIssueCanvasUpdates(vRect);
    };

    bool shouldExplicitlyIssueUpdates = false;

    QVector<KisUpdateInfoSP> infoObjects;
    KisUpdateInfoList originalInfoObjects;
    m_d->projectionUpdatesCompressor.takeUpdateInfo(originalInfoObjects);

    // A full update follows every resize, so the updates before the last one
    // would only be written for an image size that does not exist anymore.
    auto lastResize = originalInfoObjects.constEnd();
    for (auto it = originalInfoObjects.constBegin();
         it != originalInfoObjects.constEnd();
         ++it) {

        const KisMarkerUpdateInfo *marker = dynamic_cast<const KisMarkerUpdateInfo*>(it->data());
        if (marker && marker->type() == KisMarkerUpdateInfo::ResizeImage) {
            lastResize = it;
        }
    }
    bool isStaleSize = lastResize != originalInfoObjects.constEnd();

    for (auto it = originalInfoObjects.constBegin();
         it != originalInfoObjects.constEnd();
         ++it) {

        KisUpdateInfoSP info = *it;

        const KisMarkerUpdateInfo *batchInfo = dynamic_cast<const KisMarkerUpdateInfo*>(info.data());

        if (it == lastResize) {
            isStaleSize = false;
            const QSize imageSize = batchInfo->dirtyImageRect().size();
            Q_EMIT sigContinueResizeImage(imageSize.width(), imageSize.height());
            shouldExplicitlyIssueUpdates = true;
            continue;
        }

        if (isStaleSize &&
            (!batchInfo || batchInfo->type() == KisMarkerUpdateInfo::ResizeImage)) {
            continue;
        }

        if (batchInfo) {
            if (!infoObjects.isEmpty()) {
                uploadData(infoObjects);
                infoObjects.clear();
            }

            if (batchInfo->type() == KisMarkerUpdateInfo::StartBatch) {
                m_d->isBatchUpdateActive++;
            } else if (batchInfo->type() == KisMarkerUpdateInfo::EndBatch) {
                m_d->isBatchUpdateActive--;
                KIS_SAFE_ASSERT_RECOVER_RETURN_VALUE(m_d->isBatchUpdateActive >= 0, false);
                if (m_d->isBatchUpdateActive == 0) {
                    shouldExplicitlyIssueUpdates = true;
                }
            } else if (batchInfo->type() == KisMarkerUpdateInfo::BlockLodUpdates) {
                m_d->canvasWidget->setLodResetInProgress(true);
            } else if (batchInfo->type() == KisMarkerUpdateInfo::UnblockLodUpdates) {
                m_d->canvasWidget->setLodResetInProgress(false);
                shouldExplicitlyIssueUpdates = true;
            }
        } else {
            infoObjects << info;
        }
    }

    if (!infoObjects.isEmpty()) {
        uploadData(infoObjects);
    } else if (shouldExplicitlyIssueUpdates) {
        tryIssueCanvasUpdates(m_d->coordinatesConverter->imageRectInImagePixels());
    }

    if (dispatch && tookUpdates) {
        // The immediate canvas (Wayland, Android child window) uploads and
        // dispatches in the same turn instead of going through
        // updateCanvasProjection() or pickupPendingProjectionUpdates().
        KisLatencyProbe::mark("projection_update", 0, 0, 3);
    }

    return tookUpdates;
}

void KisCanvas2::slotBeginUpdatesBatch()
{
    KisUpdateInfoSP info =
        new KisMarkerUpdateInfo(KisMarkerUpdateInfo::StartBatch,
                                      m_d->coordinatesConverter->imageRectInImagePixels());
    m_d->projectionUpdatesCompressor.putUpdateInfo(info);
    notifyCanvasCacheUpdated();
}

void KisCanvas2::slotEndUpdatesBatch()
{
    KisUpdateInfoSP info =
        new KisMarkerUpdateInfo(KisMarkerUpdateInfo::EndBatch,
                                      m_d->coordinatesConverter->imageRectInImagePixels());
    m_d->projectionUpdatesCompressor.putUpdateInfo(info);
    notifyCanvasCacheUpdated();
}

void KisCanvas2::slotSetLodUpdatesBlocked(bool value)
{
    KisUpdateInfoSP info =
        new KisMarkerUpdateInfo(value ?
                                KisMarkerUpdateInfo::BlockLodUpdates :
                                KisMarkerUpdateInfo::UnblockLodUpdates,
                                m_d->coordinatesConverter->imageRectInImagePixels());
    m_d->projectionUpdatesCompressor.putUpdateInfo(info);
    notifyCanvasCacheUpdated();
}

void KisCanvas2::requestCanvasUpdateMaybeCompressed()
{
    /**
    * Qt's own update compression is not part of the Qt fork anymore, so the
    * canvas keeps its own compressor here.
    */
    if (m_d->canvasDrawsImmediately) {
        // The Wayland child window draws once per event-loop turn; a 10 ms
        // compressor here would only delay hover and outline updates.
        slotDoCanvasUpdate();
        return;
    }
    m_d->canvasUpdateCompressor.start();
}

bool KisCanvas2::defersCanvasUpdateForBusyWidget(bool drawsImmediately,
                                                 bool canvasBusy)
{
    return !drawsImmediately && canvasBusy;
}

void KisCanvas2::slotDoCanvasUpdate()
{
    KisLatencyProbe::mark("canvas_update_dispatch");

    if (m_d->framePacer && !m_d->issuingPacedUpdate) {
        m_d->framePacer->requestFrame();
        return;
    }

    /**
     * WARNING: in isBusy() we access openGL functions without making the painting
     * context current. We hope that currently active context will be Qt's one,
     * which is shared with our own.
     */
    if (defersCanvasUpdateForBusyWidget(m_d->canvasDrawsImmediately,
                                        m_d->canvasWidget->isBusy())) {
        KisLatencyProbe::mark("canvas_busy_defer");
        // just restarting the timer
        m_d->canvasUpdateCompressor.start();
        return;
    }

    QRect combinedUpdateRect = m_d->savedCanvasProjectionUpdateRect | m_d->savedOverlayUpdateRect;
    // x/y = the canvas widget size at the moment the update is issued. An
    // empty rect here (with a dispatch already recorded) means the request
    // never had a region to update.
    KisLatencyProbe::mark("canvas_update_issued", m_d->canvasWidget->widget()->width(),
                          m_d->canvasWidget->widget()->height(),
                          (combinedUpdateRect.isEmpty() ? 1 : 0) | (m_d->updateSceneRequested ? 2 : 0));
    if (!combinedUpdateRect.isEmpty()) {
        // TODO: Remove this signal (only used by the old KisSketchView)
        Q_EMIT updateCanvasRequested(combinedUpdateRect);

        if (wrapAroundViewingMode() && !m_d->savedCanvasProjectionUpdateRect.isEmpty()) {
            const QRect widgetRect = m_d->canvasWidget->widget()->rect();
            const QRect imageRect = m_d->coordinatesConverter->imageRectInImagePixels();

            const QRect widgetRectInImagePixels =
                m_d->coordinatesConverter->widgetToImage(widgetRect).toAlignedRect();

            const QRect rc = m_d->coordinatesConverter->widgetToImage(m_d->savedCanvasProjectionUpdateRect).toAlignedRect();

            const QVector<QRect> updateRects =
                KisWrappedRect::multiplyWrappedRect(rc, imageRect, widgetRectInImagePixels, wrapAroundViewingModeAxis());

            Q_FOREACH(const QRect &rc, updateRects) {
                const QRect widgetUpdateRect =
                    m_d->coordinatesConverter->imageToWidget(rc).toAlignedRect() & widgetRect;
                m_d->canvasWidget->updateCanvasImage(widgetUpdateRect);
            }
            m_d->canvasWidget->updateCanvasDecorations(m_d->savedOverlayUpdateRect);
        } else {
            m_d->canvasWidget->updateCanvasImage(m_d->savedCanvasProjectionUpdateRect);
            m_d->canvasWidget->updateCanvasDecorations(m_d->savedOverlayUpdateRect);
        }
    } else if (m_d->updateSceneRequested) {
        m_d->canvasWidget->widget()->update();
    }

    m_d->savedCanvasProjectionUpdateRect = QRect();
    m_d->savedOverlayUpdateRect = QRect();
    m_d->updateSceneRequested = false;
}

void KisCanvas2::updateCanvasWidgetImpl(const QRect &rc)
{
    QRect rect = m_d->canvasWidget->widget()->rect();
    if (!rc.isEmpty()) {
        rect &= rc;
        if (rect.isEmpty()) {
            return;
        }
    }
    // We don't know if it's the canvas projection or the overlay that's
    // changed, so we update both.
    m_d->savedCanvasProjectionUpdateRect |= rect;
    m_d->savedOverlayUpdateRect |= rect;
    requestCanvasUpdateMaybeCompressed();
}

void KisCanvas2::updateCanvas()
{
    updateCanvasWidgetImpl();
}

QRect KisCanvas2::KisCanvas2Private::docUpdateRectToWidget(const QRectF &docRect)
{
    QRect widgetRect = coordinatesConverter->documentToWidget(docRect).toAlignedRect();
    widgetRect.adjust(-2, -2, 2, 2);
    return widgetRect & canvasWidget->widget()->rect();
}

void KisCanvas2::updateCanvas(const QRectF& documentRect)
{
    // updateCanvas is called from tools, never from the projection
    // updates, so no need to prescale!
    QRect widgetRect = m_d->docUpdateRectToWidget(documentRect);
    if (!widgetRect.isEmpty()) {
        updateCanvasWidgetImpl(widgetRect);
    }
}

void KisCanvas2::updateCanvasProjection(const QRectF &docRect)
{   
    QRect widgetRect = m_d->docUpdateRectToWidget(docRect);
    if (!widgetRect.isEmpty()) {
        m_d->savedCanvasProjectionUpdateRect |= widgetRect;
        requestCanvasUpdateMaybeCompressed();
    }
}

void KisCanvas2::updateCanvasDecorations()
{
    m_d->savedOverlayUpdateRect = m_d->canvasWidget->widget()->rect();
    requestCanvasUpdateMaybeCompressed();
}

void KisCanvas2::updateCanvasDecorations(const QRectF &docRect)
{
    QRect widgetRect = m_d->docUpdateRectToWidget(docRect);
    if (!widgetRect.isEmpty()) {
        m_d->savedOverlayUpdateRect |= widgetRect;
        requestCanvasUpdateMaybeCompressed();
    }
}

void KisCanvas2::updateCanvasToolOutlineDoc(const QRectF &docRect)
{
    QRect widgetRect = m_d->docUpdateRectToWidget(docRect);
    // x/y = the widget rect after clipping to the canvas widget, extra bit 1 =
    // the document rect was empty.
    KisLatencyProbe::mark("canvas_outline_doc", widgetRect.width(), widgetRect.height(),
                          docRect.isEmpty() ? 1 : 0);
    if (!widgetRect.isEmpty()) {
        updateCanvasToolOutlineWdg(widgetRect);
    }
}

void KisCanvas2::updateCanvasToolOutlineWdg(const QRect &widgetRect)
{
    QRect rect = widgetRect & m_d->canvasWidget->widget()->rect();
    // x/y = the canvas widget size. A zero size (or an empty intersection)
    // stops every outline update before slotDoCanvasUpdate(), which looked
    // like "the update path stopped" in the 2026-11-10 official Qt run.
    // extra bit 1 = the clipped rect is empty, bit 2 = the widget is visible.
    KisLatencyProbe::mark("canvas_outline_wdg", m_d->canvasWidget->widget()->width(),
                          m_d->canvasWidget->widget()->height(),
                          (rect.isEmpty() ? 1 : 0) |
                          (m_d->canvasWidget->widget()->isVisible() ? 2 : 0));
    if (!rect.isEmpty()) {
        m_d->savedOverlayUpdateRect |= rect;
#ifdef HAVE_NO_QT_UPDATE_COMPRESSIO
        m_d->canvasUpdateCompressor.start();
#else
        slotDoCanvasUpdate();
#endif
    }
}

void KisCanvas2::updateCanvasScene()
{
    m_d->updateSceneRequested = true;
    requestCanvasUpdateMaybeCompressed();
}

void KisCanvas2::disconnectCanvasObserver(QObject *object)
{
    KoCanvasBase::disconnectCanvasObserver(object);
    m_d->view->disconnect(object);
}

void KisCanvas2::slotEffectiveZoomChanged(qreal newZoom)
{
    Q_UNUSED(newZoom)

    notifyLevelOfDetailChange();
}

QRect KisCanvas2::regionOfInterest() const
{
    return m_d->regionOfInterest;
}

void KisCanvas2::slotUpdateRegionOfInterest()
{
    const QRect oldRegionOfInterest = m_d->regionOfInterest;

    const qreal ratio = m_d->regionOfInterestMargin;
    const QRect proposedRoi = KisAlgebra2D::blowRect(m_d->coordinatesConverter->widgetRectInImagePixels(), ratio).toAlignedRect();

    const QRect imageRect = m_d->coordinatesConverter->imageRectInImagePixels();

    m_d->regionOfInterest = proposedRoi & imageRect;

    if (m_d->regionOfInterest != oldRegionOfInterest) {
        Q_EMIT sigRegionOfInterestChanged(m_d->regionOfInterest);
    }
}

void KisCanvas2::slotUpdateReferencesBounds()
{
    QRectF referencesRect;
    KisReferenceImagesLayerSP layer = m_d->view->document()->referenceImagesLayer();
    if (layer) {
        referencesRect = layer->boundingImageRect();
    }

    m_d->view->canvasController()->syncOnReferencesChange(referencesRect);
}

void KisCanvas2::setRenderingLimit(const QRect &rc)
{
    m_d->renderingLimit = rc;
}

QRect KisCanvas2::renderingLimit() const
{
    return m_d->renderingLimit;
}

KisPopupPalette *KisCanvas2::popupPalette()
{
    return m_d->popupPalette;
}

void KisCanvas2::slotTrySwitchShapeManager()
{
    // Still needs to be recalculated in some cases, like when deleting vector layers
    localShapeManager();
}

void KisCanvas2::notifyLevelOfDetailChange()
{
    KisImageSP image = this->image();

    if (m_d->bootstrapLodBlocked || !m_d->lodIsSupported()) {
        image->setLodPreferences(KisLodPreferences(KisLodPreferences::None, 0));
    } else {
        const qreal effectiveZoom = m_d->coordinatesConverter->effectiveZoom();

        KisConfig cfg(true);
        const int maxLod = cfg.numMipmapLevels();
        const int lod = KisLodTransform::scaleToLod(effectiveZoom, maxLod);
        KisLodPreferences::PreferenceFlags flags = KisLodPreferences::LodSupported;

        if (m_d->lodPreferredInImage) {
            flags |= KisLodPreferences::LodPreferred;
        }
        image->setLodPreferences(KisLodPreferences(flags, lod));
    }
}

KisViewManager* KisCanvas2::viewManager() const
{
    if (m_d->view) {
        return m_d->view->viewManager();
    }
    return 0;
}

QPointer<KisView>KisCanvas2::imageView() const
{
    return m_d->view;
}

KisImageWSP KisCanvas2::image() const
{
    return m_d->view->image();

}

KisImageWSP KisCanvas2::currentImage() const
{
    return m_d->view->image();
}

void KisCanvas2::slotCanvasStateChanged()
{
    if (!m_d->currentCanvasIsOpenGL) {
        Q_ASSERT(m_d->prescaledProjection);
        auto state = KisCanvasState::fromConverter(*m_d->coordinatesConverter);
        m_d->prescaledProjection->notifyCanvasStateChanged(state);
    }

    updateCanvas();
    m_d->regionOfInterestUpdateCompressor.start();

    Q_EMIT sigCanvasStateChanged();
}

void KisCanvas2::slotConfigChanged()
{
    KisConfig cfg(true);
    m_d->coordinatesConverter->setVastScrolling(cfg.vastScrolling());
    m_d->regionOfInterestMargin = KisImageConfig(true).animationCacheRegionOfInterestMargin();

    resetCanvas(cfg.useOpenGL());

    QWidget *mainWindow = m_d->view->mainWindow();
    KIS_SAFE_ASSERT_RECOVER_RETURN(mainWindow);

    QWidget *topLevelWidget = mainWindow->topLevelWidget();
    KIS_SAFE_ASSERT_RECOVER_RETURN(topLevelWidget);

    KIS_SAFE_ASSERT_RECOVER_RETURN(m_d->multiSurfaceState);
    auto newState = m_d->multiSurfaceSetupManager.onConfigChanged(*m_d->multiSurfaceState,
                                                                  m_d->currentScreenId(),
                                                                  cfg.canvasSurfaceColorSpaceManagementMode(),
                                                                  KisDisplayConfig::optionsFromKisConfig(cfg));
    m_d->assignChangedMultiSurfaceState(newState);

    initializeFpsDecoration();
}

void KisCanvas2::slotScreenChanged(QScreen *screen)
{
    const int screenId = qApp->screens().indexOf(screen);

    if (screenId < 0) {
        warnUI << "Failed to get screenNumber for updating display profile.";
        return;
    }

    KIS_SAFE_ASSERT_RECOVER_RETURN(m_d->multiSurfaceState);
    auto newState = m_d->multiSurfaceSetupManager.onScreenChanged(*m_d->multiSurfaceState,
                                                                  screenId);
    m_d->assignChangedMultiSurfaceState(newState);
}

void KisCanvas2::refetchDataFromImage()
{
    KisImageSP image = this->image();
    KisImageReadOnlyBarrierLock l(image);
    startUpdateInPatches(image->bounds());
}

void KisCanvas2::KisCanvas2Private::assignChangedMultiSurfaceStateSkipCanvasSurface(const KisMultiSurfaceStateManager::State &newState)
{
    // the surface state is supposed to be initialized on canvas creation
    KIS_SAFE_ASSERT_RECOVER_RETURN(multiSurfaceState);

    if (*multiSurfaceState == newState) return;

    const KisMultiSurfaceStateManager::State oldState = *this->multiSurfaceState;
    this->multiSurfaceState = newState;

    displayColorConverter.setMultiSurfaceDisplayConfig(newState.multiConfig);

    if (oldState.multiConfig.canvasDisplayConfig() != newState.multiConfig.canvasDisplayConfig()) {
        KisImageSP image = view->image();
        KisImageReadOnlyBarrierLock l(image);
        canvasWidget->setDisplayConfig(multiSurfaceState->multiConfig.canvasDisplayConfig());

        q->refetchDataFromImage();

        // we changed the canvas conversion mode, so the canvas background color
        // has changed as well
        q->updateCanvas();
    }
}

void KisCanvas2::KisCanvas2Private::assignChangedMultiSurfaceState(const KisMultiSurfaceStateManager::State &newState)
{
    assignChangedMultiSurfaceStateSkipCanvasSurface(newState);

#if KRITA_USE_SURFACE_COLOR_MANAGEMENT_API

    if (surfaceColorManager) {
        surfaceColorManager->setDisplayConfigOptions(newState.surfaceMode, newState.multiConfig.options());
    }

#endif
}

void KisCanvas2::slotSurfaceFormatChanged(const KisDisplayConfig &config)
{
#if KRITA_USE_SURFACE_COLOR_MANAGEMENT_API

    KIS_SAFE_ASSERT_RECOVER_RETURN(m_d->multiSurfaceState);
    if (m_d->multiSurfaceState->multiConfig.canvasDisplayConfig() == config) return;

    if (m_d->multiSurfaceState->isCanvasOpenGL) {
        if (config.isHDR &&
            m_d->canvasWidget->currentBitDepthMode() < KisOpenGLCanvas2::BitDepthMode::Depth10Bit) {

            const QString warningMessage = i18n(
                "WARNING: HDR mode was activated on surface working in 8-bit mode!\n"
                "Please activate 10-bit mode in LibrePaint's Preferences dialog and restart "
                "LibrePaint to avoid color banding!");

            m_d->view->showFloatingMessage(warningMessage, koIcon("warning"), 7000, KisFloatingMessage::High);
            warnOpenGL.noquote() << QString(warningMessage).replace('\n', ' ');
            warnOpenGL << ppVar(QSurfaceFormat::defaultFormat());
        }
    }

    auto newState = m_d->multiSurfaceSetupManager.onCanvasSurfaceFormatChanged(*m_d->multiSurfaceState, config);
    m_d->assignChangedMultiSurfaceStateSkipCanvasSurface(newState);
#else
    Q_UNUSED(config);
#endif
}

void KisCanvas2::addDecoration(KisCanvasDecorationSP deco)
{
    m_d->canvasWidget->addDecoration(deco);
}

KisCanvasDecorationSP KisCanvas2::decoration(const QString& id) const
{
    return m_d->canvasWidget->decoration(id);
}


QPoint KisCanvas2::documentOrigin() const
{
    /**
     * In Krita we don't use document origin anymore.
     * All the centering when needed (vastScrolling < 0.5) is done
     * automatically by the KisCoordinatesConverter.
     */

    return QPoint();
}

QPoint KisCanvas2::documentOffset() const
{
    return m_d->coordinatesConverter->documentOffset();
}

void KisCanvas2::setFavoriteResourceManager(KisFavoriteResourceManager* favoriteResourceManager)
{
    m_d->popupPalette = new KisPopupPalette(viewManager(), m_d->coordinatesConverter, favoriteResourceManager, displayColorConverter()->displayRendererInterface(),
                                            m_d->canvasWidget->widget());
    connect(m_d->popupPalette, SIGNAL(zoomLevelChanged(int)), this, SLOT(slotPopupPaletteRequestedZoomChange(int)));
    connect(m_d->popupPalette, SIGNAL(sigUpdateCanvas()), this, SLOT(updateCanvas()));
    connect(m_d->view->mainWindow(), SIGNAL(themeChanged()), m_d->popupPalette, SLOT(slotUpdateIcons()));
}

void KisCanvas2::slotPopupPaletteRequestedZoomChange(int zoom ) {
    m_d->view->canvasController()->setZoom(KoZoomMode::ZOOM_CONSTANT, (qreal)(zoom/100.0)); // 1.0 is 100% zoom
}

void KisCanvas2::setCursor(const QCursor &cursor)
{
    canvasWidget()->setCursor(cursor);
}

KisAnimationFrameCacheSP KisCanvas2::frameCache() const
{
    return m_d->frameCache;
}

KisCanvasAnimationState *KisCanvas2::animationState() const
{
    return m_d->animationPlayer.data();
}

void KisCanvas2::slotSelectionChanged()
{
    KisShapeLayer* shapeLayer = dynamic_cast<KisShapeLayer*>(viewManager()->activeLayer().data());
    if (!shapeLayer) {
        return;
    }
    m_d->shapeManager.selection()->deselectAll();
    Q_FOREACH (KoShape* shape, shapeLayer->shapeManager()->selection()->selectedShapes()) {
        m_d->shapeManager.selection()->select(shape);
    }
}

void KisCanvas2::setWrapAroundViewingMode(bool value)
{
    KisCanvasDecorationSP infinityDecoration =
        m_d->canvasWidget->decoration(INFINITY_DECORATION_ID);

    if (infinityDecoration) {
        infinityDecoration->setVisible(!value);
    }

    m_d->canvasWidget->setWrapAroundViewingMode(value);
}

bool KisCanvas2::wrapAroundViewingMode() const
{
    return m_d->canvasWidget->wrapAroundViewingMode();
}

void KisCanvas2::setWrapAroundViewingModeAxis(WrapAroundAxis value)
{
    m_d->canvasWidget->setWrapAroundViewingModeAxis(value);
    updateCanvas();
}

WrapAroundAxis KisCanvas2::wrapAroundViewingModeAxis() const
{
    return m_d->canvasWidget->wrapAroundViewingModeAxis();
}

void KisCanvas2::bootstrapFinished()
{
    if (!m_d->bootstrapLodBlocked) return;

    m_d->bootstrapLodBlocked = false;
    setLodPreferredInCanvas(m_d->lodPreferredInImage);

    // Initialization of audio tracks is deferred until after canvas has been completely constructed.
    m_d->animationPlayer->setupAudioTracks();
}

void KisCanvas2::setLodPreferredInCanvas(bool value)
{
    if (!KisOpenGL::supportsLoD()) {
        qWarning() << "WARNING: Level of Detail functionality is available only with openGL + GLSL 1.3 support";
    }

    m_d->lodPreferredInImage =
        value && m_d->lodIsSupported();

    notifyLevelOfDetailChange();

    KisConfig cfg(false);
    cfg.setLevelOfDetailEnabled(m_d->lodPreferredInImage);
}

bool KisCanvas2::lodPreferredInCanvas() const
{
    return m_d->lodPreferredInImage;
}

KisPaintingAssistantsDecorationSP KisCanvas2::paintingAssistantsDecoration() const
{
    KisCanvasDecorationSP deco = decoration("paintingAssistantsDecoration");
    return qobject_cast<KisPaintingAssistantsDecoration*>(deco.data());
}

bool KisCanvas2::activeToolSupportsPaintingAssistants() const
{
    return m_d->toolProxy.supportsPaintingAssistants();
}

KisReferenceImagesDecorationSP KisCanvas2::referenceImagesDecoration() const
{
    KisCanvasDecorationSP deco = decoration("referenceImagesDecoration");
    return qobject_cast<KisReferenceImagesDecoration*>(deco.data());
}

KisInputActionGroupsMaskInterface::SharedInterface KisCanvas2::inputActionGroupsMaskInterface()
{
    return m_d->inputActionGroupsMaskInterface;
}

QString KisCanvas2::colorManagementReport() const
{
#if KRITA_USE_SURFACE_COLOR_MANAGEMENT_API
    QString report;
    QDebug str(&report);

    if (m_d->canvasWidget) {
        str << "(canvas bit depth report)" << Qt::endl;
        str << Qt::endl;
        str.noquote().nospace() << m_d->canvasWidget->currentBitDepthUserReport();
    }

    str << Qt::endl;

    if (m_d->surfaceColorManager) {
        str.noquote().nospace() << QString("(canvas surface color manager)\n");
        str.noquote().nospace() << QString("\n");
        str.noquote().nospace() << m_d->surfaceColorManager->colorManagementReport();
    } else {
        str.noquote().nospace() << QString("Surface color management is not supported on this platform\n");
    }

    return report;
#else
    return "Surface color management is disabled\n";
#endif
}
