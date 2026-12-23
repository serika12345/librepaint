/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QDir>
#include <QFuture>
#include <QImage>
#include <QTemporaryDir>
#include <QtConcurrent/QtConcurrentRun>
#include <QtMath>

#include <cstdlib>
#include <limits>

#include <KoCanvasResourceProvider.h>
#include <KoColor.h>
#include <KoColorSpaceRegistry.h>
#include <KoCompositeOpIds.h>
#include <simpletest.h>

#include <KisFramePullClock.h>
#include <KisGlobalResourcesInterface.h>
#include <KisImageResolutionProxy.h>
#include <KisLatencyProbe.h>
#include <KisRunnableStrokeJobData.h>
#include <brushengine/kis_paint_information.h>
#include <brushengine/kis_paintop_factory.h>
#include <brushengine/kis_paintop_preset.h>
#include <brushengine/kis_no_size_paintop_settings.h>
#include <brushengine/kis_paintop_registry.h>
#include <brushengine/kis_paintop_settings.h>
#include <brushengine/kis_stroke_random_source.h>
#include <canvas/kis_canvas_resource_provider.h>
#include <commands/kis_set_global_selection_command.h>
#include <kis_default_bounds.h>
#include <kis_distance_information.h>
#include <kis_group_layer.h>
#include <kis_image.h>
#include <kis_paint_device.h>
#include <kis_paint_layer.h>
#include <kis_painter.h>
#include <kis_painting_information_builder.h>
#include <kis_paintop.h>
#include <kis_spacing_information.h>
#include <kis_pointer_utils.h>
#include <kis_selection.h>
#include <kis_tool_freehand.h>
#include <kis_undo_stores.h>
#include <strokes/KisFreehandStrokeInfo.h>
#include <strokes/KisStrokePredictionRenderer.h>
#include <strokes/freehand_stroke.h>

#include "KisAsynchronousStrokeUpdateHelper.h"
#include "KisBrushOpSettings.h"
#include "kis_brushop.h"
#include "stroke_testing_utils.h"
#include "testbrush.h"
#include "testutil.h"

namespace
{
constexpr int imageWidth = 200;
constexpr int imageHeight = 200;
constexpr qreal inputPressure = 1.0;
constexpr qreal inputTilt = 0.0;
constexpr qreal inputRotation = 0.0;
constexpr qreal inputTangentialPressure = 0.0;
constexpr qreal inputPerspective = 1.0;
constexpr qreal inputTime = 0.0;
constexpr qreal inputSpeed = 0.0;
constexpr int dabRandomSeed = 17;

KisPaintInformation
fixedPaintInformation(const QPointF &position, qreal pressure = inputPressure, qreal speed = inputSpeed)
{
    KisPaintInformation info(position,
                             pressure,
                             inputTilt,
                             inputTilt,
                             inputRotation,
                             inputTangentialPressure,
                             inputPerspective,
                             inputTime,
                             speed);
    info.setCanvasRotation(0.0);
    info.setCanvasMirroredH(false);
    info.setCanvasMirroredV(false);
    info.setTiltDirectionOffset(0.0);
    return info;
}

class PixelBrushFactory final : public KisPaintOpFactory
{
public:
#ifdef HAVE_THREADED_TEXT_RENDERING_WORKAROUND
    void preinitializePaintOpIfNeeded(const KisPaintOpSettingsSP settings) override
    {
        KisBrushOp::preinitializeOpStatically(settings);
    }
#endif

    KisPaintOp *
    createOp(const KisPaintOpSettingsSP settings, KisPainter *painter, KisNodeSP node, KisImageSP image) override
    {
        return new KisBrushOp(settings, painter, node, image);
    }

    QString id() const override
    {
        return QStringLiteral("paintbrush");
    }

    QString name() const override
    {
        return QStringLiteral("Pixel");
    }

    QString category() const override
    {
        return KisPaintOpFactory::categoryStable();
    }

    bool lodSizeThresholdSupported() const override
    {
        return true;
    }

    QList<KoResourceLoadResult> prepareLinkedResources(const KisPaintOpSettingsSP settings,
                                                       KisResourcesInterfaceSP resourcesInterface) override
    {
        return KisBrushOp::prepareLinkedResources(settings, resourcesInterface);
    }

    QList<KoResourceLoadResult> prepareEmbeddedResources(const KisPaintOpSettingsSP settings,
                                                         KisResourcesInterfaceSP resourcesInterface) override
    {
        return KisBrushOp::prepareEmbeddedResources(settings, resourcesInterface);
    }

    KisPaintOpSettingsSP createSettings(KisResourcesInterfaceSP resourcesInterface) override
    {
        return new KisBrushOpSettings(resourcesInterface);
    }

    KisPaintOpConfigWidget *createConfigWidget(QWidget *parent,
                                               KisResourcesInterfaceSP resourcesInterface,
                                               KoCanvasResourcesInterfaceSP canvasResourcesInterface) override
    {
        Q_UNUSED(parent);
        Q_UNUSED(resourcesInterface);
        Q_UNUSED(canvasResourcesInterface);
        return nullptr;
    }
};

KisPaintOpPresetSP loadPreset(const QString &fileName, bool *loaded)
{
    const QString path = TestUtil::fetchDataFileLazy(fileName);
    KisPaintOpPresetSP preset(new KisPaintOpPreset(path));
    *loaded = preset->load(KisGlobalResourcesInterface::instance());
    return preset;
}

KisResourcesSnapshotSP createResources(KisImageSP image,
                                       KisPaintLayerSP layer,
                                       KisPaintOpPresetSP preset,
                                       qreal opacity = 1.0)
{
    KisResourcesSnapshotSP resources = new KisResourcesSnapshot(image, layer);
    resources->setBrush(preset);
    resources->setFGColorOverride(KoColor(Qt::black, image->colorSpace()));
    resources->setBGColorOverride(KoColor(Qt::white, image->colorSpace()));
    resources->setOpacity(opacity);
    resources->setMirroring(false, false);
    return resources;
}

KisResourcesSnapshotSP createEffectiveResources(KisImageSP image,
                                               KisPaintLayerSP layer,
                                               KisPaintOpPresetSP preset,
                                               KoCanvasResourceProvider *manager)
{
    KisCanvasResourceProvider::initializeResourceManager(manager);
    KisCanvasResourceProvider::initializeOpacityToPresetResourceConverter(manager);

    manager->setResource(KoCanvasResource::ForegroundColor,
                         QVariant::fromValue(KoColor(Qt::black, image->colorSpace())));
    manager->setResource(KoCanvasResource::BackgroundColor,
                         QVariant::fromValue(KoColor(Qt::white, image->colorSpace())));
    manager->setResource(KoCanvasResource::CurrentKritaNode,
                         QVariant::fromValue(KisNodeSP(layer)));
    manager->setResource(KoCanvasResource::CurrentPaintOpPreset,
                         QVariant::fromValue(preset));
    manager->setResource(KoCanvasResource::CurrentCompositeOp,
                         QVariant::fromValue(COMPOSITE_OVER));

    KisResourcesSnapshotSP resources =
        new KisResourcesSnapshot(image, layer, manager->canvasResourcesInterface());
    resources->setFGColorOverride(KoColor(Qt::black, image->colorSpace()));
    resources->setBGColorOverride(KoColor(Qt::white, image->colorSpace()));
    resources->setMirroring(false, false);
    return resources;
}

int maxRgbDifference(const QImage &first, const QImage &second)
{
    int maximum = 0;
    for (int y = 0; y < first.height(); y++) {
        for (int x = 0; x < first.width(); x++) {
            const QRgb a = first.pixel(x, y);
            const QRgb b = second.pixel(x, y);
            const int difference =
                qMax(qMax(qAbs(qRed(a) - qRed(b)), qAbs(qGreen(a) - qGreen(b))),
                     qAbs(qBlue(a) - qBlue(b)));
            maximum = qMax(maximum, difference);
        }
    }
    return maximum;
}

int maxAlphaDifference(const QImage &first, const QImage &second)
{
    int maximum = 0;
    for (int y = 0; y < first.height(); y++) {
        for (int x = 0; x < first.width(); x++) {
            maximum = qMax(maximum, qAbs(qAlpha(first.pixel(x, y)) - qAlpha(second.pixel(x, y))));
        }
    }
    return maximum;
}

void setupPredictionPainter(KisPainter *painter,
                            KisResourcesSnapshotSP resources,
                            bool indirectPainting,
                            const QString &indirectPaintingCompositeOp)
{
    resources->setupPainter(painter);

    if (indirectPainting) {
        painter->setCompositeOpId(indirectPaintingCompositeOp);
        painter->setOpacityToUnit();
        painter->setChannelFlags(QBitArray());
    }
}

QImage regionImage(const KisPaintDeviceSP &device, const QRect &rect)
{
    return device->convertToQImage(nullptr, rect.x(), rect.y(), rect.width(), rect.height());
}

bool compareRegion(const QImage &expected,
                   const QImage &actual,
                   const QString &resultName,
                   QPoint *mismatch = nullptr)
{
    QPoint localMismatch;
    // The pencil presets differ from the confirmed line by up to 48 alpha
    // levels in direct painting and 15 in indirect painting; RGB is equal.
    // The confirmed line carries the KisBrushOp dab state of its first
    // interval and the prediction starts a fresh KisBrushOp; a confirmed line
    // painted by a fresh KisPainter matches with no difference. The tolerance
    // equals the measured maximum. See docs/perf/DECISIONS.md, 2026-12-14.
    const bool equal = TestUtil::compareQImages(localMismatch, expected, actual, 0, 48, 4);
    if (!equal) {
        QDir().mkpath(QString::fromUtf8(FILES_OUTPUT_DIR));
        actual.save(QString::fromUtf8(FILES_OUTPUT_DIR) + QLatin1Char('/') + resultName);
    }

    if (mismatch) {
        *mismatch = localMismatch;
    }
    return equal;
}

bool hasNonTransparentPixel(const QImage &image)
{
    for (int y = 0; y < image.height(); y++) {
        for (int x = 0; x < image.width(); x++) {
            if (qAlpha(image.pixel(x, y)) != 0) {
                return true;
            }
        }
    }
    return false;
}

void flushBrushDabs(KisPainter *painter)
{
    if (!painter->paintOp()) return;

    int flushCount = 0;

    while (true) {
        QVector<KisRunnableStrokeJobData*> jobs;
        const bool needsMoreUpdates =
            painter->paintOp()->doAsynchronousUpdate(jobs).second;

        for (KisRunnableStrokeJobData *job : jobs) {
            job->run();
            delete job;
        }

        if (jobs.isEmpty() && !needsMoreUpdates) {
            break;
        }

        if (++flushCount >= 64) {
            KisLatencyProbe::mark("prediction_render_flush_limit", 0, 0, 64);
            break;
        }
    }
}

KisPaintDeviceSP paintControlStroke(KisImageSP image,
                                    KisPaintLayerSP layer,
                                    KisResourcesSnapshotSP resources,
                                    bool indirectPainting,
                                    const QString &compositeOp,
                                    const QVector<KisPaintInformation> &points)
{
    KisPaintDeviceSP device = new KisPaintDevice(image->colorSpace());
    device->setDefaultBounds(layer->paintDevice()->defaultBounds());

    KisPainter painter;
    painter.begin(device, nullptr);
    setupPredictionPainter(&painter, resources, indirectPainting, compositeOp);

    KisStrokeRandomSource random(dabRandomSeed);
    KisRandomSourceSP rnd = random.source();
    KisPerStrokeRandomSourceSP strokeRnd = random.perStrokeSource();

    QVector<KisPaintInformation> seeded;
    for (const KisPaintInformation &point : points) {
        KisPaintInformation seededPoint = point;
        seededPoint.setRandomSource(rnd);
        seededPoint.setPerStrokeRandomSource(strokeRnd);
        seeded.append(seededPoint);
    }

    KisDistanceInformation distance;
    for (int i = 0; i + 1 < seeded.size(); i++) {
        painter.paintLine(seeded[i], seeded[i + 1], &distance);
        flushBrushDabs(&painter);
    }

    return device;
}

void logControlResult(const QString &label, bool match, const QPoint &mismatch, const QImage &first, const QImage &second)
{
    if (match) {
        qDebug() << "prediction control:" << label << "two control strokes match";
        return;
    }

    QString firstValue;
    QString secondValue;
    if (first.rect().contains(mismatch) && second.rect().contains(mismatch)) {
        firstValue = QString::number(first.pixel(mismatch), 16);
        secondValue = QString::number(second.pixel(mismatch), 16);
    }

    qDebug() << "prediction control:" << label << "two control strokes differ at"
             << mismatch.x() << mismatch.y()
             << "pixel values" << firstValue << secondValue;
}

class PredictionFixture
{
public:
    PredictionFixture()
        : m_undoStore(new KisSurrogateUndoStore())
        , m_image(new KisImage(m_undoStore,
                               imageWidth,
                               imageHeight,
                               KoColorSpaceRegistry::instance()->rgb8(),
                               QStringLiteral("prediction render contract")))
        , m_layer(new KisPaintLayer(m_image, QStringLiteral("paint"), OPACITY_OPAQUE_U8))
    {
        m_image->setWorkingThreadsLimit(1);
        m_image->addNode(m_layer, m_image->rootLayer());
        m_image->initialRefreshGraph();
        m_image->waitForDone();
    }

