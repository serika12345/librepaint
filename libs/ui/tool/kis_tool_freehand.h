/*
 *  SPDX-FileCopyrightText: 2003-2008 Boudewijn Rempt <boud@valdyas.org>
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_TOOL_FREEHAND_H_
#define KIS_TOOL_FREEHAND_H_

#include <atomic>
#include <memory>
#include <QPainterPath>
#include <strokes/KisStrokePathRenderer.h>
#include <brushengine/kis_paint_information.h>
#include <brushengine/kis_paintop_settings.h>
#include <kis_distance_information.h>
#include <kis_resources_snapshot.h>
#include <kis_figure_painting_stroke.h>

#include <memory>
#include <tuple>
#include <QLineF>

#include <QTimer>
#include <QFutureWatcher>
#include <QImage>

#include "kis_types.h"
#include "kis_quick_shape.h"
#include "kis_tool_paint.h"
#include "kis_smoothing_options.h"
#include "kis_signal_compressor_with_param.h"
#include "KoPointerEvent.h"
#include <KisStrokePrediction.h>
#include <KisStrokePredictor.h>
#include <KisFingerHoldDetector.h>

#include "kritaui_export.h"

#include <memory>

class KoPointerEvent;
class KoCanvasBase;
class KUndo2MagicString;

class KisPaintingInformationBuilder;
class KisToolFreehandHelper;
class QTimer;
class KisQuickShapeTracker;
class KisQuickShapePreview;
class KisQuickShapeSwitchButton;
class KUndo2Command;
class KUndo2Stack;


class KRITAUI_EXPORT KisToolFreehand : public KisToolPaint
{

    Q_OBJECT

public:
    KisToolFreehand(KoCanvasBase * canvas, const QCursor & cursor, const KUndo2MagicString &transactionText,
                    bool useSavedSmoothing = true);
    ~KisToolFreehand() override;
    int flags() const override;
    void mouseMoveEvent(KoPointerEvent *event) override;

    bool touchDuringStroke(const KisTouchContact &contact) override;

    bool eventFilter(QObject *watched, QEvent *event) override;

public Q_SLOTS:
    void activate(const QSet<KoShape*> &shapes) override;
    void deactivate() override;

protected:
    bool trySampleByPaintOp(KoPointerEvent *event, AlternateAction action);

    bool primaryActionSupportsHiResEvents() const override;
    void beginPrimaryAction(KoPointerEvent *event) override;
    void continuePrimaryAction(KoPointerEvent *event) override;
    void endPrimaryAction(KoPointerEvent *event) override;

    void paint(QPainter &gc, const KoViewConverter &converter) override;

    void activateAlternateAction(AlternateAction action) override;
    void deactivateAlternateAction(AlternateAction action) override;

    void beginAlternateAction(KoPointerEvent *event, AlternateAction action) override;
    void continueAlternateAction(KoPointerEvent *event, AlternateAction action) override;
    void endAlternateAction(KoPointerEvent *event, AlternateAction action) override;

    bool wantsAutoScroll() const override;


    /// Whether the stroke is drawn where the pointer is, so that the display-only
    /// prediction line fits it. Tools that delay or reshape the stroke (Dyna,
    /// Lazy Brush) keep the default; the brush tool turns it on.
    virtual bool strokePredictionSupported() const { return false; }

    /// True when holding the pointer still may replace the stroke with a figure.
    virtual bool quickShapeSupported() const { return false; }

    virtual void initStroke(KoPointerEvent *event);
    virtual void doStroke(KoPointerEvent *event);
    virtual void endStroke();



    KisOptimizedBrushOutline getOutlinePath(const QPointF &documentPos,
                                            const KoPointerEvent *event,
                                            KisPaintOpSettings::OutlineMode outlineMode) override;


    KisPaintingInformationBuilder* paintingInformationBuilder() const;
    void resetHelper(KisToolFreehandHelper *helper);

    bool supportsPaintingAssistants() const override;

protected Q_SLOTS:

    void explicitUpdateOutline();
    void resetCursorStyle() override;
    void setAssistant(bool assistant);
    void setOnlyOneAssistantSnap(bool assistant);
    void setSnapEraser(bool assistant);
    void slotDoResizeBrush(qreal newSize);

private:
    friend class KisToolFreehandPaintingInformationBuilder;
    friend class KisStrokePredictionRenderContractTest;

    /**
     * Adjusts a coordinates according to a KisPaintingAssistant,
     * if available.
     */
    QPointF adjustPosition(const QPointF& point, const QPointF& strokeBegin);

    /**
     * Calculates a coefficient for KisPaintInformation
     * according to perspective grid values
     */
    qreal calculatePerspective(const QPointF &documentPoint);

    /**
     * Display-only prediction line (Issue #129). The prediction never reaches
     * the paint device, the history or the saved file.
     */
    bool evaluatePrediction();
    void startPrediction(KoPointerEvent *event);
    void updatePrediction(KoPointerEvent *event);
    void clearPrediction(int reason);
    /// Called when no pointer event arrived for the prediction's gap time: a
    /// pressed pointer that stops sends no events, so the last prediction would
    /// stay on the screen until the release.
    void expirePrediction();
    void abortQuickShape();
    /// Ends the editing state and stops receiving fingers for it.
    void leaveQuickShape();
    void quickShapeContact(const KisTouchContact &contact);
    /// The shape is regular while a finger or the Shift key is held.
    void updateQuickShapeRegular();
    void commitQuickShape();
    void resetQuickShapeTracking();
    void prepareQuickShapePreview();
    void finishQuickShapePreviewPreparation();
    void updateQuickShapeCanvas(const QRectF &dirty);
    void retireQuickShapePreview(quint64 generation);
    void updateQuickShapePreview();
    void startQuickShapeBrushRender();
    QTransform quickShapeDabPlacement(const QPainterPath &path);
    void finishQuickShapeBrushRender();
    void dropQuickShapeSourceStroke();
    KUndo2Stack *quickShapeUndoStack() const;
    const KUndo2Command *lastUndoCommand() const;
    /// Shows the button for the other form once the document has the shape.
    void offerQuickShapeSwitch(quint64 generation);
    void dropQuickShapeSwitch();
    /// Draws the other form of the last shape and replaces the shape with it.
    void switchQuickShape();
    void finishQuickShapeSwitch(quint64 generation, bool settled);
    qreal canvasZoom() const;

