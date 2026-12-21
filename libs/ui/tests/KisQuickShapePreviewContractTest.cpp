/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <QImage>
#include <QPainter>
#include <QElapsedTimer>
#include <QTest>
#include <cmath>
#include <kis_quick_shape.h>
#include "tool/KisQuickShapePreview.h"

namespace {
QImage sample()
{
    QImage image(80, 16, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.fillRect(QRect(4, 4, 72, 8), QColor(200, 40, 90, 32));
    return image;
}
QImage render(KisQuickShapePreview &preview, const QTransform &transform = QTransform())
{
    QImage image(512, 512, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    preview.paint(painter, transform, QRect(0, 0, 512, 512));
    return image;
}
}
class KisQuickShapePreviewContractTest : public QObject
{
    Q_OBJECT
private Q_SLOTS:
    void endpointFollowsImmediatelyUsingOneCapturedSample();
    void lengthChangesKeepWidthColorAndOpacity();
    void ellipseChangesKeepOpacityWithoutOverlappingSegments();
    void cornersAreFilledWithoutOverlap();
    void cornerJoinIsRoundAtTheStrokeWidth();
    void cancellationAndViewTransformRestorePainterState();
    void largeShapeDisplayHasBoundedWork();
    void largeFigureRasterStaysBounded();
    void fractionalViewTransformSmoothsEdges();
};
void KisQuickShapePreviewContractTest::endpointFollowsImmediatelyUsingOneCapturedSample()
{
    KisQuickShapePreview preview;
    preview.setStrokeSample(sample(), QLineF(8, 8, 72, 8), 1.0);
    KisQuickShape shape = KisQuickShape::recognize({QPointF(100, 100), QPointF(300, 100)});
    preview.update(shape);
    QCOMPARE(render(preview).pixelColor(250, 100).alpha(), 32);
    shape.setLineEnd(QPointF(100, 300));
    const QRectF dirty = preview.update(shape);
    QVERIFY(dirty.contains(QPointF(250, 100)));
    QVERIFY(dirty.contains(QPointF(100, 250)));
    const QImage changed = render(preview);
    QCOMPARE(changed.pixelColor(250, 100).alpha(), 0);
    QCOMPARE(changed.pixelColor(100, 250).alpha(), 32);
    QCOMPARE(preview.path().currentPosition(), QPointF(100, 300));
}
void KisQuickShapePreviewContractTest::lengthChangesKeepWidthColorAndOpacity()
{
    KisQuickShapePreview preview;
    preview.setStrokeSample(sample(), QLineF(8, 8, 72, 8), 1.0);
    KisQuickShape shape = KisQuickShape::recognize({QPointF(100, 100), QPointF(300, 100)});
    int width = -1;
    for (int end : {250, 400, 200}) {
        shape.setLineEnd(QPointF(end, 100));
        preview.update(shape);
        const QImage frame = render(preview);
        const QColor color = frame.pixelColor(150, 100);
        QCOMPARE(color.alpha(), 32);
        QVERIFY(std::abs(color.red() - 200) <= 4);
        QVERIFY(std::abs(color.blue() - 90) <= 4);
        int currentWidth = 0;
        for (int y = 70; y < 130; ++y) currentWidth += frame.pixelColor(150, y).alpha() > 0;
        if (width < 0) width = currentWidth;
        QCOMPARE(currentWidth, width);
    }
}
void KisQuickShapePreviewContractTest::ellipseChangesKeepOpacityWithoutOverlappingSegments()
{
    QVector<QPointF> points;
    for (int i = 0; i <= 100; ++i) {
        const qreal angle = i * 2 * M_PI / 100;
        points.append(QPointF(250 + 100 * std::cos(angle), 250 + 60 * std::sin(angle)));
    }
    KisQuickShape shape = KisQuickShape::recognize(points);
    QCOMPARE(shape.type(), KisQuickShape::Ellipse);
    KisQuickShapePreview preview;
    preview.setStrokeSample(sample(), QLineF(8, 8, 72, 8), 1.0);
    QImage previous;
    for (int i = 0; i < 4; ++i) {
        shape.setScale(1.0 + i * 0.1);
        shape.setRotation(i * 0.3);
        shape.setRegular(i == 3);
        preview.update(shape);
        const QImage frame = render(preview);
        QVERIFY(frame != previous);
        int painted = 0;
        for (int y = 0; y < frame.height(); ++y) for (int x = 0; x < frame.width(); ++x) {
            const int alpha = frame.pixelColor(x, y).alpha();
            QVERIFY2(alpha <= 32, "Texture segments must replace, rather than accumulate opacity at their joins");
            painted += alpha > 0;
        }
        QVERIFY(painted > 500);
        for (int point = 0; point < 200; ++point) {
            const QPointF position = preview.path().pointAtPercent(point / 200.0);
            QVERIFY2(frame.pixelColor(qRound(position.x()), qRound(position.y())).alpha() >= 28,
                     "The brush must remain continuous across mesh and texture joins");
        }
        if (i == 2 && qEnvironmentVariableIsSet("LIBREPAINT_PREVIEW_ARTIFACT")) {
            QImage displayed(frame.size(), frame.format());
            displayed.fill(Qt::white);
            QPainter painter(&displayed);
            painter.drawImage(QPoint(), frame);
            painter.end();
            QVERIFY(displayed.save(qEnvironmentVariable("LIBREPAINT_PREVIEW_ARTIFACT")));
        }
        previous = frame;
    }
}
/*
 * Consumer: The freehand brush while a recognized polygon is edited.
 * Operation: Draws a rectangle, a triangle and an open corner in the preview.
 * Observable result: The stroke keeps its width and opacity around corners.
 * Failure impact: Corners look thinner, notched or darker than the sides.
 */
void KisQuickShapePreviewContractTest::cornersAreFilledWithoutOverlap()
{
    const QVector<QVector<QPointF>> outlines {
        {{120, 120}, {380, 120}, {380, 320}, {120, 320}, {120, 120}},
        {{120, 360}, {400, 330}, {230, 110}, {120, 360}},
        {{100, 120}, {380, 140}, {330, 380}}};
    for (const QVector<QPointF> &outline : outlines) {
        QVector<QPointF> points;
        for (int side = 0; side + 1 < outline.size(); ++side) {
            for (int i = 0; i < 40; ++i) points.append(outline[side] + (outline[side + 1] - outline[side]) * (i / 40.0));
        }
        points.append(outline.last());
        KisQuickShape shape = KisQuickShape::recognize(points);
        QVERIFY(shape.corners().size() >= 3);
        for (bool regular : {false, true}) {
            shape.setRegular(regular);
            KisQuickShapePreview preview;
            preview.setStrokeSample(sample(), QLineF(8, 8, 72, 8), 1.0);
            preview.update(shape);
            const QImage frame = render(preview);
            for (int y = 0; y < frame.height(); ++y) for (int x = 0; x < frame.width(); ++x) {
                QVERIFY(frame.pixelColor(x, y).alpha() <= 32);
            }
            // The whole width stays painted along the outline and its corners.
            for (int i = 0; i < 400; ++i) {
                const QPointF position = preview.path().pointAtPercent(i / 400.0);
                for (const QPointF &offset : {QPointF(), QPointF(2, 0), QPointF(-2, 0), QPointF(0, 2), QPointF(0, -2)}) {
                    const QPointF at = position + offset;
                    if (!frame.rect().contains(at.toPoint())) continue;
                    if (!shape.isClosed() && (i < 12 || i > 388)) continue;
                    QVERIFY2(frame.pixelColor(at.toPoint()).alpha() >= 28,
                             qPrintable(QStringLiteral("%1,%2 alpha %3").arg(at.x()).arg(at.y())
                                            .arg(frame.pixelColor(at.toPoint()).alpha())));
                }
            }
            if (qEnvironmentVariableIsSet("LIBREPAINT_PREVIEW_ARTIFACT")) {
                QImage displayed(frame.size(), frame.format());
                displayed.fill(Qt::white);
                QPainter painter(&displayed);
                for (int pass = 0; pass < 6; ++pass) painter.drawImage(QPoint(), frame);
                painter.end();
                displayed.save(qEnvironmentVariable("LIBREPAINT_PREVIEW_ARTIFACT")
                               + QStringLiteral("-%1-%2.png").arg(shape.type()).arg(regular));
            }
        }
    }
}
/*
 * Consumer: The freehand brush while a recognized polygon is edited.
 * Operation: Draws a corner from a round brush whose last dab stops short of
 * the end of the sample because of the brush spacing.
 * Observable result: The outside of the corner is round at the stroke width.
 * Failure impact: A step shows where the side meets the corner.
 */
void KisQuickShapePreviewContractTest::cornerJoinIsRoundAtTheStrokeWidth()
{
    QImage brush(120, 40, QImage::Format_ARGB32_Premultiplied);
    brush.fill(Qt::transparent);
    QPainter painter(&brush);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(Qt::black, 24, Qt::SolidLine, Qt::RoundCap));
    painter.drawLine(QPointF(20, 20), QPointF(96, 20));
    painter.end();

    QVector<QPointF> points;
    for (int i = 0; i <= 80; ++i) {
        points.append(i < 40 ? QPointF(100 + 5 * i, 100) : QPointF(300, 100 + 5 * (i - 40)));
    }
    const KisQuickShape shape = KisQuickShape::recognize(points);
    QCOMPARE(shape.type(), KisQuickShape::Polyline);
    KisQuickShapePreview preview;
    preview.setStrokeSample(brush, QLineF(20, 20, 100, 20), 1.0);
    preview.update(shape);
    const QImage frame = render(preview);
    const QPointF corner = shape.corners().at(1);
    for (int degrees = -85; degrees <= -5; degrees += 5) {
        const qreal angle = degrees * M_PI / 180.0;
        const QPointF outward(std::cos(angle), std::sin(angle));
        QVERIFY2(frame.pixelColor((corner + outward * 10.5).toPoint()).alpha() > 200, qPrintable(QString::number(degrees)));
        QVERIFY2(frame.pixelColor((corner + outward * 14.0).toPoint()).alpha() < 60, qPrintable(QString::number(degrees)));
    }
}
void KisQuickShapePreviewContractTest::cancellationAndViewTransformRestorePainterState()
{
    KisQuickShapePreview preview;
    preview.setStrokeSample(sample(), QLineF(8, 8, 72, 8), 1.0);
    preview.update(KisQuickShape::recognize({QPointF(50, 50), QPointF(150, 50)}));
    QImage frame(512, 512, QImage::Format_ARGB32_Premultiplied);
    frame.fill(Qt::transparent);
    QPainter painter(&frame);
    const QPen pen = painter.pen();
    preview.paint(painter, QTransform::fromScale(2, 2), QRect(0, 0, 512, 512));
    QCOMPARE(painter.transform(), QTransform());
    QCOMPARE(painter.pen(), pen);
    QCOMPARE(painter.opacity(), 1.0);
    painter.end();
    QCOMPARE(frame.pixelColor(200, 100).alpha(), 32);
    QVERIFY(!preview.clear().isEmpty());
    QVERIFY(preview.path().isEmpty());
    QCOMPARE(render(preview).pixelColor(200, 100).alpha(), 0);
    QVERIFY(preview.clear().isEmpty());
}
void KisQuickShapePreviewContractTest::largeShapeDisplayHasBoundedWork()
{
    QVector<QPointF> points;
    for (int i = 0; i <= 100; ++i) {
        const qreal angle = i * 2 * M_PI / 100;
        points.append(QPointF(1750 + 950 * std::cos(angle), 1240 + 650 * std::sin(angle)));
    }
    KisQuickShape shape = KisQuickShape::recognize(points);
    KisQuickShapePreview preview;
    preview.setStrokeSample(sample(), QLineF(8, 8, 72, 8), 1.0);
    QImage frame(1718, 1200, QImage::Format_ARGB32_Premultiplied);
    QElapsedTimer timer;
    timer.start();
    for (int i = 0; i < 60; ++i) {
        shape.setRotation(i * 0.01);
        preview.update(shape);
        frame.fill(Qt::transparent);
        QPainter painter(&frame);
        preview.paint(painter, QTransform::fromScale(0.479, 0.479), QRect(0, 0, 1718, 1200));
    }
    qInfo() << "large shape preview ms/frame" << timer.elapsed() / 60.0;
}

void KisQuickShapePreviewContractTest::largeFigureRasterStaysBounded()
{
    /**
     * The preview raster covers the whole figure, so its cost would otherwise
     * grow with the on-screen area. A figure that fills a retina viewport has
     * to stay inside the raster budget, otherwise the frame rate collapses.
     */
    QImage retinaSample(197, 69, QImage::Format_ARGB32_Premultiplied);
    retinaSample.fill(Qt::transparent);
    {
        QPainter samplePainter(&retinaSample);
        samplePainter.fillRect(QRect(0, 31, 197, 7), QColor(200, 40, 90, 32));
    }
    QVector<QPointF> fullScreenPoints;
    for (int i = 0; i <= 100; ++i) {
        const qreal angle = i * 2 * M_PI / 100;
        fullScreenPoints.append(QPointF(1000 + 900 * std::cos(angle), 800 + 600 * std::sin(angle)));
    }
    KisQuickShape fullScreenShape = KisQuickShape::recognize(fullScreenPoints);
    KisQuickShapePreview preview;
    preview.setStrokeSample(retinaSample, QLineF(34, 34, 162, 34), 4.7);
    QImage frame(2360, 1640, QImage::Format_ARGB32_Premultiplied);
    frame.setDevicePixelRatio(2);
    QElapsedTimer timer;
    timer.start();
    for (int i = 0; i < 30; ++i) {
        fullScreenShape.setRotation(i * 0.002);
        preview.update(fullScreenShape);
        frame.fill(Qt::transparent);
        QPainter painter(&frame);
        preview.paint(painter, QTransform(), QRect(0, 0, 1180, 820));
    }
    qInfo() << "retina full-screen preview ms/frame" << timer.elapsed() / 30.0;

    QVERIFY2(preview.frameDevicePixelCount() <= 1500 * 1000,
             qPrintable(QStringLiteral("preview raster grew to %1 device pixels")
                            .arg(preview.frameDevicePixelCount())));
}
void KisQuickShapePreviewContractTest::fractionalViewTransformSmoothsEdges()
{
    KisQuickShapePreview preview;
    preview.setStrokeSample(sample(), QLineF(8, 8, 72, 8), 1.0);
    preview.update(KisQuickShape::recognize({QPointF(100, 100), QPointF(300, 100)}));
    const QImage frame = render(preview, QTransform::fromTranslate(0.25, 0.25));
    bool interpolated = false;
    for (int y = 85; y < 115; ++y) {
        const int alpha = frame.pixelColor(200, y).alpha();
        interpolated |= alpha > 0 && alpha < 32;
    }
    QVERIFY2(interpolated, "Fractional positioning must interpolate coverage along the body of the stroke");
    QImage hidpi(1024, 1024, QImage::Format_ARGB32_Premultiplied);
    hidpi.setDevicePixelRatio(2);
    hidpi.fill(Qt::transparent);
    QPainter painter(&hidpi);
    preview.paint(painter, QTransform::fromTranslate(0.125, 0.125), QRect(0, 0, 512, 512));
    painter.end();
    interpolated = false;
    for (int y = 170; y < 230; ++y) {
        const int alpha = hidpi.pixelColor(400, y).alpha();
        interpolated |= alpha > 0 && alpha < 32;
    }
    QVERIFY2(interpolated, "High-density displays must preserve smooth subpixel coverage");
}
QTEST_GUILESS_MAIN(KisQuickShapePreviewContractTest)
#include "KisQuickShapePreviewContractTest.moc"
