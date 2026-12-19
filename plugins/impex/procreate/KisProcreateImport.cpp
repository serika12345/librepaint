/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisProcreateImport.h"

#include <kpluginfactory.h>

#include <document/KisDocument.h>

#include "KisProcreateConverter.h"

K_PLUGIN_FACTORY_WITH_JSON(KisProcreateImportFactory, "krita_procreate_import.json", registerPlugin<KisProcreateImport>();)

KisProcreateImport::KisProcreateImport(QObject *parent, const QVariantList &)
    : KisImportExportFilter(parent)
{
}

KisProcreateImport::~KisProcreateImport()
{
}

KisImportExportErrorCode KisProcreateImport::convert(KisDocument *document, QIODevice *io, KisPropertiesConfigurationSP /*configuration*/)
{
    KisProcreateConverter converter(document);
    const KisImportExportErrorCode result = converter.buildImage(io);
    if (result.isOk()) {
        document->setCurrentImage(converter.image());
    }
    return result;
}

#include <KisProcreateImport.moc>
