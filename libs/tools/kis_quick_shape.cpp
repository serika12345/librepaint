/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <kis_quick_shape.h>

#include "kis_quick_shape_fit.h"

#include <QPolygonF>
#include <QTransform>
#include <QtGlobal>

#include <cmath>
#include <limits>

namespace {

// Gestures shorter than this cannot be told apart from a dot and are left
// unsnapped.
const qreal kMinLineLength = 8.0;

// A gesture counts as a line when every sample stays inside the larger of
// these two distances from the chord.
const qreal kLineResidualAbsolute = 3.0;
const qreal kLineResidualRatio = 0.06;

const qreal kMinEllipseRadius = 4.0;

// Mean absolute deviation of the normalized ellipse radius. The samples of a
// hand-drawn ellipse scatter around a value of one.
const qreal kEllipseResidualTolerance = 0.25;

// Largest start-to-end gap, relative to the major diameter, that still counts
// as a closed ellipse.
const qreal kEllipseClosureRatio = 0.5;

// Largest start-to-end gap, relative to the size, of a closed polygon.
const qreal kPolygonClosureRatio = 0.25;

// Largest mean distances, relative to the size, between the samples and the
// outline of a polygon or an arc.
const qreal kPolygonErrorRatio = 0.035;
const qreal kArcErrorRatio = 0.03;

// An unclosed stroke stays an ellipse up to this mean distance, even when an
// arc follows the samples more closely.
const qreal kOpenEllipseErrorRatio = 0.04;

// Angle step of the regular form.
const qreal kAngleStep = M_PI / 12.0;

// Distance between the samples used for the fits, relative to the size
// of the stroke.
const qreal kSampleSpacingRatio = 0.02;

QPointF meanPosition(const QVector<QPointF> &points)
{
    QPointF sum;
    for (const QPointF &point : points) {
        sum += point;
    }
    return sum / points.size();
}

/**
 * Keeps samples that are evenly spread along the stroke. A slow or held pen
 * reports many samples at one place, which would pull the principal axes of
 * the ellipse toward that place.
 */
QVector<QPointF> spreadSamples(const QVector<QPointF> &points)
{
    QPointF low = points.first();
    QPointF high = low;
    for (const QPointF &point : points) {
        low = QPointF(qMin(low.x(), point.x()), qMin(low.y(), point.y()));
        high = QPointF(qMax(high.x(), point.x()), qMax(high.y(), point.y()));
    }
    const qreal spacing = kSampleSpacingRatio * qMax(high.x() - low.x(), high.y() - low.y());

    QVector<QPointF> result {points.first()};
    for (const QPointF &point : points) {
        const QPointF moved = point - result.last();
        if (std::hypot(moved.x(), moved.y()) >= spacing) {
            result.append(point);
        }
    }
    // Open shapes end at the held pen.
    if (result.size() > 1) {
        result.last() = points.last();
    }
    return result;
}

qreal dotProduct(const QPointF &a, const QPointF &b)
{
    return a.x() * b.x() + a.y() * b.y();
}

qreal snapAngle(qreal angle)
{
    return std::round(angle / kAngleStep) * kAngleStep;
}

/** Moves \p end to the nearest angle step around \p start. */
QPointF snapDirection(const QPointF &start, const QPointF &end)
{
    const QPointF offset = end - start;
    const qreal angle = snapAngle(std::atan2(offset.y(), offset.x()));
    const qreal length = std::hypot(offset.x(), offset.y());
    return start + QPointF(std::cos(angle), std::sin(angle)) * length;
}

struct EllipseResidual {
    /// Mean deviation of the normalized radius.
    qreal radius {0.0};
    /// Mean distance in pixels.
    qreal distance {0.0};
};

EllipseResidual meanEllipseResidual(const QVector<QPointF> &points,
                          const QPointF &center,
                          const QPointF &axis,
                          qreal radiusX,
                          qreal radiusY)
{
    const QPointF perpendicular(-axis.y(), axis.x());
    EllipseResidual sum;

    for (const QPointF &point : points) {
        const QPointF offset = point - center;
        const qreal u = dotProduct(offset, axis) / radiusX;
        const qreal v = dotProduct(offset, perpendicular) / radiusY;
        const qreal radius = std::sqrt(u * u + v * v);
        sum.radius += qAbs(radius - 1.0);
        if (radius > 0.0) {
            sum.distance += qAbs(radius - 1.0) / radius * std::hypot(offset.x(), offset.y());
        }
    }

    sum.radius /= points.size();
    sum.distance /= points.size();
    return sum;
}

struct EllipseFit {
    bool valid {false};
    QPointF center;
    qreal radiusX {0.0};
    qreal radiusY {0.0};
    qreal rotation {0.0};
    /// Mean distance in pixels.
    qreal error {0.0};
};

EllipseFit fitEllipse(const QVector<QPointF> &points, qreal chordLength)
{
    EllipseFit result;

    // Principal axes of the samples give a rotated ellipse that follows the
    // direction the user actually drew in.
    const QPointF mean = meanPosition(points);
    qreal sxx = 0.0;
    qreal sxy = 0.0;
    qreal syy = 0.0;

    for (const QPointF &point : points) {
        const QPointF offset = point - mean;
        sxx += offset.x() * offset.x();
        sxy += offset.x() * offset.y();
        syy += offset.y() * offset.y();
    }

    sxx /= points.size();
    sxy /= points.size();
    syy /= points.size();

    const qreal angle = 0.5 * std::atan2(2.0 * sxy, sxx - syy);
    const QPointF axis(std::cos(angle), std::sin(angle));
    const QPointF perpendicular(-axis.y(), axis.x());

    qreal minU = std::numeric_limits<qreal>::max();
    qreal maxU = -std::numeric_limits<qreal>::max();
    qreal minV = std::numeric_limits<qreal>::max();
    qreal maxV = -std::numeric_limits<qreal>::max();

    for (const QPointF &point : points) {
        const QPointF offset = point - mean;
        const qreal u = dotProduct(offset, axis);
        const qreal v = dotProduct(offset, perpendicular);
        minU = qMin(minU, u);
        maxU = qMax(maxU, u);
        minV = qMin(minV, v);
        maxV = qMax(maxV, v);
    }

    const qreal radiusX = (maxU - minU) / 2.0;
    const qreal radiusY = (maxV - minV) / 2.0;

    if (radiusX < kMinEllipseRadius || radiusY < kMinEllipseRadius) {
        return result;
    }

    const qreal size = 2.0 * qMax(radiusX, radiusY);
    if (chordLength > kEllipseClosureRatio * size) {
        return result;
    }

    const QPointF center = mean
        + axis * ((minU + maxU) / 2.0)
        + perpendicular * ((minV + maxV) / 2.0);

    const EllipseResidual residual = meanEllipseResidual(points, center, axis, radiusX, radiusY);
    if (residual.radius > kEllipseResidualTolerance) {
        return result;
    }

    result.valid = true;
    result.center = center;
    result.radiusX = radiusX;
    result.radiusY = radiusY;
    result.rotation = angle;
    result.error = residual.distance;
    return result;
}

} // namespace

