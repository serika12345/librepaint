/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "kis_quick_shape.h"

#include <QRandomGenerator>
#include <QTest>

#include <cmath>

namespace {

QVector<QPointF> straightLine(const QPointF &start, const QPointF &end, int samples)
{
    QVector<QPointF> points;
    for (int i = 0; i < samples; ++i) {
        const qreal t = qreal(i) / (samples - 1);
        points.append(start + (end - start) * t);
    }
    return points;
}

QVector<QPointF> ellipseSamples(const QPointF &center,
                                qreal radiusX,
                                qreal radiusY,
                                qreal rotation,
                                int samples)
{
    const QPointF axis(std::cos(rotation), std::sin(rotation));
    const QPointF perpendicular(-axis.y(), axis.x());

    QVector<QPointF> points;
    for (int i = 0; i < samples; ++i) {
        const qreal t = 2.0 * M_PI * qreal(i) / samples;
        points.append(center
                      + axis * (radiusX * std::cos(t))
                      + perpendicular * (radiusY * std::sin(t)));
    }
    return points;
}

/** Adds the slow waver and the fine jitter of a hand to \p points. */
QVector<QPointF> drawnByHand(const QVector<QPointF> &points, qreal size, QRandomGenerator &random)
{
    const auto phase = [&random] { return random.generateDouble() * 2.0 * M_PI; };
    const qreal px = phase();
    const qreal py = phase();
    const qreal waves = 2.0 + 3.0 * random.generateDouble();
    QVector<QPointF> result;
    for (int i = 0; i < points.size(); ++i) {
        const qreal t = waves * 2.0 * M_PI * i / points.size();
        result.append(points[i]
                      + QPointF(std::sin(t + px), std::sin(t + py)) * (0.012 * size)
                      + QPointF(random.generateDouble() - 0.5, random.generateDouble() - 0.5) * 0.8);
    }
    return result;
}

/**
 * Samples an outline with rounded corners. A closed outline starts at
 * \p start of its first side and ends at \p end of the whole way round, so
 * that it leaves a gap below one and overshoots above one.
 */
QVector<QPointF> outlineSamples(const QVector<QPointF> &corners, bool closed, qreal start, qreal end)
{
    const int sides = corners.size() - (closed ? 0 : 1);
    qreal total = 0.0;
    QVector<qreal> lengths;
    for (int i = 0; i < sides; ++i) {
        const QPointF side = corners[(i + 1) % corners.size()] - corners[i];
        lengths.append(std::hypot(side.x(), side.y()));
        total += lengths.last();
    }
    const auto at = [&](qreal distance) {
        if (closed) distance = std::fmod(distance + total, total);
        distance = qBound(qreal(0.0), distance, total);
        int side = 0;
        while (side < sides - 1 && distance > lengths[side]) distance -= lengths[side++];
        return corners[side] + (corners[(side + 1) % corners.size()] - corners[side]) * (distance / lengths[side]);
    };
    const qreal rounding = 0.012 * total;
    QVector<QPointF> points;
    const int count = 240;
    for (int i = 0; i < count; ++i) {
        const qreal distance = start * lengths.first() + end * total * i / (count - 1);
        points.append((at(distance - rounding) + at(distance) + at(distance + rounding)) / 3.0);
    }
    return points;
}

QVector<QPointF> placed(const QVector<QPointF> &points, qreal size, qreal angle, const QPointF &offset)
{
    QVector<QPointF> result;
    for (const QPointF &point : points) {
        result.append(offset + QPointF(point.x() * std::cos(angle) - point.y() * std::sin(angle),
                                       point.x() * std::sin(angle) + point.y() * std::cos(angle)) * size);
    }
    return result;
}

qreal distance(const QPointF &a, const QPointF &b) { return std::hypot(a.x() - b.x(), a.y() - b.y()); }

qreal nearestCorner(const QVector<QPointF> &corners, const QPointF &point)
{
    qreal nearest = 1e9;
    for (const QPointF &corner : corners) nearest = qMin(nearest, distance(corner, point));
    return nearest;
}

KisQuickShapeTracker heldTracker(const QVector<QPointF> &points)
{
    KisQuickShapeTracker tracker;
    tracker.begin(points.first());
    for (int i = 1; i < points.size(); ++i) tracker.extend(points[i]);
    tracker.recognize();
    return tracker;
}

/** Angle of the side from \p a to \p b, as distance to the next 15 degree step. */
qreal stepError(const QPointF &a, const QPointF &b)
{
    return qAbs(std::remainder(std::atan2(b.y() - a.y(), b.x() - a.x()), M_PI / 12.0));
}

const QVector<QPointF> Rectangle {{0, 0}, {1, 0}, {1, 0.6}, {0, 0.6}};
const QVector<QPointF> Trapezoid {{0.25, 0}, {0.75, 0}, {1, 0.6}, {0, 0.6}};
const QVector<QPointF> Scalene {{0, 0}, {1, 0.1}, {0.3, 0.7}};

} // namespace

