/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_QUICK_SHAPE_FIT_H
#define KIS_QUICK_SHAPE_FIT_H

#include <QPainterPath>
#include <QPointF>
#include <QVector>

/**
 * Corner and curve fits used by KisQuickShape::recognize().
 *
 * Every fit reports the mean distance between the drawn samples and the fitted
 * outline in image pixels, so that the caller can compare different shapes.
 */
namespace KisQuickShapeFit
{

struct Polygon {
    QVector<QPointF> corners;
    bool closed {false};
    qreal error {0.0};

    bool isValid() const { return corners.size() >= 3; }
};

struct Arc {
    QPainterPath path;
    /// Signed distance from the middle of the chord to the arc.
    qreal height {0.0};
    qreal error {0.0};

    bool isValid() const { return !path.isEmpty(); }
};

/**
 * Fits straight sides between the sharp corners of \p points. A closed polygon
 * has at least three corners. The corners of an open one include both ends.
 */
Polygon fitPolygon(const QVector<QPointF> &points, bool closed);

/** Fits a curve that bends to one side and keeps both ends of \p points. */
Arc fitArc(const QVector<QPointF> &points);

/** Circular arc from \p start to \p end with the signed \p height over the chord. */
QPainterPath circularArc(const QPointF &start, const QPointF &end, qreal height);

/** Turns nearly right-angled \p corners of a quadrilateral into a rectangle. */
QVector<QPointF> squareCorners(const QVector<QPointF> &corners);

/** Polygon with equal sides and angles at the place and size of \p corners. */
QVector<QPointF> regularPolygon(const QVector<QPointF> &corners);

} // namespace KisQuickShapeFit

#endif // KIS_QUICK_SHAPE_FIT_H
