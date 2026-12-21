/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisProcreateChunk.h"

#include <cstring>

#include <QTransform>
#include <QtEndian>

#include <lz4.h>
#include <minilzo.h>

namespace {

QImage flipped(const QImage &image, bool horizontally, bool vertically)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
    Qt::Orientations orientations;
    orientations.setFlag(Qt::Horizontal, horizontally);
    orientations.setFlag(Qt::Vertical, vertically);
    return image.flipped(orientations);
#else
    return image.mirrored(horizontally, vertically);
#endif
}

} // namespace

namespace KisProcreateChunk
{

int Grid::columns() const
{
    return (canvas.width() + tileSize - 1) / tileSize;
}

int Grid::rows() const
{
    return (canvas.height() + tileSize - 1) / tileSize;
}

QRect Grid::tileRect(int column, int row) const
{
    const int x = column * tileSize;
    const int bottom = row * tileSize;
    const int width = qMin(tileSize, canvas.width() - x);
    const int height = qMin(tileSize, canvas.height() - bottom);
    return QRect(x, canvas.height() - bottom - height, width, height);
}

bool decompressLzo(const QByteArray &source, int expectedSize, QByteArray *result)
{
    if (expectedSize <= 0 || lzo_init() != LZO_E_OK) {
        return false;
    }

    QByteArray output(expectedSize, Qt::Uninitialized);
    lzo_uint outputSize = lzo_uint(expectedSize);
    const int status = lzo1x_decompress_safe(reinterpret_cast<const unsigned char *>(source.constData()),
                                             lzo_uint(source.size()),
                                             reinterpret_cast<unsigned char *>(output.data()),
                                             &outputSize,
                                             nullptr);
    if (status != LZO_E_OK || outputSize != lzo_uint(expectedSize)) {
        return false;
    }

    *result = output;
    return true;
}

bool decompressLz4(const QByteArray &source, int expectedSize, QByteArray *result)
{
    // Apple's framing of raw LZ4 blocks: "bv41" starts a compressed block and
    // "bv4-" a stored one, each followed by the decoded and the encoded size
    // as little-endian 32 bit values; "bv4$" ends the stream. A compressed
    // block refers back into the output of the blocks before it.
    static const int MagicSize = 4;
    static const int BlockHeaderSize = 12;

    if (expectedSize <= 0) {
        return false;
    }

    QByteArray output(expectedSize, Qt::Uninitialized);
    const char *input = source.constData();
    const qint64 inputSize = source.size();
    qint64 inputPos = 0;
    qint64 outputPos = 0;

    while (true) {
        if (inputSize - inputPos < MagicSize) {
            return false;
        }
        const char *magic = input + inputPos;
        if (memcmp(magic, "bv4$", MagicSize) == 0) {
            break;
        }

        const bool compressed = memcmp(magic, "bv41", MagicSize) == 0;
        if (!compressed && memcmp(magic, "bv4-", MagicSize) != 0) {
            return false;
        }
        if (inputSize - inputPos < BlockHeaderSize) {
            return false;
        }
        const qint64 decodedSize = qFromLittleEndian<quint32>(reinterpret_cast<const uchar *>(magic) + 4);
        const qint64 encodedSize = qFromLittleEndian<quint32>(reinterpret_cast<const uchar *>(magic) + 8);
        inputPos += BlockHeaderSize;

        if (encodedSize > inputSize - inputPos || decodedSize > expectedSize - outputPos) {
            return false;
        }

        if (compressed) {
            const int decoded = LZ4_decompress_safe_usingDict(input + inputPos,
                                                              output.data() + outputPos,
                                                              int(encodedSize),
                                                              int(decodedSize),
                                                              output.constData(),
                                                              int(outputPos));
            if (decoded != decodedSize) {
                return false;
            }
        } else {
            if (encodedSize != decodedSize) {
                return false;
            }
            memcpy(output.data() + outputPos, input + inputPos, size_t(decodedSize));
        }

        inputPos += encodedSize;
        outputPos += decodedSize;
    }

    if (outputPos != expectedSize) {
        return false;
    }

    *result = output;
    return true;
}

QImage tileImage(const QByteArray &pixels, const QSize &size, QImage::Format format)
{
    const int bytesPerPixel = format == QImage::Format_Grayscale8 ? 1 : 4;
    const int stride = size.width() * bytesPerPixel;
    if (size.isEmpty() || qint64(pixels.size()) != qint64(stride) * size.height()) {
        return QImage();
    }

    QImage image(size, format);
    for (int y = 0; y < size.height(); ++y) {
        memcpy(image.scanLine(size.height() - 1 - y), pixels.constData() + qint64(y) * stride, size_t(stride));
    }
    return image;
}

QSize orientedSize(const QSize &stored, int orientation)
{
    return orientation == 3 || orientation == 4 ? stored.transposed() : stored;
}

void orient(QImage *image, QRect *rect, const QSize &stored, int orientation, bool flipHorizontally, bool flipVertically)
{
    const int width = stored.width();
    const int height = stored.height();
    QRect r = *rect;

    if (flipHorizontally || flipVertically) {
        *image = flipped(*image, flipHorizontally, flipVertically);
        r.moveTo(flipHorizontally ? width - r.x() - r.width() : r.x(),
                 flipVertically ? height - r.y() - r.height() : r.y());
    }

    switch (orientation) {
    case 2:
        *image = flipped(*image, true, true);
        r.moveTo(width - r.x() - r.width(), height - r.y() - r.height());
        break;
    case 3:
        // 270 degrees clockwise: the right edge of the stored canvas becomes the top.
        *image = image->transformed(QTransform().rotate(270));
        r = QRect(r.y(), width - r.x() - r.width(), r.height(), r.width());
        break;
    case 4:
        // 90 degrees clockwise: the left edge of the stored canvas becomes the top.
        *image = image->transformed(QTransform().rotate(90));
        r = QRect(height - r.y() - r.height(), r.x(), r.height(), r.width());
        break;
    default:
        break;
    }

    *rect = r;
}

}
