/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "KisStrokePathRenderer.h"

#include <QThread>
#include <QThreadPool>
#include <QtConcurrent>
#include <condition_variable>
#include <deque>

#include <KisRunnableStrokeJobData.h>
#include <KisRunnableStrokeJobsInterface.h>
#include <KoColorSpace.h>
#include <KoCompositeOpIds.h>
#include <KoMixColorsOp.h>
#include <brushengine/kis_paintop.h>
#include <brushengine/kis_paintop_preset.h>
#include <brushengine/kis_paintop_settings.h>
#include <brushengine/kis_stroke_random_source.h>
#include <kis_default_bounds.h>
#include <kis_distance_information.h>
#include <kis_lod_transform.h>
#include <kis_node.h>
#include <kis_image.h>
#include <kis_paint_device.h>
#include <kis_paint_layer.h>
#include <kis_painter.h>
#include <kis_paintop_utils.h>
#include <kis_random_source.h>
#include <strokes/KisFreehandStrokeInfo.h>
#include <strokes/KisMaskedFreehandStrokePainter.h>
#include <strokes/KisMaskingBrushRenderer.h>

namespace {

/**
 * Runs brush jobs in the order of a stroke queue: concurrent jobs side by
 * side, every other job alone. Jobs may add further jobs while they run.
 */
class PooledJobsExecutor : public KisRunnableStrokeJobsInterface
{
public:
    ~PooledJobsExecutor() override { waitForDone(); }

    void addRunnableJobs(const QVector<KisRunnableStrokeJobDataBase *> &list) override
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (KisRunnableStrokeJobDataBase *job : list) {
            m_queue.emplace_back(job);
        }
        startJobs();
    }

    void waitForDone()
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_done.wait(lock, [this] { return m_queue.empty() && m_running == 0; });
    }

private:
    static QThreadPool *pool()
    {
        static QThreadPool *instance = [] {
            QThreadPool *pool = new QThreadPool();
            // The screen follows the pen while the brush draws: leave cores for it.
            const int cores = QThread::idealThreadCount();
            pool->setMaxThreadCount(cores > 4 ? cores - 2 : qMax(1, cores - 1));
            return pool;
        }();
        return instance;
    }

    void startJobs()
    {
        while (!m_queue.empty() && !m_exclusiveRunning) {
            const bool concurrent =
                m_queue.front()->sequentiality() == KisStrokeJobData::CONCURRENT;
            if (!concurrent && m_running > 0) break;

            std::shared_ptr<KisRunnableStrokeJobDataBase> job(std::move(m_queue.front()));
            m_queue.pop_front();
            ++m_running;
            m_exclusiveRunning = !concurrent;
            pool()->start([this, job] () mutable {
                job->run();
                job.reset();
                std::lock_guard<std::mutex> lock(m_mutex);
                --m_running;
                m_exclusiveRunning = false;
                startJobs();
                if (m_queue.empty() && m_running == 0) m_done.notify_all();
            });
        }
    }

private:
    std::mutex m_mutex;
    std::condition_variable m_done;
    std::deque<std::unique_ptr<KisRunnableStrokeJobDataBase>> m_queue;
    int m_running {0};
    bool m_exclusiveRunning {false};
};

QTransform scaledToLevel(const QTransform &transform, int levelOfDetail)
{
    const qreal scale = KisLodTransform::lodToScale(levelOfDetail);
    return QTransform::fromScale(1 / scale, 1 / scale) * transform * QTransform::fromScale(scale, scale);
}

class ScaledBounds : public KisDefaultBounds
{
public:
    explicit ScaledBounds(int levelOfDetail) : m_levelOfDetail(levelOfDetail) {}
    int currentLevelOfDetail() const override { return m_levelOfDetail; }

private:
    const int m_levelOfDetail;
};

}