Q_DECLARE_METATYPE(KisQuickShape::ShapeType)

class KisQuickShapeContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void recognizesStraightLines();
    void recognizesTwoSampleLine();
    void recognizesWobblyLine();
    void recognizesEllipse();
    void heldSamplesKeepTheEllipseRotation();
    void circleSnapKeepsLargestRadius();
    void recognizesDrawnShapes_data();
    void recognizesDrawnShapes();
    void fitsCornersOfPolygons();
    void recognizesArc();
    void rejectsWaveAndSpiral();
    void regularFormsKeepPlaceAndSize();
    void regularLineAndPolylineFollowAngleSteps();
    void trackerMovesOpenShapesAboutTheirStart();
    void trackerScalesPolygonAboutItsCenter();
    void similarityFollowsEditsOnly();
    void rejectsShortGesture();
    void trackerRestartsHoldAfterMovement();
    void trackerRecognizesHeldGesture();
    void trackerMovesLineEndpointWithThePointer();
    void trackerScalesEllipseAboutItsCenter();
    void trackerRotatesAndScalesEllipse_data();
    void trackerRotatesAndScalesEllipse();
    void trackerSwitchesAFinishedShape();
};

void KisQuickShapeContractTest::recognizesStraightLines()
{
    const KisQuickShape horizontal =
        KisQuickShape::recognize(straightLine(QPointF(10.0, 20.0), QPointF(210.0, 20.0), 16));
    QCOMPARE(horizontal.type(), KisQuickShape::Line);
    QCOMPARE(horizontal.lineStart(), QPointF(10.0, 20.0));
    QCOMPARE(horizontal.lineEnd(), QPointF(210.0, 20.0));

    const KisQuickShape diagonal =
        KisQuickShape::recognize(straightLine(QPointF(0.0, 0.0), QPointF(120.0, 90.0), 24));
    QCOMPARE(diagonal.type(), KisQuickShape::Line);
}

void KisQuickShapeContractTest::recognizesTwoSampleLine()
{
    // A short drag with few move events still describes a straight gesture.
    const KisQuickShape shape =
        KisQuickShape::recognize(QVector<QPointF>{QPointF(20.0, 20.0), QPointF(120.0, 60.0)});
    QCOMPARE(shape.type(), KisQuickShape::Line);
    QCOMPARE(shape.lineEnd(), QPointF(120.0, 60.0));
}

void KisQuickShapeContractTest::recognizesWobblyLine()
{
    QVector<QPointF> points;
    for (int i = 0; i < 40; ++i) {
        const qreal x = 20.0 + 8.0 * i;
        const qreal wobble = (i % 2 == 0) ? 1.5 : -1.5;
        points.append(QPointF(x, 100.0 + wobble));
    }

    const KisQuickShape shape = KisQuickShape::recognize(points);
    QCOMPARE(shape.type(), KisQuickShape::Line);
}

void KisQuickShapeContractTest::recognizesEllipse()
{
    const QVector<QPointF> points =
        ellipseSamples(QPointF(150.0, 90.0), 80.0, 40.0, 0.0, 64);
    const KisQuickShape shape = KisQuickShape::recognize(points);

    QCOMPARE(shape.type(), KisQuickShape::Ellipse);
    QVERIFY(qAbs(shape.center().x() - 150.0) < 1.0);
    QVERIFY(qAbs(shape.center().y() - 90.0) < 1.0);
    QVERIFY(qAbs(shape.radiusX() - 80.0) < 1.0);
    QVERIFY(qAbs(shape.radiusY() - 40.0) < 1.0);

    const QVector<QPointF> rotated =
        ellipseSamples(QPointF(0.0, 0.0), 70.0, 25.0, M_PI / 6.0, 64);
    const KisQuickShape rotatedShape = KisQuickShape::recognize(rotated);
    QCOMPARE(rotatedShape.type(), KisQuickShape::Ellipse);
    QVERIFY(qAbs(rotatedShape.rotation() - M_PI / 6.0) < 0.05);
}

/*
 * Consumer: The freehand brush that recognizes a held stroke.
 * Operation: Draws a rotated ellipse that starts between its axes, then holds
 * the pen at the end while the digitizer keeps sending samples with tremor.
 * Observable result: The fitted ellipse keeps the drawn rotation and radii.
 * Failure impact: The figure turns away from the drawn ellipse, more so the
 * higher the report rate of the pen is.
 */