private Q_SLOTS:
    void updateMaskSyntheticEventsFromTouch();
    void slotQuickShapeHoldTimeout();

protected:
    friend class KisViewManager;
    friend class KisView;
    KisSmoothingOptionsSP smoothingOptions() const;
    bool m_assistant {false};
    double m_magnetism {1.0};
    bool m_only_one_assistant {true};
    bool m_eraser_snapping {false};

private:
    KisPaintingInformationBuilder *m_infoBuilder {nullptr};
    KisToolFreehandHelper *m_helper {nullptr};

    QPointF m_initialGestureDocPoint;
    QPointF m_lastDocumentPoint;
    qreal m_lastPaintOpSize {0.0};
    QPoint m_initialGestureGlobalPoint;

    bool m_paintopBasedSamplingInAction {false};
    KisSignalCompressorWithParam<qreal> m_brushResizeCompressor;

    std::unique_ptr<KisStrokePredictor> m_predictor;
    KisStrokePredictionSettings m_predictionSettings;
    qreal m_predictionMaxMovePx {0.0};
    // 20 ms from DECISIONS.md 2026-11-19 (line 192) and 2026-12-14
    // (line 345): Linux X11 arrival intervals reached 18.3 ms and Linux GNOME
    // Wayland kept the expiry; the cited rows do not name the machine.
    qreal m_predictionExpiryMs {20.0};
    bool m_predictionActive {false};
    bool m_predictionEnabledForStroke {false};
    bool m_predictionShown {false};
    QTimer *m_predictionExpiry {nullptr};

    std::optional<KoPointerEventWrapper> m_beginAlternateActionEvent;

    QTimer m_quickShapeHoldTimer;
    std::unique_ptr<KisQuickShapeTracker> m_quickShapeTracker;
    std::unique_ptr<KisQuickShapePreview> m_quickShapePreview;
    KisFingerHoldDetector m_quickShapeFinger;
    bool m_quickShapeFingerHeld {false};
    bool m_quickShapeShiftHeld {false};
    bool m_quickShapeTouchSourceActive {false};
    KisPaintInformation m_quickShapePaintInformation;
    KisResourcesSnapshotSP m_quickShapeResources;
    QFutureWatcher<std::tuple<QImage, QLineF, qreal>> m_quickShapeSampleWatcher;
    quint64 m_quickShapeGeneration {0};
    quint64 m_quickShapeSampleGeneration {0};
    int m_quickShapeRandomSeed {0};
    bool m_quickShapeSamplePending {false};
    bool m_quickShapeActive {false};

    struct QuickShapeBrushFrame {
        QImage pixels;
        QRect imageRect;
        QPainterPath path;
        qint64 shapeTimeNs {0};
        quint64 generation {0};
    };
    /// Draws the outline with the brush; null while the sample overlay is
    /// used, see KisConfig::quickShapeBrushPreview().
    KisStrokePathRendererSP m_quickShapeRenderer;
    QFutureWatcher<QuickShapeBrushFrame> m_quickShapeBrushWatcher;
    std::shared_ptr<std::atomic_bool> m_quickShapeReleased;
    QMetaObject::Connection m_quickShapeUploadConnection;
    qint64 m_quickShapeShapeTimeNs {0};
    qint64 m_quickShapeUnpaintedTimeNs {0};
    bool m_quickShapeBrushRunning {false};
    /// Outline of the brush pixels. Edits that only move, turn or scale it
    /// evenly transform these pixels; another outline is drawn again.
    QPainterPath m_quickShapeBrushPath;
    /// Draws every edited outline again behind the transformed pixels, so that
    /// the width and the grain return to the brush settings, see
    /// KisConfig::quickShapeBrushRedraw().
    bool m_quickShapeRedraw {false};
    /// Outline that decides about the dabs while redrawing. The dabs move with
    /// the edited outline, so that the grain does not jump at every drawing.
    QPainterPath m_quickShapeDabPath;
    /// Scale of the brush pixels on the screen, for the latency log.
    qreal m_quickShapeShownScale {1.0};
    bool m_quickShapeSourceStrokeShown {false};

    /// The last shape in the document, kept where a button switches its form.
    struct QuickShapeSwitch {
        KisQuickShape shape;
        KisPaintInformation information;
        KisResourcesSnapshotSP resources;
        KisStrokePathRendererSP renderer;
        int randomSeed {0};
        const KUndo2Command *before {nullptr};
        const KUndo2Command *command {nullptr};
    };
    std::optional<QuickShapeSwitch> m_quickShapeSwitch;
    std::unique_ptr<KisQuickShapeSwitchButton> m_quickShapeSwitchButton;
    QMetaObject::Connection m_quickShapeUndoConnection;
    /// The other form replaces the shape of this command.
    bool m_quickShapeSwitching {false};
    const KUndo2Command *m_quickShapeReplacedCommand {nullptr};
};



#endif // KIS_TOOL_FREEHAND_H_
