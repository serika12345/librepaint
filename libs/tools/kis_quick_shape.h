/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_QUICK_SHAPE_H
#define KIS_QUICK_SHAPE_H

#include <QPainterPath>
#include <QPointF>
#include <QTransform>
#include <QVector>
#include <optional>

#include <kritatools_export.h>

/**
 * Shape fitted to a freehand gesture the user held in place.
 *
 * Positions use image pixel coordinates. path() returns the outline with the
 * current scale and rotation. An open shape keeps its start in place during
 * these edits, a closed one its center.
 *
 * The regular form keeps the fitted shape and is applied to the outline only:
 * an ellipse becomes a circle, a closed polygon gets equal sides and angles,
 * and an arc becomes circular. Angles then advance in steps of 15 degrees.
 */
class KRITATOOLS_EXPORT KisQuickShape
{
public:
    enum ShapeType {
        NoShape,
        Line,
        Arc,
        Polyline,
        Ellipse,
        Triangle,
        Quadrilateral,
        Polygon
    };

    /**
     * Fits the closest shape to \p points. Returns an invalid shape when no
     * shape follows the samples closely enough.
     */
    static KisQuickShape recognize(const QVector<QPointF> &points);

    bool isValid() const;
    ShapeType type() const;

    /** True when the outline returns to its start. */
    bool isClosed() const;

    /** Outline in its current form, scale and rotation. */
    QPainterPath path() const;

    /**
     * The even scaling, rotation and move that turns one outline into the
     * other, or nothing when the outlines differ in more than that.
     */
    static std::optional<QTransform> similarity(const QPainterPath &from, const QPainterPath &to);

    /** Corners of a polygon or polyline, including both ends of a polyline. */
    QVector<QPointF> corners() const;

    QPointF lineStart() const;
    QPointF lineEnd() const;

    QPointF center() const;
    qreal radiusX() const;
    qreal radiusY() const;
    qreal rotation() const;

    void setRegular(bool value);
    bool isRegular() const;

    /**
     * Sets the line endpoint to \p position while keeping its start fixed.
     * Returns true when the endpoint changed.
     */
    bool setLineEnd(const QPointF &position);

    /**
     * Scales any shape but a line about pivot(). Returns true when the
     * resulting size changed.
     */
    bool setScale(qreal factor);
    qreal scale() const;

    /**
     * Sets the rotation in radians of any shape but a line. Returns true when
     * it changed. The rotation of a fitted ellipse is the direction of its
     * first radius. Other shapes start at zero.
     */
    bool setRotation(qreal angle);

    /** Point that stays in place while the shape is scaled and rotated. */
    QPointF pivot() const;

private:
    qreal effectiveRotation() const;

    ShapeType m_type {NoShape};
    QPointF m_start;
    QPointF m_end;
    QPointF m_center;
    qreal m_radiusX {0.0};
    qreal m_radiusY {0.0};
    qreal m_rotation {0.0};
    qreal m_scale {1.0};
    QVector<QPointF> m_corners;
    QVector<QPointF> m_regularCorners;
    QPainterPath m_curve;
    QPainterPath m_regularCurve;
    qreal m_minScale {1.0};
    /// Direction that the regular form aligns with the angle steps.
    qreal m_baseAngle {0.0};
    bool m_regular {false};
};

/**
 * Collects the pointer samples of one gesture and detects the hold that
 * requests a quick shape.
 *
 * The UI owner feeds every converted pointer position to extend() and restarts
 * its hold timer when that call reports that the pointer moved beyond the hold
 * slop. When the timer elapses without further motion, recognize() fits the
 * collected samples.
 */
class KRITATOOLS_EXPORT KisQuickShapeTracker
{
public:
    static constexpr qreal DefaultHoldSlop = 3.0;

    void begin(const QPointF &position);

    /**
     * Adds one sample and returns true when the pointer moved further than the
     * hold slop from the position where the hold was last restarted.
     */
    bool extend(const QPointF &position);
    void reset();

    bool isTracking() const;

    /**
     * Fits a shape to the collected samples and stores it. Returns true when a
     * shape was recognized; tracking then stops.
     */
    bool recognize();

    const KisQuickShape &shape() const;

    /** Takes a finished shape back, so that its form can be switched. */
    void restore(const KisQuickShape &shape);

    /**
     * Switches the recognized shape between its fitted and its regular form.
     * Returns true when a recognized shape changed.
     */
    bool setRegular(bool regular);

    /**
     * Applies the pointer position to the recognized shape: a line keeps its
     * start fixed and follows the pointer with its endpoint. Another shape scales
     * and rotates about its pivot relative to the place where the hold was detected.
     * Returns true when the shape changed.
     */
    bool adjustTo(const QPointF &position);

    void setHoldSlop(qreal slop);
    int pointCount() const;

private:
    QVector<QPointF> m_points;
    QPointF m_holdAnchor;
    QPointF m_referencePoint;
    QPointF m_lastAdjustPosition;
    qreal m_referenceRotation {0.0};
    qreal m_holdSlop {DefaultHoldSlop};
    KisQuickShape m_shape;
    bool m_tracking {false};
};

#endif // KIS_QUICK_SHAPE_H