void KisQuickShapeContractTest::heldSamplesKeepTheEllipseRotation()
{
    const qreal rotation = 0.5;
    const QVector<QPointF> ring = ellipseSamples(QPointF(300.0, 300.0), 120.0, 80.0, rotation, 120);
    QVector<QPointF> points;
    for (int i = 0; i < ring.size(); ++i) {
        points.append(ring.at((i + 15) % ring.size()));
    }
    const QPointF held = points.last();
    for (int i = 0; i < 180; ++i) {
        points.append(held + QPointF(0.4 * ((i % 3) - 1), 0.4 * ((i % 2) ? 1 : -1)));
    }

    const KisQuickShape shape = KisQuickShape::recognize(points);
    QCOMPARE(shape.type(), KisQuickShape::Ellipse);
    QVERIFY2(qAbs(shape.rotation() - rotation) < 0.03,
             qPrintable(QStringLiteral("rotation %1").arg(shape.rotation())));
    QVERIFY(qAbs(shape.radiusX() - 120.0) < 2.0);
    QVERIFY(qAbs(shape.radiusY() - 80.0) < 2.0);
}

void KisQuickShapeContractTest::circleSnapKeepsLargestRadius()
{
    const QVector<QPointF> points =
        ellipseSamples(QPointF(0.0, 0.0), 100.0, 30.0, 0.0, 64);
    const KisQuickShape shape = KisQuickShape::recognize(points);
    QCOMPARE(shape.type(), KisQuickShape::Ellipse);
    QVERIFY(!shape.isRegular());
    QVERIFY(qAbs(shape.radiusX() - 100.0) < 1.5);
    QVERIFY(qAbs(shape.radiusY() - 30.0) < 1.5);

    KisQuickShape circle = shape;
    circle.setRegular(true);
    QVERIFY(qAbs(circle.radiusX() - 100.0) < 1.5);
    QVERIFY(qAbs(circle.radiusY() - 100.0) < 1.5);

    circle.setRegular(false);
    QVERIFY(qAbs(circle.radiusY() - 30.0) < 1.5);
}

void KisQuickShapeContractTest::recognizesDrawnShapes_data()
{
    QTest::addColumn<QVector<QPointF>>("outline");
    QTest::addColumn<bool>("closed");
    QTest::addColumn<KisQuickShape::ShapeType>("type");

    QTest::newRow("rectangle") << Rectangle << true << KisQuickShape::Quadrilateral;
    QTest::newRow("square") << QVector<QPointF>{{0, 0}, {1, 0}, {1, 1}, {0, 1}} << true << KisQuickShape::Quadrilateral;
    QTest::newRow("trapezoid") << Trapezoid << true << KisQuickShape::Quadrilateral;
    QTest::newRow("diamond") << QVector<QPointF>{{0.5, 0}, {0.9, 0.6}, {0.5, 1.2}, {0.1, 0.6}} << true
                             << KisQuickShape::Quadrilateral;
    QTest::newRow("triangle") << Scalene << true << KisQuickShape::Triangle;
    QTest::newRow("equilateral") << QVector<QPointF>{{0, 0}, {1, 0}, {0.5, 0.866}} << true << KisQuickShape::Triangle;
    QVector<QPointF> pentagon;
    QVector<QPointF> star;
    for (int i = 0; i < 5; ++i) {
        pentagon.append(QPointF(std::cos(i * 0.4 * M_PI), std::sin(i * 0.4 * M_PI)) * 0.6);
    }
    for (int i = 0; i < 10; ++i) {
        star.append(QPointF(std::cos(i * 0.2 * M_PI), std::sin(i * 0.2 * M_PI)) * (i % 2 ? 0.3 : 0.7));
    }
    QTest::newRow("pentagon") << pentagon << true << KisQuickShape::Polygon;
    QTest::newRow("star") << star << true << KisQuickShape::Polygon;
    QTest::newRow("corner") << QVector<QPointF>{{0, 0}, {1, 0}, {1, 0.8}} << false << KisQuickShape::Polyline;
    QTest::newRow("zigzag") << QVector<QPointF>{{0, 0}, {0.3, 0.6}, {0.6, 0}, {0.9, 0.6}} << false
                            << KisQuickShape::Polyline;
    QTest::newRow("circle") << ellipseSamples(QPointF(), 0.5, 0.5, 0.0, 90) << true << KisQuickShape::Ellipse;
    QTest::newRow("ellipse") << ellipseSamples(QPointF(), 0.6, 0.35, 0.0, 90) << true << KisQuickShape::Ellipse;
    QTest::newRow("flat-ellipse") << ellipseSamples(QPointF(), 0.6, 0.15, 0.0, 90) << true << KisQuickShape::Ellipse;
    QVector<QPointF> quarter;
    QVector<QPointF> bow;
    QVector<QPointF> horseshoe;
    for (int i = 0; i <= 60; ++i) {
        const qreal t = i / 60.0;
        quarter.append(QPointF(std::cos(t * M_PI / 2), std::sin(t * M_PI / 2)));
        bow.append(QPointF(1.2 * t, 1.2 * t * t));
        horseshoe.append(QPointF(std::cos(t * M_PI * 1.3), std::sin(t * M_PI * 1.3)) * 0.6);
    }
    QTest::newRow("quarter-circle") << quarter << false << KisQuickShape::Arc;
    QTest::newRow("uneven-bow") << bow << false << KisQuickShape::Arc;
    QTest::newRow("horseshoe") << horseshoe << false << KisQuickShape::Arc;
}

