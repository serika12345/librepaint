/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef KISVIDEOFRAMESAMPLER_H
#define KISVIDEOFRAMESAMPLER_H

#include <functional>

#include <QByteArray>
#include <QImage>

#include "KisVideoImporter.h"
#include "kritaui_export.h"

/// Turns the decoded frames of a video into the frames of the imported
/// animation at the import's frame rate, as FFmpeg's -ss, -t and -r do:
/// output frame k shows the decoded frame nearest to start + k / fps.
class KRITAUI_EXPORT KisVideoFrameSampler
{
public:
    /// Receives each output frame; returning false stops the sampling.
    using Sink = std::function<bool(int index, const QImage &frame)>;

    KisVideoFrameSampler(const KisVideoImportSettings &settings, Sink sink);

    /// The number of output frames that the settings ask for.
    int frameCount() const;

    /// Takes the next decoded frame, in presentation order, at its time in
    /// the video. Returns false once every output frame is out or the sink
    /// stopped, so the caller can stop decoding.
    bool push(double seconds, const QImage &frame);

    /// Gives the remaining output frames up to the end of the last decoded
    /// frame after the decoder reaches the end of the video.
    void finish();

private:
    bool emitUntil(double seconds);

    KisVideoImportSettings m_settings;
    Sink m_sink;
    int m_count = 0;
    int m_next = 0;
    bool m_stopped = false;
    bool m_hasPrevious = false;
    double m_previousSeconds = 0.0;
    double m_previousDuration = 0.0;
    QImage m_previous;
};

/// Keeps the first frame and the frames whose scene change score exceeds the
/// threshold. The score is the one of FFmpeg's select filter: the mean
/// absolute difference of the RGB bytes of consecutive frames, and its change
/// from the previous difference, divided by 100.
class KRITAUI_EXPORT KisVideoSceneFilter
{
public:
    explicit KisVideoSceneFilter(double threshold);

    bool keep(const QImage &frame);

private:
    double m_threshold;
    bool m_first = true;
    double m_previousDifference = 0.0;
    QImage m_previous;
};

#endif