KisQuickShape KisQuickShape::recognize(const QVector<QPointF> &samples)
{
    KisQuickShape result;

    if (samples.size() < 2) {
        return result;
    }

    const QPointF start = samples.first();
    const QPointF end = samples.last();
    const QPointF chord = end - start;
    const qreal chordLength = std::hypot(chord.x(), chord.y());

    // Compare against the chord first so that a nearly straight gesture keeps
    // its endsamples instead of the slightly different principal axis.
    if (chordLength >= kMinLineLength) {
        const QPointF direction = chord / chordLength;
        qreal maxDeviation = 0.0;

        for (const QPointF &point : samples) {
            const QPointF offset = point - start;
            const qreal perpendicular = qAbs(-offset.x() * direction.y() + offset.y() * direction.x());
            maxDeviation = qMax(maxDeviation, perpendicular);
        }

        const qreal tolerance = qMax(kLineResidualAbsolute, kLineResidualRatio * chordLength);
        if (maxDeviation <= tolerance) {
            result.m_type = Line;
            result.m_start = start;
            result.m_end = end;
            return result;
        }
    }

    // The other shapes need enough samples to describe their curvature.
    const QVector<QPointF> points = spreadSamples(samples);
    if (points.size() < 5) {
        return result;
    }

    const QRectF bounds = QPolygonF(points).boundingRect();
    const qreal size = qMax(bounds.width(), bounds.height());
    if (size < 2.0 * kMinEllipseRadius) {
        return result;
    }

    const EllipseFit ellipse = fitEllipse(points, chordLength);

    KisQuickShapeFit::Polygon polygon;
    if (chordLength <= kPolygonClosureRatio * size) {
        polygon = KisQuickShapeFit::fitPolygon(points, true);
    }
    if (!polygon.isValid()) {
        polygon = KisQuickShapeFit::fitPolygon(points, false);
    }

    KisQuickShapeFit::Arc arc;
    if (chordLength > kPolygonClosureRatio * size
        && (!ellipse.valid || ellipse.error > kOpenEllipseErrorRatio * size)) {
        arc = KisQuickShapeFit::fitArc(points);
    }

    const bool usePolygon = polygon.isValid() && polygon.error <= kPolygonErrorRatio * size;
    const bool useArc = arc.isValid() && arc.error <= kArcErrorRatio * size;

    if (usePolygon && (!useArc || polygon.error < arc.error)
        && (!ellipse.valid || polygon.error < ellipse.error)) {
        if (!polygon.closed) {
            result.m_type = Polyline;
            result.m_corners = polygon.corners;
            result.m_center = polygon.corners.first();
        } else {
            result.m_type = polygon.corners.size() == 3 ? Triangle
                : polygon.corners.size() == 4           ? Quadrilateral
                                                        : Polygon;
            result.m_corners = KisQuickShapeFit::squareCorners(polygon.corners);
            result.m_regularCorners = KisQuickShapeFit::regularPolygon(result.m_corners);
            result.m_center = meanPosition(result.m_corners);
            const QPointF side = result.m_regularCorners[1] - result.m_regularCorners[0];
            result.m_baseAngle = std::atan2(side.y(), side.x());
        }
        result.m_minScale = qMin(qreal(1.0), qreal(4.0) / size);
        return result;
    }

    if (useArc) {
        result.m_type = Arc;
        result.m_curve = arc.path;
        result.m_center = arc.path.elementAt(0);
        result.m_regularCurve =
            KisQuickShapeFit::circularArc(result.m_center, arc.path.currentPosition(), arc.height);
        const QPointF arcChord = arc.path.currentPosition() - result.m_center;
        result.m_baseAngle = std::atan2(arcChord.y(), arcChord.x());
        result.m_minScale = qMin(qreal(1.0), qreal(4.0) / size);
        return result;
    }

    if (ellipse.valid) {
        result.m_type = Ellipse;
        result.m_center = ellipse.center;
        result.m_radiusX = ellipse.radiusX;
        result.m_radiusY = ellipse.radiusY;
        result.m_rotation = ellipse.rotation;
        // The smallest radius defines how far the ellipse may shrink, so that
        // the shape never collapses into nothing.
        result.m_minScale = qMin(qreal(1.0), qreal(2.0) / qMin(ellipse.radiusX, ellipse.radiusY));
    }
    return result;
}