/*
 * Consumer: The freehand brush that recognizes a held stroke.
 * Operation: Draws each figure with rounded corners, a wavering hand, any
 * rotation and size, and an end that misses or passes the start.
 * Observable result: The recognized shape is the drawn one.
 * Failure impact: The stroke turns into another figure, or a drawn circle
 * turns into a polygon.
 */
void KisQuickShapeContractTest::recognizesDrawnShapes()
{
    QFETCH(QVector<QPointF>, outline);
    QFETCH(bool, closed);
    QFETCH(KisQuickShape::ShapeType, type);

    QRandomGenerator random(7);
    QMap<int, int> types;
    const int runs = 200;
    for (int run = 0; run < runs; ++run) {
        const qreal size = 60.0 + 900.0 * random.generateDouble();
        const qreal start = closed && run % 2 ? random.generateDouble() : 0.0;
        const qreal end = closed ? 0.94 + 0.11 * random.generateDouble() : 1.0;
        const QVector<QPointF> points =
            placed(outlineSamples(outline, closed, start, end), size, 2 * M_PI * random.generateDouble(), QPointF(500, 400));
        ++types[KisQuickShape::recognize(drawnByHand(points, size, random)).type()];
    }
    QString found;
    for (auto it = types.constBegin(); it != types.constEnd(); ++it) {
        found += QStringLiteral(" type%1=%2").arg(it.key()).arg(it.value());
    }
    QVERIFY2(types.value(type) >= runs * 97 / 100, qPrintable(found));
}

void KisQuickShapeContractTest::fitsCornersOfPolygons()
{
    for (const QVector<QPointF> &outline : {Rectangle, Trapezoid, Scalene}) {
        for (qreal end : {0.95, 1.0, 1.05}) {
            const KisQuickShape shape = KisQuickShape::recognize(
                placed(outlineSamples(outline, true, 0.4, end), 400.0, 0.3, QPointF(500, 400)));
            QVERIFY(shape.isClosed());
            QCOMPARE(shape.corners().size(), outline.size());
            for (const QPointF &corner : placed(outline, 400.0, 0.3, QPointF(500, 400))) {
                QVERIFY2(nearestCorner(shape.corners(), corner) < 6.0,
                         qPrintable(QString::number(nearestCorner(shape.corners(), corner))));
            }
        }
    }

    // A nearly level rectangle becomes a level one with right angles.
    QVector<QPointF> skewed = placed(outlineSamples({{0, 0}, {1, 0.03}, {0.98, 0.6}, {0.02, 0.58}}, true, 0.0, 1.0),
                                     400.0, 0.02, QPointF(500, 400));
    const QVector<QPointF> corners = KisQuickShape::recognize(skewed).corners();
    QCOMPARE(corners.size(), 4);
    for (int i = 0; i < 4; ++i) {
        const QPointF side = corners[(i + 1) % 4] - corners[i];
        QVERIFY(qMin(qAbs(side.x()), qAbs(side.y())) < 1e-6);
    }
}

void KisQuickShapeContractTest::recognizesArc()
{
    // Three quarters of a circle leave a gap that is too wide for an ellipse.
    QVector<QPointF> points;
    for (int i = 0; i < 48; ++i) {
        const qreal t = 1.5 * M_PI * i / 47.0;
        points.append(QPointF(120.0 * std::cos(t), 120.0 * std::sin(t)));
    }
    const KisQuickShape shape = KisQuickShape::recognize(points);
    QCOMPARE(shape.type(), KisQuickShape::Arc);
    QVERIFY(!shape.isClosed());
    const QPainterPath path = shape.path();
    QVERIFY(distance(path.elementAt(0), points.first()) < 0.01);
    QVERIFY(distance(path.currentPosition(), points.last()) < 0.01);
    for (int i = 0; i <= 50; ++i) {
        QVERIFY(qAbs(distance(path.pointAtPercent(i / 50.0), QPointF()) - 120.0) < 1.0);
    }
}

