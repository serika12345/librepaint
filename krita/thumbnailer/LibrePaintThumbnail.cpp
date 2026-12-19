/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "LibrePaintThumbnail.h"

#include <QFile>
#include <QStringList>

#include <quazip.h>
#include <quazipfile.h>

#ifdef HAVE_CLIP_READER
#include <exception>
#include <vector>

#include "clipfile.h"
#endif

namespace
{
// The stored previews are at most this large on their longer side.
const int storedPreviewSize = 256;

QImage readEntry(QuaZip &archive, const QString &name)
{
    if (!archive.setCurrentFile(name)) {
        return QImage();
    }
    QuaZipFile entry(&archive);
    if (!entry.open(QIODevice::ReadOnly)) {
        return QImage();
    }
    return QImage::fromData(entry.readAll(), "PNG");
}

QImage scaledToFit(const QImage &image, int size)
{
    if (image.isNull() || (image.width() <= size && image.height() <= size)) {
        return image;
    }
    return image.scaled(size, size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
}

#ifdef HAVE_CLIP_READER
bool isClipFile(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) && file.read(8) == "CSFCHUNK";
}

// .clip stores the PNG that CLIP STUDIO PAINT wrote in its SQLite database.
QImage readClipPreview(const QString &path)
{
    try {
        clip::ClipFile file;
        std::vector<uint8_t> png;
        int width = 0;
        int height = 0;
        if (file.load(QFile::encodeName(path).constData()) && file.previewPng(png, width, height)) {
            return QImage::fromData(png.data(), int(png.size()), "PNG");
        }
    } catch (const std::exception &) {
        // A damaged file can ask for more memory than there is.
    }
    return QImage();
}
#endif
}

QImage librepaintThumbnail(const QString &path, int size)
{
    if (size <= 0) {
        return QImage();
    }

#ifdef HAVE_CLIP_READER
    if (isClipFile(path)) {
        return scaledToFit(readClipPreview(path), size);
    }
#endif

    QuaZip archive(path);
    if (!archive.open(QuaZip::mdUnzip)) {
        return QImage();
    }

    // .kra stores preview.png and .ora stores Thumbnails/thumbnail.png; both
    // store mergedimage.png, which is needed only for larger thumbnails.
    // .procreate stores only the thumbnail that Procreate wrote at
    // QuickLook/Thumbnail.png.
    QStringList candidates = {QStringLiteral("preview.png"),
                              QStringLiteral("Thumbnails/thumbnail.png"),
                              QStringLiteral("QuickLook/Thumbnail.png")};
    if (size > storedPreviewSize) {
        candidates.prepend(QStringLiteral("mergedimage.png"));
    } else {
        candidates.append(QStringLiteral("mergedimage.png"));
    }

    for (const QString &name : candidates) {
        const QImage image = readEntry(archive, name);
        if (!image.isNull()) {
            return scaledToFit(image, size);
        }
    }
    return QImage();
}