KisRenderedStrokePath KisRenderedStrokePath::transformed(const QTransform &transform, int levelOfDetail) const
{
    if (transform.isIdentity() || !device) return *this;

    const QTransform forward = scaledToLevel(transform, levelOfDetail);
    const QTransform backward = forward.inverted();

    QVector<QRect> areas;
    QRect total;
    for (const QRect &rect : rects) {
        areas << forward.mapRect(QRectF(rect)).toAlignedRect().adjusted(-1, -1, 1, 1);
        total |= areas.last();
    }

    KisRenderedStrokePath result;
    result.device = new KisPaintDevice(device->colorSpace());
    result.device->setDefaultBounds(device->defaultBounds());
    result.rects = KisPaintOpUtils::splitAndFilterDabRect(total, areas, 64);

    // Interpolate between four pixels like the preview on the screen. An
    // outline of half the size or less averages several such positions for
    // each pixel.
    const int samples = qMax(1, qFloor(std::hypot(backward.m11(), backward.m12()) + 1e-6));
    const int one = 1 << 12;
    const KoColorSpace *colorSpace = device->colorSpace();
    const int pixelSize = colorSpace->pixelSize();
    KisPaintDeviceSP sourceDevice = device;
    KisPaintDevice *source = sourceDevice.data();
    KisPaintDevice *target = result.device.data();
    QtConcurrent::blockingMap(result.rects, [=] (const QRect &rect) {
        const QRect area = backward.mapRect(QRectF(rect)).toAlignedRect().adjusted(-2, -2, 2, 2);
        QVector<quint8> from(area.width() * area.height() * pixelSize);
        QVector<quint8> to(rect.width() * rect.height() * pixelSize);
        source->readBytes(from.data(), area);

        QVector<const quint8 *> colors(samples * samples * 4);
        QVector<qint16> weights(samples * samples * 4);
        quint8 *pixel = to.data();
        for (int y = rect.top(); y <= rect.bottom(); ++y) {
            for (int x = rect.left(); x <= rect.right(); ++x, pixel += pixelSize) {
                int n = 0;
                for (int sy = 0; sy < samples; ++sy) {
                    for (int sx = 0; sx < samples; ++sx) {
                        const QPointF p = backward.map(QPointF(x + (sx + 0.5) / samples,
                                                               y + (sy + 0.5) / samples))
                            - QPointF(0.5, 0.5);
                        const int left = qFloor(p.x());
                        const int top = qFloor(p.y());
                        const int right = qRound((p.x() - left) * 64);
                        const int lower = qRound((p.y() - top) * 64);
                        const quint8 *corner = from.constData()
                            + ((top - area.top()) * area.width() + left - area.left()) * pixelSize;
                        const int line = area.width() * pixelSize;
                        colors[n] = corner;
                        weights[n++] = qint16((64 - right) * (64 - lower));
                        colors[n] = corner + pixelSize;
                        weights[n++] = qint16(right * (64 - lower));
                        colors[n] = corner + line;
                        weights[n++] = qint16((64 - right) * lower);
                        colors[n] = corner + line + pixelSize;
                        weights[n++] = qint16(right * lower);
                    }
                }
                colorSpace->mixColorsOp()->mixColors(colors.constData(), weights.constData(), n,
                                                     pixel, one * samples * samples);
            }
        }
        target->writeBytes(to.constData(), rect);
    });
    return result;
}

KisStrokePathRenderer::KisStrokePathRenderer(const KisResourcesSnapshot &resources,
                                             const KisPaintInformation &information, int randomSeed)
    : m_resources(resources)
    , m_information(information)
    , m_randomSeed(randomSeed)
{
}

KisStrokePathRenderer::~KisStrokePathRenderer() = default;

bool KisStrokePathRenderer::canRender(const KisResourcesSnapshot &resources)
{
    return dynamic_cast<KisPaintLayer *>(resources.currentNode().data())
        && resources.image() && !resources.image()->wrapAroundModeActive()
        && resources.currentPaintOpPreset()
        && resources.currentPaintOpPreset()->paintOp().id() == QLatin1String("paintbrush")
        && resources.compositeOpId() == COMPOSITE_OVER;
}

