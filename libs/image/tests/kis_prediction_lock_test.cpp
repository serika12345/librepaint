/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kis_prediction_lock_test.h"

#include <QFuture>
#include <QtConcurrent/QtConcurrentRun>

#include <KoColorSpaceRegistry.h>

#include "kis_image.h"
#include "kis_paint_device.h"
#include "kis_paint_layer.h"

namespace {

/**
 * Exposes the write lock for the temporary target, which is protected in
 * KisIndirectPaintingSupport.
 */
class ExposedPaintLayer : public KisPaintLayer
{
public:
    ExposedPaintLayer(const KoColorSpace *colorSpace)
        : KisPaintLayer(nullptr, QStringLiteral("prediction lock"),
                        OPACITY_OPAQUE_U8, colorSpace)
    {
    }

    template <typename Body>
    bool withTemporaryTargetWriteLock(Body body)
    {
        WriteLocker locker(this);
        return body();
    }
};

} // namespace

void KisPredictionLockTest::predictionQueriesReturnWhileWriteLocked()
{
    ExposedPaintLayer *exposed =
        new ExposedPaintLayer(KoColorSpaceRegistry::instance()->rgb8());
    KisPaintLayerSP layer(exposed);

    layer->setPrediction(layer->paintDevice(), QRect(10, 10, 20, 20),
                         KisIndirectPaintingSupport::PredictionMode::ReplaceOriginal);
    QVERIFY(layer->hasPrediction());

    QFuture<bool> query = QtConcurrent::run([layer] {
        const bool hasPrediction = layer->hasPrediction();
        const bool needProjection = layer->needProjection();
        return hasPrediction && needProjection;
    });

    const bool returned = exposed->withTemporaryTargetWriteLock([&] {
        return QTest::qWaitFor([&] { return query.isFinished(); }, 1000);
    });

    query.waitForFinished();

    QVERIFY2(returned,
             "hasPrediction() and needProjection() did not return within 1 s "
             "while the temporary target was locked for writing");
    QVERIFY(query.result());
}

SIMPLE_TEST_MAIN(KisPredictionLockTest)
