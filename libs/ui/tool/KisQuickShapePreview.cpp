/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "KisQuickShapePreview.h"
#include <QPainter>
#include <kis_quick_shape.h>
#include <cmath>

QRectF KisQuickShapePreview::update(const KisQuickShape &shape)
{
    const QRectF previous = bounds();
    m_closed = shape.isClosed();
    m_path = shape.path();
    m_frame = QImage();
    return previous.united(bounds());
}

QRectF KisQuickShapePreview::setStrokeSample(const QImage &sample, const QLineF &sampleLine, qreal sampleScale)
{
    const QRectF previous = bounds();
    // Qt copies an image at 1:1 to whole pixels and interpolates only a scaled
    // one. The smooth enlargement makes every drawing a scaled one and keeps
    // partial coverage at subpixel positions.
    const int grid = 2;
    const QImage image = sample.convertToFormat(QImage::Format_ARGB32_Premultiplied)
                             .scaled(sample.size() * grid, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    const QLineF line(sampleLine.p1() * grid, sampleLine.p2() * grid);
    const qreal scale = sampleScale / grid;
    m_sampleScale = scale;
    m_halfWidth = image.height() * scale / 2.0;
    const int cap = image.height();
    const int start = qRound(line.x1() + cap / 2.0);
    const int end = qRound(line.x2() - cap / 2.0);
    m_body = image.copy(QRect(start, 0, qMax(1, end - start), image.height()))
                 .convertToFormat(QImage::Format_ARGB32_Premultiplied);
    m_head = image.copy(QRect(qRound(line.x1() - cap / 2.0), 0, cap, cap))
                 .convertToFormat(QImage::Format_ARGB32_Premultiplied);
    m_tail = image.copy(QRect(qRound(line.x2() - cap / 2.0), 0, cap, cap))
                 .convertToFormat(QImage::Format_ARGB32_Premultiplied);
    m_frame = QImage();
    return previous.united(bounds());
}

QRectF KisQuickShapePreview::clear()
{
    const QRectF previous = bounds();
    m_path = QPainterPath();
    m_body = m_head = m_tail = m_frame = QImage();
    m_halfWidth = 0;
    m_brushPixels = QImage();
    m_brushPixelsRect = QRect();
    m_brushTransform = QTransform();
    return previous;
}

QRectF KisQuickShapePreview::setBrushPixels(const QImage &pixels, const QRect &imageRect,
                                            const QTransform &transform)
{
    const QRectF previous = bounds();
    m_brushPixels = pixels;
    m_brushPixelsRect = imageRect;
    m_brushTransform = transform;
    return previous.united(bounds());
}

QRectF KisQuickShapePreview::setBrushTransform(const QTransform &transform)
{
    const QRectF previous = bounds();
    m_brushTransform = transform;
    return previous.united(bounds());
}

QRectF KisQuickShapePreview::eraseBrushPixels(const QRect &imageRect)
{
    const QRectF rect = QRectF(imageRect) & bounds();
    if (m_brushPixels.isNull() || rect.isEmpty()) return QRectF();
    QPainter painter(&m_brushPixels);
    painter.setCompositionMode(QPainter::CompositionMode_Clear);
    painter.scale(qreal(m_brushPixels.width()) / m_brushPixelsRect.width(),
                  qreal(m_brushPixels.height()) / m_brushPixelsRect.height());
    painter.translate(-m_brushPixelsRect.topLeft());
    painter.setTransform(m_brushTransform.inverted(), true);
    painter.fillRect(rect, Qt::transparent);
    return rect;
}

bool KisQuickShapePreview::showsBrushPixels() const
{
    return !m_brushPixels.isNull();
}

QRectF KisQuickShapePreview::bounds() const
{
    const QRectF brush = m_brushTransform.mapRect(QRectF(m_brushPixelsRect));
    if (m_path.elementCount() == 0 || m_body.isNull()) return brush;
    return brush | m_path.boundingRect().adjusted(-m_halfWidth, -m_halfWidth, m_halfWidth, m_halfWidth);
}

const QPainterPath &KisQuickShapePreview::path() const { return m_path; }

void KisQuickShapePreview::rasterize(const QTransform &transform, const QRect &viewport, qreal dpr) const
{
    m_frameTransform = transform;
    m_frameViewport = viewport;
    m_frameDpr = dpr;
    const qreal zoom = std::hypot(transform.m11(), transform.m12());
    const qreal halfWidth = m_halfWidth * zoom;
    const qreal sampleScale = m_sampleScale * zoom;
    const QPainterPath path = transform.map(m_path);
    m_frameBounds = path.boundingRect().adjusted(-halfWidth - 1, -halfWidth - 1, halfWidth + 1, halfWidth + 1)
                       .toAlignedRect().intersected(viewport);
    if (m_frameBounds.isEmpty() || sampleScale <= 0) return;
    /**
     * The raster covers the whole figure, so its cost grows with the on-screen
     * area. Bound the device pixels of the preview; a figure that fills the
     * viewport is drawn slightly softer instead of dropping frames.
     */
    const qint64 maxFrameDevicePixels = 1000 * 1000;
    qreal effectiveDpr = dpr;
    const qint64 requestedDevicePixels =
        qint64(m_frameBounds.width()) * m_frameBounds.height() * qRound64(dpr * dpr * 1000) / 1000;
    if (requestedDevicePixels > maxFrameDevicePixels) {
        effectiveDpr = dpr * std::sqrt(qreal(maxFrameDevicePixels) / qreal(requestedDevicePixels));
    }
    m_frame = QImage(QSize(qCeil(m_frameBounds.width() * effectiveDpr), qCeil(m_frameBounds.height() * effectiveDpr)),
                     QImage::Format_ARGB32_Premultiplied);
    m_frame.setDevicePixelRatio(effectiveDpr);
    m_frame.fill(Qt::transparent);
    QPainter raster(&m_frame);
    raster.translate(-m_frameBounds.topLeft());
    // Sample edges already contain coverage. Internal mesh edges are shared;
    // replacing pixels avoids darker seams where neighboring strips meet.
    raster.setCompositionMode(QPainter::CompositionMode_Source);
    raster.setRenderHint(QPainter::SmoothPixmapTransform);
    const auto normalized = [](QPointF v) {
        const qreal length = std::hypot(v.x(), v.y());
        return length > 0 ? v / length : QPointF(1, 0);
    };
    for (QPolygonF points : path.toSubpathPolygons()) {
        if (m_closed && points.size() > 1 && points.first() == points.last()) points.removeLast();
        if (points.size() < 2) continue;
        const int count = points.size();
        const int segments = count - (m_closed ? 0 : 1);
        const auto direction = [&](int segment) {
            return normalized(points[(segment + 1) % count] - points[segment]);
        };
        const auto normal = [&](int segment) {
            const QPointF tangent = direction(segment);
            return QPointF(-tangent.y(), tangent.x()) * halfWidth;
        };
        // Change of direction at each sharp corner, zero along curves and at
        // the ends. Flattened curves turn less than the limit per point.
        QVector<qreal> corners(count, 0.0);
        for (int i = m_closed ? 0 : 1; i < segments; ++i) {
            const QPointF before = direction((i + count - 1) % count);
            const QPointF after = direction(i);
            const qreal angle = std::atan2(before.x() * after.y() - before.y() * after.x(),
                                           before.x() * after.x() + before.y() * after.y());
            if (qAbs(angle) > 0.35) corners[i] = angle;
        }
        QVector<QPointF> normals;
        for (int i = 0; i < count; ++i) {
            const QPointF previous = points[m_closed ? (i + count - 1) % count : qMax(0, i - 1)];
            const QPointF next = points[m_closed ? (i + 1) % count : qMin(count - 1, i + 1)];
            const QPointF tangent = normalized(next - previous);
            normals.append(QPointF(-tangent.y(), tangent.x()) * halfWidth);
        }
        qreal offset = 0;
        for (int i = 0; i < segments; ++i) {
            const int next = (i + 1) % count;
            const qreal length = QLineF(points[i], points[next]).length();
            if (length <= 0) continue;
            const QPointF startNormal = corners[i] != 0 ? normal(i) : normals[i];
            const QPointF endNormal = corners[next] != 0 ? normal(i) : normals[next];
            QPolygonF destination {points[i] - startNormal, points[next] - endNormal,
                                   points[next] + endNormal, points[i] + startNormal};
            QPolygonF source {QPointF(offset, 0), QPointF(offset + length / sampleScale, 0),
                              QPointF(offset + length / sampleScale, m_body.height()), QPointF(offset, m_body.height())};
            QTransform mapping;
            if (QTransform::quadToQuad(source, destination, mapping)) {
                // The strips of a corner meet on its bisector inside the turn.
                // Outside the turn each strip ends square and the round join
                // below fills the wedge between them.
                QPolygonF area = destination;
                const auto inset = [&](int point) {
                    const qreal distance = halfWidth * std::tan(qAbs(corners[point]) / 2);
                    return direction(i) * qMin(distance, length);
                };
                if (corners[i] != 0) {
                    area[corners[i] > 0 ? 3 : 0] += inset(i);
                }
                if (corners[next] != 0) {
                    area[corners[next] > 0 ? 2 : 1] -= inset(next);
                }
                // Each end passes through the corner itself.
                area.insert(2, points[next]);
                area.append(points[i]);
                QPainterPath strip;
                strip.addPolygon(area);
                strip.closeSubpath();
                raster.save();
                raster.setClipPath(strip, Qt::IntersectClip);
                raster.setTransform(mapping, true);
                const int firstTile = qFloor(offset / m_body.width());
                const int lastTile = qFloor((offset + length / sampleScale) / m_body.width());
                for (int tile = firstTile; tile <= lastTile; ++tile) {
                    raster.drawImage(QPointF(tile * m_body.width(), 0), m_body);
                }
                raster.restore();
            }
            offset += length / sampleScale;
        }
        const auto cap = [&](const QPointF &point, const QPointF &tangent, const QImage &image) {
            raster.save();
            raster.translate(point);
            raster.rotate(std::atan2(tangent.y(), tangent.x()) * 180 / M_PI);
            raster.drawImage(QRectF(-halfWidth, -halfWidth, halfWidth * 2, halfWidth * 2), image);
            raster.restore();
        };
        for (int i = 0; i < count; ++i) {
            if (corners[i] == 0) continue;
            const QPointF before = direction((i + count - 1) % count);
            const qreal side = corners[i] > 0 ? -1 : 1;
            const QPointF first = QPointF(-before.y(), before.x()) * side * halfWidth;
            QPolygonF wedge {points[i]};
            const int steps = qMax(2, qCeil(qAbs(corners[i]) / 0.2));
            for (int step = 0; step <= steps; ++step) {
                const qreal angle = corners[i] * step / steps;
                wedge.append(points[i] + QPointF(first.x() * std::cos(angle) - first.y() * std::sin(angle),
                                                 first.x() * std::sin(angle) + first.y() * std::cos(angle)));
            }
            QPainterPath join;
            join.addPolygon(wedge);
            join.closeSubpath();
            raster.save();
            raster.setClipPath(join, Qt::IntersectClip);
            // The first dab lies exactly on the start of the sample, while the
            // last one may stop short of its end by the brush spacing.
            cap(points[i], direction(i), m_head);
            raster.restore();
        }
        if (!m_closed) {
            cap(points.first(), points[1] - points[0], m_head);
            cap(points.last(), points.last() - points[count - 2], m_tail);
        }
    }

}

void KisQuickShapePreview::paint(QPainter &painter, const QTransform &transform, const QRect &viewport) const
{
    if (showsBrushPixels()) {
        painter.save();
        painter.setOpacity(1.0);
        painter.setTransform(transform, true);
        // The canvas shows separate pixels from 200 % on.
        painter.setRenderHint(QPainter::SmoothPixmapTransform,
                              !m_brushTransform.isIdentity()
                                  || std::hypot(transform.m11(), transform.m12()) < 2.0);
        painter.setTransform(m_brushTransform, true);
        painter.drawImage(QRectF(m_brushPixelsRect), m_brushPixels, QRectF(m_brushPixels.rect()));
        painter.restore();
        return;
    }
    if (m_body.isNull() || m_path.elementCount() == 0) return;
    const qreal dpr = painter.device()->devicePixelRatioF();
    if (m_frame.isNull() || m_frameTransform != transform || m_frameViewport != viewport || m_frameDpr != dpr) {
        rasterize(transform, viewport, dpr);
    }
    if (m_frame.isNull()) return;
    painter.save();
    painter.setOpacity(1.0);
    painter.drawImage(m_frameBounds.topLeft(), m_frame);
    painter.restore();
}

qint64 KisQuickShapePreview::frameDevicePixelCount() const
{
    return qint64(m_frame.width()) * m_frame.height();
}