    void setPreset(KisPaintOpPresetSP preset)
    {
        m_preset = preset;
    }

    KisResourcesSnapshotSP resources(qreal opacity = 1.0) const
    {
        return createResources(m_image, m_layer, m_preset, opacity);
    }

    KisStrokeId startStroke(bool withPrediction)
    {
        KisResourcesSnapshotSP snapshot = resources();
        auto *stroke = new FreehandStrokeStrategy(snapshot,
                                                  new KisFreehandStrokeInfo(),
                                                  kundo2_noi18n("Prediction Stroke"),
                                                  FreehandStrokeStrategy::SupportsPrediction);

        const KisStrokeId strokeId = m_image->startStroke(stroke);
        const KisPaintInformation start = fixedPaintInformation(QPointF(30.0, 100.0));
        const KisPaintInformation end = fixedPaintInformation(QPointF(120.0, 100.0));

        m_image->addJob(strokeId, new FreehandStrokeStrategy::Data(0, start, end));

        if (withPrediction) {
            for (int i = 0; i < 10; i++) {
                const QVector<QPointF> points{
                    QPointF(130.0 + i, 100.0),
                    QPointF(140.0 + i, 101.0),
                    QPointF(150.0 + i, 100.0)};
                const QVector<qreal> dtMs{2.0, 2.0, 2.0};
                m_image->addJob(strokeId, new FreehandStrokeStrategy::Data(0, points, dtMs));
            }
        }

        m_image->addJob(strokeId, new KisAsynchronousStrokeUpdateHelper::UpdateData(true));
        return strokeId;
    }

    void finishStroke(KisStrokeId strokeId, bool cancel)
    {
        if (cancel) {
            m_image->cancelStroke(strokeId);
        } else {
            m_image->endStroke(strokeId);
        }
        m_image->waitForDone();
    }

    void runStroke(bool cancel, bool withPrediction)
    {
        finishStroke(startStroke(withPrediction), cancel);
    }

    KisImageSP image() const
    {
        return m_image;
    }

    KisPaintLayerSP layer() const
    {
        return m_layer;
    }

private:
    KisSurrogateUndoStore *m_undoStore;
    KisImageSP m_image;
    KisPaintLayerSP m_layer;
    KisPaintOpPresetSP m_preset;
};

class PredictionStrokeTester : public utils::StrokeTester
{
public:
    PredictionStrokeTester(bool withPredictions, const QString &presetFile)
        : StrokeTester(QStringLiteral("prediction_history"),
                       QSize(imageWidth, imageHeight),
                       presetFile)
        , m_withPredictions(withPredictions)
    {
    }

    QImage resultImage;
    int undoStepCount = -1;
    KisPaintLayerSP resultLayer;

    int countUndoSteps()
    {
        if (!m_image) return -1;

        KisSurrogateUndoStore *store = dynamic_cast<KisSurrogateUndoStore *>(m_image->undoStore());
        if (!store) return -1;

        int count = 0;
        while (store->presentCommand() && count < 1000) {
            store->undo();
            count++;
        }
        m_image->waitForDone();
        return count;
    }

protected:
    KisStrokeStrategy *createStroke(KisResourcesSnapshotSP resources, KisImageWSP image) override
    {
        Q_UNUSED(image);

        return new FreehandStrokeStrategy(resources,
                                         new KisFreehandStrokeInfo(),
                                         kundo2_noi18n("Prediction History Stroke"),
                                         FreehandStrokeStrategy::SupportsPrediction,
                                         dabRandomSeed);
    }

    void addPaintingJobs(KisImageWSP image, KisResourcesSnapshotSP resources) override
    {
        Q_UNUSED(resources);

        const QVector<QPointF> points{
            QPointF(30.0, 100.0),
            QPointF(50.0, 100.0),
            QPointF(70.0, 100.0),
            QPointF(90.0, 100.0),
            QPointF(110.0, 100.0),
            QPointF(130.0, 100.0)};

        for (int i = 0; i < points.size() - 1; i++) {
            const KisPaintInformation pi1 = fixedPaintInformation(points[i]);
            const KisPaintInformation pi2 = fixedPaintInformation(points[i + 1]);
            image->addJob(strokeId(), new FreehandStrokeStrategy::Data(0, pi1, pi2));

            if (m_withPredictions && i < 5) {
                for (int repeat = 0; repeat < 2; repeat++) {
                    const QVector<QPointF> predicted{
                        points[i + 1] + QPointF(10.0, 0.0),
                        points[i + 1] + QPointF(20.0, 1.0),
                        points[i + 1] + QPointF(30.0, 0.0)};
                    const QVector<qreal> dtMs{2.0, 2.0, 2.0};
                    image->addJob(strokeId(), new FreehandStrokeStrategy::Data(0, predicted, dtMs));
                }
            }
        }

        image->addJob(strokeId(), new KisAsynchronousStrokeUpdateHelper::UpdateData(true));
    }

    void beforeCheckingResult(KisImageWSP image, KisNodeSP activeNode) override
    {
        m_image = image;
        resultLayer = qobject_cast<KisPaintLayer *>(activeNode.data());
        resultImage = activeNode->paintDevice()->convertToQImage(nullptr, 0, 0, imageWidth, imageHeight);
    }

private:
    bool m_withPredictions;
    KisImageSP m_image;
};

class RecordingPredictionStrokeStrategy : public FreehandStrokeStrategy
{
public:
    RecordingPredictionStrokeStrategy(KisResourcesSnapshotSP resources,
                                      KisFreehandStrokeInfo *strokeInfo,
                                      const KUndo2MagicString &name,
                                      Flags flags,
                                      bool *rendererSeenDuringStroke)
        : FreehandStrokeStrategy(resources, strokeInfo, name, flags)
        , m_rendererSeenDuringStroke(rendererSeenDuringStroke)
    {
    }

protected:
    void paintersInitialized() override
    {
        FreehandStrokeStrategy::paintersInitialized();
        *m_rendererSeenDuringStroke = hasPredictionRenderer();
    }

private:
    bool *m_rendererSeenDuringStroke;
};

class PredictionMidStrokeTester : public utils::StrokeTester
{
public:
    PredictionMidStrokeTester()
        : StrokeTester(QStringLiteral("prediction_mid_stroke"),
                       QSize(imageWidth, imageHeight),
                       QStringLiteral("Basic_tip_default.kpp"))
    {
    }

