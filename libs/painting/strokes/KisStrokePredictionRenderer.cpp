/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisStrokePredictionRenderer.h"

#include <QBitArray>

#include <chrono>

#include <KisLatencyProbe.h>

#include "kis_distance_information.h"
#include "kis_paint_device.h"
#include "kis_paint_information.h"
#include "kis_painter.h"
#include "kis_paintop.h"
#include "KisRenderedDab.h"
#include "kis_paintop_preset.h"
#include "kis_paintop_settings.h"
#include "KisRunnableStrokeJobData.h"
#include "KisStrokePredictionRenderBudget.h"
#include "kis_resources_snapshot.h"
#include "kis_stroke_random_source.h"

namespace {
// The pixel brush writes its dabs only in the jobs of doAsynchronousUpdate.
void flushDabs(KisPaintOp *paintOp)
{
    if (!paintOp) return;

    int flushCount = 0;

    while (true) {
        QVector<KisRunnableStrokeJobData*> jobs;
        const bool needsMoreUpdates = paintOp->doAsynchronousUpdate(jobs).second;

        for (KisRunnableStrokeJobData *job : jobs) {
            job->run();
            delete job;
        }

        if (jobs.isEmpty() && !needsMoreUpdates) {
            break;
        }

        if (++flushCount >= KisStrokePredictionRenderer::kMaximumPredictionFlushCount) {
            KisLatencyProbe::mark("prediction_render_flush_limit", 0, 0,
                                      KisStrokePredictionRenderer::kMaximumPredictionFlushCount);
            break;
        }
    }
}
}

struct Q_DECL_HIDDEN KisStrokePredictionRenderer::Private
{
    Private(KisResourcesSnapshotSP _resources,
            KisPaintDeviceSP _source,
            KisSelectionSP _selection,
            bool _indirectPainting,
            const QString &_indirectPaintingCompositeOp)
        : resources(_resources),
          source(_source),
          selection(_selection),
          indirectPainting(_indirectPainting),
          indirectPaintingCompositeOp(_indirectPaintingCompositeOp)
    {
    }

    KisResourcesSnapshotSP resources;
    KisPaintDeviceSP source;
    KisSelectionSP selection;
    const bool indirectPainting;
    const QString indirectPaintingCompositeOp;

    KisPaintDeviceSP devices[2];
    QScopedPointer<KisPainter> painters[2];
    int nextIndex = 0;
};

KisStrokePredictionRenderer::KisStrokePredictionRenderer(KisResourcesSnapshotSP resources,
                                                         KisPaintDeviceSP source,
                                                         KisSelectionSP selection,
                                                         bool indirectPainting,
                                                         const QString &indirectPaintingCompositeOp)
    : m_d(new Private(resources, source, selection, indirectPainting, indirectPaintingCompositeOp))
{
    for (int i = 0; i < 2; i++) {
        KisPaintDeviceSP device = new KisPaintDevice(source->colorSpace());
        device->setDefaultBounds(source->defaultBounds());

        KisPainter *painter = new KisPainter();
        painter->begin(device, !indirectPainting ? selection : nullptr);
        resources->setupPainter(painter);

        if (indirectPainting) {
            painter->setCompositeOpId(indirectPaintingCompositeOp);
            painter->setOpacityToUnit();
            painter->setChannelFlags(QBitArray());
        }

        // The painter keeps its own KisFakeRunnableStrokeJobsExecutor, but the
        // pixel brush dabs are written only when the jobs returned by
        // doAsynchronousUpdate are run, so render() runs those jobs before it
        // returns.
        m_d->devices[i] = device;
        m_d->painters[i].reset(painter);
    }
}

KisStrokePredictionRenderer::~KisStrokePredictionRenderer()
{
    for (int i = 0; i < 2; i++) {
        if (m_d->painters[i]) {
            m_d->painters[i]->end();
        }
    }
}