void KisQuickShapeContractTest::rejectsWaveAndSpiral()
{
    QVector<QPointF> wave;
    QVector<QPointF> spiral;
    for (int i = 0; i <= 120; ++i) {
        wave.append(QPointF(3.0 * i, 60.0 * std::sin(i * 2.0 * M_PI / 120.0)));
        const qreal t = i * 4.0 * M_PI / 120.0;
        spiral.append(QPointF(std::cos(t), std::sin(t)) * (20.0 + 12.0 * t));
    }
    QCOMPARE(KisQuickShape::recognize(wave).type(), KisQuickShape::NoShape);
    QCOMPARE(KisQuickShape::recognize(spiral).type(), KisQuickShape::NoShape);
}

/*
 * Consumer: A finger on the canvas or the Shift key during the edit.
 * Operation: Turns the regular form on and off after a rotation.
 * Observable result: All sides are equal, the longest side keeps its length,
 * a side lies on a 15 degree step, and the drawn form returns unchanged.
 * Failure impact: The square or triangle jumps away or the figure is lost.
 */
void KisQuickShapeContractTest::regularFormsKeepPlaceAndSize()
{
    for (const QVector<QPointF> &outline : {Rectangle, Trapezoid, Scalene}) {
        const QVector<QPointF> points =
            placed(outlineSamples(outline, true, 0.0, 1.0), 400.0, 0.5, QPointF(500, 400));
        KisQuickShapeTracker tracker = heldTracker(points);
        const QPointF pivot = tracker.shape().pivot();
        QVERIFY(tracker.adjustTo(pivot + placed({points.last() - pivot}, 1.0, 0.2, QPointF()).first()));
        const QVector<QPointF> drawn = tracker.shape().corners();
        qreal longest = 0.0;
        for (int i = 0; i < drawn.size(); ++i) {
            longest = qMax(longest, distance(drawn[i], drawn[(i + 1) % drawn.size()]));
        }

        QVERIFY(tracker.setRegular(true));
        const QVector<QPointF> regular = tracker.shape().corners();
        QCOMPARE(regular.size(), drawn.size());
        QPointF center;
        for (int i = 0; i < regular.size(); ++i) {
            QVERIFY(qAbs(distance(regular[i], regular[(i + 1) % regular.size()]) - longest) < 0.01);
            center += regular[i] / regular.size();
        }
        QVERIFY(stepError(regular[0], regular[1]) < 1e-6);
        QVERIFY(distance(center, pivot) < 0.01);

        QVERIFY(tracker.setRegular(false));
        QCOMPARE(tracker.shape().corners(), drawn);
    }
}

