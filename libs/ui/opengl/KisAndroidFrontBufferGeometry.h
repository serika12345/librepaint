/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_ANDROID_FRONT_BUFFER_GEOMETRY_H
#define KIS_ANDROID_FRONT_BUFFER_GEOMETRY_H

#include <QPoint>
#include <QPointF>
#include <QSize>
#include <QtGlobal>
#include <QtMath>

/**
 * The parts of the Android front buffer prototype
 * (build/agent-loop/andfb0-spec.md) that do not depend on Android: the
 * AHardwareBuffer usage and the placement of the pen square inside the
 * buffer. The host contract test checks both.
 */
namespace KisAndroidFrontBuffer
{
/// android/hardware_buffer.h: AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN = 1 << 4.
constexpr quint64 UsageCpuWriteOften = 1ULL << 4;
/// AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY = 1 << 11.
constexpr quint64 UsageComposerOverlay = 1ULL << 11;
/// AHARDWAREBUFFER_USAGE_FRONT_BUFFER = 1ULL << 32.
constexpr quint64 UsageFrontBuffer = 1ULL << 32;
/// The usage of the prototype buffer: the CPU writes it, the compositor shows
/// it as an overlay, and the writes go to the buffer that is on screen.
constexpr quint64 Usage =
    UsageCpuWriteOften | UsageComposerOverlay | UsageFrontBuffer;

/// The side of the black square that follows the pen, in buffer pixels.
constexpr int SquareSize = 8;

/**
 * The top-left pixel of the square centered on the pen position, clamped so
 * that the square stays inside the buffer. A position outside the buffer
 * leaves the square on the nearest edge.
 */
inline QPoint squareTopLeft(const QPointF &positionPixels, const QSize &bufferPixels)
{
    const int maxX = qMax(0, bufferPixels.width() - SquareSize);
    const int maxY = qMax(0, bufferPixels.height() - SquareSize);
    const int x = qBound(0, qRound(positionPixels.x()) - SquareSize / 2, maxX);
    const int y = qBound(0, qRound(positionPixels.y()) - SquareSize / 2, maxY);
    return QPoint(x, y);
}

} // namespace KisAndroidFrontBuffer

#endif // KIS_ANDROID_FRONT_BUFFER_GEOMETRY_H