bool KisQuickShape::isValid() const
{
    return m_type != NoShape;
}

KisQuickShape::ShapeType KisQuickShape::type() const
{
    return m_type;
}

bool KisQuickShape::isClosed() const
{
    return m_type == Ellipse || m_type == Triangle || m_type == Quadrilateral || m_type == Polygon;
}

qreal KisQuickShape::effectiveRotation() const
{
    return m_regular ? snapAngle(m_baseAngle + m_rotation) - m_baseAngle : m_rotation;
}

QVector<QPointF> KisQuickShape::corners() const
{
    QVector<QPointF> result = m_regular && isClosed() ? m_regularCorners : m_corners;
    const qreal rotation = isClosed() ? effectiveRotation() : m_rotation;
    QTransform transform;
    transform.translate(m_center.x(), m_center.y());
    transform.rotateRadians(rotation);
    transform.scale(m_scale, m_scale);
    transform.translate(-m_center.x(), -m_center.y());
    for (QPointF &corner : result) {
        corner = transform.map(corner);
    }

    if (m_regular && !isClosed()) {
        const QVector<QPointF> drawn = result;
        for (int i = 1; i < drawn.size(); ++i) {
            result[i] = snapDirection(result[i - 1], result[i - 1] + drawn[i] - drawn[i - 1]);
        }
    }
    return result;
}

