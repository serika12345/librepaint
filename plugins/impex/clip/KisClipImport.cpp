/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisClipImport.h"

#include <kpluginfactory.h>

#include <document/KisDocument.h>

#include "KisClipConverter.h"

K_PLUGIN_FACTORY_WITH_JSON(KisClipImportFactory, "krita_clip_import.json", registerPlugin<KisClipImport>();)

KisClipImport::KisClipImport(QObject *parent, const QVariantList &)
    : KisImportExportFilter(parent)
{
}

KisClipImport::~KisClipImport()
{
}

KisImportExportErrorCode KisClipImport::convert(KisDocument *document, QIODevice *io, KisPropertiesConfigurationSP /*configuration*/)
{
    KisClipConverter converter(document);
    const KisImportExportErrorCode result = converter.buildImage(io);
    if (result.isOk()) {
        document->setCurrentImage(converter.image());
    }
    return result;
}

#include <KisClipImport.moc>
