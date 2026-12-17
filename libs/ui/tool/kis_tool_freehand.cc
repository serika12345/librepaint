/*
 *  kis_tool_freehand.cc - part of Krita
 *
 *  SPDX-FileCopyrightText: 2003-2007 Boudewijn Rempt <boud@valdyas.org>
 *  SPDX-FileCopyrightText: 2004 Bart Coppens <kde@bartcoppens.be>
 *  SPDX-FileCopyrightText: 2007, 2008, 2010 Cyrille Berger <cberger@cberger.net>
 *  SPDX-FileCopyrightText: 2009 Lukáš Tvrdý <lukast.dev@gmail.com>
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kis_tool_freehand.h"
#include <KisAospModelStrokePredictor.h>
#include <KisLatencyProbe.h>
#include <KisStrokePredictionCap.h>
#include <KisStrokePredictorFactory.h>
#include <klocalizedstring.h>
#include <QPainter>
#include <QRect>
#include <QThreadPool>
#include <QThread>
#include <QApplication>
#include <QScreen>
#include <QRandomGenerator>
#include <QtConcurrentRun>
#include <kis_coordinates_converter.h>
#include "canvas/kis_canvas_widget_base.h"
#include "canvas/KisDisplayConfig.h"
#include <color/kis_display_color_transform.h>


#include <functional>
#include <cmath>
#include <kis_icon.h>
#include <KoCanvasBase.h>
#include <KoCanvasResourcesIds.h>
#include <KoPointerEvent.h>
#include <KoViewConverter.h>
#include <KoCanvasController.h>

//pop up palette
#include <canvas/kis_canvas_resource_provider.h>

// Krita/image
#include <kis_image.h>
#include <kis_figure_painting_stroke.h>
#include <kis_painter.h>
#include <brushengine/kis_paintop.h>
#include <brushengine/kis_paintop_preset.h>
#include <brushengine/KisOptimizedBrushOutline.h>


// Krita/ui
#include "KisPerStrokeRandomSource.h"
#include "canvas/kis_abstract_perspective_grid.h"
#include <QKeyEvent>
#include <QLineF>
#include <QTimer>

#include "application/kis_config.h"
#include <KisPredictionHorizonEstimator.h>
#include <KisStrokePredictionHorizon.h>
#include <KisStrokePredictionPolicy.h>
#include <KoCompositeOpIds.h>
#include "kis_assert.h"
#include "kis_config_notifier.h"
#include "kis_global.h"
#include <kis_layer.h>
#include "kis_image_config.h"
#include "canvas/kis_canvas2.h"
#include <kis_coordinates_converter.h>
#ifdef Q_OS_WIN
#include <KisWindowsPointerTimes.h>
#endif
#include "canvas/kis_display_color_converter.h"
#include "canvas/KisQuickShapeTouchSource.h"
#include "KisQuickShapePreview.h"
#include "KisQuickShapeSwitchButton.h"
#include <document/KisDocument.h>
#include <kundo2stack.h>
#include <cstring>
#include <chrono>
#include <QtConcurrentMap>
#include "kis_cursor.h"
#include <application/ui/workspace/KisView.h>
#include <application/ui/workspace/KisViewManager.h>
#include <canvas/kis_painting_assistants_decoration.h>
#include <qcursor.h>
#include <QtGlobal>
#include <qguiapplication.h>
#include <qhashfunctions.h>
#include <qnumeric.h>
#include <qobject.h>
#include <qobjectdefs.h>
#include <qpointer.h>
#include <qset.h>
#include "kis_painting_information_builder_adapters.h"
#include "kis_quick_shape.h"
#include "kis_random_source.h"
#include "kis_tool.h"
#include "kis_tool_freehand_helper.h"
#include "kis_tool_paint.h"
#include "kis_tool_utils.h"
#include "kis_types.h"
#include "kundo2magicstring.h"

using namespace std::placeholders; // For _1 placeholder

namespace {

// How long the pointer must stay inside the hold slop before the gesture is
// treated as a request for a snapped shape.
const int kQuickShapeHoldDelayMs = 500;
/// A brush render above this time lets the sample overlay follow the pen until
/// the pen rests.
const int kQuickShapeRetireDelayMs = 100;
qint64 quickShapeNowNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Pointer movement that restarts the hold delay, measured in canvas widget
// pixels and converted to image pixels for the current zoom.
const qreal kQuickShapeHoldSlopWidgetPixels = 3.0;

}


KisToolFreehand::KisToolFreehand(KoCanvasBase * canvas, const QCursor & cursor,
                                 const KUndo2MagicString &transactionText, bool useSavedSmoothing)
    : KisToolPaint(canvas, cursor),
      m_brushResizeCompressor(200, std::bind(&KisToolFreehand::slotDoResizeBrush, this, _1)),
      m_quickShapeTracker(new KisQuickShapeTracker()),
      m_quickShapePreview(new KisQuickShapePreview())
{

    setSupportOutline(true);

    m_quickShapeHoldTimer.setSingleShot(true);
    connect(&m_quickShapeHoldTimer, SIGNAL(timeout()), SLOT(slotQuickShapeHoldTimeout()));
    connect(&m_quickShapeSampleWatcher, &QFutureWatcher<std::tuple<QImage, QLineF, qreal>>::finished,
            this, &KisToolFreehand::finishQuickShapePreviewPreparation);
    connect(&m_quickShapeBrushWatcher, &QFutureWatcher<QuickShapeBrushFrame>::finished,
            this, &KisToolFreehand::finishQuickShapeBrushRender);

    updateMaskSyntheticEventsFromTouch();
    connect(KisConfigNotifier::instance(), SIGNAL(touchPaintingChanged()),
            SLOT(updateMaskSyntheticEventsFromTouch()));

    m_infoBuilder = new KisToolFreehandPaintingInformationBuilder(this);
    m_helper = new KisToolFreehandHelper(m_infoBuilder, canvas->resourceManager(), transactionText,
                                         new KisSmoothingOptions(useSavedSmoothing));

    connect(m_helper, SIGNAL(requestExplicitUpdateOutline()), SLOT(explicitUpdateOutline()));

    connect(qobject_cast<KisCanvas2*>(canvas)->viewManager(), SIGNAL(brushOutlineToggled()), SLOT(explicitUpdateOutline()));

    KisCanvasResourceProvider *provider = qobject_cast<KisCanvas2*>(canvas)->viewManager()->canvasResourceProvider();

    connect(provider, SIGNAL(sigEffectiveCompositeOpChanged()), SLOT(explicitUpdateOutline()));
    connect(provider, SIGNAL(sigEffectiveCompositeOpChanged()), SLOT(resetCursorStyle()));
    connect(provider, SIGNAL(sigPaintOpPresetChanged(KisPaintOpPresetSP)), SLOT(explicitUpdateOutline()));
    connect(provider, SIGNAL(sigPaintOpPresetChanged(KisPaintOpPresetSP)), SLOT(resetCursorStyle()));
}

KisToolFreehand::~KisToolFreehand()
{
    dropQuickShapeSwitch();
    resetQuickShapeTracking();
    delete m_helper;
    delete m_infoBuilder;
}

void KisToolFreehand::mouseMoveEvent(KoPointerEvent *event)
{
    KisToolPaint::mouseMoveEvent(event);
    m_helper->cursorMoved(convertToPixelCoord(event));
}

KisSmoothingOptionsSP KisToolFreehand::smoothingOptions() const
{
    return m_helper->smoothingOptions();
}

void KisToolFreehand::resetCursorStyle()
{
    KisConfig cfg(true);

    bool useSeparateEraserCursor = cfg.separateEraserCursor() && isEraser();

    switch (useSeparateEraserCursor ? cfg.eraserCursorStyle() : cfg.newCursorStyle()) {
    case CURSOR_STYLE_NO_CURSOR:
        useCursor(KisCursor::blankCursor());
        break;
    case CURSOR_STYLE_POINTER:
        useCursor(KisCursor::arrowCursor());
        break;
    case CURSOR_STYLE_SMALL_ROUND:
        useCursor(KisCursor::roundCursor());
        break;
    case CURSOR_STYLE_CROSSHAIR:
        useCursor(KisCursor::crossCursor());
        break;
    case CURSOR_STYLE_TRIANGLE_RIGHTHANDED:
        useCursor(KisCursor::triangleRightHandedCursor());
        break;
    case CURSOR_STYLE_TRIANGLE_LEFTHANDED:
        useCursor(KisCursor::triangleLeftHandedCursor());
        break;
    case CURSOR_STYLE_BLACK_PIXEL:
        useCursor(KisCursor::pixelBlackCursor());
        break;
    case CURSOR_STYLE_WHITE_PIXEL:
        useCursor(KisCursor::pixelWhiteCursor());
        break;
    case CURSOR_STYLE_ERASER:
        useCursor(KisCursor::eraserCursor());
        break;
    case CURSOR_STYLE_TOOLICON:
    default:
        KisToolPaint::resetCursorStyle();
        break;
    }
}

KisPaintingInformationBuilder* KisToolFreehand::paintingInformationBuilder() const
{
    return m_infoBuilder;
}

void KisToolFreehand::resetHelper(KisToolFreehandHelper *helper)
{
    delete m_helper;
    m_helper = helper;
}

bool KisToolFreehand::supportsPaintingAssistants() const
{
    return true;
}

int KisToolFreehand::flags() const
{
    return KisTool::FLAG_USES_CUSTOM_COMPOSITEOP|KisTool::FLAG_USES_CUSTOM_PRESET
           |KisTool::FLAG_USES_CUSTOM_SIZE;
}

void KisToolFreehand::activate(const QSet<KoShape*> &shapes)
{
    KisToolPaint::activate(shapes);
}

void KisToolFreehand::deactivate()
{
    if (mode() == PAINT_MODE) {
        clearPrediction(3);
        if (m_quickShapeActive) {
            abortQuickShape();
        } else {
            endStroke();
        }
        setMode(KisTool::HOVER_MODE);
    }
    dropQuickShapeSwitch();
    if (m_quickShapeSwitching) {
        resetQuickShapeTracking();
    }
    KisToolPaint::deactivate();
}

void KisToolFreehand::initStroke(KoPointerEvent *event)
{
    dropQuickShapeSwitch();
    resetQuickShapeTracking();

    const QPointF pixelCoords = convertToPixelCoord(event);

    m_helper->initPaint(event,
                        pixelCoords,
                        image(),
                        currentNode(),
                        image().data());

    // Holding an airbrush still builds up paint, so it keeps the stroke.
    if (!quickShapeSupported() || currentPaintOpPreset()->settings()->isAirbrushing()
        || !KisConfig(true).useQuickShape()) {
        return;
    }

    m_quickShapeTracker->setHoldSlop(kQuickShapeHoldSlopWidgetPixels / canvasZoom());
    m_quickShapeTracker->begin(pixelCoords);
    m_quickShapeHoldTimer.start(kQuickShapeHoldDelayMs);
}

void KisToolFreehand::doStroke(KoPointerEvent *event)
{
    m_helper->paintEvent(event);
}

void KisToolFreehand::endStroke()
{
    resetQuickShapeTracking();

    m_helper->endPaint();
    bool paintOpIgnoredEvent = currentPaintOpPreset()->settings()->mouseReleaseEvent();
    Q_UNUSED(paintOpIgnoredEvent);

    clearPrediction(1);
}

bool KisToolFreehand::primaryActionSupportsHiResEvents() const
{
    return true;
}

void KisToolFreehand::beginPrimaryAction(KoPointerEvent *event)
{
    // FIXME: workaround for the Duplicate Op
    trySampleByPaintOp(event, SampleFgImage);

    requestUpdateOutline(event->point, event);

    NodePaintAbility paintability = nodePaintAbility();
    // Record why a press did or did not start a stroke. With the official Qt
    // Windows build no stroke started at all (2026-11-10 22:55), and the probe
    // log cannot tell a blocked layer apart from a press that never arrived.
    // extra bit 1 = the node is editable, bit 2 = the node is paintable, bit 4
    // = a paint op preset exists.
    KisLatencyProbe::mark("stroke_begin", event->point.x(), event->point.y(),
        (nodeEditable() ? 1 : 0) | (paintability == PAINT ? 2 : 0) |
        (currentPaintOpPreset() ? 4 : 0));
    // XXX: move this to KisTool and make it work properly for clone layers: for clone layers, the shape paint tools don't work either
    if (!nodeEditable() || paintability != PAINT) {
        if (paintability == KisToolPaint::VECTOR || paintability == KisToolPaint::CLONE){
            KisCanvas2 * kiscanvas = static_cast<KisCanvas2*>(canvas());
            QString message = i18n("The brush tool cannot paint on this layer.  Please select a paint layer or mask.");
            kiscanvas->viewManager()->showFloatingMessage(message, koIcon("object-locked"));
        }
        else if (paintability == MYPAINTBRUSH_UNPAINTABLE) {
            KisCanvas2 * kiscanvas = static_cast<KisCanvas2*>(canvas());
            QString message = i18n("The MyPaint Brush Engine is not available for this colorspace");
            kiscanvas->viewManager()->showFloatingMessage(message, koIcon("object-locked"));
        }
        event->ignore();

        return;
    }

    KIS_SAFE_ASSERT_RECOVER_RETURN(!m_helper->isRunning());

    setMode(KisTool::PAINT_MODE);

    KisCanvas2 *canvas2 = dynamic_cast<KisCanvas2 *>(canvas());
    if (canvas2) {
        canvas2->viewManager()->disableControls();
    }

    evaluatePrediction();
    initStroke(event);
    startPrediction(event);
}

void KisToolFreehand::continuePrimaryAction(KoPointerEvent *event)
{
    CHECK_MODE_SANITY_OR_RETURN(KisTool::PAINT_MODE);

    requestUpdateOutline(event->point, event);

    if (m_quickShapeActive) {
        /**
         * The recognized shape has replaced the freehand stroke. The pointer
         * stays pressed so that the user can move the line endpoint or resize
         * and rotate the ellipse, hold a finger or Shift for a circle, and release to
         * commit the shape.
         */
        if (m_quickShapeTracker->adjustTo(convertToPixelCoord(event))) {
            updateQuickShapePreview();
        }
        return;
    }

    if (m_quickShapeTracker->isTracking()
        && m_quickShapeTracker->extend(convertToPixelCoord(event))) {
        m_quickShapeHoldTimer.start(kQuickShapeHoldDelayMs);
    }

    /**
     * Actual painting
     */
    doStroke(event);

    if (m_predictionActive) {
        updatePrediction(event);
    }
}

