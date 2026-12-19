/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <simpletest.h>

#include <cstring>

#include <QBuffer>
#include <QPair>
#include <QTemporaryDir>
#include <QtEndian>

#include <KoColor.h>
#include <KoColorProfile.h>
#include <KoCompositeOpRegistry.h>
#include <KoStore.h>

#include <KisImportExportManager.h>
#include <application/ui/orchestration/KisPart.h>
#include <document/KisDocument.h>
#include <kis_group_layer.h>
#include <kis_image.h>
#include <kis_paint_device.h>
#include <kis_paint_layer.h>
#include <kis_transparency_mask.h>

#include <lz4.h>
#include <minilzo.h>

#include "filestest.h"

#include "KisProcreateBinaryPlist.h"
#include "KisProcreateChunk.h"
#include "KisProcreateConverter.h"
#include "KisProcreateDocument.h"

namespace {

const QString ProcreateMimetype = "application/x-procreate";

QByteArray bigEndian(quint64 value, int size)
{
    QByteArray bytes;
    for (int i = size - 1; i >= 0; --i) {
        bytes.append(char((value >> (8 * i)) & 0xFF));
    }
    return bytes;
}

QByteArray littleEndian32(quint32 value)
{
    QByteArray bytes(4, 0);
    qToLittleEndian(value, reinterpret_cast<uchar *>(bytes.data()));
    return bytes;
}

/// Writes the subset of the binary property list format that the test files use.
class PlistWriter
{
public:
    typedef QVector<QPair<QString, int>> Entries;

    int addString(const QString &value)
    {
        return add(marker(0x50, value.size()) + value.toLatin1());
    }

    int addInt(qint64 value)
    {
        return add(QByteArray(1, char(0x13)) + bigEndian(quint64(value), 8));
    }

    int addReal(double value)
    {
        quint64 bits = 0;
        memcpy(&bits, &value, sizeof(bits));
        return add(QByteArray(1, char(0x23)) + bigEndian(bits, 8));
    }

    int addBool(bool value)
    {
        return add(QByteArray(1, char(value ? 0x09 : 0x08)));
    }

    int addData(const QByteArray &value)
    {
        return add(marker(0x40, value.size()) + value);
    }

    int addUid(int value)
    {
        return add(QByteArray(1, char(0x81)) + bigEndian(quint64(value), 2));
    }

    int addArray(const QVector<int> &items)
    {
        QByteArray bytes = marker(0xA0, items.size());
        Q_FOREACH (int item, items) {
            bytes += bigEndian(quint64(item), RefSize);
        }
        return add(bytes);
    }

    int addDict(const Entries &entries)
    {
        QByteArray keys;
        QByteArray values;
        Q_FOREACH (const auto &entry, entries) {
            keys += bigEndian(quint64(addString(entry.first)), RefSize);
            values += bigEndian(quint64(entry.second), RefSize);
        }
        return add(marker(0xD0, entries.size()) + keys + values);
    }

    QByteArray finish(int top) const
    {
        QByteArray bytes("bplist00");
        QByteArray table;
        Q_FOREACH (const QByteArray &object, m_objects) {
            table += bigEndian(quint64(bytes.size()), OffsetSize);
            bytes += object;
        }
        const int tableOffset = bytes.size();
        bytes += table;
        bytes += QByteArray(6, 0);
        bytes += char(OffsetSize);
        bytes += char(RefSize);
        bytes += bigEndian(quint64(m_objects.size()), 8);
        bytes += bigEndian(quint64(top), 8);
        bytes += bigEndian(quint64(tableOffset), 8);
        return bytes;
    }

private:
    static const int RefSize = 2;
    static const int OffsetSize = 4;

    static QByteArray marker(int type, int count)
    {
        if (count < 15) {
            return QByteArray(1, char(type | count));
        }
        return QByteArray(1, char(type | 0xF)) + QByteArray(1, char(0x11)) + bigEndian(quint64(count), 2);
    }

    int add(const QByteArray &object)
    {
        m_objects.append(object);
        return m_objects.size() - 1;
    }