void KisQuickShapeContractTest::regularLineAndPolylineFollowAngleSteps()
{
    // A triangle on a nearly level base stands level in its regular form.
    KisQuickShapeTracker triangle = heldTracker(
        placed(outlineSamples({{-0.4, 0.35}, {0.5, 0.3}, {-0.1, -0.4}}, true, 0.0, 1.0), 300.0, 0.0, QPointF(300, 300)));
    QCOMPARE(triangle.shape().type(), KisQuickShape::Triangle);
    QVERIFY(triangle.setRegular(true));
    qreal level = 1e9;
    const QVector<QPointF> corners = triangle.shape().corners();
    for (int i = 0; i < 3; ++i) level = qMin(level, qAbs(corners[i].y() - corners[(i + 1) % 3].y()));
    QVERIFY(level < 1e-6);

    KisQuickShapeTracker line = heldTracker(straightLine(QPointF(20, 30), QPointF(220, 45), 30));
    QVERIFY(line.setRegular(true));
    QCOMPARE(line.shape().lineStart(), QPointF(20, 30));
    QVERIFY(qAbs(line.shape().lineEnd().y() - 30.0) < 1e-6);
    QVERIFY(qAbs(line.shape().lineEnd().x() - 20.0 - std::hypot(200.0, 15.0)) < 1e-6);
    QVERIFY(line.adjustTo(QPointF(120, 140)));
    QVERIFY(stepError(line.shape().lineStart(), line.shape().path().currentPosition()) < 1e-6);
    QVERIFY(line.setRegular(false));
    QCOMPARE(line.shape().lineEnd(), QPointF(120, 140));

    KisQuickShapeTracker polyline =
        heldTracker(placed(outlineSamples({{0, 0}, {1, 0.07}, {0.95, 0.8}}, false, 0.0, 1.0), 300.0, 0.0, QPointF(50, 50)));
    QCOMPARE(polyline.shape().type(), KisQuickShape::Polyline);
    const QVector<QPointF> drawn = polyline.shape().corners();
    QVERIFY(polyline.setRegular(true));
    const QVector<QPointF> stepped = polyline.shape().corners();
    QCOMPARE(stepped.size(), 3);
    QCOMPARE(stepped.first(), drawn.first());
    for (int i = 1; i < stepped.size(); ++i) {
        QVERIFY(stepError(stepped[i - 1], stepped[i]) < 1e-6);
        QVERIFY(qAbs(distance(stepped[i - 1], stepped[i]) - distance(drawn[i - 1], drawn[i])) < 1e-6);
    }

    // A bow becomes part of a circle with its chord on an angle step.
    QVector<QPointF> bow;
    for (int i = 0; i <= 60; ++i) bow.append(QPointF(5.0 * i, 0.08 * i * i));
    KisQuickShapeTracker arc = heldTracker(bow);
    QCOMPARE(arc.shape().type(), KisQuickShape::Arc);
    QVERIFY(arc.setRegular(true));
    const QPainterPath path = arc.shape().path();
    QVERIFY(stepError(path.elementAt(0), path.currentPosition()) < 1e-6);
    const QPointF a = path.pointAtPercent(0.25) - path.pointAtPercent(0.0);
    const QPointF b = path.pointAtPercent(0.5) - path.pointAtPercent(0.25);
    const QPointF c = path.pointAtPercent(1.0) - path.pointAtPercent(0.75);
    const QPointF d = path.pointAtPercent(0.75) - path.pointAtPercent(0.5);
    const auto bend = [](const QPointF &u, const QPointF &v) {
        return std::atan2(u.x() * v.y() - u.y() * v.x(), u.x() * v.x() + u.y() * v.y());
    };
    QVERIFY(qAbs(bend(a, b) - bend(d, c)) < 0.01);
}

void KisQuickShapeContractTest::trackerMovesOpenShapesAboutTheirStart()
{
    QVector<QPointF> quarter;
    for (int i = 0; i <= 60; ++i) {
        const qreal t = i * M_PI / 120.0;
        quarter.append(QPointF(300 + 200 * std::cos(t), 300 + 200 * std::sin(t)));
    }
    for (const QVector<QPointF> &points :
         {quarter, outlineSamples({{50, 50}, {350, 60}, {330, 300}}, false, 0.0, 1.0)}) {
        KisQuickShapeTracker tracker = heldTracker(points);
        QVERIFY(tracker.shape().isValid() && !tracker.shape().isClosed());
        for (const QPointF &position : {QPointF(700, 100), QPointF(120, 420)}) {
            QVERIFY(tracker.adjustTo(position));
            QVERIFY(distance(tracker.shape().path().elementAt(0), points.first()) < 0.01);
            QVERIFY(distance(tracker.shape().path().currentPosition(), position) < 0.5);
        }
    }
}

void KisQuickShapeContractTest::trackerScalesPolygonAboutItsCenter()
{
    const QVector<QPointF> points = placed(outlineSamples(Rectangle, true, 0.0, 1.0), 200.0, 0.0, QPointF(300, 300));
    KisQuickShapeTracker tracker = heldTracker(points);
    const QVector<QPointF> drawn = tracker.shape().corners();
    const QPointF pivot = tracker.shape().pivot();
    QVERIFY(tracker.adjustTo(pivot + (points.last() - pivot) * 2.0));
    const QVector<QPointF> scaled = tracker.shape().corners();
    for (int i = 0; i < 4; ++i) {
        QVERIFY(distance(scaled[i], pivot + (drawn[i] - pivot) * 2.0) < 0.01);
    }
    QVERIFY(tracker.adjustTo(pivot + (points.last() - pivot) * 0.0001));
    QVERIFY(tracker.shape().path().boundingRect().width() > 3.0);
}

