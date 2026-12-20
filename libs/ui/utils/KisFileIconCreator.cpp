/*
 *  SPDX-FileCopyrightText: 2019-2020 Agata Cacko <cacko.azh@gmail.com>
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisFileIconCreator.h"
#include "kis_types.h"

#include <QFile>
#include <QFileInfo>
#include <QApplication>

#include <KoStore.h>

#include <KisMimeDatabase.h>
#include <document/KisDocument.h>
#include <application/ui/orchestration/KisPart.h>
#include <KisPreviewFileDialog.h>
#include <QFileInfo>

#include <kis_painting_tweaks.h>
#include <kis_paint_device.h>
#include <KisStaticInitializer.h>
#include <qbrush.h>
#include <qnamespace.h>
#include <qnumeric.h>
#include <qpixmap.h>
#include <qscopedpointer.h>
#include <qsize.h>
#include <qstringview.h>
#include <QtGlobal>

#ifdef LIBREPAINT_CLIP_PREVIEW
#include <cstdlib>

#include "clipstoredpreview/clipstoredpreview.h"
#endif

namespace
{

KIS_DECLARE_STATIC_INITIALIZER {
    KisPreviewFileDialog::s_iconCreator = new KisFileIconCreator();
}


QIcon createIcon(const QImage &source, const QSize &iconSize)
{
    QImage result;

    QSize scaled = source.size().scaled(iconSize, Qt::KeepAspectRatio);
    qreal scale = scaled.width()/(qreal)(source.width());



    if (scale >= 2) {
        // it can be treated like pixel art
        // first scale with NN
        int scaleInt = qRound(scale);
        result = source.scaled(scaleInt*source.size(), Qt::KeepAspectRatio, Qt::FastTransformation);
        // them with smooth transformation to make sure the whole icon is filled in
        result = result.scaled(iconSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    } else {
        result = source.scaled(iconSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }

    // The cropping here centers the image with the difference
    // between the result and the expected width/height.
    // The final size must be compared with iconSize
    // because otherwise parts of the image may be chopped off if
    // result > iconSize.
    result = result.convertToFormat(QImage::Format_ARGB32) // add transparency
        .copy((result.width() - iconSize.width()) / 2, (result.height() - iconSize.height()) / 2, iconSize.width(), iconSize.height());

    // draw faint outline
    QPainter painter(&result);
    QColor textColor = qApp->palette().color(QPalette::Text);
    QColor backgroundColor = qApp->palette().color(QPalette::Window);
    QColor blendedColor = KisPaintingTweaks::blendColors(textColor, backgroundColor, 0.1);
    painter.setPen(blendedColor);
    painter.setBrush(QBrush(blendedColor));

    painter.setCompositionMode(QPainter::CompositionMode_DestinationOver);
    painter.drawRect(result.rect().adjusted(0, 0, -1, -1));

    QColor blendedColorBrighter = KisPaintingTweaks::blendColors(textColor, backgroundColor, 0.2);
    painter.setPen(blendedColorBrighter);
    painter.setBrush(QBrush());

    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    painter.drawRect(result.rect().adjusted(0, 0, -1, -1));

    painter.end(); // Otherwise there will always be a copy

    return QIcon(QPixmap::fromImage(result));
}

#ifdef LIBREPAINT_CLIP_PREVIEW
int readClipAt(void *context, uint64_t offset, void *buffer, size_t size)
{
    QFile *file = static_cast<QFile *>(context);
    return file->seek(qint64(offset)) && file->read(static_cast<char *>(buffer), qint64(size)) == qint64(size);
}

// The preview that CLIP STUDIO PAINT stored in the document.
QImage readClipPreview(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QImage();
    }
    size_t size = 0;
    unsigned char *png = clipStoredPreview(readClipAt, &file, uint64_t(file.size()), &size);
    const QImage image = png ? QImage::fromData(png, int(size), "PNG") : QImage();
    std::free(png);
    return image;
}
#endif

}


bool KisFileIconCreator::createFileIcon(QString path, QIcon &icon, qreal devicePixelRatioF, QSize iconSize)
{
    iconSize *= devicePixelRatioF;
    QFileInfo fi(path);
    if (fi.exists()) {
        QString mimeType = KisMimeDatabase::mimeTypeForFile(path);
        if (mimeType == KisDocument::nativeFormatMimeType()
               || mimeType == "application/x-krita-archive"
               || mimeType == "image/openraster"
               || mimeType == "application/x-procreate") {

            QScopedPointer<KoStore> store(KoStore::createStore(path, KoStore::Read));
            if (store) {
                QString thumbnailpath;
                if (store->hasFile(QString("Thumbnails/thumbnail.png"))){
                    thumbnailpath = QString("Thumbnails/thumbnail.png");
                }
                else if (store->hasFile(QString("mergedimage.png"))) {
                    thumbnailpath = QString("mergedimage.png");
                }
                else if (store->hasFile(QString("preview.png"))) {
                    thumbnailpath = QString("preview.png");
                }
                else if (store->hasFile(QString("QuickLook/Thumbnail.png"))) {
                    // written by Procreate
                    thumbnailpath = QString("QuickLook/Thumbnail.png");
                }
                if (!thumbnailpath.isEmpty() && store->open(thumbnailpath)) {

                    QByteArray bytes = store->read(store->size());
                    store->close();
                    QImage img;
                    if (!img.loadFromData(bytes)) {
                        return false;
                    }

                    icon = createIcon(img, iconSize);
                    return true;

                } else {
                    return false;
                }
            } else {
                return false;
            }
#ifdef LIBREPAINT_CLIP_PREVIEW
        } else if (mimeType == "image/vnd.clip") {
            const QImage img = readClipPreview(path);
            if (img.isNull()) {
                return false;
            }
            icon = createIcon(img, iconSize);
            return true;
#endif
        } else if (mimeType == "image/tiff" || mimeType == "image/x-tiff" || mimeType == "image/jxl") {
            // Workaround for a bug in Qt tiff QImageIO plugin
            // XXX: Also for JPEG-XL if KImageFormats haven't updated to accommodate libjxl >= v0.9.0 API changes.
            QScopedPointer<KisDocument> doc(KisPart::instance()->createTemporaryDocument());
            doc->setFileBatchMode(true);
            bool r = doc->openPath(path, KisDocument::DontAddToRecent);
            if (r) {
                KisPaintDeviceSP projection = doc->image()->projection();
                const QRect bounds = projection->exactBounds();
                QSize imageSize = bounds.size();
                if (imageSize.width() > iconSize.width() || imageSize.height() > iconSize.height()) {
                    imageSize.scale(iconSize, Qt::KeepAspectRatio);
                }
                const QImage &thumbnail = projection->createThumbnailUncached(imageSize.width(), imageSize.height(), bounds);
                icon = createIcon(thumbnail, iconSize);
                return true;
            } else {
                return false;
            }
        } else {
            QImage img;
            img.load(path);
            if (!img.isNull()) {
                icon = createIcon(img, iconSize);
                return true;
            } else {
                return false;
            }
        }
    } else {
        return false;
    }
}
