/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QBuffer>
#include <QTemporaryDir>
#include <QTest>

#include <quazip.h>
#include <quazipfile.h>

#include "LibrePaintThumbnail.h"

class LibrePaintThumbnailContractTest : public QObject
{
    Q_OBJECT

private:
    static QByteArray png(int width, int height, const QColor &color)
    {
        QImage image(width, height, QImage::Format_ARGB32);
        image.fill(color);
        QByteArray data;
        QBuffer buffer(&data);
        buffer.open(QIODevice::WriteOnly);
        image.save(&buffer, "PNG");
        return data;
    }

    // Writes a document archive holding the given entries.
    static QString document(const QTemporaryDir &directory, const QString &name,
                            const QList<QPair<QString, QByteArray>> &entries)
    {
        const QString path = directory.filePath(name);
        QuaZip archive(path);
        if (!archive.open(QuaZip::mdCreate)) {
            return QString();
        }
        for (const auto &entry : entries) {
            QuaZipFile file(&archive);
            if (!file.open(QIODevice::WriteOnly, QuaZipNewInfo(entry.first))) {
                return QString();
            }
            file.write(entry.second);
            file.close();
        }
        archive.close();
        return path;
    }

private Q_SLOTS:
    void smallThumbnailComesFromTheStoredPreview()
    {
        QTemporaryDir directory;
        const QString path = document(directory, "image.kra",
                                      {{"mergedimage.png", png(2000, 1000, Qt::red)},
                                       {"preview.png", png(256, 128, Qt::blue)}});
        // Operation: ask for a 128 pixel thumbnail.
        const QImage thumbnail = librepaintThumbnail(path, 128);
        QCOMPARE(thumbnail.size(), QSize(128, 64));
        QCOMPARE(thumbnail.pixelColor(10, 10), QColor(Qt::blue));
    }

    void largeThumbnailComesFromTheMergedImage()
    {
        QTemporaryDir directory;
        const QString path = document(directory, "image.kra",
                                      {{"mergedimage.png", png(2000, 1000, Qt::red)},
                                       {"preview.png", png(256, 128, Qt::blue)}});
        const QImage thumbnail = librepaintThumbnail(path, 512);
        QCOMPARE(thumbnail.size(), QSize(512, 256));
        QCOMPARE(thumbnail.pixelColor(10, 10), QColor(Qt::red));
    }

    void openRasterUsesItsThumbnailEntry()
    {
        QTemporaryDir directory;
        const QString path = document(directory, "image.ora",
                                      {{"Thumbnails/thumbnail.png", png(200, 100, Qt::green)}});
        const QImage thumbnail = librepaintThumbnail(path, 256);
        QCOMPARE(thumbnail.size(), QSize(200, 100));
        QCOMPARE(thumbnail.pixelColor(10, 10), QColor(Qt::green));
    }

    void archivalKritaDocumentUsesItsPreview()
    {
        // .krz is a compressed .kra without mergedimage.png, so a large
        // thumbnail also comes from the stored preview.
        QTemporaryDir directory;
        const QString path = document(directory, "image.krz",
                                      {{"mimetype", "application/x-krita"},
                                       {"preview.png", png(256, 128, Qt::cyan)}});
        const QImage thumbnail = librepaintThumbnail(path, 512);
        QCOMPARE(thumbnail.size(), QSize(256, 128));
        QCOMPARE(thumbnail.pixelColor(10, 10), QColor(Qt::cyan));
    }

    void procreateUsesTheThumbnailProcreateStored()
    {
        QTemporaryDir directory;
        const QString path = document(directory, "image.procreate",
                                      {{"Document.archive", "bplist00"},
                                       {"QuickLook/Thumbnail.png", png(400, 300, Qt::yellow)}});
        // Operation: ask for a 128 pixel thumbnail; the stored image is
        // larger and is scaled down.
        const QImage thumbnail = librepaintThumbnail(path, 128);
        QCOMPARE(thumbnail.size(), QSize(128, 96));
        QCOMPARE(thumbnail.pixelColor(10, 10), QColor(Qt::yellow));
    }

    void procreateWithoutAStoredThumbnailGivesNone()
    {
        QTemporaryDir directory;
        const QString path = document(directory, "image.procreate", {{"Document.archive", "bplist00"}});
        QVERIFY(librepaintThumbnail(path, 128).isNull());
    }

#ifdef CLIP_SAMPLE
    void clipUsesThePreviewClipStudioPaintStored()
    {
        // The sample is an empty 1600 x 1200 canvas.
        const QImage thumbnail = librepaintThumbnail(QStringLiteral(CLIP_SAMPLE), 128);
        QCOMPARE(thumbnail.size(), QSize(128, 96));
    }

    void truncatedClipGivesNoThumbnail()
    {
        QTemporaryDir directory;
        QFile sample(QStringLiteral(CLIP_SAMPLE));
        QVERIFY(sample.open(QIODevice::ReadOnly));
        QFile truncated(directory.filePath("image.clip"));
        QVERIFY(truncated.open(QIODevice::WriteOnly));
        truncated.write(sample.read(sample.size() / 2));
        truncated.close();
        QVERIFY(librepaintThumbnail(truncated.fileName(), 128).isNull());
    }
#endif

    void fileWithoutAPreviewGivesNoThumbnail()
    {
        QTemporaryDir directory;
        const QString empty = document(directory, "empty.kra", {{"maindoc.xml", "<DOC/>"}});
        QVERIFY(librepaintThumbnail(empty, 128).isNull());
        QVERIFY(librepaintThumbnail(directory.filePath("missing.kra"), 128).isNull());
    }
};

QTEST_GUILESS_MAIN(LibrePaintThumbnailContractTest)

#include "LibrePaintThumbnailContractTest.moc"
