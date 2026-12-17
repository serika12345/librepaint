/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kis_quick_shape_fit.h"

#include <QPolygonF>

#include <cmath>
#include <limits>

namespace {

// Number of evenly spaced samples that describe a stroke during the fit.
const int kSampleCount = 128;

// Distance, in samples, over which the change of direction is measured. The
// rounded corner of a hand-drawn figure fits into this distance.
const int kTurnReach = 5;

// Smallest change of direction that counts as a corner.
const qreal kMinCornerTurn = 35.0 * M_PI / 180.0;

// Change of direction below which two fitted sides are one side.
const qreal kMinSideTurn = 20.0 * M_PI / 180.0;

// Part of the stroke at each end that may overshoot the closing point.
const qreal kMaxOvershoot = 0.15;

const int kMaxCorners = 16;

// Largest deviation from a right angle in a hand-drawn rectangle.
const qreal kRightAngleTolerance = 15.0 * M_PI / 180.0;

// A rectangle this close to the image axes is aligned with them.
const qreal kAxisTolerance = 5.0 * M_PI / 180.0;

// A side this close to an image axis decides the direction of the regular form.
const qreal kLevelSideTolerance = 10.0 * M_PI / 180.0;

qreal dot(const QPointF &a, const QPointF &b) { return a.x() * b.x() + a.y() * b.y(); }
qreal cross(const QPointF &a, const QPointF &b) { return a.x() * b.y() - a.y() * b.x(); }
qreal length(const QPointF &v) { return std::hypot(v.x(), v.y()); }
qreal turn(const QPointF &from, const QPointF &to) { return std::atan2(cross(from, to), dot(from, to)); }

QPointF mean(const QVector<QPointF> &points)
{
    QPointF sum;
    for (const QPointF &point : points) sum += point;
    return sum / points.size();
}

QVector<QPointF> resample(const QVector<QPointF> &points, int count)
{
    QVector<qreal> distance {0.0};
    for (int i = 1; i < points.size(); ++i) {
        distance.append(distance.last() + length(points[i] - points[i - 1]));
    }
    QVector<QPointF> result;
    int segment = 1;
    for (int i = 0; i < count; ++i) {
        const qreal target = distance.last() * i / (count - 1);
        while (segment < points.size() - 1 && distance[segment] < target) ++segment;
        const qreal step = distance[segment] - distance[segment - 1];
        const qreal t = step > 0.0 ? qBound(qreal(0.0), (target - distance[segment - 1]) / step, qreal(1.0)) : 0.0;
        result.append(points[segment - 1] + (points[segment] - points[segment - 1]) * t);
    }
    return result;
}

/**
 * Cuts the ends of a closed stroke that run past the point where it closes.
 */
QVector<QPointF> trimOvershoot(const QVector<QPointF> &points)
{
    const int reach = qRound(points.size() * kMaxOvershoot);
    const qreal spacing = length(points[1] - points[0]);
    int head = 0;
    int tail = points.size() - 1;
    qreal best = std::numeric_limits<qreal>::max();
    for (int i = 0; i < reach; ++i) {
        for (int j = 0; j < reach; ++j) {
            const int last = points.size() - 1 - j;
            // A cut has to shorten the gap by more than half of its own length.
            const qreal cost = length(points[i] - points[last]) + 0.5 * spacing * (i + j);
            if (cost < best) {
                best = cost;
                head = i;
                tail = last;
            }
        }
    }
    return points.mid(head, tail - head + 1);
}

qreal distanceToSegment(const QPointF &point, const QPointF &a, const QPointF &b)
{
    const QPointF side = b - a;
    const qreal squared = dot(side, side);
    const qreal t = squared > 0.0 ? qBound(qreal(0.0), dot(point - a, side) / squared, qreal(1.0)) : 0.0;
    return length(point - (a + side * t));
}

qreal meanDistance(const QVector<QPointF> &points, const QVector<QPointF> &outline, bool closed)
{
    const int sides = outline.size() - (closed ? 0 : 1);
    qreal sum = 0.0;
    for (const QPointF &point : points) {
        qreal nearest = std::numeric_limits<qreal>::max();
        for (int i = 0; i < sides; ++i) {
            nearest = qMin(nearest, distanceToSegment(point, outline[i], outline[(i + 1) % outline.size()]));
        }
        sum += nearest;
    }
    return sum / points.size();
}

struct Side {
    QPointF point;
    QPointF direction;
};

Side fitSide(const QVector<QPointF> &points)
{
    const QPointF center = mean(points);
    qreal sxx = 0.0;
    qreal sxy = 0.0;
    qreal syy = 0.0;
    for (const QPointF &point : points) {
        const QPointF offset = point - center;
        sxx += offset.x() * offset.x();
        sxy += offset.x() * offset.y();
        syy += offset.y() * offset.y();
    }
    const qreal angle = 0.5 * std::atan2(2.0 * sxy, sxx - syy);
    QPointF direction(std::cos(angle), std::sin(angle));
    if (dot(direction, points.last() - points.first()) < 0.0) direction = -direction;
    return {center, direction};
}

/**
 * Returns the corner where two sides meet, or the drawn corner when the sides
 * are nearly parallel or meet far away from it.
 */
QPointF meetingPoint(const Side &a, const Side &b, const QPointF &drawn, qreal maxDistance)
{
    const qreal determinant = cross(a.direction, b.direction);
    if (qAbs(determinant) < 0.1) return drawn;
    const QPointF meeting = a.point + a.direction * (cross(b.point - a.point, b.direction) / determinant);
    return length(meeting - drawn) <= maxDistance ? meeting : drawn;
}

QVector<int> findCorners(const QVector<QPointF> &points, bool closed)
{
    const int count = points.size();
    QVector<qreal> turns(count, 0.0);
    for (int i = 0; i < count; ++i) {
        if (!closed && (i < kTurnReach || i >= count - kTurnReach)) continue;
        const QPointF before = points[i] - points[(i + count - kTurnReach) % count];
        const QPointF after = points[(i + kTurnReach) % count] - points[i];
        turns[i] = qAbs(turn(before, after));
    }

    QVector<int> corners;
    for (int i = 0; i < count; ++i) {
        if (turns[i] < kMinCornerTurn) continue;
        bool highest = true;
        for (int offset = -kTurnReach; offset <= kTurnReach && highest; ++offset) {
            const int other = i + offset;
            if (offset == 0 || (!closed && (other < 0 || other >= count))) continue;
            const qreal value = turns[(other + count) % count];
            highest = offset < 0 ? turns[i] > value : turns[i] >= value;
        }
        if (highest) corners.append(i);
    }
    return corners;
}

QVector<QPointF> fitCorners(const QVector<QPointF> &points, const QVector<int> &corners, bool closed, qreal size)
{
    const int count = points.size();
    QVector<int> ends = corners;
    if (!closed) {
        ends.prepend(0);
        ends.append(count - 1);
    }

    QVector<Side> sides;
    const int sideCount = ends.size() - (closed ? 0 : 1);
    for (int i = 0; i < sideCount; ++i) {
        const int first = ends[i];
        int span = ends[(i + 1) % ends.size()] - first;
        if (span <= 0) span += count;
        // Leave the rounded corners out of the fit of the side between them.
        const int margin = qMin(kTurnReach - 1, span / 4);
        QVector<QPointF> samples;
        for (int offset = margin; offset <= span - margin; ++offset) {
            samples.append(points[(first + offset) % count]);
        }
        sides.append(fitSide(samples));
    }

    QVector<QPointF> result;
    for (int i = 0; i < ends.size(); ++i) {
        const QPointF drawn = points[ends[i]];
        if (!closed && (i == 0 || i == ends.size() - 1)) {
            result.append(drawn);
        } else {
            result.append(meetingPoint(sides[(i + sides.size() - 1) % sides.size()], sides[i], drawn, 0.15 * size));
        }
    }
    return result;
}

qreal boundingSize(const QVector<QPointF> &points)
{
    const QRectF bounds = QPolygonF(points).boundingRect();
    return qMax(bounds.width(), bounds.height());
}

QPointF cubicPoint(const QPointF *c, qreal t)
{
    const qreal s = 1.0 - t;
    return c[0] * (s * s * s) + c[1] * (3 * s * s * t) + c[2] * (3 * s * t * t) + c[3] * (t * t * t);
}

/** Least-squares cubic through both ends of the evenly spaced \p points. */
bool fitCubic(const QVector<QPointF> &points, QPointF *c)
{
    c[0] = points.first();
    c[3] = points.last();
    QVector<qreal> parameters;
    for (int i = 0; i < points.size(); ++i) parameters.append(qreal(i) / (points.size() - 1));

    for (int pass = 0; pass < 5; ++pass) {
        qreal a11 = 0.0;
        qreal a12 = 0.0;
        qreal a22 = 0.0;
        QPointF b1;
        QPointF b2;
        for (int i = 0; i < points.size(); ++i) {
            const qreal t = parameters[i];
            const qreal s = 1.0 - t;
            const qreal w1 = 3 * s * s * t;
            const qreal w2 = 3 * s * t * t;
            const QPointF rest = points[i] - c[0] * (s * s * s + w1) - c[3] * (t * t * t + w2);
            a11 += w1 * w1;
            a12 += w1 * w2;
            a22 += w2 * w2;
            b1 += rest * w1;
            b2 += rest * w2;
        }
        const qreal determinant = a11 * a22 - a12 * a12;
        if (!(qAbs(determinant) > 1e-12)) return false;
        c[1] = c[0] + (b1 * a22 - b2 * a12) / determinant;
        c[2] = c[3] + (b2 * a11 - b1 * a12) / determinant;

        // Move each sample to the parameter of its nearest curve point.
        for (int i = 1; i < points.size() - 1; ++i) {
            const qreal t = parameters[i];
            const qreal s = 1.0 - t;
            const QPointF offset = cubicPoint(c, t) - points[i];
            const QPointF d1 = (c[1] - c[0]) * (3 * s * s) + (c[2] - c[1]) * (6 * s * t) + (c[3] - c[2]) * (3 * t * t);
            const QPointF d2 = (c[2] - c[1] * 2 + c[0]) * (6 * s) + (c[3] - c[2] * 2 + c[1]) * (6 * t);
            const qreal slope = dot(d1, d1) + dot(offset, d2);
            if (slope > 1e-9) parameters[i] = qBound(qreal(0.0), t - dot(offset, d1) / slope, qreal(1.0));
        }
    }
    return std::isfinite(c[1].x()) && std::isfinite(c[1].y()) && std::isfinite(c[2].x()) && std::isfinite(c[2].y());
}

QVector<QPointF> flatten(const QPainterPath &path)
{
    QVector<QPointF> result;
    for (int i = 0; i < path.elementCount(); ++i) {
        const QPainterPath::Element element = path.elementAt(i);
        if (element.type == QPainterPath::CurveToElement) {
            const QPointF curve[] = {result.last(), element, path.elementAt(i + 1), path.elementAt(i + 2)};
            for (int step = 1; step <= 16; ++step) result.append(cubicPoint(curve, step / 16.0));
            i += 2;
        } else {
            result.append(element);
        }
    }
    return result;
}

} // namespace

