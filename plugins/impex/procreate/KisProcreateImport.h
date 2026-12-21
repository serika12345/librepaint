/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef KIS_PROCREATE_IMPORT_H
#define KIS_PROCREATE_IMPORT_H

#include <QVariant>

#include <KisImportExportFilter.h>

class KisProcreateImport : public KisImportExportFilter
{
    Q_OBJECT
public:
    KisProcreateImport(QObject *parent, const QVariantList &);
    ~KisProcreateImport() override;

    KisImportExportErrorCode convert(KisDocument *document, QIODevice *io, KisPropertiesConfigurationSP configuration = 0) override;
};

#endif // KIS_PROCREATE_IMPORT_H