void KisToolFreehand::endPrimaryAction(KoPointerEvent *event)
{
    CHECK_MODE_SANITY_OR_RETURN(KisTool::PAINT_MODE);

    if (m_quickShapeActive) {
        if (m_quickShapeTracker->shape().type() == KisQuickShape::Line
            && m_quickShapeTracker->adjustTo(convertToPixelCoord(event))) {
            updateQuickShapePreview();
        }
        commitQuickShape();
    } else {
        endStroke();
    }

    if (m_assistant && static_cast<KisCanvas2*>(canvas())->paintingAssistantsDecoration()) {
        static_cast<KisCanvas2*>(canvas())->paintingAssistantsDecoration()->endStroke();
    }

    KisCanvas2 *canvas2 = dynamic_cast<KisCanvas2 *>(canvas());
    if (canvas2) {
        canvas2->viewManager()->enableControls();
    }

    setMode(KisTool::HOVER_MODE);
}

bool KisToolFreehand::evaluatePrediction()
{
    m_predictionEnabledForStroke = false;

    KisConfig cfg(true);

    KisStrokePredictionPolicyInput input;
    input.settingEnabled = cfg.strokePredictionActive();
    input.smoothingType = int(smoothingOptions()->smoothingType());
    input.paintOpId = currentPaintOpPreset()->paintOp().id();
    input.opacity = currentPaintOpPreset()->settings()->paintOpOpacity();
    input.flow = currentPaintOpPreset()->settings()->paintOpFlow();
    input.eraser = isEraser();
    input.compositeNormal = currentPaintOpPreset()->settings()->paintOpCompositeOp() == COMPOSITE_OVER;
    input.assistantActive = m_assistant;
    input.toolSupported = strokePredictionSupported();

    const KisStrokePredictionPolicyReason reason = KisStrokePredictionPolicy::evaluate(input);

    QString predictorName;
    bool modelAvailable = true;
#if defined(Q_OS_IOS)
    predictorName = QStringLiteral("ios-system");
#elif defined(Q_OS_ANDROID)
    predictorName = QStringLiteral("android-system");
#else
    predictorName = QStringLiteral("aosp-model");
    modelAvailable = KisAospModelStrokePredictor::sharedModel() != nullptr;
#endif

    // A normal launch records whether strokes draw the prediction line, and
    // why not, so a device check reads the result from the application log.
    const QString reasonName = reason == KisStrokePredictionPolicyReason::Enabled && !modelAvailable
        ? QStringLiteral("model_unavailable")
        : QString::fromLatin1(KisStrokePredictionPolicy::reasonName(reason));
    const QString logKey = reasonName + QLatin1Char('|')
        + (modelAvailable ? predictorName : QString());
    static QString loggedReason;
    if (loggedReason != logKey) {
        loggedReason = logKey;
        if (modelAvailable) {
            qInfo().noquote() << "Stroke prediction:" << reasonName
                              << QStringLiteral("predictor=") + predictorName;
        } else {
            qInfo().noquote() << "Stroke prediction:" << reasonName;
        }
    }

    KisCanvas2 *canvas2 = dynamic_cast<KisCanvas2 *>(canvas());
    if (!canvas2 || reason != KisStrokePredictionPolicyReason::Enabled || !modelAvailable) {
        KisLatencyProbe::mark("prediction_policy", 0, 0, int(reason));
        m_helper->setStrokePredictionEnabled(false);
        return false;
    }

    m_predictionEnabledForStroke = true;
    m_helper->setStrokePredictionEnabled(true);
    return true;
}