KisQuickShapeFit::Polygon KisQuickShapeFit::fitPolygon(const QVector<QPointF> &points, bool closed)
{
    Polygon result;
    result.closed = closed;
    if (points.size() < 5) return result;

    QVector<QPointF> samples = resample(points, kSampleCount);
    if (closed) {
        samples = trimOvershoot(samples);
        samples.append(samples.first());
        samples = resample(samples, kSampleCount + 1);
        // The last sample repeats the first one of the closed outline.
        samples.removeLast();
    }

    const qreal size = boundingSize(samples);
    QVector<int> corners = findCorners(samples, closed);
    const int minCorners = closed ? 3 : 1;
    while (corners.size() >= minCorners && corners.size() <= kMaxCorners) {
        const QVector<QPointF> fitted = fitCorners(samples, corners, closed, size);

        // Drop the flattest corner until every corner turns the outline.
        int flattest = -1;
        qreal smallest = kMinSideTurn;
        for (int i = 0; i < corners.size(); ++i) {
            const int at = closed ? i : i + 1;
            const QPointF before = fitted[at] - fitted[(at + fitted.size() - 1) % fitted.size()];
            const QPointF after = fitted[(at + 1) % fitted.size()] - fitted[at];
            const qreal angle = qAbs(turn(before, after));
            if (angle < smallest) {
                smallest = angle;
                flattest = i;
            }
        }
        if (flattest >= 0) {
            corners.removeAt(flattest);
            continue;
        }

        result.corners = fitted;
        result.error = meanDistance(samples, fitted, closed);
        break;
    }
    return result;
}

