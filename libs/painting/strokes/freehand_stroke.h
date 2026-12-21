/*
 *  SPDX-FileCopyrightText: 2011 Dmitry Kazakov <dimula73@gmail.com>
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef __FREEHAND_STROKE_H
#define __FREEHAND_STROKE_H


#include <functional>
#include "KisStrokePathRenderer.h"
#include <QPen>
#include <functional>
#include "kritapainting_export.h"
#include "kis_types.h"
#include "kis_node.h"
#include "kis_painter_based_stroke_strategy.h"
#include <kis_distance_information.h>
#include <brushengine/kis_paint_information.h>
#include "kis_lod_transform.h"
#include "KoColor.h"



class KRITAPAINTING_EXPORT FreehandStrokeStrategy : public KisPainterBasedStrokeStrategy
{
public:
    enum Flag {
        None = 0x0,
        SupportsContinuedInterstrokeData = 0x1,
        SupportsTimedMergeId = 0x2,
        SupportsPrediction = 0x4
    };
    Q_DECLARE_FLAGS(Flags, Flag)

public:
    class KRITAPAINTING_EXPORT Data : public KisStrokeJobData {
    public:
        ~Data() override;
        enum DabType {
            POINT,
            LINE,
            CURVE,
            POLYLINE,
            POLYGON,
            RECT,
            ELLIPSE,
            PAINTER_PATH,
            QPAINTER_PATH,
            QPAINTER_PATH_FILL,
            PREDICTION,
            RENDERED_PATH
        };

        Data(int _strokeInfoId,
             const KisPaintInformation &_pi)
            : KisStrokeJobData(KisStrokeJobData::UNIQUELY_CONCURRENT),
              strokeInfoId(_strokeInfoId),
              type(POINT), pi1(_pi)
        {}

        Data(int _strokeInfoId,
             const KisPaintInformation &_pi1,
             const KisPaintInformation &_pi2)
            : KisStrokeJobData(KisStrokeJobData::UNIQUELY_CONCURRENT),
              strokeInfoId(_strokeInfoId),
              type(LINE), pi1(_pi1), pi2(_pi2)
        {}

        Data(int _strokeInfoId,
             const KisPaintInformation &_pi1,
             const QPointF &_control1,
             const QPointF &_control2,
             const KisPaintInformation &_pi2)
            : KisStrokeJobData(KisStrokeJobData::UNIQUELY_CONCURRENT),
              strokeInfoId(_strokeInfoId),
              type(CURVE), pi1(_pi1), pi2(_pi2),
              control1(_control1), control2(_control2)
        {}

        Data(int _strokeInfoId,
             DabType _type,
             const vQPointF &_points)
            : KisStrokeJobData(KisStrokeJobData::UNIQUELY_CONCURRENT),
              strokeInfoId(_strokeInfoId),
            type(_type), points(_points)
        {}

        Data(int _strokeInfoId,
             DabType _type,
             const QRectF &_rect)
            : KisStrokeJobData(KisStrokeJobData::UNIQUELY_CONCURRENT),
              strokeInfoId(_strokeInfoId),
            type(_type), rect(_rect)
        {}

        Data(int _strokeInfoId,
             DabType _type,
             const QPainterPath &_path)
            : KisStrokeJobData(KisStrokeJobData::UNIQUELY_CONCURRENT),
              strokeInfoId(_strokeInfoId),
            type(_type), path(_path)
        {}

        Data(int _strokeInfoId,
             DabType _type,
             const QPainterPath &_path,
             const QPen &_pen, const KoColor &_customColor)
            : KisStrokeJobData(KisStrokeJobData::UNIQUELY_CONCURRENT),
              strokeInfoId(_strokeInfoId),
            type(_type), path(_path),
            pen(_pen), customColor(_customColor)
        {}

        /// points are the predicted positions, dtMs their times after the
        /// latest real point and pressures their pressure. An empty pressures
        /// keeps the pressure of the latest real point for every point.
        Data(int _strokeInfoId,
             const QVector<QPointF> &_points,
             const QVector<qreal> &_dtMs,
             const QVector<qreal> &_pressures = QVector<qreal>())
            : KisStrokeJobData(KisStrokeJobData::UNIQUELY_CONCURRENT),
              strokeInfoId(_strokeInfoId),
              type(PREDICTION), points(_points), dtMs(_dtMs), pressures(_pressures)
        {}

        /// Copies pixels that renderPath returns for the level of detail of the
        /// stroke. The painters of the stroke draw nothing.
        explicit Data(std::function<KisRenderedStrokePath(int)> _renderPath)
            : KisStrokeJobData(KisStrokeJobData::UNIQUELY_CONCURRENT),
              strokeInfoId(0),
              type(RENDERED_PATH), renderPath(std::move(_renderPath))
        {}

        KisStrokeJobData* createLodClone(int levelOfDetail) override {
            return new Data(*this, levelOfDetail);
        }

    private:
        Data(const Data &rhs, int levelOfDetail)
            : KisStrokeJobData(rhs),
              strokeInfoId(rhs.strokeInfoId),
              type(rhs.type)
        {
            KisLodTransform t(levelOfDetail);

            switch(type) {
            case Data::POINT:
                pi1 = t.map(rhs.pi1);
                break;
            case Data::LINE:
                pi1 = t.map(rhs.pi1);
                pi2 = t.map(rhs.pi2);
                break;
            case Data::CURVE:
                pi1 = t.map(rhs.pi1);
                pi2 = t.map(rhs.pi2);
                control1 = t.map(rhs.control1);
                control2 = t.map(rhs.control2);
                break;
            case Data::POLYLINE:
                points = t.map(rhs.points);
                break;
            case Data::POLYGON:
                points = t.map(rhs.points);
                break;
            case Data::RECT:
                rect = t.map(rhs.rect);
                break;
            case Data::ELLIPSE:
                rect = t.map(rhs.rect);
                break;
            case Data::PAINTER_PATH:
                path = t.map(rhs.path);
                break;
            case Data::QPAINTER_PATH:
                path = t.map(rhs.path);
                pen = rhs.pen;
                break;
            case Data::QPAINTER_PATH_FILL:
                path = t.map(rhs.path);
                pen = rhs.pen;
                customColor = rhs.customColor;
                break;
            case Data::PREDICTION:
                points = t.map(rhs.points);
                dtMs = rhs.dtMs;
                pressures = rhs.pressures;
                break;
            case Data::RENDERED_PATH:
                renderPath = rhs.renderPath;
                renderLevelOfDetail = levelOfDetail;
                break;
            };
        }
    public:
        int strokeInfoId;

        DabType type;
        KisPaintInformation pi1;
        KisPaintInformation pi2;
        QPointF control1;
        QPointF control2;

        vQPointF points;
        QVector<qreal> dtMs;
        QVector<qreal> pressures;
        QRectF rect;
        QPainterPath path;
        QPen pen;
        KoColor customColor;
        std::function<KisRenderedStrokePath(int)> renderPath;
        int renderLevelOfDetail {0};
    };

public:
    FreehandStrokeStrategy(KisResourcesSnapshotSP resources,
                           KisFreehandStrokeInfo *strokeInfo,
                           const KUndo2MagicString &name,
                           Flags flags = None);

    FreehandStrokeStrategy(KisResourcesSnapshotSP resources,
                           KisFreehandStrokeInfo *strokeInfo,
                           const KUndo2MagicString &name,
                           Flags flags,
                           int dabRandomSeed);

    FreehandStrokeStrategy(KisResourcesSnapshotSP resources,
                           QVector<KisFreehandStrokeInfo*> strokeInfos,
                           const KUndo2MagicString &name,
                           Flags flags = None);

    ~FreehandStrokeStrategy() override;

    void initStrokeCallback() override;
    void finishStrokeCallback() override;
    void cancelStrokeCallback() override;

    /**
     * Reports whether paintersInitialized() created the prediction renderer;
     * tests read it to observe the state during a stroke.
     */
    bool hasPredictionRenderer() const;

    /**
     * Test hook: registers a reader called with the target projection after
     * the prediction of an update has been merged into it. The reader also
     * receives the last confirmed point and the first predicted point, so
     * tests can check the seam between the confirmed line and the prediction.
     */
    void setPredictionProjectionReaderForTest(
        std::function<void(KisPaintDeviceSP, const QPointF &, const QPointF &)> reader);

    void doStrokeCallback(KisStrokeJobData *data) override;

    KisStrokeStrategy* createLodClone(int levelOfDetail) override;

    void notifyUserStartedStroke() override;
    void notifyUserEndedStroke() override;

protected:
    FreehandStrokeStrategy(const FreehandStrokeStrategy &rhs, int levelOfDetail);

    void paintersInitialized() override;

private:
    void init(FreehandStrokeStrategy::Flags flags);

    void tryDoUpdate(bool forceEnd = false, bool framePull = false);
    void tryDoUpdateOnNewData();
    void copyRenderedPath(const KisRenderedStrokePath &rendered);
    void issueSetDirtySignals();
    void clearLayerPrediction();

private:
    struct Private;
    const QScopedPointer<Private> m_d;
};

Q_DECLARE_OPERATORS_FOR_FLAGS(FreehandStrokeStrategy::Flags)

#endif /* __FREEHAND_STROKE_H */