void KisToolFreehand::startPrediction(KoPointerEvent *event)
{
    if (!m_predictionEnabledForStroke) return;

    KisCanvas2 *canvas2 = dynamic_cast<KisCanvas2 *>(canvas());
    if (!canvas2) return;

    KisConfig cfg(true);

    KisStrokePredictionSettings settings;
    settings.horizonMs = KisAospModelStrokePredictor::maximumHorizonMs();
    settings.anchorMs = cfg.strokePredictionAnchorMs();
    m_predictionMaxMovePx = cfg.strokePredictionMaxMoveDiameters() * currentPaintOpPreset()->settings()->paintOpSize();
    m_predictionExpiryMs = cfg.strokePredictionExpiryMs();
    m_predictionSettings = settings;

    const QTransform widgetToDocument =
        canvas2->coordinatesConverter()->documentToWidgetTransform().inverted();
    const QTransform linearWidgetToDocument(widgetToDocument.m11(),
                                            widgetToDocument.m12(),
                                            widgetToDocument.m21(),
                                            widgetToDocument.m22(),
                                            0.0, 0.0);

    m_predictor = KisStrokePredictorFactory::create(*event, m_predictionSettings,
                                                    linearWidgetToDocument);
    if (!m_predictor) {
        m_predictionActive = false;
        return;
    }
    m_predictor->reset();
    KisLatencyProbe::mark("prediction_source", 0, 0, int(m_predictor->source()));

    m_predictionActive = true;
    KisLatencyProbe::mark("prediction_policy", 0, 0, 0);
}

