/*
 *  SPDX-FileCopyrightText: 2002 Patrick Julien <freak@codepimps.org>
 *  SPDX-FileCopyrightText: 2004 Boudewijn Rempt <boud@valdyas.org>
 *  SPDX-FileCopyrightText: 2004 Clarence Dang <dang@kde.org>
 *  SPDX-FileCopyrightText: 2004 Adrian Page <adrian@pagenet.plus.com>
 *  SPDX-FileCopyrightText: 2004, 2007, 2010 Cyrille Berger <cberger@cberger.net>
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kis_paintop.h"

#include <QtMath>

#include <KoColor.h>
#include <KoColorSpace.h>

#include "kis_painter.h"

#include "kis_image.h"
#include "kis_paint_device.h"
#include <brushengine/kis_paint_information.h>
#include "kis_types.h"
#include <QtGlobal>
#include <qcontainerfwd.h>
#include <utility>
#include "kis_vec.h"
#include "kis_perspective_math.h"
#include "kis_fixed_paint_device.h"
#include "kis_paintop_utils.h"
#include "KisRenderedDab.h"


#define BEZIER_FLATNESS_THRESHOLD 0.5
#include <kis_distance_information.h>

#include <QHashFunctions>
#include <kis_random_source.h>
#include <qnumeric.h>

struct Q_DECL_HIDDEN KisPaintOp::Private {
    Private(KisPaintOp *_q)
        : q(_q) {}

    KisPaintOp *q {nullptr};

    KisFixedPaintDeviceSP dab;
    KisPainter* painter {nullptr};

    bool fanCornersEnabled {false};
    qreal fanCornersStep {1.0};

    bool placesDabs {false};
    QTransform placement;
    quint32 placedSeed {0};
    int placedCount {0};
};

/**
 * Paints the dabs of a line at their place. The sensors still see the line
 * itself, and the dab is moved and turned when its pixels are laid out.
 */
struct Q_DECL_HIDDEN KisPaintOp::PlacedDabs {
    KisPaintOp &op;
    Private &d;

    KisSpacingInformation paintAt(const KisPaintInformation &info)
    {
        KisPaintInformation placed(info);
        placed.setDabPlacement(d.placement);
        if (d.placedCount == 0) {
            d.placedSeed = quint32(info.randomSource()->generate());
        }
        placed.setRandomSource(new KisRandomSource(int(qHashMulti(0, d.placedSeed, d.placedCount++))));
        return op.paintAt(placed);
    }

    KisTimingInformation updateTimingImpl(const KisPaintInformation &info) const
    {
        return op.updateTimingImpl(info);
    }

    void updateSpacing(const KisPaintInformation &info, KisDistanceInformation &distance) const
    {
        op.updateSpacing(info, distance);
    }

    void updateTiming(const KisPaintInformation &info, KisDistanceInformation &distance) const
    {
        op.updateTiming(info, distance);
    }
};


KisPaintOp::KisPaintOp(KisPainter * painter) : d(new Private(this))
{
    d->painter = painter;
}

KisPaintOp::~KisPaintOp()
{
    d->dab.clear();
    delete d;
}

KisFixedPaintDeviceSP KisPaintOp::cachedDab()
{
    return cachedDab(d->painter->device()->colorSpace());
}

KisFixedPaintDeviceSP KisPaintOp::cachedDab(const KoColorSpace *cs)
{
    if (!d->dab || *d->dab->colorSpace() != *cs) {
        d->dab = new KisFixedPaintDevice(cs);
    }
    return d->dab;
}

void KisPaintOp::setFanCornersInfo(bool fanCornersEnabled, qreal fanCornersStep)
{
    d->fanCornersEnabled = fanCornersEnabled;
    d->fanCornersStep = fanCornersStep;
}

void KisPaintOp::splitCoordinate(qreal coordinate, qint32 *whole, qreal *fraction)
{
    const qint32 i = qFloor(coordinate);
    const qreal f = coordinate - i;

    *whole = i;
    *fraction = f;
}

std::pair<int, bool> KisPaintOp::doAsynchronousUpdate(QVector<KisRunnableStrokeJobData *> &jobs)
{
    Q_UNUSED(jobs);
    return std::make_pair(kDefaultUpdatePeriodMs, false);
}

QList<KisRenderedDab> KisPaintOp::renderPendingDabsForPreview(int *lastTakenSeqNo)
{
    if (lastTakenSeqNo) {
        *lastTakenSeqNo = -1;
    }

    return QList<KisRenderedDab>();
}

