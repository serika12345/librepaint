/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <simpletest.h>

#include <vector>

#include <QBuffer>
#include <QFile>
#include <QImage>
#include <QMap>
#include <QTemporaryDir>

#include <KoCompositeOpRegistry.h>

#include <KisImportExportManager.h>
#include <application/ui/orchestration/KisPart.h>
#include <document/KisDocument.h>
#include <kis_group_layer.h>
#include <kis_image.h>
#include <kis_paint_device.h>
#include <kis_paint_layer.h>

#include "filestest.h"

#include "KisClipConverter.h"
#include "clipfile.h"
#include "clipwrite.h"

#ifndef FILES_DATA_DIR
#error "FILES_DATA_DIR not set."
#endif

namespace {

const QString ClipMimetype = "application/x-clip-studio-paint";

QString emptyImagePath()
{
    return QString(FILES_DATA_DIR) + "emptyimage.clip";
}

QList<KisNodeSP> childrenOf(KisNodeSP parent)
{
    QList<KisNodeSP> nodes;
    for (KisNodeSP node = parent->firstChild(); node; node = node->nextSibling()) {
        nodes << node;
    }
    return nodes;
}

/// The colour of an 8 bit RGBA device pixel, which stores blue, green, red
/// and alpha.
QRgb devicePixel(KisPaintDeviceSP device, int x, int y)
{
    quint8 pixel[4] = {0, 0, 0, 0};
    device->readBytes(pixel, x, y, 1, 1);
    return qRgba(pixel[2], pixel[1], pixel[0], pixel[3]);
}

/// The preview image that CLIP STUDIO PAINT stored at save time.
QImage storedPreview(const QString &path)
{
    clip::ClipFile file;
    std::vector<uint8_t> png;
    int width = 0;
    int height = 0;
    if (!file.load(path.toUtf8().constData()) || !file.previewPng(png, width, height)) {
        return QImage();
    }
    return QImage::fromData(png.data(), int(png.size()), "PNG");
}

struct LayerIds {
    qint64 paper = 0;
    qint64 raster = 0;
};

/// The sample holds the paper layer at the bottom and one empty raster layer.
LayerIds emptyImageLayers(int *width, int *height)
{
    clip::ClipFile file;
    LayerIds ids;
    if (!file.load(emptyImagePath().toUtf8().constData())) {
        return ids;
    }
    *width = int(file.canvasWidth());
    *height = int(file.canvasHeight());
    const std::vector<clip::LayerInfo> &layers = file.layers();
    ids.paper = layers[size_t(file.roots().front())].mainId;
    ids.raster = layers[size_t(file.roots().back())].mainId;
    return ids;
}

/// Pixels that cover the left half of the canvas with one colour.
std::vector<uint8_t> leftHalf(int width, int height, QRgb colour)
{
    std::vector<uint8_t> rgba(size_t(width) * height * 4, 0);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width / 2; ++x) {
            uint8_t *pixel = &rgba[(size_t(y) * width + x) * 4];
            pixel[0] = uint8_t(qRed(colour));
            pixel[1] = uint8_t(qGreen(colour));
            pixel[2] = uint8_t(qBlue(colour));
            pixel[3] = uint8_t(qAlpha(colour));
        }
    }
    return rgba;
}

/// Writes a file with the paper, a half red multiply layer at half opacity
/// and a hidden green layer clipped onto it.
QString writeTestFile(const QTemporaryDir &directory, int *width, int *height)
{
    const LayerIds ids = emptyImageLayers(width, height);
    if (!ids.raster) {
        return QString();
    }
    clip::ClipWriter writer;
    if (!writer.load(emptyImagePath().toUtf8().constData())) {
        return QString();
    }
    const std::vector<uint8_t> red = leftHalf(*width, *height, qRgba(255, 0, 0, 255));
    writer.setPixels(ids.raster, red.data(), uint32_t(*width), uint32_t(*height));
    clip::ClipWriter::LayerAttr base;
    base.name = "Base";
    base.opacity = 128;
    base.composite = 2;
    writer.setLayerAttr(ids.raster, base);

    std::vector<uint8_t> green(size_t(*width) * (*height) * 4, 0);
    for (size_t i = 0; i < green.size(); i += 4) {
        green[i + 1] = 255;
        green[i + 3] = 255;
    }
    const int64_t top = writer.addLayer(ids.raster, "Top", green.data(), uint32_t(*width), uint32_t(*height));
    if (top <= 0) {
        return QString();
    }
    clip::ClipWriter::LayerAttr clipped;
    clipped.clipping = 1;
    clipped.visibility = 0;
    clipped.composite = 0;
    clipped.opacity = 256;
    writer.setLayerAttr(top, clipped);

    const QString path = directory.filePath("drawing.clip");
    if (writer.save(path.toUtf8().constData()) <= 0) {
        return QString();
    }
    return path;
}

} // namespace

class KisClipImportContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testCompositeOps();
    void testImportLayers();
    void testImportThroughManager();
    void testImportFailures();
    void testImportTruncatedFile();
    void testImportIncorrectFormat();
    void testImportSampleFile();
};

void KisClipImportContractTest::testCompositeOps()
{
    QCOMPARE(KisClipConverter::compositeOpId(0), COMPOSITE_OVER);
    QCOMPARE(KisClipConverter::compositeOpId(2), COMPOSITE_MULT);
    QCOMPARE(KisClipConverter::compositeOpId(8), COMPOSITE_SCREEN);
    QCOMPARE(KisClipConverter::compositeOpId(14), COMPOSITE_OVERLAY);
    QCOMPARE(KisClipConverter::compositeOpId(26), COMPOSITE_LUMINIZE);
    QCOMPARE(KisClipConverter::compositeOpId(36), COMPOSITE_DIVIDE);
    QCOMPARE(KisClipConverter::compositeOpId(99), COMPOSITE_OVER);
}

void KisClipImportContractTest::testImportLayers()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    int width = 0;
    int height = 0;
    const QString path = writeTestFile(directory, &width, &height);
    QVERIFY(!path.isEmpty());

    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QScopedPointer<KisDocument> document(KisPart::instance()->createDocument());
    KisClipConverter converter(document.data());
    QVERIFY(converter.buildImage(&file).isOk());

    KisImageSP image = converter.image();
    QVERIFY(image);
    QCOMPARE(image->size(), QSize(width, height));

    // Bottom-up: the paper, then the clipping group of the base layer.
    const QList<KisNodeSP> nodes = childrenOf(image->root());
    QCOMPARE(nodes.size(), 2);
    QVERIFY(nodes[0]->inherits("KisPaintLayer"));
    QCOMPARE(devicePixel(nodes[0]->paintDevice(), width - 1, height - 1), qRgba(255, 255, 255, 255));

    KisNodeSP clipping = nodes[1];
    QVERIFY(clipping->inherits("KisGroupLayer"));
    QCOMPARE(clipping->name(), QString("Base"));
    QCOMPARE(clipping->compositeOpId(), COMPOSITE_MULT);
    const QList<KisNodeSP> clipped = childrenOf(clipping);
    QCOMPARE(clipped.size(), 2);

    KisLayerSP base = dynamic_cast<KisLayer *>(KisNodeSP(clipped[0]).data());
    QCOMPARE(base->name(), QString("Base"));
    QCOMPARE(base->compositeOpId(), COMPOSITE_OVER);
    QCOMPARE(base->opacity(), quint8(128));
    QVERIFY(!base->alphaChannelDisabled());
    QCOMPARE(devicePixel(base->paintDevice(), 0, 0), qRgba(255, 0, 0, 255));
    QCOMPARE(devicePixel(base->paintDevice(), width - 1, 0), qRgba(0, 0, 0, 0));

    KisLayerSP top = dynamic_cast<KisLayer *>(KisNodeSP(clipped[1]).data());
    QCOMPARE(top->name(), QString("Top"));
    QVERIFY(!top->visible());
    QVERIFY(top->alphaChannelDisabled());
    QCOMPARE(devicePixel(top->paintDevice(), width - 1, height - 1), qRgba(0, 255, 0, 255));
}

void KisClipImportContractTest::testImportThroughManager()
{
    QScopedPointer<KisDocument> document(KisPart::instance()->createDocument());
    KisImportExportManager manager(document.data());
    document->setFileBatchMode(true);

    // The mime type comes from the ".clip" suffix.
    const KisImportExportErrorCode status = manager.importDocument(emptyImagePath(), QString());
    QVERIFY2(status.isOk(), qPrintable(status.errorMessage()));
    QVERIFY(document->image());
    document->image()->waitForDone();
    QCOMPARE(document->image()->root()->childCount(), 2U);
}

