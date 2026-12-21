/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef KIS_CLIP_IMPORT_H
#define KIS_CLIP_IMPORT_H

#include <QVariant>

#include <KisImportExportFilter.h>

class KisClipImport : public KisImportExportFilter
{
    Q_OBJECT
public:
    KisClipImport(QObject *parent, const QVariantList &);
    ~KisClipImport() override;

    KisImportExportErrorCode convert(KisDocument *document, QIODevice *io, KisPropertiesConfigurationSP configuration = 0) override;
};

#endif // KIS_CLIP_IMPORT_H