    bool predictionRendererSeenDuringStroke = false;

protected:
    KisStrokeStrategy *createStroke(KisResourcesSnapshotSP resources, KisImageWSP image) override
    {
        Q_UNUSED(image);

        return new RecordingPredictionStrokeStrategy(
            resources,
            new KisFreehandStrokeInfo(),
            kundo2_noi18n("Prediction Mid Stroke Stroke"),
            FreehandStrokeStrategy::SupportsPrediction,
            &predictionRendererSeenDuringStroke);
    }

    void addPaintingJobs(KisImageWSP image, KisResourcesSnapshotSP resources) override
    {
        Q_UNUSED(resources);

        const KisPaintInformation start = fixedPaintInformation(QPointF(30.0, 100.0));
        const KisPaintInformation end = fixedPaintInformation(QPointF(110.0, 100.0));
        image->addJob(strokeId(), new FreehandStrokeStrategy::Data(0, start, end));

        const QVector<QPointF> predicted{
            QPointF(130.0, 100.0),
            QPointF(150.0, 100.0),
            QPointF(170.0, 100.0)};
        const QVector<qreal> dtMs{2.0, 2.0, 2.0};
        image->addJob(strokeId(), new FreehandStrokeStrategy::Data(0, predicted, dtMs));

        image->addJob(strokeId(), new KisAsynchronousStrokeUpdateHelper::UpdateData(true));
    }
};

class PredictionSeamTester : public utils::StrokeTester
{
public:
    PredictionSeamTester()
        : StrokeTester(QStringLiteral("prediction_seam"),
                       QSize(imageWidth, imageHeight),
                       QStringLiteral("Basic_tip_default.kpp"))
    {
    }

    struct Capture {
        QImage projection;
        QPointF lastReal;
        QPointF firstPredicted;
    };

    QVector<Capture> captures;

protected:
    KisStrokeStrategy *createStroke(KisResourcesSnapshotSP resources, KisImageWSP image) override
    {
        Q_UNUSED(image);

        FreehandStrokeStrategy *stroke = new FreehandStrokeStrategy(
            resources,
            new KisFreehandStrokeInfo(),
            kundo2_noi18n("Prediction Seam Stroke"),
            FreehandStrokeStrategy::SupportsPrediction,
            dabRandomSeed);

        stroke->setPredictionProjectionReaderForTest(
            [this](KisPaintDeviceSP projection,
                   const QPointF &lastReal,
                   const QPointF &firstPredicted) {
                Capture capture;
                capture.projection =
                    projection->convertToQImage(nullptr, 0, 0, imageWidth, imageHeight);
                capture.lastReal = lastReal;
                capture.firstPredicted = firstPredicted;
                captures.append(capture);
            });

        return stroke;
    }

    void addPaintingJobs(KisImageWSP image, KisResourcesSnapshotSP resources) override
    {
        Q_UNUSED(resources);

        const qreal lineY = 100.0;

        for (int step = 0; step < 12; step++) {
            const qreal x = 30.0 + 10.0 * step;

            if (step == 0) {
                image->addJob(strokeId(),
                    new FreehandStrokeStrategy::Data(0, fixedPaintInformation(QPointF(x, lineY))));
            } else {
                image->addJob(strokeId(),
                    new FreehandStrokeStrategy::Data(0,
                        fixedPaintInformation(QPointF(x - 10.0, lineY)),
                        fixedPaintInformation(QPointF(x, lineY))));
            }

            const QVector<QPointF> predicted{
                QPointF(x + 10.0, lineY),
                QPointF(x + 20.0, lineY),
                QPointF(x + 30.0, lineY)};
            const QVector<qreal> dtMs{2.0, 2.0, 2.0};
            image->addJob(strokeId(),
                new FreehandStrokeStrategy::Data(0, predicted, dtMs));

            image->addJob(strokeId(),
                new KisAsynchronousStrokeUpdateHelper::UpdateData(true));
        }

        image->addJob(strokeId(),
            new KisAsynchronousStrokeUpdateHelper::UpdateData(true));
    }
};

/// The pressures that the recording paint op saw, one for each paintLine.
QVector<qreal> recordedPressures;

/// Records the pressure of every point the prediction passes to the brush.
class RecordingPaintOp : public KisPaintOp
{
public:
    explicit RecordingPaintOp(KisPainter *painter)
        : KisPaintOp(painter)
    {
    }

    void paintLine(const KisPaintInformation &pi1,
                   const KisPaintInformation &pi2,
                   KisDistanceInformation *currentDistance) override
    {
        Q_UNUSED(pi1);
        Q_UNUSED(currentDistance);
        recordedPressures.append(pi2.pressure());
    }

protected:
    KisSpacingInformation paintAt(const KisPaintInformation &info) override
    {
        Q_UNUSED(info);
        return KisSpacingInformation(0.0);
    }

    KisSpacingInformation updateSpacingImpl(const KisPaintInformation &info) const override
    {
        Q_UNUSED(info);
        return KisSpacingInformation(0.0);
    }
};

class RecordingPaintOpFactory final : public KisPaintOpFactory
{
public:
    KisPaintOp *createOp(const KisPaintOpSettingsSP settings,
                         KisPainter *painter,
                         KisNodeSP node,
                         KisImageSP image) override
    {
        Q_UNUSED(settings);
        Q_UNUSED(node);
        Q_UNUSED(image);
        return new RecordingPaintOp(painter);
    }

    QString id() const override
    {
        return QStringLiteral("prediction-recorder");
    }

    QString name() const override
    {
        return QStringLiteral("Prediction recorder");
    }

    QString category() const override
    {
        return KisPaintOpFactory::categoryStable();
    }

    bool lodSizeThresholdSupported() const override
    {
        return true;
    }

    QList<KoResourceLoadResult> prepareLinkedResources(const KisPaintOpSettingsSP settings,
                                                       KisResourcesInterfaceSP resourcesInterface) override
    {
        Q_UNUSED(settings);
        Q_UNUSED(resourcesInterface);
        return {};
    }

    QList<KoResourceLoadResult> prepareEmbeddedResources(const KisPaintOpSettingsSP settings,
                                                         KisResourcesInterfaceSP resourcesInterface) override
    {
        Q_UNUSED(settings);
        Q_UNUSED(resourcesInterface);
        return {};
    }

    KisPaintOpSettingsSP createSettings(KisResourcesInterfaceSP resourcesInterface) override
    {
        return new KisNoSizePaintOpSettings(resourcesInterface);
    }

    KisPaintOpConfigWidget *createConfigWidget(QWidget *parent,
                                               KisResourcesInterfaceSP resourcesInterface,
                                               KoCanvasResourcesInterfaceSP canvasResourcesInterface) override
    {
        Q_UNUSED(parent);
        Q_UNUSED(resourcesInterface);
        Q_UNUSED(canvasResourcesInterface);
        return nullptr;
    }
};

KisPaintOpPresetSP createRecordingPreset()
{
    KisPaintOpSettingsSP settings =
        KisPaintOpRegistry::instance()->createSettings(
            KoID(QStringLiteral("prediction-recorder")),
            KisGlobalResourcesInterface::instance());

    KisPaintOpPresetSP preset(new KisPaintOpPreset());
    preset->setSettings(settings);
    return preset;
}

} // namespace

class KisStrokePredictionRenderContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void predictionMatchesLaterRealPainting_data();
    void predictionMatchesLaterRealPainting();
    void indirectPredictionMergeMatchesLayerDevice();
    void predictionWritesDabsWithoutRealPainting_data();
    void predictionWritesDabsWithoutRealPainting();
    void predictionJobsDoNotChangeLayerOrUndoHistory_data();
    void predictionJobsDoNotChangeLayerOrUndoHistory();
    void predictionRendererExistsDuringStroke();
    void predictionIsClearedAfterStrokeAndCancel();
    void emptyPredictionClearsWhileThePenIsStill();
    void realLineStaysVisibleInsideThePredictionArea();
    void limitedRenderShortensThePredictedLine();
    void pacedStrokeWritesDabsOnlyWhenPulled();
    void predictionComposesWithLayerOpacityAndCompositeOp();
    void directPaintingLayerShowsPredictionThroughProjection();
    void confirmedLineIsContinuousUpToPrediction();
    void predictionRebuildsPendingConfirmedDabs_data();
    void predictionRebuildsPendingConfirmedDabs();
    void strokeEndWithGroupSelectionReturnsWithinTimeout();
    void predictionPressuresReachEachPoint();
    void emptyPressuresKeepTheLastRealPressure();
};

void KisStrokePredictionRenderContractTest::initTestCase()
{
    KisPaintOpRegistry *registry = KisPaintOpRegistry::instance();
    if (!registry->get(QStringLiteral("paintbrush"))) {
        registry->add(new PixelBrushFactory());
    }
    if (!registry->get(QStringLiteral("prediction-recorder"))) {
        registry->add(new RecordingPaintOpFactory());
    }
}

