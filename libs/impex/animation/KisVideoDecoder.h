/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef KISVIDEODECODER_H
#define KISVIDEODECODER_H

#include <memory>

#include <QImage>
#include <QString>

#include "KisVideoImporter.h"

/// Decodes the first video stream of a file into 8-bit sRGB frames for the
/// in-process video import of Android and iPadOS.
class KisVideoDecoder
{
public:
    virtual ~KisVideoDecoder() = default;

    virtual KisBasicVideoInfo info() const = 0;

    /// Moves to the key frame at or before the time; next() continues there.
    virtual bool seek(double seconds) = 0;

    /// The next frame in presentation order and its time in seconds, or
    /// false at the end of the video or on an error.
    virtual bool next(QImage *frame, double *seconds) = 0;
};

/// A decoder of the system's media framework: MediaCodec on Android and
/// AVFoundation on iPadOS. It decodes the 8-bit H.264 that the desktop reads
/// through OpenH264, because the codec policy leaves out the H.264 decoder of
/// FFmpeg. Null when the system cannot read the file or when it holds a codec
/// that the desktop does not read, such as HEVC.
std::unique_ptr<KisVideoDecoder> kisOpenSystemVideoDecoder(const QString &file);

/// A decoder of the bundled FFmpeg libraries, for the containers and codecs
/// that the system cannot read, such as VP9 in WebM. Null when FFmpeg cannot
/// read the file either.
std::unique_ptr<KisVideoDecoder> kisOpenLibavVideoDecoder(const QString &file);

/// The color characteristics for the H.273 code points that a container or
/// codec reports. The in-process decoders convert only the YUV matrix, as the
/// desktop's FFmpeg does, so the frames keep these primaries and transfer
/// characteristics and the import dialog picks the document profile from
/// them. Values that the desktop does not accept become unspecified.
ColorPrimaries kisVideoColorPrimariesFromCodePoint(int codePoint);
TransferCharacteristics kisVideoTransferCharacteristicsFromCodePoint(int codePoint);

#endif