    QVector<QByteArray> m_objects;
};

struct TestLayer {
    QString uuid;
    QString name;
    double opacity {1.0};
    bool hidden {false};
    bool clipped {false};
    int blend {0};
    QString maskUuid;
    bool isGroup {false};
    QVector<TestLayer> children;
};

/// Writes Document.archive the way NSKeyedArchiver lays it out.
class ArchiveWriter
{
public:
    ArchiveWriter()
    {
        m_pool.append(m_plist.addString("$null"));
    }

    PlistWriter &plist()
    {
        return m_plist;
    }

    /// Adds an object to "$objects" and returns a Uid value that refers to it.
    int pooled(int object)
    {
        m_pool.append(object);
        return m_plist.addUid(m_pool.size() - 1);
    }

    int string(const QString &value)
    {
        return pooled(m_plist.addString(value));
    }

    int classRef(const QString &name)
    {
        return pooled(m_plist.addDict({{"$classname", m_plist.addString(name)},
                                       {"$classes", m_plist.addArray({m_plist.addString(name), m_plist.addString("NSObject")})}}));
    }

    int array(const QVector<int> &uids)
    {
        return pooled(m_plist.addDict({{"NS.objects", m_plist.addArray(uids)}, {"$class", classRef("NSMutableArray")}}));
    }

    int layer(const TestLayer &layer)
    {
        if (layer.isGroup) {
            return pooled(m_plist.addDict({{"$class", classRef("SilicaGroup")},
                                           {"name", string(layer.name)},
                                           {"isHidden", m_plist.addBool(layer.hidden)},
                                           {"opacity", m_plist.addReal(layer.opacity)},
                                           {"children", layers(layer.children)}}));
        }

        PlistWriter::Entries entries {{"$class", classRef("SilicaLayer")},
                                      {"UUID", string(layer.uuid)},
                                      {"name", string(layer.name)},
                                      {"opacity", m_plist.addReal(layer.opacity)},
                                      {"hidden", m_plist.addBool(layer.hidden)},
                                      {"clipped", m_plist.addBool(layer.clipped)},
                                      {"blend", m_plist.addInt(qMin(layer.blend, 19))},
                                      {"extendedBlend", m_plist.addInt(layer.blend)}};
        if (layer.maskUuid.isEmpty()) {
            entries.append({"mask", m_plist.addUid(0)});
        } else {
            TestLayer mask;
            mask.uuid = layer.maskUuid;
            entries.append({"mask", this->layer(mask)});
        }
        return pooled(m_plist.addDict(entries));
    }

    int layers(const QVector<TestLayer> &list)
    {
        QVector<int> uids;
        Q_FOREACH (const TestLayer &item, list) {
            uids.append(layer(item));
        }
        return array(uids);
    }