KisQuickShapeFit::Arc KisQuickShapeFit::fitArc(const QVector<QPointF> &points)
{
    Arc result;
    if (points.size() < 5) return result;

    const QVector<QPointF> samples = resample(points, kSampleCount);
    const QPointF start = samples.first();
    const QPointF end = samples.last();
    const QPointF chord = end - start;
    const qreal half = length(chord) / 2.0;
    if (half < 1.0) return result;
    const QPointF along = chord / (2.0 * half);
    const QPointF normal(-along.y(), along.x());
    const QPointF middle = (start + end) / 2.0;

    // Circles through both ends have one free value, the position of their
    // center on the perpendicular through the middle of the chord.
    qreal numerator = 0.0;
    qreal denominator = 0.0;
    qreal side = 0.0;
    for (const QPointF &point : samples) {
        const qreal x = dot(point - middle, along);
        const qreal y = dot(point - middle, normal);
        numerator += y * (x * x + y * y - half * half);
        denominator += 2.0 * y * y;
        side += y;
    }
    if (!(denominator > 0.0)) return result;
    const qreal center = numerator / denominator;
    const qreal height = center + (side < 0.0 ? -1.0 : 1.0) * std::hypot(center, half);
    const QPainterPath circle = circularArc(start, end, height);
    const qreal circleError = meanDistance(samples, flatten(circle), false);

    QPointF c[4];
    QPainterPath curve;
    qreal curveError = std::numeric_limits<qreal>::max();
    if (fitCubic(samples, c)) {
        // Both handles on one side of the chord exclude a wave.
        const qreal first = dot(c[1] - start, normal);
        const qreal second = dot(c[2] - end, normal);
        if (first * second > 0.0) {
            curve.moveTo(start);
            curve.cubicTo(c[1], c[2], end);
            curveError = meanDistance(samples, flatten(curve), false);
        }
    }

    if (curve.isEmpty() || circleError <= qMax(1.5 * curveError, 0.01 * boundingSize(samples))) {
        result.path = circle;
        result.height = height;
        result.error = circleError;
    } else {
        result.path = curve;
        result.height = dot(cubicPoint(c, 0.5) - middle, normal);
        result.error = curveError;
    }
    return result;
}