void KisClipImportContractTest::testImportFailures()
{
    const QList<QByteArray> damaged = {
        QByteArray(),
        QByteArray("CSFCHUNK"),
        QByteArray("PK\x03\x04 not a clip file"),
    };
    for (QByteArray bytes : damaged) {
        QBuffer buffer(&bytes);
        QVERIFY(buffer.open(QIODevice::ReadOnly));
        QScopedPointer<KisDocument> document(KisPart::instance()->createDocument());
        KisClipConverter converter(document.data());
        QVERIFY(converter.buildImage(&buffer) == ImportExportCodes::FileFormatIncorrect);
        QVERIFY(!converter.image());
    }
}

void KisClipImportContractTest::testImportTruncatedFile()
{
    // Every length in the file is checked against its size, so a file cut
    // anywhere is refused.
    QFile file(emptyImagePath());
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray whole = file.readAll();
    for (int part = 1; part < 16; ++part) {
        QByteArray bytes = whole.left(whole.size() * part / 16);
        QBuffer buffer(&bytes);
        QVERIFY(buffer.open(QIODevice::ReadOnly));
        QScopedPointer<KisDocument> document(KisPart::instance()->createDocument());
        KisClipConverter converter(document.data());
        QVERIFY2(!converter.buildImage(&buffer).isOk(), qPrintable(QString::number(part)));
        QVERIFY(!converter.image());
    }
}

void KisClipImportContractTest::testImportIncorrectFormat()
{
    TestUtil::testImportIncorrectFormat(ClipMimetype);
}

namespace {

void countNodes(KisNodeSP parent, QMap<QString, int> *counts)
{
    for (KisNodeSP node = parent->firstChild(); node; node = node->nextSibling()) {
        (*counts)[QString::fromLatin1(node->metaObject()->className())]++;
        countNodes(node, counts);
    }
}

} // namespace

/**
 * Imports the file named by LIBREPAINT_CLIP_SAMPLE and prints the node
 * counts by kind and the difference between the flattened image and the
 * preview that CLIP STUDIO PAINT stored in the same file. It prints no
 * layer names and writes no file.
 */
void KisClipImportContractTest::testImportSampleFile()
{
    const QString path = qEnvironmentVariable("LIBREPAINT_CLIP_SAMPLE");
    if (path.isEmpty()) {
        QSKIP("LIBREPAINT_CLIP_SAMPLE names no file.");
    }

    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));

    QScopedPointer<KisDocument> document(KisPart::instance()->createDocument());
    KisClipConverter converter(document.data());
    const KisImportExportErrorCode status = converter.buildImage(&file);
    QVERIFY2(status.isOk(), qPrintable(status.errorMessage()));

    KisImageSP image = converter.image();
    QMap<QString, int> counts;
    countNodes(image->root(), &counts);
    qInfo() << "size" << image->size() << "resolution" << image->xRes() * 72.0 << "nodes" << counts;

    image->initialRefreshGraph();
    image->waitForDone();
    const QImage flattened = image->convertToQImage(image->bounds(), 0).convertToFormat(QImage::Format_ARGB32);
    const QImage preview = storedPreview(path).convertToFormat(QImage::Format_ARGB32);
    QCOMPARE(preview.size(), flattened.size());

    qint64 sum = 0;
    int maximum = 0;
    qint64 over16 = 0;
    const qint64 channels = qint64(preview.width()) * preview.height() * 3;
    for (int y = 0; y < preview.height(); ++y) {
        const QRgb *a = reinterpret_cast<const QRgb *>(flattened.constScanLine(y));
        const QRgb *b = reinterpret_cast<const QRgb *>(preview.constScanLine(y));
        for (int x = 0; x < preview.width(); ++x) {
            const int d[3] = {qAbs(qRed(a[x]) - qRed(b[x])), qAbs(qGreen(a[x]) - qGreen(b[x])), qAbs(qBlue(a[x]) - qBlue(b[x]))};
            for (int value : d) {
                sum += value;
                maximum = qMax(maximum, value);
                over16 += value > 16;
            }
        }
    }
    qInfo() << "difference to the stored preview: mean" << double(sum) / channels << "max" << maximum
            << "share over 16" << double(over16) / channels;
}

KISTEST_MAIN(KisClipImportContractTest)

#include "KisClipImportContractTest.moc"