void KisToolFreehand::updatePrediction(KoPointerEvent *event)
{
    if (!m_predictor) return;

    KisCanvas2 *canvas2 = dynamic_cast<KisCanvas2 *>(canvas());
    const std::shared_ptr<KisPredictionHorizonEstimator> horizonEstimatorOwner =
        canvas2 ? canvas2->predictionHorizonEstimator() : nullptr;
    KisPredictionHorizonEstimator *horizonEstimator = horizonEstimatorOwner.get();

    KisStrokePredictionSample sample;
    sample.documentPos = event->point;
    sample.timeMs = qreal(event->time());
    sample.pressure = event->pressure();
    sample.tablet = event->isTabletEvent();
    m_predictor->addSample(sample);

    // The estimator pairs the newest input with the display time of the frame
    // that shows it. The canvas takes this value when it requests the
    // presentation feedback of a frame or, on Windows, when it estimates the
    // display time from the composition timing.
    if (horizonEstimator) {
#ifdef Q_OS_WIN
        // The event time is in the base of Windows' msg.time, which advances
        // in whole milliseconds, and the frame times are performance-counter
        // nanoseconds. The pointer samples know the offset between them;
        // without a sample the input keeps no time for the estimate.
        qint64 inputNs = -1;
        const KisWindowsPointerTimes *times = KisWindowsPointerTimes::instance();
        if (times && times->performanceCounterNs(event->time(), &inputNs)) {
            horizonEstimator->recordInputNs(inputNs);
        }
#else
        horizonEstimator->recordInputNs(qint64(event->time()) * 1000000);
#endif
    }

    const KisStrokePredictionMiss miss = m_predictor->lastSampleMiss();
    if (miss != KisStrokePredictionMiss::None) {
        KisLatencyProbe::mark("prediction_miss", event->point.x(), event->point.y(), int(miss));
    }

    KisLatencyProbe::mark("prediction_update", event->point.x(), event->point.y(), qint64(event->time()));

    const KisStrokePredictionHorizon horizon =
        resolveStrokePredictionHorizon(horizonEstimator,
                                       KisAospModelStrokePredictor::maximumHorizonMs());
    KisLatencyProbe::mark("prediction_horizon", horizon.horizonMs, 0, int(horizon.source));

    KisStrokePredictionResult result = m_predictor->predict(horizon.horizonMs);

    KisImageWSP image = this->image();
    if (image) {
        KisStrokePredictionCap::mapToPixels(result, QTransform::fromScale(image->xRes(), image->yRes()));
        KisStrokePredictionCap::apply(result, m_predictionMaxMovePx);
    }

    if (image && result.valid) {
        QVector<QPointF> points;
        QVector<qreal> dtMs;
        QVector<qreal> pressures;

        const qreal horizonMs = horizon.horizonMs;

        if (result.latestIndex >= 0 && result.latestIndex < result.polyline.size()) {
            QPointF previous = result.polyline.at(result.latestIndex);
            qreal accumulatedPx = 0.0;

            for (int i = result.latestIndex + 1; i < result.polyline.size(); ++i) {
                const QPointF point = result.polyline.at(i);
                accumulatedPx += QLineF(previous, point).length();
                previous = point;

                const qreal progress = result.moveLength > 0.0
                    ? accumulatedPx / result.moveLength
                    : 1.0;

                points.append(point);
                dtMs.append(progress * horizonMs);
            }
        }

        m_helper->paintPrediction(points, dtMs, pressures);
        m_predictionShown = true;

        const QPointF tip = result.polyline.isEmpty() ? QPointF() : result.polyline.constLast();
        const int confidence = result.confidence >= 0.0
            ? qRound(result.confidence * 1000)
            : -1;
        // This mark is in image pixels; prediction_update is in document coordinates.
        KisLatencyProbe::mark("prediction_point", tip.x(), tip.y(), confidence);
    } else if (m_predictionShown) {
        m_helper->paintPrediction(QVector<QPointF>(), QVector<qreal>());
        KisLatencyProbe::mark("prediction_clear", 0, 0, 2);
        m_predictionShown = false;
    }

    if (!m_predictionExpiry) {
        m_predictionExpiry = new QTimer(this);
        m_predictionExpiry->setSingleShot(true);
        m_predictionExpiry->setTimerType(Qt::PreciseTimer);
        connect(m_predictionExpiry, &QTimer::timeout, this, [this]() { expirePrediction(); });
    }

    m_predictionExpiry->start(qRound(m_predictionExpiryMs));
}

void KisToolFreehand::expirePrediction()
{
    if (!m_predictionActive) return;
    if (!m_predictionShown) return;

    m_helper->paintPrediction(QVector<QPointF>(), QVector<qreal>());
    KisLatencyProbe::mark("prediction_clear", 0, 0, 4);
    m_predictionShown = false;
}

void KisToolFreehand::clearPrediction(int reason)
{
    const bool wasActive = m_predictionActive;

    if (m_predictionExpiry) {
        m_predictionExpiry->stop();
    }

    m_predictionActive = false;
    m_predictionShown = false;
    if (m_predictor) {
        m_predictor->reset();
    }

    // One clear row per stroke: the prediction was either showing or it was
    // not, and only the first carries the reason the stroke ended.
    if (wasActive) {
        KisLatencyProbe::mark("prediction_clear", 0, 0, reason);
    }
}

bool KisToolFreehand::trySampleByPaintOp(KoPointerEvent *event, AlternateAction action)
{
    if (action != SampleFgNode && action != SampleFgImage) return false;

    /**
     * FIXME: we need some better way to implement modifiers
     * for a paintop level. This method is used in DuplicateOp only!
     */
    QPointF pos = adjustPosition(event->point, event->point);
    qreal perspective = calculatePerspective(pos);
    if (!currentPaintOpPreset()) {
        return false;
    }
    KisPaintInformation info(convertToPixelCoord(event->point),
                             m_infoBuilder->pressureToCurve(event->pressure()),
                             event->xTilt(), event->yTilt(),
                             event->rotation(),
                             event->tangentialPressure(),
                             perspective, 0, 0);
    info.setRandomSource(new KisRandomSource());
    info.setPerStrokeRandomSource(new KisPerStrokeRandomSource());

    bool paintOpIgnoredEvent = currentPaintOpPreset()->settings()->mousePressEvent(info,
                                                                                   event->modifiers(),
                                                                                   currentNode());
    // DuplicateOP during the sampling of new source point (origin)
    // is the only paintop that returns "false" here
    return !paintOpIgnoredEvent;
}

void KisToolFreehand::activateAlternateAction(AlternateAction action)
{
    if (action != ChangeSize && action != ChangeSizeSnap) {
        KisToolPaint::activateAlternateAction(action);
        return;
    }

    useCursor(KisCursor::blankCursor());
    setOutlineVisible(true);
}

void KisToolFreehand::deactivateAlternateAction(AlternateAction action)
{
    if (action != ChangeSize && action != ChangeSizeSnap) {
        KisToolPaint::deactivateAlternateAction(action);
        return;
    }

    resetCursorStyle();
    setOutlineVisible(false);
}

void KisToolFreehand::beginAlternateAction(KoPointerEvent *event, AlternateAction action)
{
    if (trySampleByPaintOp(event, action)) {
        m_paintopBasedSamplingInAction = true;
        return;
    }

    if (action != ChangeSize && action != ChangeSizeSnap) {
        KisToolPaint::beginAlternateAction(event, action);
        return;
    }

    setMode(GESTURE_MODE);
    m_initialGestureDocPoint = event->point;
    m_initialGestureGlobalPoint = event->globalPos();

    m_lastDocumentPoint = event->point;
    m_lastPaintOpSize = currentPaintOpPreset()->settings()->paintOpSize();

    m_beginAlternateActionEvent = event->deepCopyEvent();
    requestUpdateOutline(m_initialGestureDocPoint, &m_beginAlternateActionEvent->event);
}

void KisToolFreehand::continueAlternateAction(KoPointerEvent *event, AlternateAction action)
{
    if (trySampleByPaintOp(event, action) || m_paintopBasedSamplingInAction) return;

    if (action != ChangeSize && action != ChangeSizeSnap) {
        KisToolPaint::continueAlternateAction(event, action);
        return;
    }

    QPointF lastWidgetPosition = convertDocumentToWidget(m_lastDocumentPoint);
    QPointF actualWidgetPosition = convertDocumentToWidget(event->point);

    QPointF offset = actualWidgetPosition - lastWidgetPosition;

    KisCanvas2 *canvas2 = dynamic_cast<KisCanvas2 *>(canvas());
    KIS_SAFE_ASSERT_RECOVER_RETURN(canvas2);
    QRect screenRect = QGuiApplication::primaryScreen()->availableVirtualGeometry();

    qreal scaleX = 0;
    qreal scaleY = 0;
    canvas2->coordinatesConverter()->imageScale(&scaleX, &scaleY);

    const qreal maxBrushSize = KisImageConfig(true).maxBrushSize();
    const qreal effectiveMaxDragSize = 0.5 * screenRect.width();
    const qreal effectiveMaxBrushSize = qMin(maxBrushSize, effectiveMaxDragSize / scaleX);

    const qreal scaleCoeff = effectiveMaxBrushSize / effectiveMaxDragSize;
    const qreal sizeDiff = scaleCoeff * offset.x() ;

    if (qAbs(sizeDiff) > 0.01) {
        KisPaintOpSettingsSP settings = currentPaintOpPreset()->settings();

        qreal newSize = m_lastPaintOpSize + sizeDiff;

        if (action == ChangeSizeSnap) {
            newSize = qMax(qRound(newSize), 1);
        }

        newSize = qBound(0.01, newSize, maxBrushSize);

        settings->setPaintOpSize(newSize);

        requestUpdateOutline(
            m_initialGestureDocPoint,
            m_beginAlternateActionEvent.has_value() ? &m_beginAlternateActionEvent->event : nullptr);
        //m_brushResizeCompressor.start(newSize);

        m_lastDocumentPoint = event->point;
        m_lastPaintOpSize = newSize;
    }
}

