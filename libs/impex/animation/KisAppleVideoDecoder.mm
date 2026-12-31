/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "KisVideoDecoder.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTransform>
#include <QUuid>

#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>

#include "KoColorModelStandardIds.h"
#include "kis_debug.h"

namespace {

class KisAppleVideoDecoder : public KisVideoDecoder
{
public:
    ~KisAppleVideoDecoder() override
    {
        [m_reader cancelReading];
        m_reader = nil;
        m_output = nil;
        m_track = nil;
        m_asset = nil;
        if (m_scoped) [m_url stopAccessingSecurityScopedResource];
        if (!m_copy.isEmpty()) QFile::remove(m_copy);
    }

    bool open(const QString &path)
    {
        if (openUrl([NSURL fileURLWithPath:path.toNSString()], path)) return true;
        if (m_scoped) [m_url stopAccessingSecurityScopedResource];
        m_scoped = false;
        if (m_otherCodec) return false;

        // A file that the file dialog granted to the process opens through
        // QFile but may not open in AVFoundation; a private copy does.
        m_copy = QDir::temp().filePath(QStringLiteral("librepaint-video-import-%1.%2")
                                           .arg(QUuid::createUuid().toString(QUuid::WithoutBraces),
                                                QFileInfo(path).suffix()));
        if (!QFile::copy(path, m_copy)) {
            m_copy.clear();
            return false;
        }
        return openUrl([NSURL fileURLWithPath:m_copy.toNSString()], path);
    }

    KisBasicVideoInfo info() const override
    {
        return m_info;
    }

    bool seek(double seconds) override
    {
        [m_reader cancelReading];
        m_reader = nil;
        m_output = nil;

        NSError *error = nil;
        m_reader = [AVAssetReader assetReaderWithAsset:m_asset error:&error];
        if (!m_reader) return false;

        NSDictionary *settings = @{(id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA)};
        m_output = [AVAssetReaderTrackOutput assetReaderTrackOutputWithTrack:m_track outputSettings:settings];
        m_output.alwaysCopiesSampleData = NO;
        if (![m_reader canAddOutput:m_output]) return false;
        [m_reader addOutput:m_output];

        const CMTime start = CMTimeMakeWithSeconds(std::max(0.0, seconds), 600);
        m_reader.timeRange = CMTimeRangeMake(start, kCMTimePositiveInfinity);
        if (![m_reader startReading]) {
            dbgFile << "AVAssetReader cannot read" << m_info.file
                    << QString::fromNSString(m_reader.error.localizedDescription);
            return false;
        }
        return true;
    }

    bool next(QImage *frame, double *seconds) override
    {
        if (!m_reader || m_reader.status != AVAssetReaderStatusReading) return false;

        CMSampleBufferRef sample = [m_output copyNextSampleBuffer];
        if (!sample) return false;

        bool converted = false;
        CVImageBufferRef pixels = CMSampleBufferGetImageBuffer(sample);
        if (pixels && CVPixelBufferLockBaseAddress(pixels, kCVPixelBufferLock_ReadOnly) == kCVReturnSuccess) {
            const int width = int(CVPixelBufferGetWidth(pixels));
            const int height = int(CVPixelBufferGetHeight(pixels));
            const size_t stride = CVPixelBufferGetBytesPerRow(pixels);
            const uchar *base = static_cast<const uchar *>(CVPixelBufferGetBaseAddress(pixels));
            // BGRA in memory is QImage's ARGB32 on a little-endian device.
            QImage image(width, height, QImage::Format_RGB32);
            if (!image.isNull() && base) {
                for (int y = 0; y < height; ++y) {
                    memcpy(image.scanLine(y), base + y * stride, size_t(width) * 4);
                }
                *frame = m_rotation.isIdentity() ? image : image.transformed(m_rotation);
                converted = true;
            }
            CVPixelBufferUnlockBaseAddress(pixels, kCVPixelBufferLock_ReadOnly);
        }
        *seconds = CMTimeGetSeconds(CMSampleBufferGetPresentationTimeStamp(sample));
        CFRelease(sample);
        return converted;
    }

private:
    /// Whether the profile_idc in the avcC record of an H.264 track is one of
    /// the 8-bit profiles that OpenH264 decodes on the desktop: High 10,
    /// High 4:2:2 and the 4:4:4 profiles carry more than 8 bits.
    static bool isEightBitH264(id description)
    {
        NSDictionary *atoms = (__bridge NSDictionary *)CMFormatDescriptionGetExtension(
            (__bridge CMFormatDescriptionRef)description, kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms);
        NSData *avcC = atoms[@"avcC"];
        if (avcC.length < 2) return false;
        const uint8_t profile = static_cast<const uint8_t *>(avcC.bytes)[1];
        return profile != 110 && profile != 122 && profile != 244 && profile != 44;
    }

