/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "KisInProcessVideoImporter.h"

#include <QCoreApplication>
#include <QProgressDialog>

#include <klocalizedstring.h>

#include "KisVideoDecoder.h"
#include "KisVideoFrameSampler.h"
#include "kis_debug.h"

KisInProcessVideoImporter::KisInProcessVideoImporter() = default;

KisInProcessVideoImporter::~KisInProcessVideoImporter() = default;

KisVideoDecoder *KisInProcessVideoImporter::decoderFor(const QString &file)
{
    if (m_decoder && m_file == file) return m_decoder.get();

    m_file = file;
    m_decoder = kisOpenSystemVideoDecoder(file);
    if (!m_decoder) {
        dbgFile << "The system decoder cannot read" << file << "; trying FFmpeg";
        m_decoder = kisOpenLibavVideoDecoder(file);
    }
    return m_decoder.get();
}

KisBasicVideoInfo KisInProcessVideoImporter::probe(const QString &file, QString *error)
{
    KisVideoDecoder *decoder = decoderFor(file);
    if (!decoder) {
        *error = i18n("This video's format cannot be read on this device.");
        return {};
    }
    return decoder->info();
}

QImage KisInProcessVideoImporter::frameAt(const KisBasicVideoInfo &info, double seconds)
{
    KisVideoDecoder *decoder = decoderFor(info.file);
    if (!decoder || !decoder->seek(seconds)) return QImage();

    // The seek lands on a key frame before the time; the frames up to the
    // time are decoded and the last of them is shown.
    const double tolerance = info.fps > 0 ? 0.5 / info.fps : 0.0;
    QImage shown;
    QImage frame;
    double time = 0.0;
    while (decoder->next(&frame, &time)) {
        if (time > seconds + tolerance && !shown.isNull()) break;
        shown = frame;
        if (time >= seconds - tolerance) break;
    }
    return shown;
}

RenderedFrames KisInProcessVideoImporter::render(const KisBasicVideoInfo &info,
                                                 const KisVideoImportSettings &settings,
                                                 const QDir &directory,
                                                 QWidget *progressParent)
{
    KisVideoDecoder *decoder = decoderFor(info.file);
    if (!decoder || !decoder->seek(settings.start)) return RenderedFrames();

    const Qt::TransformationMode scaling =
        settings.scaleFilter == QLatin1String("neighbor") ? Qt::FastTransformation : Qt::SmoothTransformation;
    const bool scale = settings.size.isValid() && settings.size != QSize(info.width, info.height);

    RenderedFrames frames;
    KisVideoSceneFilter sceneFilter(settings.sceneThreshold);
    bool failed = false;

    QProgressDialog progress(i18n("Extracting frames from the video..."), i18n("Cancel"), 0, 0, progressParent);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);

    KisVideoFrameSampler sampler(settings, [&](int index, const QImage &decoded) {
        progress.setValue(index);
        QCoreApplication::processEvents();
        if (progress.wasCanceled()) return false;

        const QImage frame = scale ? decoded.scaled(settings.size, Qt::IgnoreAspectRatio, scaling) : decoded;
        if (settings.filterDuplicates && !sceneFilter.keep(frame)) return true;

        const QString path = directory.absoluteFilePath(
            QStringLiteral("output_%1.png").arg(frames.renderedFrameFiles.size() + 1, 4, 10, QLatin1Char('0')));
        if (!frame.save(path, "PNG")) {
            failed = true;
            return false;
        }
        frames.renderedFrameFiles.append(path);
        if (settings.filterDuplicates) frames.renderedFrameTargetTimes.append(index);
        return true;
    });
    progress.setMaximum(sampler.frameCount());

    QImage frame;
    double time = 0.0;
    bool more = true;
    while (more && decoder->next(&frame, &time)) {
        more = sampler.push(time, frame);
    }
    if (more) sampler.finish();

    if (failed || progress.wasCanceled()) return RenderedFrames();
    return frames;
}