    QByteArray finish(int rootDict)
    {
        const int root = pooled(rootDict);
        const int top = m_plist.addDict({{"$version", m_plist.addInt(100000)},
                                         {"$archiver", m_plist.addString("NSKeyedArchiver")},
                                         {"$top", m_plist.addDict({{"root", root}})},
                                         {"$objects", m_plist.addArray(m_pool)}});
        return m_plist.finish(top);
    }

private:
    PlistWriter m_plist;
    QVector<int> m_pool;
};

QByteArray lz4Block(const QByteArray &data)
{
    QByteArray compressed(LZ4_compressBound(data.size()), 0);
    const int size = LZ4_compress_default(data.constData(), compressed.data(), data.size(), compressed.size());
    compressed.truncate(size);
    return QByteArray("bv41") + littleEndian32(quint32(data.size())) + littleEndian32(quint32(size)) + compressed;
}

QByteArray lz4Chunk(const QByteArray &data)
{
    return lz4Block(data) + QByteArray("bv4$");
}

QByteArray lzoChunk(const QByteArray &data)
{
    QByteArray work(LZO1X_1_MEM_COMPRESS, 0);
    QByteArray compressed(data.size() + data.size() / 16 + 64 + 3, 0);
    lzo_uint size = 0;
    lzo_init();
    lzo1x_1_compress(reinterpret_cast<const unsigned char *>(data.constData()),
                     lzo_uint(data.size()),
                     reinterpret_cast<unsigned char *>(compressed.data()),
                     &size,
                     work.data());
    compressed.truncate(int(size));
    return compressed;
}

const QSize CanvasSize(6, 5);
const int TileSize = 4;

/// The opaque test pixel of a layer at a position of the stored canvas, top-left origin.
QRgb storedPixel(int seed, int x, int y)
{
    return qRgba(10 * x + seed, 10 * y + seed, seed, 255);
}

quint8 storedMaskValue(int x, int y)
{
    return quint8(20 * x + y);
}

/// The bytes of one tile as the file stores them: bottom scanline first.
QByteArray tileBytes(const QRect &rect, int seed, bool grayscale)
{
    QByteArray bytes;
    for (int y = rect.bottom(); y >= rect.top(); --y) {
        for (int x = rect.left(); x <= rect.right(); ++x) {
            if (grayscale) {
                bytes.append(char(storedMaskValue(x, y)));
            } else {
                const QRgb pixel = storedPixel(seed, x, y);
                bytes.append(char(qRed(pixel)));
                bytes.append(char(qGreen(pixel)));
                bytes.append(char(qBlue(pixel)));
                bytes.append(char(qAlpha(pixel)));
            }
        }
    }
    return bytes;
}

void writeEntry(KoStore *store, const QString &name, const QByteArray &bytes)
{
    QVERIFY(store->open(name));
    QCOMPARE(store->write(bytes), qint64(bytes.size()));
    QVERIFY(store->close());
}

void writeLayerTiles(KoStore *store, const QString &uuid, int seed, bool lz4, bool grayscale, bool corrupt = false)
{
    const KisProcreateChunk::Grid grid {CanvasSize, TileSize};
    for (int row = 0; row < grid.rows(); ++row) {
        for (int column = 0; column < grid.columns(); ++column) {
            const QByteArray pixels = tileBytes(grid.tileRect(column, row), seed, grayscale);
            QByteArray chunk = lz4 ? lz4Chunk(pixels) : lzoChunk(pixels);
            if (corrupt) {
                chunk.truncate(chunk.size() / 2);
            }
            writeEntry(store, QString("%1/%2~%3.%4").arg(uuid).arg(column).arg(row).arg(lz4 ? "lz4" : "chunk"), chunk);
        }
    }
}

struct TestFile {
    int orientation {1};
    bool flipHorizontally {false};
    bool flipVertically {false};
    bool corruptTile {false};
    bool withArchive {true};
};

const int BottomSeed = 1;
const int ChildSeed = 2;
const int BaseSeed = 3;
const int TopSeed = 4;

QByteArray buildFile(const TestFile &options)
{
    TestLayer top;
    top.uuid = "TOP";
    top.name = "Top";
    top.opacity = 0.5;
    top.clipped = true;
    top.blend = 1;

    TestLayer base;
    base.uuid = "BASE";
    base.name = "Base";
    base.blend = 21;

    TestLayer child;
    child.uuid = "CHILD";
    child.name = "Child";
    child.maskUuid = "CHILDMASK";

    TestLayer group;
    group.isGroup = true;
    group.name = "Group";
    group.hidden = true;
    group.children = {child};

    TestLayer bottom;
    bottom.uuid = "BOTTOM";
    bottom.name = "Bottom";

    ArchiveWriter archive;
    PlistWriter &plist = archive.plist();

    QByteArray background;
    const float backgroundColor[4] = {1.0f, 0.0f, 0.0f, 1.0f};
    for (float component : backgroundColor) {
        quint32 bits = 0;
        memcpy(&bits, &component, sizeof(bits));
        background += littleEndian32(bits);
    }

    const QByteArray archiveBytes = archive.finish(plist.addDict({
        {"$class", archive.classRef("SilicaDocument")},
        {"size", archive.string(QString("{%1, %2}").arg(CanvasSize.width()).arg(CanvasSize.height()))},
        {"tileSize", plist.addInt(TileSize)},
        {"orientation", plist.addInt(options.orientation)},
        {"flippedHorizontally", plist.addBool(options.flipHorizontally)},
        {"flippedVertically", plist.addBool(options.flipVertically)},
        {"backgroundHidden", plist.addBool(false)},
        {"backgroundColor", archive.pooled(plist.addData(background))},
        {"name", archive.string("Doc")},
        {"SilicaDocumentArchiveDPIKey", plist.addReal(144.0)},
        {"unwrappedLayers", archive.layers({top, base, group, bottom})},
    }));

    QBuffer buffer;
    buffer.open(QIODevice::ReadWrite);
    {
        QScopedPointer<KoStore> store(KoStore::createStore(&buffer, KoStore::Write, ProcreateMimetype.toLatin1(), KoStore::Zip, false));
        if (options.withArchive) {
            writeEntry(store.data(), "Document.archive", archiveBytes);
        }
        writeLayerTiles(store.data(), "TOP", TopSeed, true, false);
        writeLayerTiles(store.data(), "BASE", BaseSeed, false, false);
        writeLayerTiles(store.data(), "CHILD", ChildSeed, true, false);
        writeLayerTiles(store.data(), "CHILDMASK", 0, true, true);
        writeLayerTiles(store.data(), "BOTTOM", BottomSeed, true, false, options.corruptTile);
    }
    return buffer.data();
}

QRgb devicePixel(KisPaintDeviceSP device, int x, int y)
{
    quint8 bgra[4] = {0, 0, 0, 0};
    device->readBytes(bgra, x, y, 1, 1);
    return qRgba(bgra[2], bgra[1], bgra[0], bgra[3]);
}

KisLayer *asLayer(KisNodeSP node)
{
    return qobject_cast<KisLayer *>(node.data());
}

QList<KisNodeSP> childrenOf(KisNodeSP node)
{
    QList<KisNodeSP> children;
    for (KisNodeSP child = node->firstChild(); child; child = child->nextSibling()) {
        children.append(child);
    }
    return children;
}

} // namespace

class KisProcreateImportContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testBinaryPlistValues();
    void testBinaryPlistRejectsDamagedInput();
    void testLz4Chunk();
    void testLzoChunk();
    void testTileGrid();
    void testOrientation();
    void testImportLayers();
    void testImportOrientation();
    void testImportFailures();
    void testImportThroughManager();
    void testImportIncorrectFormat();
    void testImportSampleFile();
};

void KisProcreateImportContractTest::testBinaryPlistValues()
{
    PlistWriter writer;
    const int top = writer.addDict({{"int", writer.addInt(300)},
                                    {"real", writer.addReal(1.5)},
                                    {"yes", writer.addBool(true)},
                                    {"data", writer.addData(QByteArray("\x01\x02\x03", 3))},
                                    {"uid", writer.addUid(7)},
                                    {"long", writer.addString(QString(40, 'x'))},
                                    {"array", writer.addArray({writer.addInt(1), writer.addInt(2)})}});

    KisProcreateBinaryPlist plist;
    QVERIFY(plist.parse(writer.finish(top)));
    QCOMPARE(plist.topObject(), top);

    typedef KisProcreateBinaryPlist P;
    QCOMPARE(plist.object(plist.dictValue(top, "int")).type, P::Int);
    QCOMPARE(plist.object(plist.dictValue(top, "int")).integer, qint64(300));
    QCOMPARE(plist.object(plist.dictValue(top, "real")).real, 1.5);
    QCOMPARE(plist.object(plist.dictValue(top, "yes")).type, P::Bool);
    QCOMPARE(plist.object(plist.dictValue(top, "yes")).integer, qint64(1));
    QCOMPARE(plist.object(plist.dictValue(top, "data")).data, QByteArray("\x01\x02\x03", 3));
    QCOMPARE(plist.object(plist.dictValue(top, "uid")).type, P::Uid);
    QCOMPARE(plist.object(plist.dictValue(top, "uid")).integer, qint64(7));
    QCOMPARE(plist.object(plist.dictValue(top, "long")).string, QString(40, 'x'));

    const P::Object &array = plist.object(plist.dictValue(top, "array"));
    QCOMPARE(array.type, P::Array);
    QCOMPARE(array.items.size(), 2);
    QCOMPARE(plist.object(array.items[1]).integer, qint64(2));

    QCOMPARE(plist.dictValue(top, "absent"), -1);
}

