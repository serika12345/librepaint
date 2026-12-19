/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "LibrePaintThumbnail.h"

#include <QStringList>

#include <quazip.h>
#include <quazipfile.h>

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
}

QImage librepaintThumbnail(const QString &path, int size)
{
    if (size <= 0) {
        return QImage();
    }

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
        if (image.isNull()) {
            continue;
        }
        if (image.width() <= size && image.height() <= size) {
            return image;
        }
        return image.scaled(size, size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    return QImage();
}
