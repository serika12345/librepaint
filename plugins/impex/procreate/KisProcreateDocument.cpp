/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisProcreateDocument.h"

#include <cmath>
#include <cstring>

#include <QRegularExpression>
#include <QtEndian>

#include <KoCompositeOpRegistry.h>

#include "KisProcreateBinaryPlist.h"

namespace {

const int MaxCanvasSide = 65536;
const int MaxTileSide = 8192;
const int MaxGroupDepth = 64;

/**
 * Access to the object graph of an NSKeyedArchiver property list: "$objects"
 * is the object pool, and a Uid value refers to an entry of that pool. Entry
 * 0 is the "$null" placeholder.
 */
class KeyedArchive
{
public:
    explicit KeyedArchive(const KisProcreateBinaryPlist &plist)
        : m_plist(plist)
        , m_pool(plist.dictValue(plist.topObject(), "$objects"))
    {
    }

    int root() const
    {
        const int top = m_plist.dictValue(m_plist.topObject(), "$top");
        return resolve(m_plist.dictValue(top, "root"));
    }

    /// Returns the object stored under @p key, or -1 for a missing or null value.
    int field(int object, const char *key) const
    {
        return resolve(m_plist.dictValue(object, QLatin1String(key)));
    }

    bool readBool(int object, const char *key, bool fallback) const
    {
        const KisProcreateBinaryPlist::Object &value = m_plist.object(field(object, key));
        return value.type == KisProcreateBinaryPlist::Bool ? value.integer != 0 : fallback;
    }

    qint64 readInt(int object, const char *key, qint64 fallback) const
    {
        const KisProcreateBinaryPlist::Object &value = m_plist.object(field(object, key));
        return value.type == KisProcreateBinaryPlist::Int ? value.integer : fallback;
    }

    double readReal(int object, const char *key, double fallback) const
    {
        const KisProcreateBinaryPlist::Object &value = m_plist.object(field(object, key));
        if (value.type == KisProcreateBinaryPlist::Real) {
            return value.real;
        }
        return value.type == KisProcreateBinaryPlist::Int ? double(value.integer) : fallback;
    }

    /// Reads a plain string or an NSString/NSMutableString object.
    QString readString(int object, const char *key) const
    {
        const int index = field(object, key);
        const KisProcreateBinaryPlist::Object &value = m_plist.object(index);
        if (value.type == KisProcreateBinaryPlist::String) {
            return value.string;
        }
        const KisProcreateBinaryPlist::Object &wrapped = m_plist.object(field(index, "NS.string"));
        return wrapped.type == KisProcreateBinaryPlist::String ? wrapped.string : QString();
    }

    /// Reads a data value or an NSData/NSMutableData object.
    QByteArray readData(int object, const char *key) const
    {
        const int index = field(object, key);
        const KisProcreateBinaryPlist::Object &value = m_plist.object(index);
        if (value.type == KisProcreateBinaryPlist::Data) {
            return value.data;
        }
        const KisProcreateBinaryPlist::Object &wrapped = m_plist.object(field(index, "NS.data"));
        return wrapped.type == KisProcreateBinaryPlist::Data ? wrapped.data : QByteArray();
    }

    QString className(int object) const
    {
        return readString(field(object, "$class"), "$classname");
    }

    /// Reads the elements of an NSArray stored under @p key.
    QVector<int> readArray(int object, const char *key) const
    {
        QVector<int> result;
        const KisProcreateBinaryPlist::Object &array = m_plist.object(field(field(object, key), "NS.objects"));
        if (array.type == KisProcreateBinaryPlist::Array) {
            Q_FOREACH (int item, array.items) {
                result.append(resolve(item));
            }
        }
        return result;
    }

private:
    int resolve(int index) const
    {
        const KisProcreateBinaryPlist::Object &value = m_plist.object(index);
        if (value.type != KisProcreateBinaryPlist::Uid) {
            return index;
        }
        const KisProcreateBinaryPlist::Object &pool = m_plist.object(m_pool);
        if (pool.type != KisProcreateBinaryPlist::Array || value.integer <= 0 || value.integer >= pool.items.size()) {
            return -1;
        }
        return pool.items[int(value.integer)];
    }