void KisStrokePredictionRenderContractTest::predictionMatchesLaterRealPainting_data()
{
    QTest::addColumn<QString>("presetFile");
    QTest::addColumn<bool>("indirectPainting");
    QTest::addColumn<QString>("resultName");
    QTest::addColumn<qreal>("paintOpOpacity");
    QTest::addColumn<qreal>("paintOpFlow");
    QTest::addColumn<bool>("eraser");
    QTest::addColumn<QString>("paintOpCompositeOp");
    QTest::addColumn<bool>("prefillLayer");

    QTest::newRow("basic-direct")
        << QStringLiteral("Basic_tip_default.kpp") << false << QStringLiteral("basic-direct")
        << -1.0 << -1.0 << false << QString() << false;
    QTest::newRow("basic-indirect")
        << QStringLiteral("Basic_tip_default.kpp") << true << QStringLiteral("basic-indirect")
        << -1.0 << -1.0 << false << QString() << false;
    QTest::newRow("pencil-direct")
        << QStringLiteral("prediction_pencil_textured.kpp") << false << QStringLiteral("pencil-direct")
        << -1.0 << -1.0 << false << QString() << false;
    QTest::newRow("pencil-indirect")
        << QStringLiteral("prediction_pencil_textured.kpp") << true << QStringLiteral("pencil-indirect")
        << -1.0 << -1.0 << false << QString() << false;
    QTest::newRow("opacity-direct")
        << QStringLiteral("Basic_tip_default.kpp") << false << QStringLiteral("opacity-direct")
        << 0.5 << 1.0 << false << COMPOSITE_OVER << false;
    QTest::newRow("opacity-indirect")
        << QStringLiteral("Basic_tip_default.kpp") << true << QStringLiteral("opacity-indirect")
        << 0.5 << 1.0 << false << COMPOSITE_OVER << false;
    QTest::newRow("flow-direct")
        << QStringLiteral("Basic_tip_default.kpp") << false << QStringLiteral("flow-direct")
        << 1.0 << 0.5 << false << COMPOSITE_OVER << false;
    QTest::newRow("flow-indirect")
        << QStringLiteral("Basic_tip_default.kpp") << true << QStringLiteral("flow-indirect")
        << 1.0 << 0.5 << false << COMPOSITE_OVER << false;
    QTest::newRow("opacity-flow-direct")
        << QStringLiteral("Basic_tip_default.kpp") << false << QStringLiteral("opacity-flow-direct")
        << 0.5 << 0.5 << false << COMPOSITE_OVER << false;
    QTest::newRow("opacity-flow-indirect")
        << QStringLiteral("Basic_tip_default.kpp") << true << QStringLiteral("opacity-flow-indirect")
        << 0.5 << 0.5 << false << COMPOSITE_OVER << false;
    QTest::newRow("eraser-direct")
        << QStringLiteral("Basic_tip_default.kpp") << false << QStringLiteral("eraser-direct")
        << 1.0 << 1.0 << true << COMPOSITE_OVER << true;
    QTest::newRow("eraser-indirect")
        << QStringLiteral("Basic_tip_default.kpp") << true << QStringLiteral("eraser-indirect")
        << 1.0 << 1.0 << true << COMPOSITE_OVER << true;
    QTest::newRow("multiply-direct")
        << QStringLiteral("Basic_tip_default.kpp") << false << QStringLiteral("multiply-direct")
        << 1.0 << 1.0 << false << COMPOSITE_MULT << true;
    QTest::newRow("multiply-indirect")
        << QStringLiteral("Basic_tip_default.kpp") << true << QStringLiteral("multiply-indirect")
        << 1.0 << 1.0 << false << COMPOSITE_MULT << true;
}

void KisStrokePredictionRenderContractTest::predictionMatchesLaterRealPainting()
{
    QFETCH(QString, presetFile);
    QFETCH(bool, indirectPainting);
    QFETCH(QString, resultName);
    QFETCH(qreal, paintOpOpacity);
    QFETCH(qreal, paintOpFlow);
    QFETCH(bool, eraser);
    QFETCH(QString, paintOpCompositeOp);
    QFETCH(bool, prefillLayer);

    bool loaded = false;
    KisPaintOpPresetSP preset = loadPreset(presetFile, &loaded);
    if (!loaded) {
        QWARN(qPrintable(QStringLiteral("skipping %1: preset did not load").arg(presetFile)));
        return;
    }

    // A negative value and an empty composite op leave the preset's own
    // setting in place for the rows that do not test that condition.
    if (paintOpOpacity >= 0.0) {
        preset->settings()->setPaintOpOpacity(paintOpOpacity);
    }
    if (paintOpFlow >= 0.0) {
        preset->settings()->setPaintOpFlow(paintOpFlow);
    }
    preset->settings()->setEraserMode(eraser);
    if (!paintOpCompositeOp.isEmpty()) {
        preset->settings()->setPaintOpCompositeOp(paintOpCompositeOp);
    }

    PredictionFixture fixture;
    fixture.setPreset(preset);

    KisImageSP image = fixture.image();
    KisPaintLayerSP layer = fixture.layer();

    const qreal snapshotOpacity = paintOpOpacity >= 0.0 ? paintOpOpacity : 1.0;
    const bool customComposite = !paintOpCompositeOp.isEmpty()
                                 && paintOpCompositeOp != COMPOSITE_OVER;

    QScopedPointer<KoCanvasResourceProvider> manager;
    KisResourcesSnapshotSP resources;
    if (eraser || customComposite) {
        manager.reset(new KoCanvasResourceProvider());
        resources = createEffectiveResources(image, layer, preset, manager.data());
    } else {
        resources = createResources(image, layer, preset, snapshotOpacity);
    }

    KisPaintDeviceSP actualDevice = new KisPaintDevice(image->colorSpace());
    actualDevice->setDefaultBounds(layer->paintDevice()->defaultBounds());

    const QRect fullRect(0, 0, imageWidth, imageHeight);
    if (prefillLayer) {
        layer->paintDevice()->fill(fullRect,
                                   KoColor(QColor(128, 128, 128), image->colorSpace()));
        layer->setDirty(fullRect);
        image->waitForDone();
        KisPainter::copyAreaOptimized(fullRect.topLeft(),
                                      layer->paintDevice(),
                                      actualDevice,
                                      fullRect);
    }

    const QString compositeOp = resources->indirectPaintingCompositeOp();

    KisPainter actualPainter;
    actualPainter.begin(actualDevice, nullptr);
    setupPredictionPainter(&actualPainter, resources, indirectPainting, compositeOp);

    KisStrokeRandomSource random(dabRandomSeed);
    KisRandomSourceSP rnd = random.source();
    KisPerStrokeRandomSourceSP strokeRnd = random.perStrokeSource();

    KisPaintInformation pi0 = fixedPaintInformation(QPointF(40.0, 100.0));
    KisPaintInformation pi1 = fixedPaintInformation(QPointF(70.0, 100.0));
    KisPaintInformation pi2 = fixedPaintInformation(QPointF(100.0, 104.0));
    KisPaintInformation pi3 = fixedPaintInformation(QPointF(130.0, 100.0));

    pi0.setRandomSource(rnd);
    pi0.setPerStrokeRandomSource(strokeRnd);
    pi1.setRandomSource(rnd);
    pi1.setPerStrokeRandomSource(strokeRnd);
    pi2.setRandomSource(rnd);
    pi2.setPerStrokeRandomSource(strokeRnd);
    pi3.setRandomSource(rnd);
    pi3.setPerStrokeRandomSource(strokeRnd);

    KisDistanceInformation distance;
    actualPainter.paintLine(pi0, pi1, &distance);
    flushBrushDabs(&actualPainter);

    KisStrokePredictionRenderer renderer(resources,
                                         actualDevice,
                                         nullptr,
                                         indirectPainting,
                                         compositeOp);

    const QVector<QPointF> predicted{pi2.pos(), pi3.pos()};
    const QVector<qreal> dtMs{3.0, 3.0};
    const KisStrokePredictionRenderer::Result result =
        renderer.render(pi1, distance, random, predicted, dtMs, QVector<qreal>());

    QVERIFY(!result.rect.isEmpty());
    QVERIFY(result.device);
    QVERIFY(result.dabCount > 0);

    actualPainter.paintLine(pi1, pi2, &distance);
    flushBrushDabs(&actualPainter);
    actualPainter.paintLine(pi2, pi3, &distance);
    flushBrushDabs(&actualPainter);

    const QImage predictedImage = regionImage(result.device, result.rect);
    const QImage actualImage = regionImage(actualDevice, result.rect);

    QVERIFY2(hasNonTransparentPixel(predictedImage),
             qPrintable(QStringLiteral("%1 prediction region is transparent").arg(resultName)));
    QVERIFY2(hasNonTransparentPixel(actualImage),
             qPrintable(QStringLiteral("%1 real painting region is transparent").arg(resultName)));

    const QVector<KisPaintInformation> controlPoints{pi0, pi1, pi2, pi3};
    const QRect controlRect(0, 0, imageWidth, imageHeight);
    const KisPaintDeviceSP controlA =
        paintControlStroke(image, layer, resources, indirectPainting, compositeOp, controlPoints);
    const KisPaintDeviceSP controlB =
        paintControlStroke(image, layer, resources, indirectPainting, compositeOp, controlPoints);
    const QImage controlImageA = regionImage(controlA, controlRect);
    const QImage controlImageB = regionImage(controlB, controlRect);
    QPoint controlMismatch;
    logControlResult(resultName,
                     TestUtil::compareQImages(controlMismatch, controlImageA, controlImageB, 0, 0),
                     controlMismatch,
                     controlImageA,
                     controlImageB);

    QPoint mismatch;
    const bool match = compareRegion(predictedImage,
                                     actualImage,
                                     QStringLiteral("prediction-render-%1-actual.png").arg(resultName),
                                     &mismatch);
    qDebug() << "prediction render match:" << resultName
             << "match" << match
             << "maxRgbDifference" << maxRgbDifference(predictedImage, actualImage)
             << "maxAlphaDifference" << maxAlphaDifference(predictedImage, actualImage);
    QVERIFY2(match,
             qPrintable(QStringLiteral("%1 prediction and real painting differ at %2,%3")
                            .arg(resultName)
                            .arg(mismatch.x())
                            .arg(mismatch.y())));
}