KisStrokePredictionRenderer::Result
KisStrokePredictionRenderer::render(const KisPaintInformation &lastReal,
                                    const KisDistanceInformation &distance,
                                    const KisStrokeRandomSource &random,
                                    const QVector<QPointF> &points,
                                    const QVector<qreal> &dtMs,
                                    const QVector<qreal> &pressures,
                                    KisPaintOp *realPaintOp,
                                    qint64 deadlineNs)
{
    if (points.isEmpty()) {
        return Result();
    }

    const qreal paintOpSize = m_d->resources->currentPaintOpPreset()->settings()->paintOpSize();
    const qreal margin = paintOpSize + 4.0;

    auto renderedBounds = [&] (const QList<KisRenderedDab> &dabs) {
        qreal minX = lastReal.pos().x();
        qreal maxX = minX;
        qreal minY = lastReal.pos().y();
        qreal maxY = minY;

        for (const QPointF &point : points) {
            minX = qMin(minX, point.x());
            maxX = qMax(maxX, point.x());
            minY = qMin(minY, point.y());
            maxY = qMax(maxY, point.y());
        }

        QRectF bounds(QPointF(minX, minY), QPointF(maxX, maxY));

        for (const KisRenderedDab &dab : dabs) {
            bounds |= QRectF(dab.realBounds());
        }

        return bounds.adjusted(-margin, -margin, margin, margin).toAlignedRect();
    };

    KisLatencyProbe::mark("prediction_render_begin", points.last().x(), points.last().y(), points.size());

    const int index = m_d->nextIndex;
    m_d->nextIndex = (m_d->nextIndex + 1) % 2;

    KisPaintDeviceSP device = m_d->devices[index];
    KisPainter *painter = m_d->painters[index].data();
    KisPaintDeviceSP source = m_d->source;

    int seqBefore = -1;
    QList<KisRenderedDab> pendingDabs;
    if (realPaintOp) {
        pendingDabs = realPaintOp->renderPendingDabsForPreview(&seqBefore);
    }

    QRect rect = renderedBounds(pendingDabs);

    int dabCount = 0;
    int redrawCount = 0;

    // A limited render splits every predicted segment, writes the dabs piece
    // by piece and stops at the deadline. The first piece is always painted.
    // A redraw paints as many pieces as the first pass.
    const bool limited = deadlineNs > 0;
    const int stepsPerSegment = !limited ? 1 :
        qMax(1, (KisStrokePredictionRenderBudget::limitedSteps + int(points.size()) - 1) / int(points.size()));
    int maxSteps = stepsPerSegment * points.size();

    while (true) {
        KisPainter::copyAreaOptimized(rect.topLeft(), source, device, rect);

        if (realPaintOp) {
            int seqAfter = -1;
            QList<KisRenderedDab> afterDabs = realPaintOp->renderPendingDabsForPreview(&seqAfter);

            if (seqAfter != seqBefore) {
                pendingDabs = afterDabs;
                rect = renderedBounds(pendingDabs);
                KisPainter::copyAreaOptimized(rect.topLeft(), source, device, rect);

                int seqRedrawn = -1;
                realPaintOp->renderPendingDabsForPreview(&seqRedrawn);

                if (seqRedrawn != seqAfter) {
                    KisLatencyProbe::mark("prediction_pending_race", 0, 0, 1);
                }

                seqBefore = seqAfter;
            }
        }

        if (realPaintOp && !pendingDabs.isEmpty()) {
            painter->bltFixed(rect, pendingDabs);
        }

        KisDistanceInformation distanceCopy(distance);
        KisRandomSourceSP rnd(new KisRandomSource(*random.source()));
        KisPerStrokeRandomSourceSP strokeRnd(new KisPerStrokeRandomSource(*random.perStrokeSource()));

        const int startDabSeqNo = distanceCopy.currentDabSeqNo();

        KisPaintInformation previous = lastReal;
        // KisPaintInformation::mix inherits the random sources from the starting
        // information, so the start of the prediction needs the copies as well.
        previous.setRandomSource(rnd);
        previous.setPerStrokeRandomSource(strokeRnd);

        int paintedSteps = 0;

        for (int i = 0; i < points.size() && paintedSteps < maxSteps; i++) {
            const qreal dt = i < dtMs.size() ? dtMs[i] : 0.0;
            const qreal pressure = i < pressures.size() ? pressures[i] : lastReal.pressure();

            KisPaintInformation pi(points[i],
                                   pressure,
                                   lastReal.xTilt(),
                                   lastReal.yTilt(),
                                   lastReal.rotation(),
                                   lastReal.tangentialPressure(),
                                   lastReal.perspective(),
                                   lastReal.currentTime() + dt,
                                   lastReal.drawingSpeed());

            pi.setCanvasRotation(lastReal.canvasRotation());
            pi.setCanvasMirroredH(lastReal.canvasMirroredH());
            pi.setCanvasMirroredV(lastReal.canvasMirroredV());
            pi.setTiltDirectionOffset(lastReal.tiltDirectionOffset());
            pi.setRandomSource(rnd);
            pi.setPerStrokeRandomSource(strokeRnd);

            const KisPaintInformation segmentStart = previous;

            for (int step = 1; step <= stepsPerSegment && paintedSteps < maxSteps; step++) {
                const KisPaintInformation stepEnd = step == stepsPerSegment ? pi :
                    KisPaintInformation::mix(qreal(step) / stepsPerSegment, segmentStart, pi);

                painter->paintLine(previous, stepEnd, &distanceCopy);
                previous = stepEnd;
                paintedSteps++;

                if (limited) {
                    flushDabs(painter->paintOp());

                    const qint64 nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                        std::chrono::steady_clock::now().time_since_epoch()).count();
                    if (redrawCount == 0 && nowNs >= deadlineNs && paintedSteps < maxSteps) {
                        maxSteps = paintedSteps;
                        KisLatencyProbe::mark("prediction_render_shortened",
                                              previous.pos().x(), previous.pos().y(),
                                              paintedSteps);
                    }
                }
            }
        }

        // How far the painted prediction reaches after the last real point, the
        // whole prediction, and the input time of that real point.
        KisLatencyProbe::mark("prediction_render_reach",
                              previous.currentTime() - lastReal.currentTime(),
                              dtMs.isEmpty() ? 0.0 : dtMs.last(),
                              lastReal.inputEventTimeNanos());

        dabCount = distanceCopy.currentDabSeqNo() - startDabSeqNo;

        flushDabs(painter->paintOp());

        const QVector<QRect> dirtyRects = painter->takeDirtyRegion();
        QRect dirtyBounds;
        for (const QRect &dirtyRect : dirtyRects) {
            dirtyBounds |= dirtyRect;
        }
        for (const KisRenderedDab &dab : pendingDabs) {
            dirtyBounds |= dab.realBounds();
        }

        if (dirtyBounds.isEmpty() || rect.contains(dirtyBounds)) {
            break;
        }

        if (redrawCount >= 1) {
            KisLatencyProbe::mark("prediction_render_clip", 0.0, 0.0, 1);
            break;
        }

        redrawCount++;
        rect |= dirtyBounds;
    }

    KisLatencyProbe::mark("prediction_pending_dabs", 0, 0, pendingDabs.size());
    KisLatencyProbe::mark("prediction_render_end", rect.width(), rect.height(), dabCount);

    Result result;
    result.device = device;
    result.rect = rect;
    result.dabCount = dabCount;
    return result;
}
