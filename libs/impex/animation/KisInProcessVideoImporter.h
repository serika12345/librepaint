/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef KISINPROCESSVIDEOIMPORTER_H
#define KISINPROCESSVIDEOIMPORTER_H

#include <memory>

#include "KisVideoImporter.h"

class KisVideoDecoder;

/// Reads videos inside the process on Android and iPadOS, which do not let
/// an application start FFmpeg. The system's decoder reads the file first and
/// the bundled FFmpeg libraries read what the system cannot.
class KisInProcessVideoImporter : public KisVideoImporter
{
public:
    KisInProcessVideoImporter();
    ~KisInProcessVideoImporter() override;

    KisBasicVideoInfo probe(const QString &file, QString *error) override;
    QImage frameAt(const KisBasicVideoInfo &info, double seconds) override;
    RenderedFrames render(const KisBasicVideoInfo &info,
                          const KisVideoImportSettings &settings,
                          const QDir &directory,
                          QWidget *progressParent) override;

private:
    KisVideoDecoder *decoderFor(const QString &file);

    QString m_file;
    std::unique_ptr<KisVideoDecoder> m_decoder;
};

#endif