QPainterPath KisQuickShapeFit::circularArc(const QPointF &start, const QPointF &end, qreal height)
{
    QPainterPath path;
    path.moveTo(start);
    const QPointF chord = end - start;
    const qreal half = length(chord) / 2.0;
    if (half <= 0.0 || qAbs(height) < 1e-6 * half) {
        path.lineTo(end);
        return path;
    }

    const QPointF normal = QPointF(-chord.y(), chord.x()) / (2.0 * half);
    const qreal radius = (height * height + half * half) / (2.0 * height);
    const QPointF center = (start + end) / 2.0 + normal * (height - radius);
    const qreal sweep = -4.0 * std::atan(height / half);

    const int pieces = qMax(1, int(std::ceil(qAbs(sweep) / (M_PI / 4.0))));
    const qreal step = sweep / pieces;
    const qreal handle = 4.0 / 3.0 * std::tan(step / 4.0);
    const QPointF offset = start - center;
    const auto rotated = [&offset](qreal angle) {
        return QPointF(offset.x() * std::cos(angle) - offset.y() * std::sin(angle),
                       offset.x() * std::sin(angle) + offset.y() * std::cos(angle));
    };
    for (int i = 0; i < pieces; ++i) {
        const QPointF from = rotated(step * i);
        const QPointF to = rotated(step * (i + 1));
        path.cubicTo(center + from + QPointF(-from.y(), from.x()) * handle,
                     center + to - QPointF(-to.y(), to.x()) * handle,
                     i == pieces - 1 ? end : center + to);
    }
    return path;
}