KisRenderedStrokePath KisStrokePathRenderer::render(const QPainterPath &path, int levelOfDetail,
                                                    const QTransform &placement)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_levelOfDetail != levelOfDetail || m_path != path || m_placement != placement) {
        m_result = paint(path, levelOfDetail, placement);
        m_placement = placement;
        m_path = path;
        m_levelOfDetail = levelOfDetail;
    }
    return m_result;
}

KisRenderedStrokePath KisStrokePathRenderer::paint(const QPainterPath &path, int levelOfDetail,
                                                   const QTransform &placement)
{
    KisPaintDeviceSP device =
        new KisPaintDevice(m_resources.currentNode()->paintDevice()->colorSpace());
    device->setDefaultBounds(new ScaledBounds(levelOfDetail));

    const bool indirect = m_resources.needsIndirectPainting();
    std::unique_ptr<KisMaskingBrushRenderer> masking;
    if (m_resources.needsMaskingBrushRendering()) {
        masking.reset(new KisMaskingBrushRenderer(device,
            m_resources.currentPaintOpPreset()->settings()->maskingBrushCompositeOp()));
    }

    // The painters own brush jobs that refer to the executor, and the running
    // jobs refer to the painters: wait before either of them goes away.
    PooledJobsExecutor executor;
    KisRenderedStrokePath result;
    result.device = device;
    {
        KisFreehandStrokeInfo strokeInfo;
        KisFreehandStrokeInfo maskInfo;
        strokeInfo.painter->begin(masking ? masking->strokeDevice() : device);
        strokeInfo.painter->setRunnableStrokeJobsInterface(&executor);
        m_resources.setupPainter(strokeInfo.painter);
        // Selection, channel locks and the stroke opacity apply once, when the
        // pixels enter the layer.
        strokeInfo.painter->setChannelFlags(QBitArray());
        if (indirect) {
            strokeInfo.painter->setCompositeOpId(m_resources.indirectPaintingCompositeOp());
            strokeInfo.painter->setOpacityToUnit();
        }
        if (masking) {
            maskInfo.painter->begin(masking->maskDevice());
            maskInfo.painter->setRunnableStrokeJobsInterface(&executor);
            m_resources.setupMaskingBrushPainter(maskInfo.painter);
        }
        const QTransform dabPlacement = scaledToLevel(placement, levelOfDetail);
        strokeInfo.painter->paintOp()->setDabPlacement(dabPlacement);
        if (masking) {
            maskInfo.painter->paintOp()->setDabPlacement(dabPlacement);
        }
        KisMaskedFreehandStrokePainter painter(&strokeInfo, masking ? &maskInfo : nullptr);

        KisStrokeRandomSource randomSources(m_randomSeed);
        randomSources.setLevelOfDetail(levelOfDetail);
        KisPaintInformation information(m_information);
        information.setRandomSource(randomSources.source());
        information.setPerStrokeRandomSource(randomSources.perStrokeSource());

        const KisLodTransform t(levelOfDetail);
        forEachStrokePathSegment(path, information,
            [&] (const KisPaintInformation &from, const KisPaintInformation &to) {
                painter.paintLine(t.map(from), t.map(to));
            },
            [&] (const KisPaintInformation &from, const QPointF &control1,
                 const QPointF &control2, const KisPaintInformation &to) {
                painter.paintBezierCurve(t.map(from), t.map(control1), t.map(control2), t.map(to));
            });

        executor.waitForDone();
        bool pending = true;
        while (pending) {
            QVector<KisRunnableStrokeJobData *> jobs;
            pending = painter.doAsynchronousUpdate(jobs).second;
            static_cast<KisRunnableStrokeJobsInterface &>(executor).addRunnableJobs(jobs);
            executor.waitForDone();
        }
        // The rects must not overlap: every pixel is masked, shown and copied
        // to the layer once.
        const QVector<QRect> dabRects = painter.takeDirtyRegion();
        QRect total;
        for (const QRect &rect : dabRects) {
            total |= rect;
        }
        result.rects = KisPaintOpUtils::splitAndFilterDabRect(total, dabRects, 64);
    }

    if (masking) {
        for (const QRect &rect : std::as_const(result.rects)) {
            masking->updateProjection(rect);
        }
    }
    return result;
}