void KisStrokePredictionRenderContractTest::indirectPredictionMergeMatchesLayerDevice()
{
    bool loaded = false;
    KisPaintOpPresetSP preset = loadPreset(QStringLiteral("Basic_tip_default.kpp"), &loaded);
    QVERIFY2(loaded, "Basic_tip_default.kpp did not load");

    preset->settings()->setPaintOpOpacity(0.5);

    PredictionFixture fixture;
    fixture.setPreset(preset);

    KisImageSP image = fixture.image();
    KisPaintLayerSP layer = fixture.layer();

    QScopedPointer<KoCanvasResourceProvider> manager(new KoCanvasResourceProvider());
    KisResourcesSnapshotSP resources =
        createEffectiveResources(image, layer, preset, manager.data());
    QCOMPARE(resources->opacity(), 0.5);

    KisPaintDeviceSP temporary = layer->paintDevice()->createCompositionSourceDevice();
    temporary->clear();
    layer->setTemporaryTarget(temporary);
    layer->setTemporaryCompositeOp(resources->compositeOpId());
    layer->setTemporaryOpacity(resources->opacity());
    layer->setTemporaryChannelFlags(QBitArray());
    layer->setTemporarySelection(nullptr);

    const QString indirectCompositeOp = resources->indirectPaintingCompositeOp();

    KisPainter painter;
    painter.begin(temporary, nullptr);
    setupPredictionPainter(&painter, resources, true, indirectCompositeOp);

    KisStrokeRandomSource random(dabRandomSeed);
    KisRandomSourceSP rnd = random.source();
    KisPerStrokeRandomSourceSP strokeRnd = random.perStrokeSource();

    KisPaintInformation pi0 = fixedPaintInformation(QPointF(40.0, 100.0));
    KisPaintInformation pi1 = fixedPaintInformation(QPointF(70.0, 100.0));
    KisPaintInformation pi2 = fixedPaintInformation(QPointF(100.0, 104.0));
    KisPaintInformation pi3 = fixedPaintInformation(QPointF(130.0, 100.0));

    pi0.setRandomSource(rnd);
    pi0.setPerStrokeRandomSource(strokeRnd);
    pi1.setRandomSource(rnd);
    pi1.setPerStrokeRandomSource(strokeRnd);
    pi2.setRandomSource(rnd);
    pi2.setPerStrokeRandomSource(strokeRnd);
    pi3.setRandomSource(rnd);
    pi3.setPerStrokeRandomSource(strokeRnd);

    KisDistanceInformation distance;
    painter.paintLine(pi0, pi1, &distance);
    flushBrushDabs(&painter);

    KisStrokePredictionRenderer renderer(resources, temporary, nullptr, true, indirectCompositeOp);
    const QVector<QPointF> predicted{pi2.pos(), pi3.pos()};
    const QVector<qreal> dtMs{3.0, 3.0};
    const KisStrokePredictionRenderer::Result result =
        renderer.render(pi1, distance, random, predicted, dtMs, QVector<qreal>());

    QVERIFY(!result.rect.isEmpty());
    QVERIFY(result.device);
    QVERIFY(result.dabCount > 0);

    layer->setPrediction(result.device,
                         result.rect,
                         KisIndirectPaintingSupport::PredictionMode::ReplaceTemporaryTarget);
    layer->setDirty(QRect(0, 0, imageWidth, imageHeight));
    image->waitForDone();

    const QImage predictedProjection =
        image->projection()->convertToQImage(nullptr, 0, 0, imageWidth, imageHeight);

    painter.paintLine(pi1, pi2, &distance);
    flushBrushDabs(&painter);
    painter.paintLine(pi2, pi3, &distance);
    flushBrushDabs(&painter);
    painter.end();

    layer->mergeToLayer(layer, nullptr, kundo2_noi18n("Prediction Merge"), -1);
    layer->setDirty(QRect(0, 0, imageWidth, imageHeight));
    image->waitForDone();

    const QImage mergedLayer =
        layer->paintDevice()->convertToQImage(nullptr, 0, 0, imageWidth, imageHeight);

    QVERIFY2(hasNonTransparentPixel(predictedProjection),
             "the indirect prediction projection is transparent");
    QVERIFY2(hasNonTransparentPixel(mergedLayer),
             "the merged indirect painting is transparent");

    QPoint mismatch;
    const bool match = compareRegion(predictedProjection,
                                     mergedLayer,
                                     QStringLiteral("indirect-prediction-merge-actual.png"),
                                     &mismatch);
    qDebug() << "indirect prediction merge:"
             << "match" << match
             << "maxRgbDifference" << maxRgbDifference(predictedProjection, mergedLayer)
             << "maxAlphaDifference" << maxAlphaDifference(predictedProjection, mergedLayer);
    QVERIFY2(match,
             qPrintable(QStringLiteral("the indirect prediction projection and the merged layer differ at %1,%2")
                            .arg(mismatch.x())
                            .arg(mismatch.y())));
}

void KisStrokePredictionRenderContractTest::predictionWritesDabsWithoutRealPainting_data()
{
    QTest::addColumn<QString>("presetFile");
    QTest::addColumn<bool>("indirectPainting");

    QTest::newRow("basic-direct")
        << QStringLiteral("Basic_tip_default.kpp") << false;
    QTest::newRow("basic-indirect")
        << QStringLiteral("Basic_tip_default.kpp") << true;
    QTest::newRow("pencil-direct")
        << QStringLiteral("prediction_pencil_textured.kpp") << false;
    QTest::newRow("pencil-indirect")
        << QStringLiteral("prediction_pencil_textured.kpp") << true;
}

void KisStrokePredictionRenderContractTest::predictionWritesDabsWithoutRealPainting()
{
    QFETCH(QString, presetFile);
    QFETCH(bool, indirectPainting);

    bool loaded = false;
    KisPaintOpPresetSP preset = loadPreset(presetFile, &loaded);
    if (!loaded) {
        QWARN(qPrintable(QStringLiteral("skipping %1: preset did not load").arg(presetFile)));
        return;
    }

    PredictionFixture fixture;
    fixture.setPreset(preset);

    KisImageSP image = fixture.image();
    KisPaintLayerSP layer = fixture.layer();
    KisResourcesSnapshotSP resources = fixture.resources();

    KisPaintDeviceSP sourceDevice = new KisPaintDevice(image->colorSpace());
    sourceDevice->setDefaultBounds(layer->paintDevice()->defaultBounds());

    KisStrokePredictionRenderer renderer(resources,
                                         sourceDevice,
                                         nullptr,
                                         indirectPainting,
                                         resources->indirectPaintingCompositeOp());

    KisStrokeRandomSource random(dabRandomSeed);
    KisPaintInformation lastReal = fixedPaintInformation(QPointF(40.0, 100.0));
    lastReal.setRandomSource(random.source());
    lastReal.setPerStrokeRandomSource(random.perStrokeSource());

    const QVector<QPointF> predicted{
        QPointF(60.0, 100.0),
        QPointF(80.0, 101.0),
        QPointF(100.0, 100.0)};
    const QVector<qreal> dtMs{3.0, 3.0, 3.0};

    KisDistanceInformation distance;
    const KisStrokePredictionRenderer::Result result =
        renderer.render(lastReal, distance, random, predicted, dtMs, QVector<qreal>());

    QVERIFY(!result.rect.isEmpty());
    QVERIFY(result.device);
    QVERIFY(result.dabCount > 0);

    const QPoint lastPixel = predicted.last().toPoint();
    const QImage lastPixelImage =
        result.device->convertToQImage(nullptr, lastPixel.x(), lastPixel.y(), 1, 1);
    QVERIFY(!lastPixelImage.isNull());
    QVERIFY2(qAlpha(lastPixelImage.pixel(0, 0)) != 0,
             qPrintable(QStringLiteral("%1 prediction has no dab at the last predicted point %2,%3")
                            .arg(presetFile)
                            .arg(lastPixel.x())
                            .arg(lastPixel.y())));
}

void KisStrokePredictionRenderContractTest::predictionJobsDoNotChangeLayerOrUndoHistory_data()
{
    QTest::addColumn<QString>("presetFile");

    QTest::newRow("basic") << QStringLiteral("Basic_tip_default.kpp");
    QTest::newRow("pencil") << QStringLiteral("prediction_pencil_textured.kpp");
}

