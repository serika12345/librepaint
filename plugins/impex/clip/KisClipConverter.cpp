/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisClipConverter.h"

#include <exception>
#include <utility>

#include <QIODevice>
#include <QPoint>
#include <QVector>
#include <QtEndian>

#include <klocalizedstring.h>

#include <KoColor.h>
#include <KoColorSpace.h>
#include <KoColorSpaceRegistry.h>
#include <KoCompositeOpRegistry.h>
#include <KisGlobalResourcesInterface.h>

#include <document/KisDocument.h>
#include <filter/kis_filter.h>
#include <filter/kis_filter_configuration.h>
#include <filter/kis_filter_registry.h>
#include <kis_adjustment_layer.h>
#include <kis_group_layer.h>
#include <kis_image.h>
#include <kis_paint_device.h>
#include <kis_paint_layer.h>
#include <kis_selection.h>
#include <kis_transparency_mask.h>

#include <sqlite3.h>

#include "clipfile.h"

namespace {

// LayerVisibility: bit 0 shows the layer, bit 1 uses its mask.
const qint64 VisibleBit = 1;
const qint64 MaskEnabledBit = 2;
// LayerFolder: bit 0 marks a folder, bit 4 keeps it open in the layer palette.
const qint64 FolderOpenBit = 16;
const qint64 PassThroughBlendMode = 30;
// FilterLayerInfo: u32 kind, u32 byte count, then the settings.
const quint32 HueSaturationLightness = 4;

quint8 opacityU8(qint64 opacity)
{
    // .clip opacity runs from 0 to 256.
    return quint8((qBound(qint64(0), opacity, qint64(256)) * 255 + 128) / 256);
}

// LayerType of the paper, the solid layer at the bottom of the canvas.
const qint64 PaperLayerType = 1584;

/// One integer column of a layer row, or @p fallback when the column is
/// missing in the file's version or empty.
qint64 layerValue(const clip::ClipFile &file, qint64 mainId, const char *column, qint64 fallback = 0)
{
    qint64 value = fallback;
    sqlite3_stmt *statement = nullptr;
    const QByteArray query = QByteArray("SELECT ") + column + " FROM Layer WHERE MainId=?";
    if (sqlite3_prepare_v2(file.db(), query.constData(), -1, &statement, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(statement, 1, mainId);
        if (sqlite3_step(statement) == SQLITE_ROW && sqlite3_column_type(statement, 0) != SQLITE_NULL) {
            value = sqlite3_column_int64(statement, 0);
        }
        sqlite3_finalize(statement);
    }
    return value;
}

QPoint layerPoint(const clip::ClipFile &file, qint64 mainId, const char *columnX, const char *columnY)
{
    // The limit keeps sums of damaged offsets inside the integer range.
    const qint64 limit = 1 << 24;
    return QPoint(int(qBound(-limit, layerValue(file, mainId, columnX), limit)),
                  int(qBound(-limit, layerValue(file, mainId, columnY), limit)));
}

/// The alpha that an offscreen has where it stores no block.
quint8 initialAlpha(const clip::OffscreenAttr &attribute)
{
    return attribute.hasInitColor ? quint8(attribute.initColor & 0xFF) : 0;
}

/// Writes the stored blocks of an offscreen with their top-left corner at
/// @p origin. An alpha device takes the alpha channel; an 8 bit RGBA device
/// stores blue, green, red and alpha. Returns false for a damaged block.
bool writeOffscreen(const clip::ClipFile &file, qint64 offscreen, KisPaintDeviceSP device, const QPoint &origin, bool alphaOnly)
{
    const clip::OffscreenAttr *attribute = file.attribute(offscreen);
    if (!attribute || !file.hasPixels(offscreen)) {
        return true;
    }
    if (!attribute->cols) {
        return false;
    }
    clip::Block block;
    for (size_t i = 0; i < attribute->blockSizes.size(); ++i) {
        if (!file.readBlock(offscreen, uint32_t(i), block)) {
            return false;
        }
        if (block.empty) {
            continue;
        }
        const size_t pixelCount = size_t(block.width) * block.height;
        quint8 *pixels = block.rgba.data();
        for (size_t pixel = 0; pixel < pixelCount; ++pixel) {
            if (alphaOnly) {
                pixels[pixel] = pixels[pixel * 4 + 3];
            } else {
                std::swap(pixels[pixel * 4], pixels[pixel * 4 + 2]);
            }
        }
        device->writeBytes(pixels,
                           origin.x() + int(i % attribute->cols) * int(block.width),
                           origin.y() + int(i / attribute->cols) * int(block.height),
                           int(block.width),
                           int(block.height));
    }
    return true;
}

} // namespace

KisClipConverter::KisClipConverter(KisDocument *document)
    : m_document(document)
{
}

KisClipConverter::~KisClipConverter()
{
    delete m_file;
}

KisImageSP KisClipConverter::image() const
{
    return m_image;
}

QString KisClipConverter::compositeOpId(qint64 clipBlendMode)
{
    // The glow variants of dodge and add have no Krita counterpart and use
    // the plain op.
    switch (clipBlendMode) {
    case 1: return COMPOSITE_DARKEN;
    case 2: return COMPOSITE_MULT;
    case 3: return COMPOSITE_BURN;
    case 4: return COMPOSITE_LINEAR_BURN;
    case 5: return COMPOSITE_SUBTRACT;
    case 6: return COMPOSITE_DARKER_COLOR;
    case 7: return COMPOSITE_LIGHTEN;
    case 8: return COMPOSITE_SCREEN;
    case 9:
    case 10: return COMPOSITE_DODGE;
    case 11:
    case 12: return COMPOSITE_ADD;
    case 13: return COMPOSITE_LIGHTER_COLOR;
    case 14: return COMPOSITE_OVERLAY;
    case 15: return COMPOSITE_SOFT_LIGHT_PHOTOSHOP;
    case 16: return COMPOSITE_HARD_LIGHT;
    case 17: return COMPOSITE_VIVID_LIGHT;
    case 18: return COMPOSITE_LINEAR_LIGHT;
    case 19: return COMPOSITE_PIN_LIGHT;
    case 20: return COMPOSITE_HARD_MIX_PHOTOSHOP;
    case 21: return COMPOSITE_DIFF;
    case 22: return COMPOSITE_EXCLUSION;
    case 23: return COMPOSITE_HUE;
    case 24: return COMPOSITE_SATURATION;
    case 25: return COMPOSITE_COLOR;
    case 26: return COMPOSITE_LUMINIZE;
    case 36: return COMPOSITE_DIVIDE;
    default: return COMPOSITE_OVER;
    }
}

KisImportExportErrorCode KisClipConverter::buildImage(QIODevice *io)
{
    try {
        return readImage(io);
    } catch (const std::exception &) {
        m_image = nullptr;
        return ImportExportCodes::FileFormatIncorrect;
    }
}

KisImportExportErrorCode KisClipConverter::readImage(QIODevice *io)
{
    // ClipFile reads the bytes in place, so they live as long as the file.
    m_bytes = io->readAll();
    delete m_file;
    m_file = new clip::ClipFile;
    if (!m_file->loadFromMemory(reinterpret_cast<const uint8_t *>(m_bytes.constData()), m_bytes.size())) {
        return ImportExportCodes::FileFormatIncorrect;
    }
    const int width = int(m_file->canvasWidth());
    const int height = int(m_file->canvasHeight());
    if (width <= 0 || height <= 0) {
        return ImportExportCodes::FileFormatIncorrect;
    }

    const KoColorSpace *colorSpace = KoColorSpaceRegistry::instance()->rgb8();
    m_image = new KisImage(m_document->createUndoStore(), width, height, colorSpace, QString());
    const double dpi = m_file->canvasResolution();
    if (dpi > 0.0) {
        m_image->setResolution(dpi / 72.0, dpi / 72.0);
    }

    QVector<int> roots;
    for (int index : m_file->roots()) {
        roots.append(index);
    }
    if (!addLayers(roots, m_image->root())) {
        m_image = nullptr;
        return ImportExportCodes::ErrorWhileReading;
    }
    return ImportExportCodes::OK;
}

bool KisClipConverter::addLayers(const QVector<int> &indices, KisNodeSP parent)
{
    // The indices run from the bottom layer to the top one, and addNode
    // puts each new node on top of its siblings.
    const std::vector<clip::LayerInfo> &layers = m_file->layers();
    KisNodeSP clippingParent;
    for (int position = 0; position < indices.size(); ++position) {
        const clip::LayerInfo &info = layers[size_t(indices[position])];
        KisLayerSP layer = createLayer(indices[position]);
        if (!layer) {
            return false;
        }

        const bool clipped = info.clipping && clippingParent;
        KisNodeSP target = parent;
        if (clipped) {
            layer->disableAlphaChannel(true);
            target = clippingParent;
        } else if (position + 1 < indices.size() && layers[size_t(indices[position + 1])].clipping) {
            // A clipped layer takes the alpha of the nearest layer below it
            // that is not clipped. A group around them limits alpha
            // inheritance to them and blends them as one unit with the
            // blend mode of the base layer.
            KisGroupLayerSP group = new KisGroupLayer(m_image, layer->name(), OPACITY_OPAQUE_U8);
            group->setCompositeOpId(layer->compositeOpId());
            layer->setCompositeOpId(COMPOSITE_OVER);
            m_image->addNode(group, parent);
            target = group;
            clippingParent = group;
        } else {
            clippingParent = nullptr;
        }

        m_image->addNode(layer, target);
        if (info.isGroup && !addLayers(QVector<int>(info.children.begin(), info.children.end()), layer)) {
            return false;
        }
        if (!addMask(info, layer)) {
            return false;
        }
    }
    return true;
}

KisLayerSP KisClipConverter::createLayer(int index)
{
    const clip::LayerInfo &info = m_file->layers()[size_t(index)];
    const QString name = QString::fromUtf8(info.name.c_str());
    KisLayerSP layer;

    if (info.isGroup) {
        KisGroupLayerSP group = new KisGroupLayer(m_image, name, opacityU8(info.opacity));
        if (info.composite == PassThroughBlendMode) {
            group->setPassThroughMode(true);
        } else {
            group->setCompositeOpId(compositeOpId(info.composite));
        }
        group->setCollapsed(!(info.folder & FolderOpenBit));
        layer = group;
    } else if (info.isFilter) {
        layer = createCorrectionLayer(info);
    } else {
        KisPaintLayerSP paintLayer = new KisPaintLayer(m_image, name, opacityU8(info.opacity), m_image->colorSpace());
        paintLayer->setCompositeOpId(compositeOpId(info.composite));
        if (!loadPixels(info, paintLayer->paintDevice())) {
            return nullptr;
        }
        layer = paintLayer;
    }

    layer->setVisible(info.visibility & VisibleBit, true);
    layer->setUserLocked(layerValue(*m_file, info.mainId, "LayerLock") != 0);
    return layer;
}

KisLayerSP KisClipConverter::createCorrectionLayer(const clip::LayerInfo &info)
{
    const QString name = QString::fromUtf8(info.name.c_str());
    QByteArray settings;
    sqlite3_stmt *statement = nullptr;
    if (sqlite3_prepare_v2(m_file->db(), "SELECT FilterLayerInfo FROM Layer WHERE MainId=?", -1, &statement, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(statement, 1, info.mainId);
        if (sqlite3_step(statement) == SQLITE_ROW) {
            const char *blob = static_cast<const char *>(sqlite3_column_blob(statement, 0));
            settings = QByteArray(blob, sqlite3_column_bytes(statement, 0));
        }
        sqlite3_finalize(statement);
    }

    const auto value = [&settings](int offset) {
        return qFromBigEndian<qint32>(reinterpret_cast<const uchar *>(settings.constData()) + offset);
    };
    KisFilterSP filter = KisFilterRegistry::instance()->value(QStringLiteral("hsvadjustment"));
    if (settings.size() >= 20 && quint32(value(0)) == HueSaturationLightness && filter) {
        KisFilterConfigurationSP configuration = filter->factoryConfiguration(KisGlobalResourcesInterface::instance());
        configuration->setProperty("h", value(8));
        configuration->setProperty("s", value(12));
        configuration->setProperty("v", value(16));
        configuration->setProperty("type", 1); // HSL
        configuration->setProperty("colorize", false);
        configuration->createLocalResourcesSnapshot();
        KisAdjustmentLayerSP adjustment = new KisAdjustmentLayer(m_image, name, configuration, nullptr);
        adjustment->setOpacity(opacityU8(info.opacity));
        return adjustment;
    }

    // The other corrections have no direct Krita filter. The layer keeps
    // its place and name and changes nothing.
    KisPaintLayerSP placeholder = new KisPaintLayer(m_image, name, opacityU8(info.opacity), m_image->colorSpace());
    return placeholder;
}

bool KisClipConverter::loadPixels(const clip::LayerInfo &info, KisPaintDeviceSP device)
{
    const qint64 offscreen = m_file->topOffscreen(info.mainId);
    const clip::OffscreenAttr *attribute = offscreen ? m_file->attribute(offscreen) : nullptr;
    const QPoint layerOffset = layerPoint(*m_file, info.mainId, "LayerOffsetX", "LayerOffsetY");

    if (attribute && initialAlpha(*attribute) > 0) {
        // The paper keeps its color in the upper 8 bits of three columns.
        const auto channel = [this, &info](const char *column) {
            return info.type == PaperLayerType ? quint8(layerValue(*m_file, info.mainId, column, 0xFFFFFFFF) >> 24) : quint8(255);
        };
        const quint8 fill[4] = {channel("DrawColorMainBlue"), channel("DrawColorMainGreen"), channel("DrawColorMainRed"), initialAlpha(*attribute)};
        device->setDefaultPixel(KoColor(fill, device->colorSpace()));
    }

    if (!attribute || !m_file->hasPixels(offscreen)) {
        // A text layer stores its rendered text in an offscreen of its own,
        // which covers the bounding box of the text.
        const qint64 object = m_file->objectOffscreen(info.mainId);
        return !object || writeOffscreen(*m_file, object, device, layerOffset + QPoint(info.bounds.x, info.bounds.y), false);
    }
    return writeOffscreen(*m_file,
                          offscreen,
                          device,
                          layerOffset + layerPoint(*m_file, info.mainId, "LayerRenderOffscrOffsetX", "LayerRenderOffscrOffsetY"),
                          false);
}

bool KisClipConverter::addMask(const clip::LayerInfo &info, KisLayerSP target)
{
    const qint64 offscreen = info.hasMask ? m_file->topOffscreen(info.mainId, true) : 0;
    const clip::OffscreenAttr *attribute = offscreen ? m_file->attribute(offscreen) : nullptr;
    if (!attribute) {
        return true;
    }

    const bool enabled = info.visibility & MaskEnabledBit;
    KisAdjustmentLayer *adjustment = dynamic_cast<KisAdjustmentLayer *>(target.data());
    if (adjustment && !enabled) {
        return true;
    }

    KisSelectionSP selection = new KisSelection();
    KisPaintDeviceSP device = selection->pixelSelection();
    const quint8 outside = initialAlpha(*attribute);
    device->setDefaultPixel(KoColor(&outside, device->colorSpace()));
    const QPoint origin = layerPoint(*m_file, info.mainId, "LayerOffsetX", "LayerOffsetY")
        + layerPoint(*m_file, info.mainId, "LayerMaskOffsetX", "LayerMaskOffsetY")
        + layerPoint(*m_file, info.mainId, "LayerMaskOffscrOffsetX", "LayerMaskOffscrOffsetY");
    if (!writeOffscreen(*m_file, offscreen, device, origin, true)) {
        return false;
    }

    if (adjustment) {
        adjustment->setInternalSelection(selection);
        return true;
    }
    KisTransparencyMaskSP mask = new KisTransparencyMask(m_image, i18n("Transparency Mask"));
    mask->initSelection(selection, target);
    mask->setVisible(enabled, true);
    m_image->addNode(mask, target);
    return true;
}
