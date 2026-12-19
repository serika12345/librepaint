/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisProcreateConverter.h"

#include <cstring>

#include <QImage>
#include <QScopedPointer>

#include <klocalizedstring.h>

#include <KoColor.h>
#include <KoColorModelStandardIds.h>
#include <KoColorProfile.h>
#include <KoColorSpace.h>
#include <KoColorSpaceRegistry.h>
#include <KoCompositeOpRegistry.h>
#include <KoStore.h>

#include <document/KisDocument.h>
#include <kis_group_layer.h>
#include <kis_image.h>
#include <kis_paint_device.h>
#include <kis_paint_layer.h>
#include <kis_transparency_mask.h>

#include "KisProcreateChunk.h"

namespace {

quint8 opacityU8(double opacity)
{
    return quint8(qRound(qBound(0.0, opacity, 1.0) * 255.0));
}

const KoColorSpace *imageColorSpace(const KisProcreateDocument &archive)
{
    KoColorSpaceRegistry *registry = KoColorSpaceRegistry::instance();
    if (!archive.colorProfileData.isEmpty()) {
        const KoColorProfile *profile = registry->createColorProfile(RGBAColorModelID.id(),
                                                                     Integer8BitsColorDepthID.id(),
                                                                     archive.colorProfileData);
        if (profile && profile->valid()) {
            const KoColorSpace *colorSpace = registry->colorSpace(RGBAColorModelID.id(), Integer8BitsColorDepthID.id(), profile);
            if (colorSpace) {
                return colorSpace;
            }
        }
    }
    return registry->rgb8();
}

} // namespace

KisProcreateConverter::KisProcreateConverter(KisDocument *document)
    : m_document(document)
{
}

KisImageSP KisProcreateConverter::image() const
{
    return m_image;
}

KisImportExportErrorCode KisProcreateConverter::buildImage(QIODevice *io)
{
    QScopedPointer<KoStore> store(KoStore::createStore(io, KoStore::Read, QByteArray(), KoStore::Zip));
    if (!store || store->bad()) {
        return ImportExportCodes::FileFormatIncorrect;
    }

    QByteArray archiveBytes;
    if (!store->extractFile("Document.archive", archiveBytes)
        || !KisProcreateDocument::parse(archiveBytes, &m_archive)) {
        return ImportExportCodes::FileFormatIncorrect;
    }

    m_store = store.data();

    const QSize size = KisProcreateChunk::orientedSize(m_archive.size, m_archive.orientation);
    const KoColorSpace *colorSpace = imageColorSpace(m_archive);
    const QString name = m_archive.name.isEmpty() ? i18n("Procreate Image") : m_archive.name;

    m_image = new KisImage(m_document->createUndoStore(), size.width(), size.height(), colorSpace, name);

    if (m_archive.dpi > 0.0) {
        m_image->setResolution(m_archive.dpi / 72.0, m_archive.dpi / 72.0);
    }

    if (!m_archive.backgroundHidden) {
        // The components are values of the document's own color profile, so
        // they become the pixel without a color conversion. The 8 bit RGBA
        // pixel stores blue, green, red and alpha in this order.
        const auto channel = [this](int index) {
            return quint8(qRound(m_archive.backgroundColor[index] * 255.0f));
        };
        const quint8 background[4] = {channel(2), channel(1), channel(0), channel(3)};
        m_image->setDefaultProjectionColor(KoColor(background, colorSpace));
    }

    const bool loaded = addLayers(m_archive.layers, m_image->root());
    m_store = nullptr;

    if (!loaded) {
        m_image = nullptr;
        return ImportExportCodes::ErrorWhileReading;
    }
    return ImportExportCodes::OK;
}

bool KisProcreateConverter::addLayers(const QVector<KisProcreateLayer> &layers, KisNodeSP parent)
{
    // The archive lists the top-most layer first; nodes are added bottom-up.
    KisNodeSP clippingParent;

    for (int i = layers.size() - 1; i >= 0; --i) {
        const KisProcreateLayer &layer = layers[i];

        if (layer.isGroup) {
            KisGroupLayerSP group = new KisGroupLayer(m_image, layer.name, opacityU8(layer.opacity));
            group->setVisible(!layer.hidden, true);
            group->setUserLocked(layer.locked);
            group->setCollapsed(layer.collapsed);
            m_image->addNode(group, parent);
            if (!addLayers(layer.children, group)) {
                return false;
            }
            clippingParent = nullptr;
            continue;
        }

        KisLayerSP paintLayer = createPaintLayer(layer);
        if (!paintLayer) {
            return false;
        }

        if (layer.clipped && clippingParent) {
            paintLayer->disableAlphaChannel(true);
            m_image->addNode(paintLayer, clippingParent);
            continue;
        }

        const bool startsClipping = i > 0 && !layers[i - 1].isGroup && layers[i - 1].clipped;
        if (startsClipping) {
            // A clipped layer takes the alpha of the one layer below it. A
            // group around that layer and its clipped layers limits alpha
            // inheritance to them, and blends them as one unit with the
            // blend mode of the base layer.
            KisGroupLayerSP group = new KisGroupLayer(m_image, layer.name, OPACITY_OPAQUE_U8);
            group->setCompositeOpId(paintLayer->compositeOpId());
            paintLayer->setCompositeOpId(COMPOSITE_OVER);
            m_image->addNode(group, parent);
            m_image->addNode(paintLayer, group);
            clippingParent = group;
        } else {
            m_image->addNode(paintLayer, parent);
            clippingParent = nullptr;
        }
    }
    return true;
}