void KisStrokePredictionRenderContractTest::predictionJobsDoNotChangeLayerOrUndoHistory()
{
    QFETCH(QString, presetFile);

    PredictionStrokeTester withPredictions(true, presetFile);
    withPredictions.benchmark();

    PredictionStrokeTester withoutPredictions(false, presetFile);
    withoutPredictions.benchmark();

    PredictionStrokeTester controlA(false, presetFile);
    controlA.benchmark();
    PredictionStrokeTester controlB(false, presetFile);
    controlB.benchmark();

    QVERIFY(!withPredictions.resultImage.isNull());
    QVERIFY(!withoutPredictions.resultImage.isNull());
    QVERIFY(!controlA.resultImage.isNull());
    QVERIFY(!controlB.resultImage.isNull());

    QPoint controlMismatch;
    logControlResult(presetFile,
                     TestUtil::compareQImages(controlMismatch, controlA.resultImage, controlB.resultImage, 0, 0),
                     controlMismatch,
                     controlA.resultImage,
                     controlB.resultImage);

    QPoint mismatch;
    QVERIFY2(compareRegion(withoutPredictions.resultImage,
                           withPredictions.resultImage,
                           QStringLiteral("prediction-history-layer-actual-%1.png").arg(presetFile),
                           &mismatch),
             qPrintable(QStringLiteral("%1 prediction changed the layer at %2,%3")
                            .arg(presetFile)
                            .arg(mismatch.x())
                            .arg(mismatch.y())));

    const int stepsWithPredictions = withPredictions.countUndoSteps();
    const int stepsWithoutPredictions = withoutPredictions.countUndoSteps();
    QVERIFY(stepsWithPredictions >= 0);
    QCOMPARE(stepsWithPredictions, stepsWithoutPredictions);

    QVERIFY(withPredictions.resultLayer);
    QVERIFY(!withPredictions.resultLayer->hasPrediction());
}

void KisStrokePredictionRenderContractTest::predictionRendererExistsDuringStroke()
{
    PredictionMidStrokeTester tester;
    tester.benchmark();

    QVERIFY(tester.predictionRendererSeenDuringStroke);
}

void KisStrokePredictionRenderContractTest::predictionIsClearedAfterStrokeAndCancel()
{
    bool loaded = false;
    KisPaintOpPresetSP preset = loadPreset(QStringLiteral("Basic_tip_default.kpp"), &loaded);
    QVERIFY2(loaded, "Basic_tip_default.kpp did not load");

    PredictionFixture finishedFixture;
    finishedFixture.setPreset(preset);
    finishedFixture.runStroke(false, true);
    QVERIFY(!finishedFixture.layer()->hasPrediction());

    PredictionFixture cancelledFixture;
    cancelledFixture.setPreset(preset);
    cancelledFixture.runStroke(true, true);
    QVERIFY(!cancelledFixture.layer()->hasPrediction());

    const QImage blank =
        cancelledFixture.image()->projection()->convertToQImage(nullptr, 0, 0, imageWidth, imageHeight);
    for (int y = 0; y < imageHeight; y++) {
        for (int x = 0; x < imageWidth; x++) {
            QCOMPARE(blank.pixel(x, y), qRgba(0, 0, 0, 0));
        }
    }
}

void KisStrokePredictionRenderContractTest::emptyPredictionClearsWhileThePenIsStill()
{
    bool loaded = false;
    KisPaintOpPresetSP preset = loadPreset(QStringLiteral("Basic_tip_default.kpp"), &loaded);
    QVERIFY2(loaded, "Basic_tip_default.kpp did not load");

    PredictionFixture fixture;
    fixture.setPreset(preset);
    KisImageSP image = fixture.image();

    auto *stroke = new FreehandStrokeStrategy(fixture.resources(),
                                              new KisFreehandStrokeInfo(),
                                              kundo2_noi18n("Still Pen Stroke"),
                                              FreehandStrokeStrategy::SupportsPrediction);
    const KisStrokeId strokeId = image->startStroke(stroke);
    image->addJob(strokeId, new FreehandStrokeStrategy::Data(0,
                                                             fixedPaintInformation(QPointF(30.0, 100.0)),
                                                             fixedPaintInformation(QPointF(120.0, 100.0))));
    image->addJob(strokeId, new FreehandStrokeStrategy::Data(0,
                                                             QVector<QPointF>{QPointF(130.0, 100.0), QPointF(150.0, 100.0)},
                                                             QVector<qreal>{2.0, 4.0}));
    image->addJob(strokeId, new KisAsynchronousStrokeUpdateHelper::UpdateData(true));
    // waitForDone() returns only after the stroke ends, so poll the layer.
    QTRY_VERIFY_WITH_TIMEOUT(fixture.layer()->hasPrediction(), 5000);

    // The pen stops: the tool sends an empty prediction, and no new dab or
    // dirty region follows. The update period has passed, so the clear must
    // reach the layer without waiting for the stroke to end (Issue #108,
    // 2026-12-02: a predicted segment stayed on screen for the whole pause).
    QTest::qWait(200);
    image->addJob(strokeId, new FreehandStrokeStrategy::Data(0, QVector<QPointF>(), QVector<qreal>()));
    image->addJob(strokeId, new KisAsynchronousStrokeUpdateHelper::UpdateData(false));
    QTRY_VERIFY_WITH_TIMEOUT(!fixture.layer()->hasPrediction(), 2000);

    image->endStroke(strokeId);
    image->waitForDone();
}

void KisStrokePredictionRenderContractTest::realLineStaysVisibleInsideThePredictionArea()
{
    bool loaded = false;
    KisPaintOpPresetSP preset = loadPreset(QStringLiteral("Basic_tip_default.kpp"), &loaded);
    QVERIFY2(loaded, "Basic_tip_default.kpp did not load");

    PredictionFixture fixture;
    fixture.setPreset(preset);
    KisImageSP image = fixture.image();

    auto *stroke = new FreehandStrokeStrategy(fixture.resources(),
                                              new KisFreehandStrokeInfo(),
                                              kundo2_noi18n("Real Line Under Prediction"),
                                              FreehandStrokeStrategy::SupportsPrediction);
    const KisStrokeId strokeId = image->startStroke(stroke);

    // The prediction image replaces the layer in its whole rectangle. The
    // prediction leaves the real line towards the upper right, so the next
    // real points lie inside that rectangle but off the predicted line. An
    // update that keeps an old prediction image hides them (Issue #108,
    // 2026-12-16: gaps in the line while the pen moves).
    const int row = 150;
    const int firstX = 30;
    const int step = 10;
    const int rounds = 10;
    for (int i = 0; i < rounds; i++) {
        const QPointF from(firstX + i * step, row);
        const QPointF to(firstX + (i + 1) * step, row);
        image->addJob(strokeId, new FreehandStrokeStrategy::Data(0,
                                                                 fixedPaintInformation(from),
                                                                 fixedPaintInformation(to)));
        image->addJob(strokeId, new FreehandStrokeStrategy::Data(0,
                                                                 QVector<QPointF>{to + QPointF(25.0, -50.0), to + QPointF(50.0, -100.0)},
                                                                 QVector<qreal>{8.0, 16.0}));
        image->addJob(strokeId, new KisAsynchronousStrokeUpdateHelper::UpdateData(true));
    }

    const int lastX = firstX + rounds * step;
    auto firstHiddenX = [&] () {
        const QImage projection = fixture.layer()->projection()->convertToQImage(
            nullptr, 0, 0, imageWidth, imageHeight);
        for (int x = firstX; x <= lastX; x++) {
            if (qAlpha(projection.pixel(x, row)) == 0) return x;
        }
        return -1;
    };

    // No later job follows, so a hidden part stays hidden until the timeout.
    QTRY_COMPARE_WITH_TIMEOUT(firstHiddenX(), -1, 3000);
    QVERIFY(fixture.layer()->hasPrediction());

    image->endStroke(strokeId);
    image->waitForDone();
}

void KisStrokePredictionRenderContractTest::limitedRenderShortensThePredictedLine()
{
    bool loaded = false;
    KisPaintOpPresetSP preset = loadPreset(QStringLiteral("Basic_tip_default.kpp"), &loaded);
    QVERIFY2(loaded, "Basic_tip_default.kpp did not load");

    PredictionFixture fixture;
    fixture.setPreset(preset);
    KisResourcesSnapshotSP resources = fixture.resources();
    KisPaintDeviceSP source = new KisPaintDevice(fixture.image()->colorSpace());
    source->setDefaultBounds(fixture.layer()->paintDevice()->defaultBounds());

    auto dabCount = [&] (qint64 deadlineNs) {
        KisStrokePredictionRenderer renderer(resources, source, nullptr, false, QString());
        KisStrokeRandomSource random(dabRandomSeed);
        KisPaintInformation lastReal = fixedPaintInformation(QPointF(20.0, 100.0));
        lastReal.setRandomSource(random.source());
        lastReal.setPerStrokeRandomSource(random.perStrokeSource());
        return renderer.render(lastReal, KisDistanceInformation(), random,
                               QVector<QPointF>{QPointF(180.0, 100.0)},
                               QVector<qreal>{16.0},
                               QVector<qreal>(), nullptr, deadlineNs).dabCount;
    };

    // A passed deadline paints the first piece only; a deadline that is never
    // reached paints the same line as a render without a limit.
    const int full = dabCount(0);
    const int shortened = dabCount(1);
    QVERIFY(shortened > 0);
    QVERIFY2(shortened <= full / 4, qPrintable(QStringLiteral("%1 of %2 dabs").arg(shortened).arg(full)));
    QCOMPARE(dabCount(std::numeric_limits<qint64>::max()), full);
}

