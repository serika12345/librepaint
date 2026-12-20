/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef KIS_CLIP_CONVERTER_H
#define KIS_CLIP_CONVERTER_H

#include <QByteArray>
#include <QString>
#include <QVector>

#include <KisImportExportErrorCode.h>
#include <kis_types.h>

class KisDocument;
class QIODevice;

namespace clip {
class ClipFile;
struct LayerInfo;
}

/**
 * Builds an image from a CLIP STUDIO PAINT .clip file: raster layers,
 * folders, pass-through folders, layer masks, clipping, blend modes,
 * opacity, visibility, locks and the resolution.
 *
 * Text and vector layers become paint layers with the pixels that CLIP
 * STUDIO PAINT stored for them. A hue, saturation and lightness correction
 * layer becomes an HSL adjustment layer. The other correction layers, and
 * gradient and fill layers without stored pixels, become empty paint layers
 * that keep their names.
 */
class KisClipConverter
{
public:
    explicit KisClipConverter(KisDocument *document);
    ~KisClipConverter();

    KisImportExportErrorCode buildImage(QIODevice *io);
    KisImageSP image() const;

    /// The layer composite op for a .clip blend mode number.
    static QString compositeOpId(qint64 clipBlendMode);

private:
    KisImportExportErrorCode readImage(QIODevice *io);
    bool addLayers(const QVector<int> &indices, KisNodeSP parent);
    KisLayerSP createLayer(int index);
    KisLayerSP createCorrectionLayer(const clip::LayerInfo &layer);
    bool loadPixels(const clip::LayerInfo &layer, KisPaintDeviceSP device);
    bool addMask(const clip::LayerInfo &layer, KisLayerSP target);

    KisDocument *m_document;
    QByteArray m_bytes;
    clip::ClipFile *m_file {nullptr};
    KisImageSP m_image;
};

#endif // KIS_CLIP_CONVERTER_H
