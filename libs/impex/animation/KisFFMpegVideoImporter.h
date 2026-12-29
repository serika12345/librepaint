/*
 *  SPDX-FileCopyrightText: 2021 Know Zero
 *  SPDX-FileCopyrightText: 2021 Eoin O'Neill <eoinoneill1991@gmail.com>
 *  SPDX-FileCopyrightText: 2021 Emmet O'Neill <emmetoneill.pdx@gmail.com>
 *  SPDX-FileCopyrightText: 2021 Wolthera van Hövell tot Westerflier <griffinvalley@gmail.com>
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef KISFFMPEGVIDEOIMPORTER_H
#define KISFFMPEGVIDEOIMPORTER_H

#include <QJsonObject>

#include "KisVideoImporter.h"

class QObject;

/// Reads videos by starting the FFmpeg and FFprobe executables, whose
/// findFFMpeg and findFFProbe descriptions the import dialog chose.
class KisFFMpegVideoImporter : public KisVideoImporter
{
public:
    KisFFMpegVideoImporter(QObject *parent, const QJsonObject &ffmpegInfo, const QJsonObject &ffprobeInfo);

    KisBasicVideoInfo probe(const QString &file, QString *error) override;
    QImage frameAt(const KisBasicVideoInfo &info, double seconds) override;
    RenderedFrames render(const KisBasicVideoInfo &info,
                          const KisVideoImportSettings &settings,
                          const QDir &directory,
                          QWidget *progressParent) override;

private:
    QObject *m_parent;
    QJsonObject m_ffmpegInfo;
    QJsonObject m_ffprobeInfo;
};

#endif