void KisProcreateImportContractTest::testBinaryPlistRejectsDamagedInput()
{
    PlistWriter writer;
    const QByteArray bytes = writer.finish(writer.addDict({{"key", writer.addString("value")}}));

    KisProcreateBinaryPlist plist;
    QVERIFY(plist.parse(bytes));
    QVERIFY(!plist.parse(bytes.left(bytes.size() - 1)));
    QVERIFY(!plist.parse(QByteArray("not a property list, only text of a similar length")));
    QVERIFY(!plist.parse(QByteArray()));

    // An object offset that points into the trailer.
    QByteArray damaged = bytes;
    damaged[damaged.size() - 32 - 1] = char(0xFF);
    damaged[damaged.size() - 32 - 2] = char(0xFF);
    QVERIFY(!plist.parse(damaged));
}

void KisProcreateImportContractTest::testLz4Chunk()
{
    QByteArray data;
    for (int i = 0; i < 4096; ++i) {
        data.append(char((i * 7) % 31));
    }

    QByteArray result;
    QVERIFY(KisProcreateChunk::decompressLz4(lz4Chunk(data), data.size(), &result));
    QCOMPARE(result, data);

    // Two blocks: the second block refers back into the output of the first.
    const int firstSize = 1000;
    const int offsets[2] = {0, firstSize};
    const int sizes[2] = {firstSize, int(data.size()) - firstSize};
    LZ4_stream_t *stream = LZ4_createStream();
    QByteArray linked;
    for (int i = 0; i < 2; ++i) {
        QByteArray compressed(LZ4_compressBound(sizes[i]), 0);
        const int size = LZ4_compress_fast_continue(stream, data.constData() + offsets[i], compressed.data(), sizes[i], compressed.size(), 1);
        linked += QByteArray("bv41") + littleEndian32(quint32(sizes[i])) + littleEndian32(quint32(size)) + compressed.left(size);
    }
    LZ4_freeStream(stream);
    linked += "bv4$";
    QVERIFY(KisProcreateChunk::decompressLz4(linked, data.size(), &result));
    QCOMPARE(result, data);

    // A stored block followed by a compressed block.
    const QByteArray stored = QByteArray("bv4-") + littleEndian32(8) + littleEndian32(8) + QByteArray("ABCDEFGH");
    QVERIFY(KisProcreateChunk::decompressLz4(stored + lz4Block(data) + "bv4$", 8 + data.size(), &result));
    QCOMPARE(result, QByteArray("ABCDEFGH") + data);

    QVERIFY(!KisProcreateChunk::decompressLz4(lz4Chunk(data), data.size() + 1, &result));
    QVERIFY(!KisProcreateChunk::decompressLz4(lz4Chunk(data), data.size() - 1, &result));
    QVERIFY(!KisProcreateChunk::decompressLz4(lz4Chunk(data).left(40), data.size(), &result));
    QVERIFY(!KisProcreateChunk::decompressLz4(lz4Block(data), data.size(), &result));
    QVERIFY(!KisProcreateChunk::decompressLz4(QByteArray("abcdefgh"), 8, &result));
}

void KisProcreateImportContractTest::testLzoChunk()
{
    QByteArray data;
    for (int i = 0; i < 4096; ++i) {
        data.append(char((i * 5) % 23));
    }

    QByteArray result;
    QVERIFY(KisProcreateChunk::decompressLzo(lzoChunk(data), data.size(), &result));
    QCOMPARE(result, data);

    QVERIFY(!KisProcreateChunk::decompressLzo(lzoChunk(data), data.size() + 1, &result));
    QVERIFY(!KisProcreateChunk::decompressLzo(lzoChunk(data), data.size() - 1, &result));
    QVERIFY(!KisProcreateChunk::decompressLzo(lzoChunk(data).left(10), data.size(), &result));
}