void KisQuickShapeContractTest::similarityFollowsEditsOnly()
{
    QPainterPath ellipse;
    ellipse.addEllipse(QPointF(300, 200), 120, 70);
    QTransform edit;
    edit.translate(300, 200);
    edit.rotate(37);
    edit.scale(1.7, 1.7);
    edit.translate(-300, -200);
    const auto found = KisQuickShape::similarity(ellipse, edit.map(ellipse));
    QVERIFY(found);
    for (const QPointF &point : {QPointF(0, 0), QPointF(420, 200), QPointF(300, 900)}) {
        QVERIFY(QLineF(found->map(point), edit.map(point)).length() < 1e-6);
    }

    QPainterPath circle;
    circle.addEllipse(QPointF(300, 200), 120, 120);
    QVERIFY(!KisQuickShape::similarity(ellipse, circle));
    QVERIFY(!KisQuickShape::similarity(QPainterPath(), circle));

    QPainterPath line(QPointF(10, 10));
    line.lineTo(110, 10);
    QPainterPath moved(QPointF(10, 10));
    moved.lineTo(10, 60);
    const auto turned = KisQuickShape::similarity(line, moved);
    QVERIFY(turned);
    QVERIFY(QLineF(turned->map(QPointF(60, 10)), QPointF(10, 35)).length() < 1e-6);
}

void KisQuickShapeContractTest::rejectsShortGesture()
{
    const QVector<QPointF> points = straightLine(QPointF(4.0, 4.0), QPointF(7.0, 5.0), 6);
    QCOMPARE(KisQuickShape::recognize(points).type(), KisQuickShape::NoShape);
}

void KisQuickShapeContractTest::trackerRestartsHoldAfterMovement()
{
    KisQuickShapeTracker tracker;
    tracker.begin(QPointF(10.0, 10.0));
    QVERIFY(tracker.isTracking());

    QVERIFY(!tracker.extend(QPointF(11.0, 10.0)));
    QVERIFY(tracker.extend(QPointF(20.0, 10.0)));
    QVERIFY(tracker.isTracking());
    QCOMPARE(tracker.pointCount(), 3);
}

void KisQuickShapeContractTest::trackerRecognizesHeldGesture()
{
    KisQuickShapeTracker tracker;
    const QVector<QPointF> points =
        straightLine(QPointF(0.0, 0.0), QPointF(160.0, 0.0), 12);

    tracker.begin(points.first());
    for (int i = 1; i < points.size(); ++i) {
        tracker.extend(points.at(i));
    }

    QVERIFY(tracker.recognize());
    QVERIFY(!tracker.isTracking());
    QCOMPARE(tracker.shape().type(), KisQuickShape::Line);
    QVERIFY(!tracker.recognize());

    QVERIFY(tracker.setRegular(true));
    QVERIFY(!tracker.setRegular(true));
}

void KisQuickShapeContractTest::trackerMovesLineEndpointWithThePointer()
{
    const QVector<QPointF> points =
        straightLine(QPointF(20.0, 30.0), QPointF(140.0, 30.0), 12);

    KisQuickShapeTracker tracker;
    tracker.begin(points.first());
    for (int i = 1; i < points.size(); ++i) {
        tracker.extend(points.at(i));
    }
    QVERIFY(tracker.recognize());

    const QPointF start = tracker.shape().lineStart();
    QCOMPARE(start, QPointF(20.0, 30.0));
    QCOMPARE(tracker.shape().lineEnd(), points.last());

    // The endpoint follows fine movement, shortening, extension and crossing
    // the start. Returning to the start can then be followed by another drag.
    const QVector<QPointF> positions {
        QPointF(139.0, 31.0),
        QPointF(20.0, 80.0),
        QPointF(400.0, 400.0),
        QPointF(-40.0, 10.0),
        start,
        QPointF(140.0, 30.0)
    };
    for (const QPointF &position : positions) {
        QVERIFY(tracker.adjustTo(position));
        QCOMPARE(tracker.shape().lineStart(), start);
        QCOMPARE(tracker.shape().lineEnd(), position);
        QVERIFY(!tracker.adjustTo(position));
    }
}

void KisQuickShapeContractTest::trackerScalesEllipseAboutItsCenter()
{
    const QVector<QPointF> points =
        ellipseSamples(QPointF(100.0, 100.0), 60.0, 30.0, 0.0, 64);

    KisQuickShapeTracker tracker;
    tracker.begin(points.first());
    for (int i = 1; i < points.size(); ++i) {
        tracker.extend(points.at(i));
    }
    QVERIFY(tracker.recognize());

    const QPointF center = tracker.shape().center();
    const qreal radiusX = tracker.shape().radiusX();
    const qreal radiusY = tracker.shape().radiusY();
    const QPointF holdPosition = points.last();
    const QPointF fromCenter = holdPosition - center;

    // Ignore the hand tremor that stays inside the hold slop.
    QVERIFY(!tracker.adjustTo(holdPosition + QPointF(1.0, 1.0)));
    QVERIFY(qAbs(tracker.shape().radiusX() - radiusX) < 0.001);

    // Moving twice as far from the center as the hold position doubles the size.
    QVERIFY(tracker.adjustTo(center + fromCenter * 2.0));
    QCOMPARE(tracker.shape().center(), center);
    QVERIFY(qAbs(tracker.shape().radiusX() - 2.0 * radiusX) < 0.5);
    QVERIFY(qAbs(tracker.shape().radiusY() - 2.0 * radiusY) < 0.5);

    // The shape never collapses into nothing.
    QVERIFY(tracker.adjustTo(center + fromCenter * 0.001));
    QCOMPARE(tracker.shape().center(), center);
    QVERIFY(tracker.shape().radiusY() > 1.9);
}