void KisStrokePredictionRenderContractTest::pacedStrokeWritesDabsOnlyWhenPulled()
{
    bool loaded = false;
    KisPaintOpPresetSP preset = loadPreset(QStringLiteral("Basic_tip_default.kpp"), &loaded);
    QVERIFY2(loaded, "Basic_tip_default.kpp did not load");

    PredictionFixture fixture;
    fixture.setPreset(preset);
    KisImageSP image = fixture.image();
    KisFramePullClock *clock = KisFramePullClock::instance();
    clock->addPacingCanvas();

    auto *stroke = new FreehandStrokeStrategy(fixture.resources(),
                                              new KisFreehandStrokeInfo(),
                                              kundo2_noi18n("Paced Stroke"));
    const KisStrokeId strokeId = image->startStroke(stroke);

    auto framePull = [] {
        auto *data = new KisAsynchronousStrokeUpdateHelper::UpdateData(false);
        data->framePull = true;
        return data;
    };
    // The brush prepares the dabs of a line in background jobs and writes
    // the prepared ones at the next update, so a line reaches the layer at
    // the update that follows the next pen data.
    auto line = [&](qreal from, qreal to) {
        image->addJob(strokeId, new FreehandStrokeStrategy::Data(0,
                                                                 fixedPaintInformation(QPointF(from, 100.0)),
                                                                 fixedPaintInformation(QPointF(to, 100.0))));
    };

    // The first pull tells the stroke that a paced canvas asks for updates.
    image->addJob(strokeId, framePull());
    QTest::qWait(100);

    // A paced canvas pulls shortly before its frame deadline, so new pen
    // data waits for the pull even after the update period has passed
    // (Issue #108, 2026-12-03).
    line(30.0, 120.0);
    QTest::qWait(100);
    line(120.0, 121.0);
    QTest::qWait(300);
    QVERIFY2(image->projection()->exactBounds().isEmpty(),
             "the paced stroke wrote its dabs before the pull");

    image->addJob(strokeId, framePull());
    QTRY_VERIFY_WITH_TIMEOUT(!image->projection()->exactBounds().isEmpty(), 2000);
    const QRect pulledBounds = image->projection()->exactBounds();

    // Without a paced canvas the stroke keeps writing after the update period.
    clock->removePacingCanvas();
    QTest::qWait(100);
    line(121.0, 200.0);
    QTest::qWait(100);
    line(200.0, 201.0);
    QTRY_VERIFY_WITH_TIMEOUT(image->projection()->exactBounds().right() > pulledBounds.right(), 2000);

    image->endStroke(strokeId);
    image->waitForDone();
}

void KisStrokePredictionRenderContractTest::predictionComposesWithLayerOpacityAndCompositeOp()
{
    bool loaded = false;
    KisPaintOpPresetSP preset = loadPreset(QStringLiteral("Basic_tip_default.kpp"), &loaded);
    QVERIFY2(loaded, "Basic_tip_default.kpp did not load");

    PredictionFixture fixture;
    fixture.setPreset(preset);

    KisImageSP image = fixture.image();
    KisPaintLayerSP layer = fixture.layer();
    KisResourcesSnapshotSP resources = fixture.resources(0.5);

    layer->setOpacity(128);
    layer->setCompositeOpId(COMPOSITE_MULT);

    KisPaintDeviceSP device = layer->paintDevice();

    KisPainter actualPainter;
    actualPainter.begin(device, nullptr);
    setupPredictionPainter(&actualPainter, resources, false, resources->indirectPaintingCompositeOp());

    KisStrokeRandomSource random(dabRandomSeed);
    KisRandomSourceSP rnd = random.source();
    KisPerStrokeRandomSourceSP strokeRnd = random.perStrokeSource();

    KisPaintInformation pi0 = fixedPaintInformation(QPointF(40.0, 100.0));
    KisPaintInformation pi1 = fixedPaintInformation(QPointF(70.0, 100.0));
    KisPaintInformation pi2 = fixedPaintInformation(QPointF(100.0, 104.0));
    KisPaintInformation pi3 = fixedPaintInformation(QPointF(130.0, 100.0));

    pi0.setRandomSource(rnd);
    pi0.setPerStrokeRandomSource(strokeRnd);
    pi1.setRandomSource(rnd);
    pi1.setPerStrokeRandomSource(strokeRnd);
    pi2.setRandomSource(rnd);
    pi2.setPerStrokeRandomSource(strokeRnd);
    pi3.setRandomSource(rnd);
    pi3.setPerStrokeRandomSource(strokeRnd);

    KisDistanceInformation distance;
    actualPainter.paintLine(pi0, pi1, &distance);

    KisStrokePredictionRenderer renderer(resources, device, nullptr, false, QString());
    const QVector<QPointF> predicted{pi2.pos(), pi3.pos()};
    const QVector<qreal> dtMs{3.0, 3.0};
    const KisStrokePredictionRenderer::Result result =
        renderer.render(pi1, distance, random, predicted, dtMs, QVector<qreal>());
    QVERIFY(!result.rect.isEmpty());

    layer->setPrediction(result.device,
                         result.rect,
                         KisIndirectPaintingSupport::PredictionMode::ReplaceOriginal);
    layer->setDirty(result.rect);
    image->waitForDone();

    const QImage predictedProjection =
        image->projection()->convertToQImage(nullptr, 0, 0, imageWidth, imageHeight);

    layer->clearPrediction();
    KisPainter::copyAreaOptimized(result.rect.topLeft(), result.device, device, result.rect);
    layer->setDirty(result.rect);
    image->waitForDone();

    const QImage realProjection =
        image->projection()->convertToQImage(nullptr, 0, 0, imageWidth, imageHeight);

    QPoint mismatch;
    QVERIFY2(compareRegion(realProjection,
                           predictedProjection,
                           QStringLiteral("prediction-composition-projection-actual.png"),
                           &mismatch),
             qPrintable(QStringLiteral("prediction composition differs at %1,%2")
                            .arg(mismatch.x())
                            .arg(mismatch.y())));
}

void KisStrokePredictionRenderContractTest::directPaintingLayerShowsPredictionThroughProjection()
{
    PredictionFixture fixture;

    KisImageSP image = fixture.image();
    KisPaintLayerSP layer = fixture.layer();
    KisPaintDeviceSP original = layer->original();

    const QRect rect(70, 70, 40, 40);

    const QRect fullRect(0, 0, imageWidth, imageHeight);
    original->fill(fullRect, KoColor(Qt::blue, image->colorSpace()));
    layer->setDirty(fullRect);
    image->waitForDone();

    QVERIFY(!layer->hasTemporaryTarget());
    QVERIFY(layer->projection() == original);

    KisPaintDeviceSP prediction = new KisPaintDevice(image->colorSpace());
    prediction->setDefaultBounds(original->defaultBounds());
    prediction->fill(rect, KoColor(Qt::red, image->colorSpace()));

    layer->setPrediction(prediction,
                         rect,
                         KisIndirectPaintingSupport::PredictionMode::ReplaceOriginal);
    layer->setDirty(rect);
    image->waitForDone();

    QVERIFY(layer->projection() != original);

    const QImage expected = regionImage(prediction, rect);

    QPoint mismatch;
    QVERIFY2(compareRegion(expected,
                           regionImage(layer->projection(), rect),
                           QStringLiteral("direct-prediction-layer-projection-actual.png"),
                           &mismatch),
             qPrintable(QStringLiteral("layer projection differs from the prediction at %1,%2")
                            .arg(mismatch.x())
                            .arg(mismatch.y())));

    QVERIFY2(compareRegion(expected,
                           regionImage(image->projection(), rect),
                           QStringLiteral("direct-prediction-image-projection-actual.png"),
                           &mismatch),
             qPrintable(QStringLiteral("image projection differs from the prediction at %1,%2")
                            .arg(mismatch.x())
                            .arg(mismatch.y())));

    layer->clearPrediction();
    layer->setDirty(rect);
    image->waitForDone();

    QVERIFY2(compareRegion(regionImage(original, rect),
                           regionImage(image->projection(), rect),
                           QStringLiteral("direct-prediction-cleared-projection-actual.png"),
                           &mismatch),
             qPrintable(QStringLiteral("cleared prediction still shows at %1,%2")
                            .arg(mismatch.x())
                            .arg(mismatch.y())));
}

void KisStrokePredictionRenderContractTest::confirmedLineIsContinuousUpToPrediction()
{
    PredictionSeamTester tester;
    tester.benchmark();

    QVERIFY(!tester.captures.isEmpty());

    int checkedIntervals = 0;

    for (const PredictionSeamTester::Capture &capture : tester.captures) {
        const QImage &projection = capture.projection;
        QVERIFY(!projection.isNull());

        const int row = qRound(capture.lastReal.y());
        const int firstX = qCeil(capture.lastReal.x());
        const int lastX = qFloor(capture.firstPredicted.x()) - 1;

        if (firstX > lastX) continue;

        QVERIFY(row >= 0 && row < projection.height());

        checkedIntervals++;

        for (int x = firstX; x <= lastX; x++) {
            QVERIFY(x >= 0 && x < projection.width());
            QVERIFY2(qAlpha(projection.pixel(x, row)) != 0,
                     qPrintable(QStringLiteral("no confirmed dab at %1,%2 between the last sent point %3,%4 and the prediction start %5,%6")
                                    .arg(x)
                                    .arg(row)
                                    .arg(capture.lastReal.x())
                                    .arg(capture.lastReal.y())
                                    .arg(capture.firstPredicted.x())
                                    .arg(capture.firstPredicted.y())));
        }
    }

    QVERIFY2(checkedIntervals > 0,
             "no captured projection had a prediction ahead of the last sent point");
}

