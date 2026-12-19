/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef KIS_PROCREATE_CHUNK_H
#define KIS_PROCREATE_CHUNK_H

#include <QByteArray>
#include <QImage>
#include <QRect>
#include <QSize>

/**
 * Tile storage of a .procreate file.
 *
 * A layer is stored as "{UUID}/{column}~{row}.chunk" (LZO1X) or
 * "{UUID}/{column}~{row}.lz4" (Apple's LZ4 block framing) entries. Tile rows
 * count up from the bottom of the stored canvas and the scanlines of a tile
 * run bottom-up. The last column and the last row hold the remainder of the
 * canvas.
 */
namespace KisProcreateChunk
{

struct Grid {
    QSize canvas;       ///< stored canvas size
    int tileSize {0};

    int columns() const;
    int rows() const;

    /// The tile's rectangle on the stored canvas, with the origin at the top left.
    QRect tileRect(int column, int row) const;
};

/// Decompresses a ".chunk" entry. Succeeds only for exactly @p expectedSize bytes.
bool decompressLzo(const QByteArray &source, int expectedSize, QByteArray *result);

/// Decompresses a ".lz4" entry. Succeeds only for exactly @p expectedSize bytes.
bool decompressLz4(const QByteArray &source, int expectedSize, QByteArray *result);

/**
 * Wraps tile bytes into an image with the top scanline first.
 * @p format is QImage::Format_RGBA8888_Premultiplied or QImage::Format_Grayscale8.
 */
QImage tileImage(const QByteArray &pixels, const QSize &size, QImage::Format format);

/// The size of the canvas as the user sees it.
QSize orientedSize(const QSize &stored, int orientation);

/**
 * Moves a tile from the stored canvas to the canvas as the user sees it:
 * the flips apply first and the rotation of @p orientation after them.
 */
void orient(QImage *image, QRect *rect, const QSize &stored, int orientation, bool flipHorizontally, bool flipVertically);

}

#endif // KIS_PROCREATE_CHUNK_H