void KisProcreateImportContractTest::testTileGrid()
{
    const KisProcreateChunk::Grid grid {CanvasSize, TileSize};
    QCOMPARE(grid.columns(), 2);
    QCOMPARE(grid.rows(), 2);

    // Row 0 is the bottom row; the last column and row hold the remainder.
    QCOMPARE(grid.tileRect(0, 0), QRect(0, 1, 4, 4));
    QCOMPARE(grid.tileRect(1, 0), QRect(4, 1, 2, 4));
    QCOMPARE(grid.tileRect(0, 1), QRect(0, 0, 4, 1));
    QCOMPARE(grid.tileRect(1, 1), QRect(4, 0, 2, 1));

    // The first stored scanline is the bottom scanline of the tile.
    const QImage image = KisProcreateChunk::tileImage(QByteArray("\x01\x02\x03\x04", 4), QSize(2, 2), QImage::Format_Grayscale8);
    QCOMPARE(image.constScanLine(0)[0], uchar(3));
    QCOMPARE(image.constScanLine(1)[1], uchar(2));
}

void KisProcreateImportContractTest::testOrientation()
{
    const QSize stored(3, 2);
    const int width = stored.width();
    const int height = stored.height();

    QImage source(stored, QImage::Format_Grayscale8);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            source.scanLine(y)[x] = uchar(10 * y + x);
        }
    }

    for (int orientation = 1; orientation <= 4; ++orientation) {
        for (int flips = 0; flips < 4; ++flips) {
            const bool flipHorizontally = flips & 1;
            const bool flipVertically = flips & 2;

            QImage image = source;
            QRect rect(QPoint(0, 0), stored);
            KisProcreateChunk::orient(&image, &rect, stored, orientation, flipHorizontally, flipVertically);

            QCOMPARE(rect, QRect(QPoint(0, 0), KisProcreateChunk::orientedSize(stored, orientation)));
            QCOMPARE(image.size(), rect.size());

            for (int y = 0; y < height; ++y) {
                for (int x = 0; x < width; ++x) {
                    const int fx = flipHorizontally ? width - 1 - x : x;
                    const int fy = flipVertically ? height - 1 - y : y;
                    QPoint target(fx, fy);
                    if (orientation == 2) {
                        target = QPoint(width - 1 - fx, height - 1 - fy);
                    } else if (orientation == 3) {
                        target = QPoint(fy, width - 1 - fx);
                    } else if (orientation == 4) {
                        target = QPoint(height - 1 - fy, fx);
                    }
                    QCOMPARE(image.constScanLine(target.y())[target.x()], uchar(10 * y + x));
                }
            }
        }
    }

    // A tile keeps its place relative to the canvas.
    QImage tile(QSize(1, 1), QImage::Format_Grayscale8);
    QRect tileRect(2, 0, 1, 1);
    KisProcreateChunk::orient(&tile, &tileRect, stored, 4, false, false);
    QCOMPARE(tileRect, QRect(1, 2, 1, 1));
}