void KisQuickShapeContractTest::trackerRotatesAndScalesEllipse_data()
{
    QTest::addColumn<qreal>("angle");
    QTest::addColumn<qreal>("scale");
    QTest::newRow("counterclockwise") << qreal(M_PI / 4) << qreal(1.0);
    QTest::newRow("clockwise") << qreal(-M_PI / 2) << qreal(1.0);
    QTest::newRow("rotate-and-enlarge") << qreal(2 * M_PI / 3) << qreal(2.0);
    QTest::newRow("angle-wrap-and-shrink") << qreal(-10 * M_PI / 9) << qreal(0.5);
}

void KisQuickShapeContractTest::trackerRotatesAndScalesEllipse()
{
    QFETCH(qreal, angle);
    QFETCH(qreal, scale);
    const QVector<QPointF> points =
        ellipseSamples(QPointF(100, 100), 60, 30, M_PI / 6, 64);
    KisQuickShapeTracker tracker;
    tracker.begin(points.first());
    for (int i = 1; i < points.size(); ++i) {
        tracker.extend(points.at(i));
    }
    QVERIFY(tracker.recognize());
    const KisQuickShape original = tracker.shape();
    const QPointF reference = points.last() - original.center();
    const QPointF rotated(reference.x() * std::cos(angle) - reference.y() * std::sin(angle),
                          reference.x() * std::sin(angle) + reference.y() * std::cos(angle));
    const QPointF position = original.center() + rotated * scale;

    // Returning to the held point restores the fitted shape without drift.
    for (int i = 0; i < 3; ++i) {
        QVERIFY(tracker.adjustTo(position));
        const KisQuickShape &shape = tracker.shape();
        QCOMPARE(shape.center(), original.center());
        QVERIFY(qAbs(shape.radiusX() - original.radiusX() * scale) < 0.001);
        QVERIFY(qAbs(shape.radiusY() - original.radiusY() * scale) < 0.001);
        QVERIFY(qAbs(std::cos(shape.rotation()) - std::cos(original.rotation() + angle)) < 0.001);
        QVERIFY(qAbs(std::sin(shape.rotation()) - std::sin(original.rotation() + angle)) < 0.001);
        QVERIFY(!tracker.adjustTo(position));

        // A circle round trip retains the edited ellipse orientation and size.
        const qreal rotation = shape.rotation();
        QVERIFY(tracker.setRegular(true));
        QVERIFY(!tracker.setRegular(true));
        QCOMPARE(shape.radiusX(), shape.radiusY());
        QVERIFY(tracker.setRegular(false));
        QCOMPARE(shape.rotation(), rotation);
        QVERIFY(qAbs(shape.radiusY() - original.radiusY() * scale) < 0.001);

        QVERIFY(tracker.adjustTo(points.last()));
        QVERIFY(qAbs(shape.rotation() - original.rotation()) < 0.001);
        QVERIFY(qAbs(shape.radiusX() - original.radiusX()) < 0.001);
    }
}

void KisQuickShapeContractTest::trackerSwitchesAFinishedShape()
{
    KisQuickShapeTracker tracker = heldTracker(
        ellipseSamples(QPointF(300, 220), 120, 70, 0.4, 80));
    QVERIFY(tracker.shape().isValid());
    const KisQuickShape finished = tracker.shape();
    tracker.reset();

    tracker.restore(finished);
    QVERIFY(!tracker.isTracking());
    QCOMPARE(tracker.shape().path(), finished.path());
    QVERIFY(tracker.setRegular(true));
    QCOMPARE(tracker.shape().radiusX(), tracker.shape().radiusY());
    const KisQuickShape regular = tracker.shape();

    tracker.restore(regular);
    QVERIFY(tracker.setRegular(false));
    QCOMPARE(tracker.shape().path(), finished.path());
}

QTEST_MAIN(KisQuickShapeContractTest)

#include "KisQuickShapeContractTest.moc"