QPainterPath KisQuickShape::path() const
{
    QPainterPath result;
    QTransform transform;
    transform.translate(m_center.x(), m_center.y());

    switch (m_type) {
    case NoShape:
        break;
    case Line:
        result.moveTo(m_start);
        result.lineTo(lineEnd());
        break;
    case Ellipse:
        result.addEllipse(QPointF(), radiusX(), radiusY());
        transform.rotateRadians(m_rotation);
        result = transform.map(result);
        break;
    case Arc:
        transform.rotateRadians(effectiveRotation());
        transform.scale(m_scale, m_scale);
        transform.translate(-m_center.x(), -m_center.y());
        result = transform.map(m_regular ? m_regularCurve : m_curve);
        break;
    case Polyline:
    case Triangle:
    case Quadrilateral:
    case Polygon:
        result.addPolygon(QPolygonF(corners()));
        if (isClosed()) {
            result.closeSubpath();
        }
        break;
    }
    return result;
}

std::optional<QTransform> KisQuickShape::similarity(const QPainterPath &from, const QPainterPath &to)
{
    const int count = from.elementCount();
    if (count > 0 && from == to) return QTransform();
    if (count < 2 || to.elementCount() != count) return std::nullopt;

    const QPointF start = from.elementAt(0);
    int far = 0;
    qreal farthest = 0.0;
    for (int i = 1; i < count; ++i) {
        const QPointF v = QPointF(from.elementAt(i)) - start;
        if (dotProduct(v, v) > farthest) {
            farthest = dotProduct(v, v);
            far = i;
        }
    }
    const QPointF v = QPointF(from.elementAt(far)) - start;
    const QPointF w = QPointF(to.elementAt(far)) - QPointF(to.elementAt(0));
    if (farthest < 1.0 || dotProduct(w, w) < 1e-6) return std::nullopt;

    const qreal a = dotProduct(v, w) / farthest;
    const qreal b = (v.x() * w.y() - v.y() * w.x()) / farthest;
    QTransform result(a, b, -b, a, 0, 0);
    const QPointF offset = QPointF(to.elementAt(0)) - result.map(start);
    result = QTransform(a, b, -b, a, offset.x(), offset.y());

    const qreal tolerance = 0.25;
    for (int i = 0; i < count; ++i) {
        if (from.elementAt(i).type != to.elementAt(i).type) return std::nullopt;
        const QPointF d = result.map(QPointF(from.elementAt(i))) - QPointF(to.elementAt(i));
        if (std::hypot(d.x(), d.y()) > tolerance) return std::nullopt;
    }
    return result;
}

QPointF KisQuickShape::lineStart() const
{
    return m_start;
}

QPointF KisQuickShape::lineEnd() const
{
    return m_regular ? snapDirection(m_start, m_end) : m_end;
}

QPointF KisQuickShape::pivot() const
{
    return m_center;
}

QPointF KisQuickShape::center() const
{
    return m_center;
}

qreal KisQuickShape::radiusX() const
{
    return (m_regular ? qMax(m_radiusX, m_radiusY) : m_radiusX) * m_scale;
}

qreal KisQuickShape::radiusY() const
{
    return (m_regular ? qMax(m_radiusX, m_radiusY) : m_radiusY) * m_scale;
}

qreal KisQuickShape::rotation() const
{
    return m_rotation;
}

void KisQuickShape::setRegular(bool value)
{
    m_regular = value;
}

bool KisQuickShape::isRegular() const
{
    return m_regular;
}

bool KisQuickShape::setLineEnd(const QPointF &position)
{
    if (m_type != Line || position == m_end) {
        return false;
    }

    m_end = position;
    return true;
}

