/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef KISVIDEOIMPORTER_H
#define KISVIDEOIMPORTER_H

#include <QDir>
#include <QImage>
#include <QList>
#include <QSize>
#include <QString>
#include <QStringList>

#include <KoColorProfileConstants.h>

#include "kritaui_export.h"

class QWidget;

struct KisBasicVideoInfo
{
    QString file;
    int stream = -1;
    int width = 0;
    int height = 0;
    float fps = 0;
    int frames = 0;
    float duration = 0;
    QString encoding;
    QString pixFormat;
    bool hasOverriddenFPS = 0;
    ColorPrimaries colorPrimaries = PRIMARIES_UNSPECIFIED;
    TransferCharacteristics colorTransfer = TRC_UNSPECIFIED;
    QString colorDepth = "";
    /// The YUV matrix and range of the stream in the names of the scale
    /// filter of FFmpeg. The desktop importer reads them from ffprobe.
    QString colorMatrix;
    QString colorRange;
};

struct RenderedFrames {
public:
    QStringList renderedFrameFiles = {};
    QList<int> renderedFrameTargetTimes = {};
    inline bool framesNeedRelocation() const { return !renderedFrameTargetTimes.empty(); }
    inline bool isEmpty() const { return renderedFrameFiles.isEmpty(); }
    inline size_t size() const { return renderedFrameFiles.size(); }
};

/// The part of a video that the import extracts as animation frames.
struct KisVideoImportSettings
{
    /// Offset in the video, in seconds, of the first frame.
    double start = 0;
    /// Length of the imported part, in seconds.
    double duration = 0;
    /// Frame rate of the extracted frames.
    double fps = 24;
    /// Size of the extracted frames; the video's size keeps it.
    QSize size;
    /// Scaling filter name: bicubic, bilinear, lanczos, neighbor or spline.
    QString scaleFilter;
    /// Keeps the first frame and then only the frames whose scene change
    /// score exceeds sceneThreshold, as FFmpeg's select=gt(scene,threshold).
    bool filterDuplicates = false;
    double sceneThreshold = 0.0;
};

/// Reads the information, a preview frame and the frames of a video for the
/// video animation import. The desktop starts FFmpeg; Android and iPadOS
/// decode inside the process.
class KRITAUI_EXPORT KisVideoImporter
{
public:
    virtual ~KisVideoImporter();

    /// The video information, or an empty file name and a message for the
    /// person importing it when the video cannot be read.
    virtual KisBasicVideoInfo probe(const QString &file, QString *error) = 0;

    /// The frame shown at the time, or a null image.
    virtual QImage frameAt(const KisBasicVideoInfo &info, double seconds) = 0;

    /// Writes the frames as output_<n>.png files into the directory. The
    /// result is empty when the import fails or the person cancels it.
    virtual RenderedFrames render(const KisBasicVideoInfo &info,
                                  const KisVideoImportSettings &settings,
                                  const QDir &directory,
                                  QWidget *progressParent) = 0;
};

#endif
