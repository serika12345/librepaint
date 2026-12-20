/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QBuffer>
#include <QIcon>
#include <QImage>
#include <QTemporaryDir>

#include <KoStore.h>
#include <simpletest.h>

#include "utils/KisFileIconCreator.h"

/**
 * The recent documents and the file dialog show the preview that Procreate
 * and CLIP STUDIO PAINT stored in their documents.
 */
class KisFileIconCreatorContractTest : public QObject
{
    Q_OBJECT

private:
    static QImage iconFor(const QString &path)
    {
        QIcon icon;
        KisFileIconCreator creator;
        if (!creator.createFileIcon(path, icon, 1.0, QSize(200, 200))) {
            return QImage();
        }
        return icon.pixmap(QSize(200, 200)).toImage();
    }

    static void writeArchive(const QString &path, const QString &entry, const QByteArray &data)
    {
        QScopedPointer<KoStore> store(KoStore::createStore(path, KoStore::Write, "", KoStore::Zip));
        QVERIFY(store->open(entry));
        QCOMPARE(store->write(data), qint64(data.size()));
        QVERIFY(store->close());
        QVERIFY(store->finalize());
    }

private Q_SLOTS:
    void showsTheThumbnailOfProcreateDocuments()
    {
        QImage thumbnail(400, 300, QImage::Format_RGB32);
        thumbnail.fill(QColor(200, 40, 60));
        QByteArray png;
        QBuffer buffer(&png);
        QVERIFY(buffer.open(QIODevice::WriteOnly) && thumbnail.save(&buffer, "PNG"));

        QTemporaryDir dir;
        const QString path = dir.filePath("artwork.procreate");
        writeArchive(path, "QuickLook/Thumbnail.png", png);
        QCOMPARE(iconFor(path).pixelColor(100, 100), QColor(200, 40, 60));
    }

    void rejectsProcreateDocumentsWithoutReadableThumbnail()
    {
        QTemporaryDir dir;
        writeArchive(dir.filePath("damaged.procreate"), "QuickLook/Thumbnail.png", "no image");
        QVERIFY(iconFor(dir.filePath("damaged.procreate")).isNull());
        writeArchive(dir.filePath("missing.procreate"), "Document.archive", "bplist00");
        QVERIFY(iconFor(dir.filePath("missing.procreate")).isNull());
    }

    void showsThePreviewOfClipDocuments()
    {
#ifdef CLIP_SAMPLE
        // The sample is an empty white canvas of 1600 x 1200 pixels.
        const QImage icon = iconFor(CLIP_SAMPLE);
        QCOMPARE(icon.pixelColor(100, 100), QColor(Qt::white));
#else
        QSKIP("built without SQLite");
#endif
    }

    void rejectsDamagedClipDocuments()
    {
        QTemporaryDir dir;
        QFile file(dir.filePath("damaged.clip"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("CSFCHUNK");
        file.close();
        QVERIFY(iconFor(file.fileName()).isNull());
    }
};

SIMPLE_TEST_MAIN(KisFileIconCreatorContractTest)

#include "KisFileIconCreatorContractTest.moc"