QVector<QPointF> KisQuickShapeFit::squareCorners(const QVector<QPointF> &corners)
{
    if (corners.size() != 4) return corners;

    const qreal winding = turn(corners[1] - corners[0], corners[2] - corners[1]) < 0.0 ? -1.0 : 1.0;
    QPointF direction;
    for (int i = 0; i < 4; ++i) {
        const QPointF side = corners[(i + 1) % 4] - corners[i];
        const QPointF next = corners[(i + 2) % 4] - corners[(i + 1) % 4];
        if (qAbs(turn(side, next) * winding - M_PI / 2.0) > kRightAngleTolerance) return corners;
        // Turn every side back onto the first one; longer sides weigh more.
        const qreal back = -winding * i * M_PI / 2.0;
        direction += QPointF(side.x() * std::cos(back) - side.y() * std::sin(back),
                             side.x() * std::sin(back) + side.y() * std::cos(back));
    }

    qreal angle = std::atan2(direction.y(), direction.x());
    const qreal axis = std::round(angle / (M_PI / 2.0)) * (M_PI / 2.0);
    if (qAbs(angle - axis) <= kAxisTolerance) angle = axis;

    const QPointF center = mean(corners);
    const QPointF u(std::cos(angle), std::sin(angle));
    const QPointF v = QPointF(-u.y(), u.x()) * winding;
    const QPointF halfU = u * (dot(corners[1] - corners[0] + corners[2] - corners[3], u) / 4.0);
    const QPointF halfV = v * (dot(corners[2] - corners[1] + corners[3] - corners[0], v) / 4.0);
    return {center - halfU - halfV, center + halfU - halfV, center + halfU + halfV, center - halfU + halfV};
}

QVector<QPointF> KisQuickShapeFit::regularPolygon(const QVector<QPointF> &corners)
{
    const int count = corners.size();
    const QPointF center = mean(corners);
    qreal sideLength = 0.0;
    qreal area = 0.0;
    for (int i = 0; i < count; ++i) {
        const QPointF next = corners[(i + 1) % count];
        area += cross(corners[i] - center, next - center);
        sideLength = qMax(sideLength, length(next - corners[i]));
    }

    // Turn every corner back onto the first one to find the orientation that
    // is closest to the drawn corners.
    const qreal winding = area < 0.0 ? -1.0 : 1.0;
    QPointF direction;
    for (int i = 0; i < count; ++i) {
        const QPointF offset = corners[i] - center;
        const qreal back = -winding * 2.0 * M_PI * i / count;
        direction += QPointF(offset.x() * std::cos(back) - offset.y() * std::sin(back),
                             offset.x() * std::sin(back) + offset.y() * std::cos(back));
    }
    qreal first = std::atan2(direction.y(), direction.x());

    // A nearly level or upright side was meant to be one.
    qreal nearest = kLevelSideTolerance;
    for (int i = 0; i < count; ++i) {
        const QPointF side = corners[(i + 1) % count] - corners[i];
        const qreal angle = std::atan2(side.y(), side.x());
        const qreal deviation = qAbs(std::remainder(angle, M_PI / 2.0));
        if (deviation < nearest) {
            nearest = deviation;
            first = angle - winding * (M_PI / 2.0 + M_PI / count + 2.0 * M_PI * i / count);
        }
    }
    const qreal radius = sideLength / (2.0 * std::sin(M_PI / count));
    QVector<QPointF> result;
    for (int i = 0; i < count; ++i) {
        const qreal angle = first + winding * 2.0 * M_PI * i / count;
        result.append(center + QPointF(std::cos(angle), std::sin(angle)) * radius);
    }
    return result;
}