    bool openUrl(NSURL *url, const QString &path)
    {
        m_url = url;
        m_scoped = [url startAccessingSecurityScopedResource];
        m_asset = [AVURLAsset URLAssetWithURL:url options:@{AVURLAssetPreferPreciseDurationAndTimingKey: @YES}];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        // The synchronous properties load the file once; the import dialog
        // waits for the information anyway.
        m_track = [[m_asset tracksWithMediaType:AVMediaTypeVideo] firstObject];
        const CMTime duration = m_asset.duration;
#pragma clang diagnostic pop
        if (!m_track) {
            if (m_scoped) [url stopAccessingSecurityScopedResource];
            m_scoped = false;
            return false;
        }

        const CGAffineTransform transform = m_track.preferredTransform;
        const CGSize natural = m_track.naturalSize;
        const CGRect turned = CGRectApplyAffineTransform(CGRectMake(0, 0, natural.width, natural.height), transform);
        // Video from a phone held upright carries a rotation in its track.
        const double degrees = std::atan2(transform.b, transform.a) * 180.0 / M_PI;
        m_rotation = QTransform().rotate(std::round(degrees));

        m_info.file = path;
        m_info.stream = int(m_track.trackID);
        m_info.width = int(std::lround(std::fabs(turned.size.width)));
        m_info.height = int(std::lround(std::fabs(turned.size.height)));
        m_info.fps = m_track.nominalFrameRate > 0 ? m_track.nominalFrameRate : 30.0f;
        m_info.duration = float(CMTimeGetSeconds(duration));
        m_info.frames = int(std::ceil(m_info.fps * m_info.duration));
        m_info.colorDepth = Integer8BitsColorDepthID.id();
        NSArray *descriptions = m_track.formatDescriptions;
        const FourCharCode code = descriptions.count > 0
            ? CMFormatDescriptionGetMediaSubType((__bridge CMFormatDescriptionRef)descriptions.firstObject)
            : 0;
        const char name[5] = {char(code >> 24), char(code >> 16), char(code >> 8), char(code), 0};
        m_info.encoding = QString::fromLatin1(name);
        if (descriptions.count > 0) {
            const CMFormatDescriptionRef description = (__bridge CMFormatDescriptionRef)descriptions.firstObject;
            const CFStringRef primaries = static_cast<CFStringRef>(
                CMFormatDescriptionGetExtension(description, kCMFormatDescriptionExtension_ColorPrimaries));
            const CFStringRef transfer = static_cast<CFStringRef>(
                CMFormatDescriptionGetExtension(description, kCMFormatDescriptionExtension_TransferFunction));
            m_info.colorPrimaries = kisVideoColorPrimariesFromCodePoint(
                primaries ? CVColorPrimariesGetIntegerCodePointForString(primaries) : 2);
            m_info.colorTransfer = kisVideoTransferCharacteristicsFromCodePoint(
                transfer ? CVTransferFunctionGetIntegerCodePointForString(transfer) : 2);
        }
        // The desktop reads H.264 through OpenH264 and the other codecs that
        // AVFoundation decodes, such as HEVC and ProRes, not at all. The
        // codecs that the desktop's FFmpeg decodes go to FFmpeg here too.
        m_otherCodec = code != kCMVideoCodecType_H264 || !isEightBitH264(descriptions.firstObject);
        if (m_otherCodec) return false;

        // The decoder of the system has to start on this file.
        return m_info.width > 0 && m_info.height > 0 && seek(0.0);
    }

    NSURL *m_url = nil;
    bool m_scoped = false;
    bool m_otherCodec = false;
    QString m_copy;
    AVURLAsset *m_asset = nil;
    AVAssetTrack *m_track = nil;
    AVAssetReader *m_reader = nil;
    AVAssetReaderTrackOutput *m_output = nil;
    QTransform m_rotation;
    KisBasicVideoInfo m_info;
};

} // namespace

std::unique_ptr<KisVideoDecoder> kisOpenSystemVideoDecoder(const QString &file)
{
    std::unique_ptr<KisAppleVideoDecoder> decoder(new KisAppleVideoDecoder());
    if (!decoder->open(file)) return nullptr;
    return decoder;
}
