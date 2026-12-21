/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef KIS_PROCREATE_CONVERTER_H
#define KIS_PROCREATE_CONVERTER_H

#include <QVector>

#include <KisImportExportErrorCode.h>
#include <kis_types.h>

#include "KisProcreateDocument.h"

class KisDocument;
class KoStore;
class QIODevice;

/**
 * Builds an image from a .procreate file: layers, groups, layer masks,
 * clipping masks, blend modes, the background color, the color profile and
 * the resolution.
 */
class KisProcreateConverter
{
public:
    explicit KisProcreateConverter(KisDocument *document);

    KisImportExportErrorCode buildImage(QIODevice *io);
    KisImageSP image() const;

private:
    bool addLayers(const QVector<KisProcreateLayer> &layers, KisNodeSP parent);
    KisLayerSP createPaintLayer(const KisProcreateLayer &layer);
    bool loadTiles(const QString &uuid, KisPaintDeviceSP device, bool grayscale);

    KisDocument *m_document;
    KoStore *m_store {nullptr};
    KisProcreateDocument m_archive;
    KisImageSP m_image;
};

#endif // KIS_PROCREATE_CONVERTER_H