KisLayerSP KisProcreateConverter::createPaintLayer(const KisProcreateLayer &layer)
{
    KisPaintLayerSP paintLayer = new KisPaintLayer(m_image, layer.name, opacityU8(layer.opacity), m_image->colorSpace());
    paintLayer->setCompositeOpId(KisProcreateDocument::compositeOpId(layer.blendMode));
    paintLayer->setVisible(!layer.hidden, true);

    if (!loadTiles(layer.uuid, paintLayer->paintDevice(), false)) {
        return nullptr;
    }

    if (!layer.maskUuid.isEmpty()) {
        KisTransparencyMaskSP mask = new KisTransparencyMask(m_image, i18n("Transparency Mask"));
        mask->initSelection(paintLayer);

        // A position without a mask tile shows the layer.
        KisPaintDeviceSP maskDevice = mask->paintDevice();
        const quint8 opaque = OPACITY_OPAQUE_U8;
        maskDevice->setDefaultPixel(KoColor(&opaque, maskDevice->colorSpace()));

        if (!loadTiles(layer.maskUuid, maskDevice, true)) {
            return nullptr;
        }
        m_image->addNode(mask, paintLayer);
    }

    paintLayer->setAlphaLocked(layer.alphaLocked);
    paintLayer->setUserLocked(layer.locked);
    return paintLayer;
}

bool KisProcreateConverter::loadTiles(const QString &uuid, KisPaintDeviceSP device, bool grayscale)
{
    const KisProcreateChunk::Grid grid {m_archive.size, m_archive.tileSize};
    const int bytesPerPixel = grayscale ? 1 : 4;

    for (int row = 0; row < grid.rows(); ++row) {
        for (int column = 0; column < grid.columns(); ++column) {
            const QString base = QStringLiteral("%1/%2~%3").arg(uuid).arg(column).arg(row);
            const bool lz4 = m_store->hasFile(base + QStringLiteral(".lz4"));
            if (!lz4 && !m_store->hasFile(base + QStringLiteral(".chunk"))) {
                // An absent tile is transparent.
                continue;
            }

            QRect rect = grid.tileRect(column, row);
            const int expectedSize = rect.width() * rect.height() * bytesPerPixel;

            QByteArray compressed;
            QByteArray pixels;
            if (!m_store->extractFile(base + (lz4 ? QStringLiteral(".lz4") : QStringLiteral(".chunk")), compressed)) {
                return false;
            }
            const bool decompressed = lz4
                ? KisProcreateChunk::decompressLz4(compressed, expectedSize, &pixels)
                : KisProcreateChunk::decompressLzo(compressed, expectedSize, &pixels);
            if (!decompressed) {
                return false;
            }

            QImage image = KisProcreateChunk::tileImage(pixels,
                                                        rect.size(),
                                                        grayscale ? QImage::Format_Grayscale8 : QImage::Format_RGBA8888_Premultiplied);
            KisProcreateChunk::orient(&image,
                                      &rect,
                                      m_archive.size,
                                      m_archive.orientation,
                                      m_archive.flippedHorizontally,
                                      m_archive.flippedVertically);

            if (!grayscale) {
                // The 8 bit RGBA color space stores straight alpha in the
                // byte order of QImage::Format_ARGB32.
                image = image.convertToFormat(QImage::Format_ARGB32);
            }

            const int stride = rect.width() * bytesPerPixel;
            QByteArray packed(stride * rect.height(), Qt::Uninitialized);
            for (int y = 0; y < rect.height(); ++y) {
                memcpy(packed.data() + y * stride, image.constScanLine(y), size_t(stride));
            }
            device->writeBytes(reinterpret_cast<const quint8 *>(packed.constData()), rect.x(), rect.y(), rect.width(), rect.height());
        }
    }
    return true;
}