static void paintBezierCurve(KisPaintOp *paintOp,
                             const KisPaintInformation &pi1,
                             const KisVector2D &control1,
                             const KisVector2D &control2,
                             const KisPaintInformation &pi2,
                             KisDistanceInformation *currentDistance
                             )
{
    LineEquation line = LineEquation::Through(toKisVector2D(pi1.pos()), toKisVector2D(pi2.pos()));
    qreal d1 = line.absDistance(control1);
    qreal d2 = line.absDistance(control2);

    if ((d1 < BEZIER_FLATNESS_THRESHOLD && d2 < BEZIER_FLATNESS_THRESHOLD)
            || qIsNaN(d1) || qIsNaN(d2)) {
        paintOp->paintLine(pi1, pi2, currentDistance);
    } else {
        // Midpoint subdivision. See Foley & Van Dam Computer Graphics P.508
        KisVector2D l2 = (toKisVector2D(pi1.pos()) + control1) / 2;
        KisVector2D h = (control1 + control2) / 2;
        KisVector2D l3 = (l2 + h) / 2;
        KisVector2D r3 = (control2 + toKisVector2D(pi2.pos())) / 2;
        KisVector2D r2 = (h + r3) / 2;
        KisVector2D l4 = (l3 + r2) / 2;

        KisPaintInformation middlePI = KisPaintInformation::mix(toQPointF(l4), 0.5, pi1, pi2);

        paintBezierCurve(paintOp, pi1, l2, l3, middlePI, currentDistance);
        paintBezierCurve(paintOp, middlePI, r2, r3, pi2, currentDistance);
    }
}

void KisPaintOp::paintBezierCurve(const KisPaintInformation &pi1,
                                  const QPointF &control1,
                                  const QPointF &control2,
                                  const KisPaintInformation &pi2,
                                  KisDistanceInformation *currentDistance)
{
    return ::paintBezierCurve(this, pi1, toKisVector2D(control1), toKisVector2D(control2), pi2, currentDistance);
}


void KisPaintOp::paintLine(const KisPaintInformation &pi1,
                           const KisPaintInformation &pi2,
                           KisDistanceInformation *currentDistance)
{
    if (d->placesDabs) {
        PlacedDabs placedDabs {*this, *d};
        KisPaintOpUtils::paintLine(placedDabs, pi1, pi2, currentDistance,
                                   d->fanCornersEnabled,
                                   d->fanCornersStep);
        return;
    }
    KisPaintOpUtils::paintLine(*this, pi1, pi2, currentDistance,
                               d->fanCornersEnabled,
                               d->fanCornersStep);
}

void KisPaintOp::setDabPlacement(const QTransform &placement)
{
    d->placesDabs = true;
    d->placement = placement;
    d->placedCount = 0;
}

const QTransform &KisPaintOp::dabPlacement() const
{
    return d->placement;
}

void KisPaintOp::paintAt(const KisPaintInformation& info, KisDistanceInformation *currentDistance)
{
    Q_ASSERT(currentDistance);
    KisPaintInformation pi(info);
    pi.paintAt(*this, currentDistance);
}

void KisPaintOp::updateSpacing(const KisPaintInformation &info,
                               KisDistanceInformation &currentDistance) const
{
    KisPaintInformation pi(info);
    KisSpacingInformation spacingInfo;
    {
        KisPaintInformation::DistanceInformationRegistrar r
            = pi.registerDistanceInformation(&currentDistance);
        spacingInfo = updateSpacingImpl(pi);
    }

    currentDistance.updateSpacing(spacingInfo);
}

void KisPaintOp::updateTiming(const KisPaintInformation &info,
                              KisDistanceInformation &currentDistance) const
{
    KisPaintInformation pi(info);
    KisTimingInformation timingInfo;
    {
        KisPaintInformation::DistanceInformationRegistrar r
            = pi.registerDistanceInformation(&currentDistance);
        timingInfo = updateTimingImpl(pi);
    }

    currentDistance.updateTiming(timingInfo);
}

KisTimingInformation KisPaintOp::updateTimingImpl(const KisPaintInformation &info) const
{
    Q_UNUSED(info);
    return KisTimingInformation();
}

KisPainter* KisPaintOp::painter() const
{
    return d->painter;
}

KisPaintDeviceSP KisPaintOp::source() const
{
    return d->painter->device();
}