void KisToolFreehand::endAlternateAction(KoPointerEvent *event, AlternateAction action)
{
    if (trySampleByPaintOp(event, action) || m_paintopBasedSamplingInAction) {
        m_paintopBasedSamplingInAction = false;
        return;
    }

    if (action != ChangeSize && action != ChangeSizeSnap) {
        KisToolPaint::endAlternateAction(event, action);
        return;
    }

    KisToolUtils::setCursorPos(m_initialGestureGlobalPoint);
    requestUpdateOutline(m_initialGestureDocPoint, 0);

    setMode(HOVER_MODE);

    m_beginAlternateActionEvent.reset();
}

bool KisToolFreehand::wantsAutoScroll() const
{
    return false;
}

void KisToolFreehand::setAssistant(bool assistant)
{
    m_assistant = assistant;
}

void KisToolFreehand::setOnlyOneAssistantSnap(bool assistant)
{
    m_only_one_assistant = assistant;
}

void KisToolFreehand::setSnapEraser(bool assistant)
{
    m_eraser_snapping = assistant;
}

void KisToolFreehand::slotDoResizeBrush(qreal newSize)
{
    KisPaintOpSettingsSP settings = currentPaintOpPreset()->settings();

    settings->setPaintOpSize(newSize);
    requestUpdateOutline(m_initialGestureDocPoint, 0);

}

QPointF KisToolFreehand::adjustPosition(const QPointF& point, const QPointF& strokeBegin)
{
    if (m_assistant && static_cast<KisCanvas2*>(canvas())->paintingAssistantsDecoration()) {
        KisCanvas2* c = static_cast<KisCanvas2*>(canvas());
        c->paintingAssistantsDecoration()->setOnlyOneAssistantSnap(m_only_one_assistant);
        c->paintingAssistantsDecoration()->setEraserSnap(m_eraser_snapping);
        QPointF ap = c->paintingAssistantsDecoration()->adjustPosition(point, strokeBegin);
        QPointF fp = (1.0 - m_magnetism) * point + m_magnetism * ap;
        // Report the final position back to the assistant so the guides
        // can follow the brush
        c->paintingAssistantsDecoration()->setAdjustedBrushPosition(fp);
        return fp;
    }
    return point;
}

qreal KisToolFreehand::calculatePerspective(const QPointF &documentPoint)
{
    qreal perspective = 1.0;
    Q_FOREACH (const KisPaintingAssistantSP assistant, static_cast<KisCanvas2*>(canvas())->paintingAssistantsDecoration()->assistants()) {
        QPointer<KisAbstractPerspectiveGrid> grid = dynamic_cast<KisAbstractPerspectiveGrid*>(assistant.data());
        if (grid && grid->isActive() && grid->contains(documentPoint)) {
            perspective = grid->distance(documentPoint);
            break;
        }
    }
    return perspective;
}

void KisToolFreehand::updateMaskSyntheticEventsFromTouch()
{
    setMaskSyntheticEvents(KisConfig(true).disableTouchOnCanvas());
}

bool KisToolFreehand::touchDuringStroke(const KisTouchContact &contact)
{
    if (!m_quickShapeActive) {
        return false;
    }

    if (!m_quickShapeTouchSourceActive) {
        quickShapeContact(contact);
    }
    return true;
}

void KisToolFreehand::quickShapeContact(const KisTouchContact &contact)
{
    KisLatencyProbe::mark("quick_shape_contact", contact.majorAxis, qreal(contact.id), contact.phase);
    m_quickShapeFingerHeld = m_quickShapeFinger.feed(contact);
    updateQuickShapeRegular();
}

void KisToolFreehand::updateQuickShapeRegular()
{
    const bool regular = m_quickShapeFingerHeld || m_quickShapeShiftHeld;
    if (m_quickShapeTracker->setRegular(regular)) {
        KisLatencyProbe::mark("quick_shape_regular", 0, 0, regular ? 1 : 0);
        updateQuickShapePreview();
    }
}

bool KisToolFreehand::eventFilter(QObject *watched, QEvent *event)
{
    // Installed on the application while a shape is edited, because the
    // keyboard focus may be in a docker while the pointer is on the canvas.
    if (m_quickShapeActive
        && (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease)) {
        const auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (keyEvent->key() == Qt::Key_Shift && !keyEvent->isAutoRepeat()) {
            m_quickShapeShiftHeld = event->type() == QEvent::KeyPress;
            updateQuickShapeRegular();
        }
    }
    return KisToolPaint::eventFilter(watched, event);
}

void KisToolFreehand::leaveQuickShape()
{
    if (m_quickShapeActive) {
        qApp->removeEventFilter(this);
        KisQuickShapeTouchSource::stop();
        dropQuickShapeSourceStroke();
    }
    m_quickShapeActive = false;
}

void KisToolFreehand::slotQuickShapeHoldTimeout()
{
    if (m_quickShapeActive || !m_helper->isRunning()) {
        return;
    }

    if (!m_quickShapeTracker->recognize()) {
        return;
    }

    m_quickShapeActive = true;
    m_quickShapePaintInformation = m_helper->currentPaintInformation();
    m_quickShapeResources = m_helper->currentResourcesSnapshot();
    m_quickShapeRandomSeed = int(QRandomGenerator::global()->generate());
    m_quickShapeBrushPath = QPainterPath();
    m_quickShapeDabPath = QPainterPath();
    m_quickShapeRedraw = KisConfig(true).quickShapeBrushRedraw();

    m_quickShapeSourceStrokeShown = true;
    disconnect(m_quickShapeUploadConnection);
    if (KisConfig(true).quickShapeBrushPreview()
        && KisStrokePathRenderer::canRender(*m_quickShapeResources)) {
        // The freehand stroke stays visible until the first brush render of
        // the shape can replace it.
        m_quickShapeRenderer = std::make_shared<KisStrokePathRenderer>(
            *m_quickShapeResources, m_quickShapePaintInformation, m_quickShapeRandomSeed);
        updateQuickShapePreview();
    } else {
        m_quickShapeRenderer.reset();
        dropQuickShapeSourceStroke();
        updateQuickShapePreview();
        prepareQuickShapePreview();
    }

    m_quickShapeFinger.reset(KisQuickShapeTouchSource::maxFingerSize());
    m_quickShapeFingerHeld = false;
    m_quickShapeTouchSourceActive =
        KisQuickShapeTouchSource::start(this, [this](const KisTouchContact &contact) {
            quickShapeContact(contact);
        });

    m_quickShapeShiftHeld = QGuiApplication::queryKeyboardModifiers().testFlag(Qt::ShiftModifier);
    qApp->installEventFilter(this);
    updateQuickShapeRegular();
}

