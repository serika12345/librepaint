/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_ANDROID_FRONT_BUFFER_BLIT_REGION_H
#define KIS_ANDROID_FRONT_BUFFER_BLIT_REGION_H

#include <QRect>
#include <QRectF>
#include <QSize>

#include <QtMath>

/**
 * Chooses the part of the intermediate framebuffer that the Android contact
 * front buffer copies into the window.
 *
 * The window keeps its previous content between frames, so only the pixels
 * that the frame changed need the copy. The inputs are in the widget's
 * logical coordinates, the top-left origin that QWidget and QPainter use. The
 * result is in device pixels with the same origin; the canvas converts it to
 * the bottom-left origin of the framebuffer.
 */
namespace KisAndroidFrontBufferBlitRegion
{
/// The outer margin in device pixels. It covers the antialiased edge of a
/// stroke just outside the rounded update rect.
constexpr int Margin = 2;

struct Region
{
    /// True when the whole framebuffer must be copied.
    bool full = true;
    /// The device-pixel rect with a top-left origin. Empty when full is true.
    QRect deviceRect;
};

/**
 * updateRect is the pending widget update before takeUpdateRect() widens it
 * for a fractional device pixel ratio. It is empty for a full redraw.
 * canvasImageDirtyRect is the logical canvas image area painted this frame.
 * Both are clipped to widgetRect before they are united. fullRedraw is true
 * for a frame that redraws the whole canvas; it copies everything.
 */
inline Region region(const QRect &updateRect,
                     const QRect &canvasImageDirtyRect,
                     const QRect &widgetRect,
                     const QSize &deviceSize,
                     qreal devicePixelRatio,
                     bool fullRedraw)
{
    Region result;
    if (fullRedraw || widgetRect.isEmpty() || deviceSize.isEmpty()
        || devicePixelRatio <= 0) {
        return result;
    }

    const QRect damage = (updateRect | canvasImageDirtyRect) & widgetRect;
    if (damage.isEmpty()) {
        return result;
    }

    const QRectF scaled(damage.x() * devicePixelRatio,
                        damage.y() * devicePixelRatio,
                        damage.width() * devicePixelRatio,
                        damage.height() * devicePixelRatio);
    // Round outward so a partly covered device pixel is copied as well.
    const int left = qFloor(scaled.left());
    const int top = qFloor(scaled.top());
    const int right = qCeil(scaled.right());
    const int bottom = qCeil(scaled.bottom());

    QRect device(left - Margin, top - Margin,
                 right - left + 2 * Margin, bottom - top + 2 * Margin);
    device &= QRect(QPoint(0, 0), deviceSize);
    if (device.isEmpty() || device == QRect(QPoint(0, 0), deviceSize)) {
        return result;
    }

    result.full = false;
    result.deviceRect = device;
    return result;
}

/// Maps a top-left device-pixel rect to the bottom-left origin of a
/// framebuffer with the given height. flipY mirrors it vertically for a
/// window whose first row is at the top.
inline QRect framebufferRect(const QRect &deviceRect, int framebufferHeight,
                             bool flipY)
{
    if (deviceRect.isEmpty() || framebufferHeight <= 0) {
        return QRect();
    }
    const int y = flipY
        ? deviceRect.y()
        : framebufferHeight - (deviceRect.y() + deviceRect.height());
    return QRect(deviceRect.x(), y, deviceRect.width(), deviceRect.height());
}
}

#endif // KIS_ANDROID_FRONT_BUFFER_BLIT_REGION_H