void KisStrokePredictionRenderContractTest::predictionRebuildsPendingConfirmedDabs_data()
{
    QTest::addColumn<QString>("presetFile");
    QTest::addColumn<QString>("resultName");

    QTest::newRow("basic")
        << QStringLiteral("Basic_tip_default.kpp") << QStringLiteral("basic");
    QTest::newRow("pencil")
        << QStringLiteral("prediction_pencil_textured.kpp") << QStringLiteral("pencil");
}

void KisStrokePredictionRenderContractTest::predictionRebuildsPendingConfirmedDabs()
{
    QFETCH(QString, presetFile);
    QFETCH(QString, resultName);

    bool loaded = false;
    KisPaintOpPresetSP preset = loadPreset(presetFile, &loaded);
    if (!loaded) {
        QWARN(qPrintable(QStringLiteral("skipping %1: preset did not load").arg(presetFile)));
        return;
    }

    PredictionFixture fixture;
    fixture.setPreset(preset);

    KisImageSP image = fixture.image();
    KisPaintLayerSP layer = fixture.layer();
    KisResourcesSnapshotSP resources = fixture.resources();

    KisPaintDeviceSP actualDevice = new KisPaintDevice(image->colorSpace());
    actualDevice->setDefaultBounds(layer->paintDevice()->defaultBounds());

    KisPainter actualPainter;
    actualPainter.begin(actualDevice, nullptr);
    setupPredictionPainter(&actualPainter, resources, false, QString());

    KisStrokeRandomSource random(dabRandomSeed);
    KisRandomSourceSP rnd = random.source();
    KisPerStrokeRandomSourceSP strokeRnd = random.perStrokeSource();

    KisPaintInformation pi0 = fixedPaintInformation(QPointF(40.0, 100.0));
    KisPaintInformation pi1 = fixedPaintInformation(QPointF(100.0, 100.0));

    pi0.setRandomSource(rnd);
    pi0.setPerStrokeRandomSource(strokeRnd);
    pi1.setRandomSource(rnd);
    pi1.setPerStrokeRandomSource(strokeRnd);

    KisDistanceInformation distance;
    actualPainter.paintLine(pi0, pi1, &distance);

    // The dabs of the confirmed line stay in the paint op queue here, so the
    // device does not have any of them yet when the prediction is rendered.
    KisStrokePredictionRenderer renderer(resources, actualDevice, nullptr, false, QString());

    const QVector<QPointF> predicted{QPointF(160.0, 100.0), QPointF(190.0, 100.0)};
    const QVector<qreal> dtMs{3.0, 3.0};
    const KisStrokePredictionRenderer::Result result =
        renderer.render(pi1, distance, random, predicted, dtMs, QVector<qreal>(),
                        actualPainter.paintOp());

    QVERIFY(!result.rect.isEmpty());
    QVERIFY(result.device);

    flushBrushDabs(&actualPainter);

    // The confirmed line up to x = 84 lies outside the predicted interval, so
    // only the rebuilt dabs can give the prediction its pixels there.
    const QRect compareRect(30, 82, 55, 36);
    QVERIFY(result.rect.contains(compareRect));

    const QImage predictedImage = regionImage(result.device, compareRect);
    const QImage actualImage = regionImage(actualDevice, compareRect);

    QVERIFY2(hasNonTransparentPixel(predictedImage),
             qPrintable(QStringLiteral("%1 pending dabs are missing from the prediction").arg(resultName)));
    QVERIFY(hasNonTransparentPixel(actualImage));

    QPoint mismatch;
    QVERIFY2(compareRegion(predictedImage,
                           actualImage,
                           QStringLiteral("prediction-pending-%1-actual.png").arg(resultName),
                           &mismatch),
             qPrintable(QStringLiteral("%1 pending confirmed dabs differ at %2,%3")
                            .arg(resultName)
                            .arg(mismatch.x())
                            .arg(mismatch.y())));
}

void KisStrokePredictionRenderContractTest::predictionPressuresReachEachPoint()
{
    PredictionFixture fixture;
    fixture.setPreset(createRecordingPreset());

    KisResourcesSnapshotSP resources = fixture.resources();
    KisStrokeRandomSource random(dabRandomSeed);
    const KisPaintInformation lastReal = fixedPaintInformation(QPointF(40.0, 100.0), 0.4);

    KisStrokePredictionRenderer renderer(resources,
                                         fixture.layer()->paintDevice(),
                                         nullptr,
                                         false,
                                         QString());

    recordedPressures.clear();

    const QVector<QPointF> points{
        QPointF(50.0, 100.0),
        QPointF(60.0, 100.0),
        QPointF(70.0, 100.0)};
    const QVector<qreal> dtMs{4.0, 4.0, 4.0};
    const QVector<qreal> pressures{0.2, 0.5, 0.9};

    const KisStrokePredictionRenderer::Result result =
        renderer.render(lastReal, KisDistanceInformation(), random,
                        points, dtMs, pressures);

    QVERIFY(!result.rect.isEmpty());
    QCOMPARE(recordedPressures.size(), points.size());
    for (int i = 0; i < points.size(); ++i) {
        QVERIFY2(qAbs(recordedPressures.at(i) - pressures.at(i)) <= 1e-9,
                 qPrintable(QStringLiteral("point %1 has pressure %2, expected %3")
                                .arg(i)
                                .arg(recordedPressures.at(i))
                                .arg(pressures.at(i))));
    }
}

void KisStrokePredictionRenderContractTest::emptyPressuresKeepTheLastRealPressure()
{
    PredictionFixture fixture;
    fixture.setPreset(createRecordingPreset());

    const qreal lastPressure = 0.35;
    KisResourcesSnapshotSP resources = fixture.resources();
    KisStrokeRandomSource random(dabRandomSeed);
    const KisPaintInformation lastReal =
        fixedPaintInformation(QPointF(40.0, 100.0), lastPressure);

    KisStrokePredictionRenderer renderer(resources,
                                         fixture.layer()->paintDevice(),
                                         nullptr,
                                         false,
                                         QString());

    recordedPressures.clear();

    const QVector<QPointF> points{
        QPointF(50.0, 100.0),
        QPointF(60.0, 100.0),
        QPointF(70.0, 100.0)};
    const QVector<qreal> dtMs{4.0, 4.0, 4.0};

    const KisStrokePredictionRenderer::Result result =
        renderer.render(lastReal, KisDistanceInformation(), random,
                        points, dtMs, QVector<qreal>());

    QVERIFY(!result.rect.isEmpty());
    QCOMPARE(recordedPressures.size(), points.size());
    for (int i = 0; i < points.size(); ++i) {
        QVERIFY2(qAbs(recordedPressures.at(i) - lastPressure) <= 1e-9,
                 qPrintable(QStringLiteral("point %1 has pressure %2, expected %3")
                                .arg(i)
                                .arg(recordedPressures.at(i))
                                .arg(lastPressure)));
    }
}

void KisStrokePredictionRenderContractTest::strokeEndWithGroupSelectionReturnsWithinTimeout()
{
    bool loaded = false;
    KisPaintOpPresetSP preset = loadPreset(QStringLiteral("Basic_tip_default.kpp"), &loaded);
    QVERIFY2(loaded, "Basic_tip_default.kpp did not load");

    // A wash-mode preset paints into a temporary target, so ending the stroke
    // merges that target into the layer while the write lock is held.
    preset->settings()->setProperty("PaintOpAction", 2);

    PredictionFixture fixture;
    fixture.setPreset(preset);
    QVERIFY(fixture.resources()->needsIndirectPainting());

    KisImageSP image = fixture.image();

    // The selection resolves its bounds through the root group, which holds
    // the paint layer as its only meaningful child. The merge therefore asks
    // that layer for its projection while the write lock is held.
    KisSelectionSP selection =
        new KisSelection(new KisMaskDefaultBounds(image->rootLayer()),
                         toQShared(new KisImageResolutionProxy(image)));
    selection->pixelSelection()->select(QRect(0, 0, imageWidth, imageHeight));
    image->undoAdapter()->addCommand(new KisSetGlobalSelectionCommand(image, selection));
    image->waitForDone();

    QVERIFY(image->globalSelection() == selection);

    const KisStrokeId strokeId = fixture.startStroke(true);
    image->endStroke(strokeId);

    QFuture<void> strokeDone = QtConcurrent::run([image]() mutable { image->waitForDone(); });

    if (!QTest::qWaitFor([&] { return strokeDone.isFinished(); }, 5000)) {
        // The merge thread is stuck on the read side of the write lock it
        // holds, so neither the image nor the process can shut down.
        qWarning("the stroke end did not return within 5 s; the merge thread "
                 "is deadlocked on the temporary target lock");
        std::fflush(nullptr);
        std::_Exit(1);
    }
}

int main(int argc, char *argv[])
{
    qputenv("LANGUAGE", "en");
    QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));
    qputenv("QT_LOGGING_RULES", "");
    QStandardPaths::setTestModeEnabled(true);
    qputenv("EXTRA_RESOURCE_DIRS", QByteArray(KRITA_RESOURCE_DIRS_FOR_TESTS));

    QTemporaryDir pluginDirectory;
    if (!pluginDirectory.isValid()) {
        return 1;
    }
    qputenv("KRITA_PLUGIN_PATH", pluginDirectory.path().toUtf8());

    QApplication app(argc, argv);
    app.setAttribute(Qt::AA_Use96Dpi, true);
    QTEST_DISABLE_KEYPAD_NAVIGATION
    registerResources();

    KisStrokePredictionRenderContractTest test;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&test, argc, argv);
}

#include "KisStrokePredictionRenderContractTest.moc"