void KisProcreateImportContractTest::testImportLayers()
{
    QScopedPointer<KisDocument> document(KisPart::instance()->createDocument());
    QByteArray bytes = buildFile(TestFile());
    QBuffer buffer(&bytes);
    QVERIFY(buffer.open(QIODevice::ReadOnly));

    KisProcreateConverter converter(document.data());
    QVERIFY(converter.buildImage(&buffer).isOk());

    KisImageSP image = converter.image();
    QVERIFY(image);
    QCOMPARE(image->size(), CanvasSize);
    QCOMPARE(image->objectName(), QString("Doc"));
    QCOMPARE(image->xRes(), 2.0);
    const quint8 *background = image->defaultProjectionColor().data();
    QCOMPARE(qRgba(background[2], background[1], background[0], background[3]), qRgba(255, 0, 0, 255));

    // Bottom-up: the bottom layer, the group, then the clipping group.
    const QList<KisNodeSP> nodes = childrenOf(image->root());
    QCOMPARE(nodes.size(), 3);

    KisNodeSP bottom = nodes[0];
    QCOMPARE(bottom->name(), QString("Bottom"));
    QVERIFY(bottom->inherits("KisPaintLayer"));
    QVERIFY(bottom->visible());
    QCOMPARE(bottom->compositeOpId(), COMPOSITE_OVER);
    for (int y = 0; y < CanvasSize.height(); ++y) {
        for (int x = 0; x < CanvasSize.width(); ++x) {
            QCOMPARE(devicePixel(bottom->paintDevice(), x, y), storedPixel(BottomSeed, x, y));
        }
    }

    KisNodeSP group = nodes[1];
    QCOMPARE(group->name(), QString("Group"));
    QVERIFY(group->inherits("KisGroupLayer"));
    QVERIFY(!group->visible());
    QCOMPARE(group->childCount(), 1U);

    KisNodeSP child = group->firstChild();
    QCOMPARE(child->name(), QString("Child"));
    QCOMPARE(devicePixel(child->paintDevice(), 5, 0), storedPixel(ChildSeed, 5, 0));
    QCOMPARE(child->childCount(), 1U);
    KisNodeSP mask = child->firstChild();
    QVERIFY(mask->inherits("KisTransparencyMask"));
    for (int y = 0; y < CanvasSize.height(); ++y) {
        for (int x = 0; x < CanvasSize.width(); ++x) {
            quint8 value = 0;
            mask->paintDevice()->readBytes(&value, x, y, 1, 1);
            QCOMPARE(value, storedMaskValue(x, y));
        }
    }
    quint8 outside = 0;
    mask->paintDevice()->readBytes(&outside, 100, 100, 1, 1);
    QCOMPARE(outside, quint8(255));

    // The base layer and the layer clipped onto it share a group that takes
    // the blend mode of the base layer.
    KisNodeSP clipping = nodes[2];
    QCOMPARE(clipping->name(), QString("Base"));
    QVERIFY(clipping->inherits("KisGroupLayer"));
    QCOMPARE(clipping->compositeOpId(), COMPOSITE_VIVID_LIGHT);
    const QList<KisNodeSP> clipped = childrenOf(clipping);
    QCOMPARE(clipped.size(), 2);

    QCOMPARE(clipped[0]->name(), QString("Base"));
    QCOMPARE(clipped[0]->compositeOpId(), COMPOSITE_OVER);
    QVERIFY(!asLayer(clipped[0])->alphaChannelDisabled());
    QCOMPARE(devicePixel(clipped[0]->paintDevice(), 0, 4), storedPixel(BaseSeed, 0, 4));

    QCOMPARE(clipped[1]->name(), QString("Top"));
    QCOMPARE(clipped[1]->compositeOpId(), COMPOSITE_MULT);
    QCOMPARE(clipped[1]->opacity(), quint8(128));
    QVERIFY(asLayer(clipped[1])->alphaChannelDisabled());
    QCOMPARE(devicePixel(clipped[1]->paintDevice(), 4, 1), storedPixel(TopSeed, 4, 1));
}

void KisProcreateImportContractTest::testImportOrientation()
{
    TestFile options;
    options.orientation = 4;
    options.flipHorizontally = true;

    QScopedPointer<KisDocument> document(KisPart::instance()->createDocument());
    QByteArray bytes = buildFile(options);
    QBuffer buffer(&bytes);
    QVERIFY(buffer.open(QIODevice::ReadOnly));

    KisProcreateConverter converter(document.data());
    QVERIFY(converter.buildImage(&buffer).isOk());

    KisImageSP image = converter.image();
    QCOMPARE(image->size(), CanvasSize.transposed());

    // The flip applies on the stored canvas, the quarter turn after it.
    KisNodeSP bottom = image->root()->firstChild();
    for (int y = 0; y < CanvasSize.height(); ++y) {
        for (int x = 0; x < CanvasSize.width(); ++x) {
            const int flippedX = CanvasSize.width() - 1 - x;
            const QPoint target(CanvasSize.height() - 1 - y, flippedX);
            QCOMPARE(devicePixel(bottom->paintDevice(), target.x(), target.y()), storedPixel(BottomSeed, x, y));
        }
    }
}