void KisToolFreehand::dropQuickShapeSourceStroke()
{
    if (!m_quickShapeSourceStrokeShown) return;
    m_quickShapeSourceStrokeShown = false;
    if (m_quickShapeSwitching) {
        // The preview of the other form covers the canvas by now. Undoing the
        // shape before the new one is drawn keeps one step in the history.
        if (lastUndoCommand() == m_quickShapeReplacedCommand) {
            quickShapeUndoStack()->undo();
        } else {
            m_quickShapeSwitching = false;
        }
        return;
    }
    /**
     * Drop the freehand stroke so that the snapped shape replaces it instead
     * of being painted over it. The prediction line belongs to that stroke.
     */
    clearPrediction(5);
    m_helper->cancelPaint();
}

void KisToolFreehand::paint(QPainter &gc, const KoViewConverter &converter)
{
    const auto *canvas2 = static_cast<KisCanvas2 *>(canvas());
    gc.save();
    gc.setTransform(QTransform());
    m_quickShapePreview->paint(gc, canvas2->coordinatesConverter()->imageToWidgetTransform(),
                               canvas2->canvasWidget()->rect());
    gc.restore();
    if (m_quickShapeUnpaintedTimeNs > 0) {
        // extra = the time in microseconds from the shape change to this paint
        KisLatencyProbe::mark("quick_shape_painted", m_quickShapePreview->showsBrushPixels(), m_quickShapeShownScale,
                              (quickShapeNowNs() - m_quickShapeUnpaintedTimeNs) / 1000);
        m_quickShapeUnpaintedTimeNs = 0;
    }

    KisToolPaint::paint(gc, converter);
}

void KisToolFreehand::updateQuickShapePreview()
{
    if (m_quickShapeActive) {
        m_quickShapeShapeTimeNs = quickShapeNowNs();
        QRectF dirty = m_quickShapePreview->update(m_quickShapeTracker->shape());
        if (m_quickShapeRenderer) {
            const auto transform = KisQuickShape::similarity(m_quickShapeBrushPath, m_quickShapePreview->path());
            if (!transform) {
                startQuickShapeBrushRender();
                return;
            }
            if (!m_quickShapePreview->showsBrushPixels()) return;
            dirty |= m_quickShapePreview->setBrushTransform(*transform);
            m_quickShapeShownScale = std::hypot(transform->m11(), transform->m12());
            if (m_quickShapeRedraw && !transform->isIdentity()) {
                startQuickShapeBrushRender();
            }
        }
        m_quickShapeUnpaintedTimeNs = m_quickShapeShapeTimeNs;
        updateQuickShapeCanvas(dirty);
    } else {
        updateQuickShapeCanvas(m_quickShapePreview->clear());
    }
}

void KisToolFreehand::updateQuickShapeCanvas(const QRectF &dirty)
{
    if (!dirty.isEmpty()) {
        const qreal margin = 8.0 / canvasZoom();
        canvas()->updateCanvas(convertToPt(dirty.adjusted(-margin, -margin, margin, margin)));
    }
}

void KisToolFreehand::prepareQuickShapePreview()
{
    if (!m_quickShapeActive || m_quickShapeSamplePending) return;
    // Prepare one small brush material after cancellation. Shape edits only
    // update the display owner; they never enter this preparation path.
    if (!m_quickShapeResources->image()->isIdle()) {
        const quint64 generation = m_quickShapeGeneration;
        QTimer::singleShot(16, this, [this, generation] {
            if (generation == m_quickShapeGeneration) prepareQuickShapePreview();
        });
        return;
    }
    m_quickShapeSampleGeneration = m_quickShapeGeneration;
    m_quickShapeSamplePending = true;
    const auto resources = m_quickShapeResources;
    const auto information = m_quickShapePaintInformation;
    const int seed = m_quickShapeRandomSeed;
    const auto displayConfig = static_cast<KisCanvas2 *>(canvas())->displayColorConverter()->multiSurfaceDisplayConfig();
    m_quickShapeSampleWatcher.setFuture(QtConcurrent::run([resources, information, seed, displayConfig] {
        const auto sample = KisFigurePaintingStroke::createPreviewSample(*resources, information, seed);
        KisDisplayColorTransform transform;
        transform.setInputColorSpace(sample.device->colorSpace());
        transform.setDisplayConfiguration(displayConfig.uiProfile, displayConfig.canvasProfile,
                                          displayConfig.intent, displayConfig.conversionFlags);
        return std::make_tuple(transform.convertImageToDisplayColorSpace(sample.device, sample.bounds),
                               sample.line, sample.imageUnitsPerPixel);
    }));
}

void KisToolFreehand::finishQuickShapePreviewPreparation()
{
    m_quickShapeSamplePending = false;
    if (!m_quickShapeActive) return;
    if (m_quickShapeSampleGeneration != m_quickShapeGeneration) {
        prepareQuickShapePreview();
        return;
    }
    const auto sample = m_quickShapeSampleWatcher.result();
    updateQuickShapeCanvas(m_quickShapePreview->setStrokeSample(std::get<0>(sample), std::get<1>(sample),
                                                               std::get<2>(sample)));
    if (m_quickShapeSwitching) {
        dropQuickShapeSourceStroke();
        finishQuickShapeSwitch(m_quickShapeGeneration, false);
    }
}

QTransform KisToolFreehand::quickShapeDabPlacement(const QPainterPath &path)
{
    // The distance between the dabs grows and shrinks with the outline. Beyond
    // this scale the stroke would look too light or too dark.
    const qreal maxScale = 1.5;
    const auto placement = KisQuickShape::similarity(m_quickShapeDabPath, path);
    if (placement) {
        const qreal scale = std::hypot(placement->m11(), placement->m12());
        if (scale < maxScale && scale > 1 / maxScale) return *placement;
    }
    m_quickShapeDabPath = path;
    return QTransform();
}

