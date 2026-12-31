/*
 *  SPDX-FileCopyrightText: 2021 Know Zero
 *  SPDX-FileCopyrightText: 2021 Eoin O'Neill <eoinoneill1991@gmail.com>
 *  SPDX-FileCopyrightText: 2021 Emmet O'Neill <emmetoneill.pdx@gmail.com>
 *  SPDX-FileCopyrightText: 2021 Wolthera van Hövell tot Westerflier <griffinvalley@gmail.com>
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "KisFFMpegVideoImporter.h"
#include "KisVideoColorCharacteristics.h"

#include <QFile>
#include <QJsonArray>
#include <QScopedPointer>
#include <QtMath>

#include <klocalizedstring.h>

#include "KoColorModelStandardIds.h"
#include "KisFFMpegWrapper.h"
#include "KisVideoFrameSampler.h"
#include "kis_debug.h"

namespace
{
// The YUV matrix that ffprobe reports, in the names of the scale filter. A
// stream without one uses the matrix of its resolution, as the libav decoder
// of Android and iPadOS does.
QString scaleFilterMatrix(const QString &colorSpace, int height)
{
    if (colorSpace == QLatin1String("bt709")) {
        return QStringLiteral("bt709");
    } else if (colorSpace == QLatin1String("smpte170m") || colorSpace == QLatin1String("bt470bg")) {
        return QStringLiteral("bt601");
    } else if (colorSpace == QLatin1String("bt2020nc") || colorSpace == QLatin1String("bt2020c")) {
        return QStringLiteral("bt2020");
    } else if (colorSpace == QLatin1String("fcc") || colorSpace == QLatin1String("smpte240m")) {
        return colorSpace;
    }
    return height >= 720 ? QStringLiteral("bt709") : QStringLiteral("bt601");
}

// The automatic conversion of FFmpeg 8 to RGB uses the BT.601 matrix whatever
// the stream reports, so the scale filter names the matrix of the stream.
QString colorConversionFilter(const KisBasicVideoInfo &info)
{
    return QStringLiteral("scale=in_color_matrix=%1:in_range=%2")
        .arg(info.colorMatrix.isEmpty() ? scaleFilterMatrix(QString(), info.height) : info.colorMatrix,
             info.colorRange.isEmpty() ? QStringLiteral("tv") : info.colorRange);
}
} // namespace

KisFFMpegVideoImporter::KisFFMpegVideoImporter(QObject *parent, const QJsonObject &ffmpegInfo, const QJsonObject &ffprobeInfo)
    : m_parent(parent)
    , m_ffmpegInfo(ffmpegInfo)
    , m_ffprobeInfo(ffprobeInfo)
{
}

KisBasicVideoInfo KisFFMpegVideoImporter::probe(const QString &inputFile, QString *error)
{
    const QJsonObject &ffmpegInfo = m_ffmpegInfo;
    const QJsonObject &ffprobeInfo = m_ffprobeInfo;
    struct KisBasicVideoInfo videoInfoData;

    KisFFMpegWrapper *ffprobe = new KisFFMpegWrapper(m_parent);
    QJsonObject ffprobeJsonObj;

    const QString unsupportedFormat = i18n("Your FFMpeg version does not support this format");

    if (ffprobeInfo["enabled"].toBool()) {
        ffprobeJsonObj = ffprobe->ffprobe(inputFile, ffprobeInfo["path"].toString());
    }

    // Attempt manual probing with ffmpeg itself if ffprobe is disable or if something went wrong with ffprobe.
    if ( !ffprobeInfo["enabled"].toBool() || ffprobeJsonObj["error"].toInt() == FFProbeErrorCodes::INVALID_JSON ) {
        KisFFMpegWrapper *ffmpeg = new KisFFMpegWrapper(m_parent);

        ffprobeJsonObj = ffmpeg->ffmpegProbe(inputFile, ffmpegInfo["path"].toString(), false);

        dbgFile << "ffmpeg probe1" << ffprobeJsonObj;

        QJsonObject ffprobeProgress = ffprobeJsonObj["progress"].toObject();

        videoInfoData.frames = ffprobeProgress["frame"].toString().toInt();
    }

    if ( ffprobeJsonObj["error"].toInt() == FFProbeErrorCodes::UNSUPPORTED_CODEC) {
        // If, after all of that, we still don't determine a supported codec then we'll back out.
        *error = unsupportedFormat;
        return {};
    } else if ( ffprobeJsonObj["error"].toInt() == FFProbeErrorCodes::NONE ) {

        QJsonObject ffprobeFormat = ffprobeJsonObj["format"].toObject();
        QJsonArray ffprobeStreams = ffprobeJsonObj["streams"].toArray();

        videoInfoData.file = inputFile;
        for (const QJsonValueRef &streamItemRef : ffprobeStreams) {
            QJsonObject streamItemObj = streamItemRef.toObject();

            if ( streamItemObj["codec_type"].toString() == "video" ) {
                videoInfoData.stream = streamItemObj["index"].toInt();
                break;
            }
        }

        if ( videoInfoData.stream == -1 ) {
            *error = i18n("No video stream could be found!");
            return {};
        }

        const QJsonObject ffprobeSelectedStream = ffprobeStreams[videoInfoData.stream].toObject();

        const QJsonObject decoders = ffmpegInfo.value("codecs").toObject();

        const QString codecName = ffprobeSelectedStream["codec_name"].toString();

        const auto decoder = decoders.constFind(codecName);

        if (decoder == decoders.constEnd() ) {
            dbgFile << "Codec missing or unsupported:" << codecName;
            *error = unsupportedFormat;
            return {};
        } else if (!decoder->toObject().value("decoding").toBool()) {
            dbgFile << "Codec not supported for decoding:" << codecName;
            *error = unsupportedFormat;
            return {};
        }

        videoInfoData.width = ffprobeSelectedStream["width"].toInt();
        videoInfoData.height = ffprobeSelectedStream["height"].toInt();
        videoInfoData.encoding = ffprobeSelectedStream["codec_name"].toString();
        videoInfoData.colorPrimaries = KisVideoColorCharacteristics::colorPrimariesFromName(ffprobeSelectedStream["color_primaries"].toString());
        videoInfoData.colorTransfer = KisVideoColorCharacteristics::transferCharacteristicsFromName(ffprobeSelectedStream["color_transfer"].toString());
        videoInfoData.colorMatrix = scaleFilterMatrix(ffprobeSelectedStream["color_space"].toString(), videoInfoData.height);
        videoInfoData.colorRange = ffprobeSelectedStream["color_range"].toString() == QLatin1String("pc")
            ? QStringLiteral("pc") : QStringLiteral("tv");

        // bits_per_raw_sample was introduced in 2014.
        if (ffprobeSelectedStream.value("bits_per_raw_sample").toInt() > 8) {
            videoInfoData.colorDepth = Integer16BitsColorDepthID.id();
        } else {
            videoInfoData.colorDepth = Integer8BitsColorDepthID.id();
        }

        // frame rate comes back in odd format...so we need to do a bit of work so it is more usable.
        // data will come back like "50/3"
        QStringList rawFrameRate = ffprobeSelectedStream["r_frame_rate"].toString().split('/');

        if (!rawFrameRate.isEmpty())
            videoInfoData.fps = qCeil(rawFrameRate[0].toFloat() / rawFrameRate[1].toFloat());

        if ( !ffprobeSelectedStream["nb_frames"].isNull() ) {
            videoInfoData.frames = ffprobeSelectedStream["nb_frames"].toString().toInt();
        }

        // Get duration from stream, if it doesn't exist such as on VP8 and VP9, try to get it out of format
        if ( !ffprobeSelectedStream["duration"].isNull() ) {
            videoInfoData.duration = ffprobeSelectedStream["duration"].toString().toFloat();
        } else if ( !ffprobeFormat["duration"].isNull() ) {
            videoInfoData.duration = ffprobeFormat["duration"].toString().toFloat();
        } else if ( videoInfoData.frames ) {
            videoInfoData.duration = videoInfoData.frames / videoInfoData.fps;
        }

        dbgFile << "Initial video info from probe: "
                << "stream:" << videoInfoData.stream
                << "frames:" << videoInfoData.frames
                << "duration:" << videoInfoData.duration
                << "fps:" << videoInfoData.fps
                << "encoding:" << videoInfoData.encoding;

        if ( !videoInfoData.frames && !videoInfoData.duration ) {
            KisFFMpegWrapper *ffmpeg = new KisFFMpegWrapper(m_parent);

            QJsonObject ffmpegJsonObj = ffmpeg->ffmpegProbe(inputFile, ffmpegInfo["path"].toString(), false);

            dbgFile << "ffmpeg probe2" << ffmpegJsonObj;

            if ( ffprobeJsonObj["error"].toInt() != FFProbeErrorCodes::NONE ) {
                *error = i18n("Failed to load video information");
                return {};
            }

            QJsonObject ffmpegProgressJsonObj = ffmpegJsonObj["progress"].toObject();
            float ffmpegFPS = ffmpegProgressJsonObj["ffmpeg_fps"].toString().toFloat();

            videoInfoData.frames = ffmpegProgressJsonObj["frame"].toString().toInt();

            if (ffmpegFPS > 0 && videoInfoData.frames) {
                videoInfoData.duration = videoInfoData.frames / ffmpegFPS;
                videoInfoData.fps = ffmpegFPS;
            } else {
                videoInfoData.duration = ffmpegProgressJsonObj["out_time_ms"].toString().toFloat() / 1000000;
                if (videoInfoData.frames) videoInfoData.fps =  videoInfoData.frames / videoInfoData.duration;
            }

        }
    }

    // if there is no data on frames but duration and fps exists like OGV, try to estimate it
    if ( videoInfoData.fps && videoInfoData.duration && !videoInfoData.frames ) {
        videoInfoData.frames = qCeil( videoInfoData.fps * videoInfoData.duration );
    }

    dbgFile << "Final video info from probe: "
            << "stream:" << videoInfoData.stream
            << "frames:" << videoInfoData.frames
            << "duration:" << videoInfoData.duration
            << "fps:" << videoInfoData.fps
            << "encoding:" << videoInfoData.encoding;

    const float calculatedFrameRateByDuration = videoInfoData.frames / videoInfoData.duration;
    const int frameRateDifference = qAbs(videoInfoData.fps - calculatedFrameRateByDuration);

    if (frameRateDifference > 1) {
        // something is not right with the frame rate with this file, so let's use our calculated value
        // to make  sure we get the whole duration
        videoInfoData.hasOverriddenFPS = true;
        videoInfoData.fps = calculatedFrameRateByDuration;
    } else {
        videoInfoData.hasOverriddenFPS = false;
    }

    return videoInfoData;
}

QImage KisFFMpegVideoImporter::frameAt(const KisBasicVideoInfo &info, double seconds)
{
    QStringList args;

    args << "-ss" << QString::number(seconds)
         << "-i" << info.file
         << "-v" << "quiet"
         << "-vframes" << "1"
         << "-vf" << colorConversionFilter(info)
         << "-vcodec" << "png"
         << "-f" << "image2pipe"
         << "pipe:1";

    const QByteArray byteImage = KisFFMpegWrapper::runProcessAndReturn(m_ffmpegInfo["path"].toString(), args, FFMPEG_TIMEOUT);
    return byteImage.isEmpty() ? QImage() : QImage::fromData(byteImage, "PNG");
}

RenderedFrames KisFFMpegVideoImporter::render(const KisBasicVideoInfo &info,
                                              const KisVideoImportSettings &settings,
                                              const QDir &directory,
                                              QWidget *progressParent)
{
    // KisFFMpegWrapper shows its own progress dialog.
    Q_UNUSED(progressParent);

    RenderedFrames frames;
    QStringList &frameFileList = frames.renderedFrameFiles;
    QList<int> &frameTimeList = frames.renderedFrameTargetTimes;

    QStringList args;
    args << "-ss" << QString::number(settings.start)
         << "-i" << info.file;

    QString scale = colorConversionFilter(info);
    if (info.width != settings.size.width() || info.height != settings.size.height()) {
        scale.append(":w=")
            .append(QString::number(settings.size.width()))
            .append(":h=")
            .append(QString::number(settings.size.height()))
            .append(":flags=")
            .append(settings.scaleFilter);
    }

    args << "-t" << QString::number(settings.duration)
         << "-r" << QString::number(settings.fps)
         << "-vf" << scale;

    {
        KisFFMpegWrapperSettings ffmpegSettings;

        ffmpegSettings.processPath = m_ffmpegInfo["path"].toString();
        ffmpegSettings.args = args;
        ffmpegSettings.outputFile = directory.filePath("output_%04d.png");
        ffmpegSettings.logPath = QDir::tempPath() + QDir::separator() + "librepaint" + QDir::separator() + "ffmpeg.log";
        ffmpegSettings.totalFrames = qCeil(settings.duration * settings.fps);
        ffmpegSettings.progressMessage = i18nc("FFMPEG animated video import message. arg1: frame progress number. arg2: file suffix."
                                               , "Extracted %1 frames from %2 video.", "[progress]", "[suffix]");

        QScopedPointer<KisFFMpegWrapper> ffmpeg(new KisFFMpegWrapper(m_parent));

        ffmpeg->startNonBlocking(ffmpegSettings);

        bool ffmpegSuccess = ffmpeg->waitForFinished();
        if (!ffmpegSuccess) {
            return RenderedFrames();
        }

        frameFileList = directory.entryList(QStringList() << "output_*.png",QDir::Files);
        frameFileList.replaceInStrings("output_", directory.absolutePath() + QDir::separator() + "output_");

        dbgFile << "Import frames list:" << frameFileList;
    }

    // The duplicate filter runs on the extracted frames, as on Android and
    // iPadOS, so both keep the same frames. The select filter of FFmpeg
    // cannot run in the extraction because FFmpeg 8 refuses a
    // fixed frame rate together with the variable rate that it produces.
    if (settings.filterDuplicates) {
        KisVideoSceneFilter sceneFilter(settings.sceneThreshold);
        QStringList keptFiles;
        for (int index = 0; index < frameFileList.size(); ++index) {
            const QString &file = frameFileList.at(index);
            if (sceneFilter.keep(QImage(file))) {
                keptFiles.append(file);
                frameTimeList.append(index);
            } else {
                QFile::remove(file);
            }
        }
        frameFileList = keptFiles;

        dbgFile << "Assign to frames:" << ppVar(frameTimeList);
    }

    return frames;
}