void KisProcreateImportContractTest::testImportFailures()
{
    {
        TestFile options;
        options.corruptTile = true;
        QScopedPointer<KisDocument> document(KisPart::instance()->createDocument());
        QByteArray bytes = buildFile(options);
        QBuffer buffer(&bytes);
        QVERIFY(buffer.open(QIODevice::ReadOnly));
        KisProcreateConverter converter(document.data());
        QVERIFY(converter.buildImage(&buffer) == KisImportExportErrorCode(ImportExportCodes::ErrorWhileReading));
        QVERIFY(!converter.image());
    }
    {
        TestFile options;
        options.withArchive = false;
        QScopedPointer<KisDocument> document(KisPart::instance()->createDocument());
        QByteArray bytes = buildFile(options);
        QBuffer buffer(&bytes);
        QVERIFY(buffer.open(QIODevice::ReadOnly));
        KisProcreateConverter converter(document.data());
        QVERIFY(converter.buildImage(&buffer) == KisImportExportErrorCode(ImportExportCodes::FileFormatIncorrect));
    }
}

void KisProcreateImportContractTest::testImportThroughManager()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath("drawing.procreate");
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(buildFile(TestFile()));
    }

    QScopedPointer<KisDocument> document(KisPart::instance()->createDocument());
    KisImportExportManager manager(document.data());
    document->setFileBatchMode(true);

    // The mime type comes from the ".procreate" suffix.
    const KisImportExportErrorCode status = manager.importDocument(path, QString());
    QVERIFY2(status.isOk(), qPrintable(status.errorMessage()));
    QVERIFY(document->image());
    document->image()->waitForDone();
    QCOMPARE(document->image()->size(), CanvasSize);
    QCOMPARE(document->image()->root()->childCount(), 3U);
}

void KisProcreateImportContractTest::testImportIncorrectFormat()
{
    TestUtil::testImportIncorrectFormat(ProcreateMimetype);
}

namespace {

void printNodes(KisNodeSP parent, int depth)
{
    for (KisNodeSP node = parent->lastChild(); node; node = node->prevSibling()) {
        qInfo().noquote() << QString(2 * depth, ' ') + node->name()
                          << node->metaObject()->className()
                          << "op" << node->compositeOpId()
                          << "opacity" << node->opacity()
                          << "visible" << node->visible()
                          << "bounds" << node->exactBounds();
        printNodes(node, depth + 1);
    }
}

} // namespace

/**
 * Imports the file named by LIBREPAINT_PROCREATE_SAMPLE, prints its layer
 * tree and writes the flattened image next to it as "<file>.png", for a
 * comparison with QuickLook/Thumbnail.png of the same file.
 */
void KisProcreateImportContractTest::testImportSampleFile()
{
    const QString path = qEnvironmentVariable("LIBREPAINT_PROCREATE_SAMPLE");
    if (path.isEmpty()) {
        QSKIP("LIBREPAINT_PROCREATE_SAMPLE names no file.");
    }

    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));

    QScopedPointer<KisDocument> document(KisPart::instance()->createDocument());
    KisProcreateConverter converter(document.data());
    const KisImportExportErrorCode status = converter.buildImage(&file);
    QVERIFY2(status.isOk(), qPrintable(status.errorMessage()));

    KisImageSP image = converter.image();
    qInfo() << "size" << image->size() << "resolution" << image->xRes() * 72.0
            << "profile" << image->colorSpace()->profile()->name()
            << "background" << image->defaultProjectionColor().toQColor();
    printNodes(image->root(), 0);

    image->initialRefreshGraph();
    image->waitForDone();
    QVERIFY(image->convertToQImage(image->bounds(), 0).save(path + ".png"));
}

KISTEST_MAIN(KisProcreateImportContractTest)

#include "KisProcreateImportContractTest.moc"