void KisToolFreehand::startQuickShapeBrushRender()
{
    // One render at a time; a shape that changes meanwhile is drawn next.
    if (m_quickShapeBrushRunning) return;
    m_quickShapeBrushRunning = true;

    const auto *canvas2 = static_cast<KisCanvas2 *>(canvas());
    const QTransform imageToWidget = canvas2->coordinatesConverter()->imageToWidgetTransform();
    const qreal zoom = std::hypot(imageToWidget.m11(), imageToWidget.m12())
        * canvas2->canvasWidget()->devicePixelRatioF();
    // Halve the pixels like the canvas mipmaps when the view is zoomed out.
    int reduction = 1;
    while (reduction < 16 && zoom * reduction <= 0.5) {
        reduction *= 2;
    }

    QuickShapeBrushFrame frame;
    frame.path = m_quickShapePreview->path();
    frame.shapeTimeNs = m_quickShapeShapeTimeNs;
    const QTransform placement = quickShapeDabPlacement(frame.path);
    const QPainterPath dabPath = m_quickShapeDabPath;
    frame.generation = m_quickShapeGeneration;
    const KisStrokePathRendererSP renderer = m_quickShapeRenderer;
    const auto displayConfig = canvas2->displayColorConverter()->multiSurfaceDisplayConfig();
    m_quickShapeBrushWatcher.setFuture(QtConcurrent::run([=] () mutable {
        const qint64 startNs = quickShapeNowNs();
        const KisRenderedStrokePath rendered = renderer->render(dabPath, 0, placement);
        const qint64 renderedNs = quickShapeNowNs();

        // The parts outside the view are kept: an edit may bring them in.
        QVector<QRect> rects = rendered.rects;
        QRect total;
        for (const QRect &rect : rects) {
            total |= rect;
        }
        if (!total.isEmpty()) {
            const int maxTextureSize = 4096;
            while (qMax(total.width(), total.height()) / reduction > maxTextureSize) {
                reduction *= 2;
            }
            const auto down = [reduction] (int value) { return qFloor(qreal(value) / reduction) * reduction; };
            total = QRect(QPoint(down(total.left()), down(total.top())),
                          QPoint(down(total.right()) + reduction - 1, down(total.bottom()) + reduction - 1));
            QImage image(total.size(), QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            uchar *bits = image.bits();
            const qsizetype stride = image.bytesPerLine();
            QtConcurrent::blockingMap(rects, [&] (const QRect &rect) {
                KisDisplayColorTransform transform;
                transform.setInputColorSpace(rendered.device->colorSpace());
                transform.setDisplayConfiguration(displayConfig.uiProfile, displayConfig.canvasProfile,
                                                  displayConfig.intent, displayConfig.conversionFlags);
                const QImage part = transform.convertImageToDisplayColorSpace(rendered.device, rect)
                                        .convertToFormat(QImage::Format_ARGB32_Premultiplied);
                const QPoint offset = rect.topLeft() - total.topLeft();
                for (int y = 0; y < part.height(); ++y) {
                    memcpy(bits + (offset.y() + y) * stride + offset.x() * 4,
                           part.constScanLine(y), size_t(part.width()) * 4);
                }
            });
            for (int step = 1; step < reduction; step *= 2) {
                image = image.scaled(image.size() / 2, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            }
            frame.pixels = image;
            frame.imageRect = total;
        }
        // x/y = the size of the pixels in the image, extra = microseconds
        KisLatencyProbe::mark("quick_shape_brush_render", total.width(), total.height(),
                              (renderedNs - startNs) / 1000);
        KisLatencyProbe::mark("quick_shape_brush_frame", total.width(), total.height(),
                              (quickShapeNowNs() - startNs) / 1000);
        return frame;
    }));
}

void KisToolFreehand::finishQuickShapeBrushRender()
{
    m_quickShapeBrushRunning = false;
    if (!m_quickShapeActive || !m_quickShapeRenderer) return;
    const QuickShapeBrushFrame frame = m_quickShapeBrushWatcher.result();
    const auto transform = KisQuickShape::similarity(frame.path, m_quickShapePreview->path());
    if (frame.generation != m_quickShapeGeneration || !transform) {
        // The outline may have returned to the one that is already shown.
        const auto shown = KisQuickShape::similarity(m_quickShapeBrushPath, m_quickShapePreview->path());
        if (!shown || (m_quickShapeRedraw && !shown->isIdentity())) startQuickShapeBrushRender();
        return;
    }
    if (!m_quickShapePreview->showsBrushPixels()) {
        m_quickShapeUnpaintedTimeNs = m_quickShapeShapeTimeNs;
    }
    m_quickShapeBrushPath = frame.path;
    m_quickShapeShownScale = std::hypot(transform->m11(), transform->m12());
    updateQuickShapeCanvas(m_quickShapePreview->setBrushPixels(frame.pixels, frame.imageRect, *transform));
    dropQuickShapeSourceStroke();
    // x = scale from the drawn to the edited outline, extra = age of the drawn
    // outline in microseconds
    KisLatencyProbe::mark("quick_shape_brush_swap", m_quickShapeShownScale, 0,
                          (quickShapeNowNs() - frame.shapeTimeNs) / 1000);
    if (m_quickShapeReplacedCommand) {
        finishQuickShapeSwitch(m_quickShapeGeneration, false);
        return;
    }
    if (m_quickShapeRedraw && !transform->isIdentity()) startQuickShapeBrushRender();
}

void KisToolFreehand::retireQuickShapePreview(quint64 generation)
{
    if (generation != m_quickShapeGeneration || m_quickShapeActive) return;
    if (!image()->isIdle()) {
        QTimer::singleShot(16, this, [this, generation] { retireQuickShapePreview(generation); });
        return;
    }
    updateQuickShapeCanvas(m_quickShapePreview->clear());
}

void KisToolFreehand::commitQuickShape()
{
    const QPainterPath path = m_quickShapePreview->path();
    leaveQuickShape();
    m_quickShapeHoldTimer.stop();
    m_quickShapeSwitching = false;
    m_quickShapeReplacedCommand = nullptr;

    KisQuickShape otherForm = m_quickShapeTracker->shape();
    otherForm.setRegular(!otherForm.isRegular());
    const auto difference = KisQuickShape::similarity(path, otherForm.path());
    if (!KisQuickShapeTouchSource::fingersReachShape() && !path.isEmpty()
        && !(difference && difference->isIdentity())) {
        m_quickShapeSwitch = QuickShapeSwitch {m_quickShapeTracker->shape(), m_quickShapePaintInformation,
                                              m_quickShapeResources, m_quickShapeRenderer,
                                              m_quickShapeRandomSeed, lastUndoCommand(), nullptr};
        const quint64 generation = m_quickShapeGeneration;
        QTimer::singleShot(16, this, [this, generation] { offerQuickShapeSwitch(generation); });
    }

    if (!path.isEmpty()) {
        KisFigurePaintingStroke stroke(kundo2_i18n("Draw Shape"), *m_quickShapeResources, m_quickShapeRandomSeed);
        if (m_quickShapeRenderer) {
            // The document takes the pixels that the preview shows, or with
            // redrawing the pixels of the final outline. The canvas then
            // replaces the preview area by area, so that no area shows
            // both of them.
            const KisStrokePathRendererSP renderer = m_quickShapeRenderer;
            const auto released = std::make_shared<std::atomic_bool>(false);
            m_quickShapeReleased = released;
            m_quickShapeUploadConnection =
                connect(static_cast<KisCanvas2 *>(canvas()), &KisCanvas2::sigProjectionRectsUploaded,
                        this, [this, released] (const QVector<QRect> &imageRects) {
                            if (!*released || released != m_quickShapeReleased) return;
                            for (const QRect &rect : imageRects) {
                                updateQuickShapeCanvas(m_quickShapePreview->eraseBrushPixels(rect));
                            }
                        });
            const auto shown = m_quickShapeRedraw
                ? std::nullopt : KisQuickShape::similarity(m_quickShapeBrushPath, path);
            const QTransform transform = shown.value_or(QTransform());
            QPainterPath drawn = m_quickShapeBrushPath;
            QTransform placement;
            if (!shown) {
                placement = quickShapeDabPlacement(path);
                drawn = m_quickShapeDabPath;
            }
            stroke.paintRenderedPath([renderer, released, drawn, placement, transform] (int levelOfDetail) {
                const KisRenderedStrokePath rendered =
                    renderer->render(drawn, levelOfDetail, placement).transformed(transform, levelOfDetail);
                *released = true;
                return rendered;
            });
        } else {
            stroke.paintStrokePath(path, m_quickShapePaintInformation);
        }
    }

    m_quickShapeTracker->reset();
    m_quickShapeResources.clear();
    if (m_quickShapeRenderer) {
        m_quickShapeRenderer.reset();
        // The last canvas upload may follow the end of the stroke by a frame.
        const quint64 generation = m_quickShapeGeneration;
        QTimer::singleShot(kQuickShapeRetireDelayMs, this, [this, generation] {
            retireQuickShapePreview(generation);
        });
    } else {
        retireQuickShapePreview(m_quickShapeGeneration);
    }
}

void KisToolFreehand::abortQuickShape()
{
    leaveQuickShape();
    updateQuickShapePreview();
    resetQuickShapeTracking();
}

KUndo2Stack *KisToolFreehand::quickShapeUndoStack() const
{
    const auto view = static_cast<KisCanvas2 *>(canvas())->imageView();
    return view && view->document() ? view->document()->undoStack() : nullptr;
}

const KUndo2Command *KisToolFreehand::lastUndoCommand() const
{
    const KUndo2Stack *stack = quickShapeUndoStack();
    return stack && stack->index() > 0 ? stack->command(stack->index() - 1) : nullptr;
}

void KisToolFreehand::offerQuickShapeSwitch(quint64 generation)
{
    if (!m_quickShapeSwitch || generation != m_quickShapeGeneration || m_quickShapeActive) return;
    if (!image()->isIdle()) {
        QTimer::singleShot(16, this, [this, generation] { offerQuickShapeSwitch(generation); });
        return;
    }
    m_quickShapeSwitch->command = lastUndoCommand();
    if (!m_quickShapeSwitch->command || m_quickShapeSwitch->command == m_quickShapeSwitch->before) {
        dropQuickShapeSwitch();
        return;
    }
    // Any other change of the document ends the offer.
    m_quickShapeUndoConnection = connect(quickShapeUndoStack(), &KUndo2QStack::indexChanged,
                                         this, [this] { dropQuickShapeSwitch(); });

    auto *canvas2 = static_cast<KisCanvas2 *>(canvas());
    if (!m_quickShapeSwitchButton) {
        m_quickShapeSwitchButton = std::make_unique<KisQuickShapeSwitchButton>(canvas2->canvasWidget());
        connect(m_quickShapeSwitchButton.get(), &KisQuickShapeSwitchButton::clicked,
                this, &KisToolFreehand::switchQuickShape);
    }
    QString text = i18nc("button that returns a snapped shape to the drawn form", "As Drawn");
    if (!m_quickShapeSwitch->shape.isRegular()) {
        switch (m_quickShapeSwitch->shape.type()) {
        case KisQuickShape::Ellipse:
            text = i18nc("button that turns an ellipse into a circle", "Circle");
            break;
        case KisQuickShape::Triangle:
            text = i18nc("button that evens out a triangle", "Equilateral Triangle");
            break;
        case KisQuickShape::Quadrilateral:
            text = i18nc("button that evens out a quadrilateral", "Square");
            break;
        case KisQuickShape::Polygon:
            text = i18nc("button that evens out a polygon", "Regular Polygon");
            break;
        default:
            text = i18nc("button that aligns a line or an arc with angle steps", "Snap Angle");
            break;
        }
    }
    const QRectF shapeRect = canvas2->coordinatesConverter()->imageToWidgetTransform()
                                 .mapRect(m_quickShapeSwitch->shape.path().boundingRect());
    m_quickShapeSwitchButton->offer(text, shapeRect.toAlignedRect());
}

void KisToolFreehand::dropQuickShapeSwitch()
{
    disconnect(m_quickShapeUndoConnection);
    m_quickShapeSwitch.reset();
    if (m_quickShapeSwitchButton) m_quickShapeSwitchButton->hide();
}

void KisToolFreehand::switchQuickShape()
{
    if (!m_quickShapeSwitch) return;
    const QuickShapeSwitch last = *m_quickShapeSwitch;
    dropQuickShapeSwitch();
    if (m_quickShapeActive || m_helper->isRunning() || !image()->isIdle()
        || lastUndoCommand() != last.command) {
        return;
    }

    resetQuickShapeTracking();
    m_quickShapeActive = true;
    m_quickShapeSwitching = true;
    m_quickShapeReplacedCommand = last.command;
    m_quickShapeSourceStrokeShown = true;
    m_quickShapePaintInformation = last.information;
    m_quickShapeResources = last.resources;
    m_quickShapeRenderer = last.renderer;
    m_quickShapeRandomSeed = last.randomSeed;
    m_quickShapeBrushPath = QPainterPath();
    m_quickShapeDabPath = QPainterPath();
    m_quickShapeRedraw = KisConfig(true).quickShapeBrushRedraw();
    m_quickShapeTracker->restore(last.shape);
    m_quickShapeTracker->setRegular(!last.shape.isRegular());
    updateQuickShapePreview();
    if (!m_quickShapeRenderer) {
        prepareQuickShapePreview();
    }
}

void KisToolFreehand::finishQuickShapeSwitch(quint64 generation, bool settled)
{
    if (generation != m_quickShapeGeneration || !m_quickShapeActive || !m_quickShapeReplacedCommand) return;
    if (!m_quickShapeSwitching) {
        // The history changed before the other form was ready.
        resetQuickShapeTracking();
        return;
    }
    // The canvas shows the undone area before the new stroke starts to take
    // the preview away area by area.
    const bool idle = image()->isIdle();
    if (!idle || !settled) {
        QTimer::singleShot(idle ? 34 : 16, this, [this, generation, idle] {
            finishQuickShapeSwitch(generation, idle);
        });
        return;
    }
    commitQuickShape();
}

void KisToolFreehand::resetQuickShapeTracking()
{
    if (m_quickShapeSwitching) {
        if (m_quickShapeSourceStrokeShown) {
            // The document still has the first form; keep it.
            m_quickShapeSourceStrokeShown = false;
        } else {
            // The first form is undone, so the other one has to follow.
            commitQuickShape();
            dropQuickShapeSwitch();
        }
    }
    m_quickShapeSwitching = false;
    m_quickShapeReplacedCommand = nullptr;
    leaveQuickShape();
    m_quickShapeHoldTimer.stop();
    ++m_quickShapeGeneration;
    updateQuickShapeCanvas(m_quickShapePreview->clear());
    disconnect(m_quickShapeUploadConnection);
    m_quickShapeReleased.reset();
    m_quickShapeRenderer.reset();
    m_quickShapeTracker->reset();
    m_quickShapeResources.clear();
    m_quickShapePaintInformation = KisPaintInformation();
}

qreal KisToolFreehand::canvasZoom() const
{
    KoCanvasResourceProvider *provider = canvas()->resourceManager();
    if (!provider) {
        return 1.0;
    }

    const qreal zoom = provider->resource(KoCanvasResource::EffectiveZoom).toReal();
    return zoom > 0.01 ? zoom : 1.0;
}

void KisToolFreehand::explicitUpdateOutline()
{
    requestUpdateOutline(m_outlineDocPoint, 0);
}

KisOptimizedBrushOutline KisToolFreehand::getOutlinePath(const QPointF &documentPos,
                                             const KoPointerEvent *event,
                                             KisPaintOpSettings::OutlineMode outlineMode)
{
    if (currentPaintOpPreset())
        return m_helper->paintOpOutline(convertToPixelCoord(documentPos),
                                        event,
                                        currentPaintOpPreset()->settings(),
                                        outlineMode);
    else
        return KisOptimizedBrushOutline();
}