    const KisProcreateBinaryPlist &m_plist;
    int m_pool;
};

/// Parses the "{width, height}" notation of NSStringFromCGSize.
bool parseSize(const QString &text, QSize *size)
{
    static const QRegularExpression pattern(
        QStringLiteral("^\\{\\s*([0-9]+(?:\\.[0-9]+)?)\\s*,\\s*([0-9]+(?:\\.[0-9]+)?)\\s*\\}$"));
    const QRegularExpressionMatch match = pattern.match(text.trimmed());
    if (!match.hasMatch()) {
        return false;
    }
    const double width = match.captured(1).toDouble();
    const double height = match.captured(2).toDouble();
    if (width < 1.0 || height < 1.0 || width > MaxCanvasSide || height > MaxCanvasSide) {
        return false;
    }
    *size = QSize(int(width), int(height));
    return true;
}

/// The newest blend key present in the layer wins.
int readBlendMode(const KeyedArchive &archive, int object)
{
    static const char *const keys[] = {"extendedBlend2", "extendedBlend", "blend"};
    for (const char *key : keys) {
        const qint64 value = archive.readInt(object, key, -1);
        if (value >= 0) {
            return int(value);
        }
    }
    return 0;
}

bool parseLayerTree(const KeyedArchive &archive, const QVector<int> &objects, int depth, QVector<KisProcreateLayer> *layers)
{
    if (depth > MaxGroupDepth) {
        return false;
    }

    Q_FOREACH (int object, objects) {
        const QString className = archive.className(object);
        KisProcreateLayer layer;

        if (className == QLatin1String("SilicaGroup")) {
            layer.isGroup = true;
            layer.name = archive.readString(object, "name");
            layer.opacity = archive.readReal(object, "opacity", 1.0);
            layer.hidden = archive.readBool(object, "isHidden", false);
            layer.locked = archive.readBool(object, "isLocked", false);
            layer.collapsed = archive.readBool(object, "isCollapsed", false);
            if (!parseLayerTree(archive, archive.readArray(object, "children"), depth + 1, &layer.children)) {
                return false;
            }
        } else if (className == QLatin1String("SilicaLayer")) {
            layer.uuid = archive.readString(object, "UUID");
            if (layer.uuid.isEmpty()) {
                return false;
            }
            layer.name = archive.readString(object, "name");
            layer.opacity = archive.readReal(object, "opacity", 1.0);
            layer.hidden = archive.readBool(object, "hidden", false);
            layer.locked = archive.readBool(object, "locked", false);
            layer.clipped = archive.readBool(object, "clipped", false);
            layer.alphaLocked = archive.readBool(object, "preserve", false);
            layer.blendMode = readBlendMode(archive, object);
            layer.maskUuid = archive.readString(archive.field(object, "mask"), "UUID");
        } else {
            // An entry of a class this reader does not know keeps the rest of
            // the document readable.
            continue;
        }

        layers->append(layer);
    }
    return true;
}

} // namespace

bool KisProcreateDocument::parse(const QByteArray &bytes, KisProcreateDocument *document)
{
    KisProcreateBinaryPlist plist;
    if (!plist.parse(bytes)) {
        return false;
    }

    const KeyedArchive archive(plist);
    const int root = archive.root();
    if (root < 0) {
        return false;
    }

    KisProcreateDocument result;

    if (!parseSize(archive.readString(root, "size"), &result.size)) {
        return false;
    }

    const qint64 tileSize = archive.readInt(root, "tileSize", 0);
    if (tileSize < 1 || tileSize > MaxTileSide) {
        return false;
    }
    result.tileSize = int(tileSize);

    result.orientation = int(archive.readInt(root, "orientation", 1));
    result.flippedHorizontally = archive.readBool(root, "flippedHorizontally", false);
    result.flippedVertically = archive.readBool(root, "flippedVertically", false);
    result.backgroundHidden = archive.readBool(root, "backgroundHidden", false);
    result.name = archive.readString(root, "name");

    // Four little-endian 32 bit floats: red, green, blue and alpha.
    const QByteArray background = archive.readData(root, "backgroundColor");
    if (background.size() >= 16) {
        for (int i = 0; i < 4; ++i) {
            const quint32 bits = qFromLittleEndian<quint32>(reinterpret_cast<const uchar *>(background.constData()) + 4 * i);
            float value = 0.0f;
            memcpy(&value, &bits, sizeof(value));
            result.backgroundColor[i] = std::isfinite(value) ? qBound(0.0f, value, 1.0f) : 1.0f;
        }
    }

    const double dpi = archive.readReal(root, "SilicaDocumentArchiveDPIKey", 0.0);
    result.dpi = std::isfinite(dpi) && dpi > 0.0 ? dpi : 0.0;

    const int profile = archive.field(root, "colorProfile");
    result.colorProfileName = archive.readString(profile, "SiColorProfileArchiveICCNameKey");
    result.colorProfileData = archive.readData(profile, "SiColorProfileArchiveICCDataKey");

    if (archive.field(root, "unwrappedLayers") < 0
        || !parseLayerTree(archive, archive.readArray(root, "unwrappedLayers"), 0, &result.layers)) {
        return false;
    }

    *document = result;
    return true;
}

QString KisProcreateDocument::compositeOpId(int blendMode)
{
    switch (blendMode) {
    case 1: return COMPOSITE_MULT;
    case 2: return COMPOSITE_SCREEN;
    case 3: return COMPOSITE_ADD;
    case 4: return COMPOSITE_LIGHTEN;
    case 5: return COMPOSITE_EXCLUSION;
    case 6: return COMPOSITE_DIFF;
    case 7: return COMPOSITE_SUBTRACT;
    case 8: return COMPOSITE_LINEAR_BURN;
    case 9: return COMPOSITE_DODGE;
    case 10: return COMPOSITE_BURN;
    case 11: return COMPOSITE_OVERLAY;
    case 12: return COMPOSITE_HARD_LIGHT;
    case 13: return COMPOSITE_COLOR;
    case 14: return COMPOSITE_LUMINIZE;
    case 15: return COMPOSITE_HUE;
    case 16: return COMPOSITE_SATURATION;
    case 17: return COMPOSITE_SOFT_LIGHT_PHOTOSHOP;
    case 19: return COMPOSITE_DARKEN;
    case 20: return COMPOSITE_HARD_MIX_PHOTOSHOP;
    case 21: return COMPOSITE_VIVID_LIGHT;
    case 22: return COMPOSITE_LINEAR_LIGHT;
    case 23: return COMPOSITE_PIN_LIGHT;
    case 24: return COMPOSITE_LIGHTER_COLOR;
    case 25: return COMPOSITE_DARKER_COLOR;
    case 26: return COMPOSITE_DIVIDE;
    default: return COMPOSITE_OVER;
    }
}