bool KisQuickShape::setScale(qreal factor)
{
    if (!isValid() || m_type == Line || !(factor > 0.0)) {
        return false;
    }

    const qreal scale = qBound(m_minScale, factor, qreal(100.0));

    if (qFuzzyCompare(scale, m_scale)) {
        return false;
    }

    m_scale = scale;
    return true;
}

qreal KisQuickShape::scale() const
{
    return m_scale;
}

bool KisQuickShape::setRotation(qreal angle)
{
    if (!isValid() || m_type == Line || !std::isfinite(angle)) {
        return false;
    }

    const qreal rotation = std::remainder(angle, 2.0 * M_PI);
    if (qAbs(rotation - m_rotation) < 1e-9) {
        return false;
    }

    m_rotation = rotation;
    return true;
}

void KisQuickShapeTracker::begin(const QPointF &position)
{
    reset();
    m_points.append(position);
    m_holdAnchor = position;
    m_referencePoint = position;
    m_lastAdjustPosition = position;
    m_tracking = true;
}

bool KisQuickShapeTracker::extend(const QPointF &position)
{
    if (!m_tracking) {
        return false;
    }

    m_points.append(position);

    const QPointF moved = position - m_holdAnchor;
    if (std::hypot(moved.x(), moved.y()) <= m_holdSlop) {
        return false;
    }

    m_holdAnchor = position;
    return true;
}

void KisQuickShapeTracker::reset()
{
    m_points.clear();
    m_holdAnchor = QPointF();
    m_referencePoint = QPointF();
    m_lastAdjustPosition = QPointF();
    m_referenceRotation = 0.0;
    m_shape = KisQuickShape();
    m_tracking = false;
}

bool KisQuickShapeTracker::isTracking() const
{
    return m_tracking;
}

bool KisQuickShapeTracker::recognize()
{
    if (!m_tracking) {
        return false;
    }

    const KisQuickShape shape = KisQuickShape::recognize(m_points);
    if (!shape.isValid()) {
        return false;
    }

    m_shape = shape;
    m_referencePoint = m_points.last();
    m_lastAdjustPosition = m_points.last();
    m_referenceRotation = shape.rotation();
    m_tracking = false;
    return true;
}

const KisQuickShape &KisQuickShapeTracker::shape() const
{
    return m_shape;
}

void KisQuickShapeTracker::restore(const KisQuickShape &shape)
{
    reset();
    m_shape = shape;
}

bool KisQuickShapeTracker::setRegular(bool regular)
{
    if (!m_shape.isValid() || m_shape.isRegular() == regular) {
        return false;
    }

    m_shape.setRegular(regular);
    return true;
}

bool KisQuickShapeTracker::adjustTo(const QPointF &position)
{
    if (!m_shape.isValid()) {
        return false;
    }

    if (m_shape.type() == KisQuickShape::Line) {
        return m_shape.setLineEnd(position);
    }

    // Ignore the hand tremor that keeps the pointer inside the hold slop, so
    // that the shape is not rebuilt for every incoming event.
    const QPointF moved = position - m_lastAdjustPosition;
    if (std::hypot(moved.x(), moved.y()) <= m_holdSlop) {
        return false;
    }

    m_lastAdjustPosition = position;

    const QPointF center = m_shape.pivot();
    const QPointF reference = m_referencePoint - center;
    const QPointF current = position - center;
    const qreal referenceDistance = std::hypot(reference.x(), reference.y());
    const qreal currentDistance = std::hypot(current.x(), current.y());

    if (referenceDistance < 1.0) {
        return false;
    }

    const bool scaled = m_shape.setScale(currentDistance / referenceDistance);
    bool rotated = false;
    if (currentDistance > 1e-3) {
        const qreal angle = std::atan2(reference.x() * current.y() - reference.y() * current.x(),
                                      dotProduct(reference, current));
        rotated = m_shape.setRotation(m_referenceRotation + angle);
    }
    return scaled || rotated;
}

void KisQuickShapeTracker::setHoldSlop(qreal slop)
{
    m_holdSlop = qMax(qreal(0.0), slop);
}

int KisQuickShapeTracker::pointCount() const
{
    return m_points.size();
}
