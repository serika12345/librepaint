/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "KisVideoDecoder.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <QFile>
#include <QTransform>

#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaFormat.h>

#include "KoColorModelStandardIds.h"
#include "kis_debug.h"

namespace {

// MediaFormat values of the color-standard, color-transfer and color-range
// keys.
constexpr int32_t COLOR_STANDARD_BT709 = 1;
constexpr int32_t COLOR_STANDARD_BT2020 = 6;
constexpr int32_t COLOR_TRANSFER_ST2084 = 6;
constexpr int32_t COLOR_TRANSFER_HLG = 7;
constexpr int32_t COLOR_RANGE_FULL = 1;
// MediaCodecInfo.CodecCapabilities color formats of byte buffer output.
constexpr int32_t COLOR_FormatYUV420Planar = 19;
constexpr int32_t COLOR_FormatYUV420SemiPlanar = 21;
constexpr int32_t COLOR_FormatYUV420Flexible = 0x7f420888;
constexpr int64_t DEQUEUE_TIMEOUT_US = 10000;

// The layout of the "image-data" buffer of a MediaCodec output format, the
// MediaImage2 structure of frameworks/native media/hardware/VideoAPI.h.
struct MediaImage2 {
    uint32_t type;
    uint32_t numPlanes;
    uint32_t width;
    uint32_t height;
    uint32_t bitDepth;
    uint32_t bitDepthAllocated;
    struct PlaneInfo {
        uint32_t offset;
        int32_t colInc;
        int32_t rowInc;
        uint32_t horizSubsampling;
        uint32_t vertSubsampling;
    } plane[4];
};
constexpr uint32_t MEDIA_IMAGE_TYPE_YUV = 1;

/// Whether the MediaCodecInfo.CodecProfileLevel profile of a track allows more
/// than 8 bits a sample, which a decoder gives only in a wider color format.
bool isTenBitProfile(const QByteArray &mime, int32_t profile)
{
    if (mime == "video/x-vnd.on2.vp9") return profile & (0x4 | 0x8 | 0x1000 | 0x2000 | 0x4000 | 0x8000);
    if (mime == "video/av01") return profile == 0x2 || profile == 0x1000 || profile == 0x2000;
    if (mime == "video/avc") return profile == 0x10 || profile == 0x20 || profile == 0x40;
    return false;
}

/// Where the Y, U and V samples of a decoded YUV 4:2:0 frame lie in the
/// output buffer.
struct PlaneLayout {
    qint64 offset[3] = {0, 0, 0};
    qint64 colInc[3] = {1, 1, 1};
    qint64 rowInc[3] = {0, 0, 0};
    bool valid = false;
};

class KisAndroidVideoDecoder : public KisVideoDecoder
{
public:
    ~KisAndroidVideoDecoder() override
    {
        if (m_codec) {
            AMediaCodec_stop(m_codec);
            AMediaCodec_delete(m_codec);
        }
        if (m_format) AMediaFormat_delete(m_format);
        if (m_extractor) AMediaExtractor_delete(m_extractor);
    }

    bool open(const QString &path)
    {
        // A content URI from the file dialog opens as a file descriptor.
        m_file.setFileName(path);
        if (!m_file.open(QIODevice::ReadOnly) || m_file.handle() < 0) return false;

        m_extractor = AMediaExtractor_new();
        if (AMediaExtractor_setDataSourceFd(m_extractor, m_file.handle(), 0, m_file.size()) != AMEDIA_OK) {
            return false;
        }

        const char *mime = nullptr;
        const size_t tracks = AMediaExtractor_getTrackCount(m_extractor);
        for (size_t i = 0; i < tracks; ++i) {
            AMediaFormat *format = AMediaExtractor_getTrackFormat(m_extractor, i);
            const char *trackMime = nullptr;
            if (AMediaFormat_getString(format, AMEDIAFORMAT_KEY_MIME, &trackMime)
                && QByteArray(trackMime).startsWith("video/")) {
                m_track = int(i);
                m_format = format;
                mime = trackMime;
                break;
            }
            AMediaFormat_delete(format);
        }
        // The desktop reads no HEVC, because its FFmpeg leaves the decoder
        // out, and the import reads the same formats here.
        if (m_track < 0 || QByteArray(mime) == "video/hevc") return false;
        AMediaExtractor_selectTrack(m_extractor, size_t(m_track));

        int32_t width = 0;
        int32_t height = 0;
        AMediaFormat_getInt32(m_format, AMEDIAFORMAT_KEY_WIDTH, &width);
        AMediaFormat_getInt32(m_format, AMEDIAFORMAT_KEY_HEIGHT, &height);
        if (width <= 0 || height <= 0) return false;
        AMediaFormat_getInt32(m_format, "rotation-degrees", &m_rotation);
        m_width = width;
        m_height = height;

        const bool turned = m_rotation == 90 || m_rotation == 270;
        m_info.file = path;
        m_info.stream = m_track;
        m_info.width = turned ? height : width;
        m_info.height = turned ? width : height;
        m_info.encoding = QString::fromLatin1(mime);
        m_info.colorDepth = Integer8BitsColorDepthID.id();
        readColorCharacteristics();

        int64_t durationUs = 0;
        AMediaFormat_getInt64(m_format, AMEDIAFORMAT_KEY_DURATION, &durationUs);
        m_info.duration = float(durationUs / 1e6);
        int32_t rate = 0;
        float rateFloat = 0.0f;
        if (AMediaFormat_getInt32(m_format, AMEDIAFORMAT_KEY_FRAME_RATE, &rate) && rate > 0) {
            m_info.fps = float(rate);
        } else if (AMediaFormat_getFloat(m_format, AMEDIAFORMAT_KEY_FRAME_RATE, &rateFloat) && rateFloat > 0) {
            m_info.fps = rateFloat;
        } else {
            m_info.fps = 30.0f;
        }
        m_info.frames = int(std::ceil(m_info.fps * m_info.duration));

        // MediaCodec cannot copy 10-bit frames into 8-bit byte buffers, so
        // 10-bit tracks are left to FFmpeg, as on the desktop.
        int32_t profile = -1;
        int32_t transfer = 0;
        AMediaFormat_getInt32(m_format, "profile", &profile);
        AMediaFormat_getInt32(m_format, "color-transfer", &transfer);
        if (isTenBitProfile(QByteArray(mime), profile) || transfer == COLOR_TRANSFER_ST2084
            || transfer == COLOR_TRANSFER_HLG) {
            return false;
        }

        m_codec = AMediaCodec_createDecoderByType(mime);
        if (!m_codec) {
            dbgFile << "MediaCodec has no decoder for" << mime;
            return false;
        }

        // The frames come out in byte buffers. A surface output would let
        // Qualcomm decoders pick their compressed UBWC layout, whose planes
        // the CPU cannot read even through an ImageReader asking for CPU use.
        // The track format configures the decoder; it is not needed in its
        // original form afterwards.
        AMediaFormat_setInt32(m_format, AMEDIAFORMAT_KEY_COLOR_FORMAT, COLOR_FormatYUV420Flexible);
        const media_status_t configured = AMediaCodec_configure(m_codec, m_format, nullptr, nullptr, 0);
        if (configured != AMEDIA_OK || AMediaCodec_start(m_codec) != AMEDIA_OK) {
            dbgFile << "MediaCodec cannot decode" << mime << width << "x" << height;
            return false;
        }

        return true;
    }

    /// MediaFormat names the color characteristics with its own constants;
    /// they map to the H.273 code points that the desktop reads.
    void readColorCharacteristics()
    {
        int32_t standard = 0;
        int32_t transfer = 0;
        AMediaFormat_getInt32(m_format, "color-standard", &standard);
        AMediaFormat_getInt32(m_format, "color-transfer", &transfer);

        int primariesCode = 2;
        switch (standard) {
        case 1: primariesCode = 1; break; // COLOR_STANDARD_BT709
        case 2: primariesCode = 5; break; // COLOR_STANDARD_BT601_PAL
        case 4: primariesCode = 6; break; // COLOR_STANDARD_BT601_NTSC
        case 6: primariesCode = 9; break; // COLOR_STANDARD_BT2020
        default: break;
        }

        int transferCode = 2;
        switch (transfer) {
        case 1: transferCode = 8; break; // COLOR_TRANSFER_LINEAR
        case 3: // COLOR_TRANSFER_SDR_VIDEO: BT.709 and BT.601 share the curve
            transferCode = (standard == 2 || standard == 4) ? 6 : 1;
            break;
        case 6: transferCode = 16; break; // COLOR_TRANSFER_ST2084
        case 7: transferCode = 18; break; // COLOR_TRANSFER_HLG
        default: break;
        }

        m_info.colorPrimaries = kisVideoColorPrimariesFromCodePoint(primariesCode);
        m_info.colorTransfer = kisVideoTransferCharacteristicsFromCodePoint(transferCode);
    }

    KisBasicVideoInfo info() const override
    {
        return m_info;
    }

    bool seek(double seconds) override
    {
        if (AMediaExtractor_seekTo(m_extractor, int64_t(seconds * 1e6), AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC) != AMEDIA_OK) {
            return false;
        }
        AMediaCodec_flush(m_codec);
        m_inputDone = false;
        m_outputDone = false;
        return true;
    }

    bool next(QImage *frame, double *seconds) override
    {
        // TODO(perf): polls the decoder in steps of DEQUEUE_TIMEOUT_US
        // instead of the asynchronous codec callbacks. Revisit if the import
        // of long videos is slow.
        for (int idle = 0; idle < 500 && !m_outputDone; ++idle) {
            feedInput();

            AMediaCodecBufferInfo info;
            const ssize_t index = AMediaCodec_dequeueOutputBuffer(m_codec, &info, DEQUEUE_TIMEOUT_US);
            if (index == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                readOutputFormat();
                continue;
            }
            if (index < 0) continue;

            bool converted = false;
            if (info.size > 0) {
                size_t capacity = 0;
                const uint8_t *buffer = AMediaCodec_getOutputBuffer(m_codec, size_t(index), &capacity);
                if (buffer && size_t(info.offset) + size_t(info.size) <= capacity) {
                    converted = convert(buffer + info.offset, qint64(info.size), frame);
                }
                *seconds = info.presentationTimeUs / 1e6;
            }
            AMediaCodec_releaseOutputBuffer(m_codec, size_t(index), false);
            if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) m_outputDone = true;
            if (converted) return true;
            if (info.size > 0) return false;
        }
        return false;
    }

private:
    void feedInput()
    {
        if (m_inputDone) return;
        const ssize_t index = AMediaCodec_dequeueInputBuffer(m_codec, 0);
        if (index < 0) return;
        size_t capacity = 0;
        uint8_t *buffer = AMediaCodec_getInputBuffer(m_codec, size_t(index), &capacity);
        const ssize_t size = AMediaExtractor_readSampleData(m_extractor, buffer, capacity);
        if (size < 0) {
            AMediaCodec_queueInputBuffer(m_codec, size_t(index), 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
            m_inputDone = true;
            return;
        }
        AMediaCodec_queueInputBuffer(m_codec, size_t(index), 0, size_t(size),
                                     uint64_t(AMediaExtractor_getSampleTime(m_extractor)), 0);
        AMediaExtractor_advance(m_extractor);
    }

    void readOutputFormat()
    {
        AMediaFormat *format = AMediaCodec_getOutputFormat(m_codec);
        AMediaFormat_getInt32(format, "color-standard", &m_colorStandard);
        AMediaFormat_getInt32(format, "color-range", &m_colorRange);

        int32_t width = m_width;
        int32_t height = m_height;
        AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_WIDTH, &width);
        AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_HEIGHT, &height);
        int32_t left = 0, top = 0, right = width - 1, bottom = height - 1;
        if (AMediaFormat_getRect(format, "crop", &left, &top, &right, &bottom)) {
            m_crop = QRect(QPoint(left, top), QPoint(right, bottom));
        } else {
            m_crop = QRect(0, 0, width, height);
        }

        m_layout = PlaneLayout();
        void *data = nullptr;
        size_t size = 0;
        if (AMediaFormat_getBuffer(format, "image-data", &data, &size) && size >= sizeof(MediaImage2)) {
            MediaImage2 image;
            std::memcpy(&image, data, sizeof(image));
            if (image.type == MEDIA_IMAGE_TYPE_YUV && image.numPlanes == 3 && image.bitDepthAllocated == 8) {
                for (int i = 0; i < 3; ++i) {
                    m_layout.offset[i] = image.plane[i].offset;
                    m_layout.colInc[i] = image.plane[i].colInc;
                    m_layout.rowInc[i] = image.plane[i].rowInc;
                }
                m_layout.valid = true;
            }
        }
        if (!m_layout.valid) {
            // Decoders that give no image-data describe the planar and
            // semi-planar layouts with the stride and slice height.
            int32_t colorFormat = 0;
            int32_t stride = width;
            int32_t sliceHeight = height;
            AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_COLOR_FORMAT, &colorFormat);
            AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_STRIDE, &stride);
            AMediaFormat_getInt32(format, "slice-height", &sliceHeight);
            stride = std::max(stride, width);
            sliceHeight = std::max(sliceHeight, height);
            const qint64 lumaSize = qint64(stride) * sliceHeight;
            if (colorFormat == COLOR_FormatYUV420Planar) {
                m_layout.offset[1] = lumaSize;
                m_layout.offset[2] = lumaSize + lumaSize / 4;
                m_layout.rowInc[0] = stride;
                m_layout.rowInc[1] = m_layout.rowInc[2] = stride / 2;
                m_layout.valid = true;
            } else if (colorFormat == COLOR_FormatYUV420SemiPlanar) {
                m_layout.offset[1] = lumaSize;
                m_layout.offset[2] = lumaSize + 1;
                m_layout.colInc[1] = m_layout.colInc[2] = 2;
                m_layout.rowInc[0] = m_layout.rowInc[1] = m_layout.rowInc[2] = stride;
                m_layout.valid = true;
            } else {
                dbgFile << "MediaCodec gives the unknown color format" << colorFormat;
            }
        }
        AMediaFormat_delete(format);
    }

    bool convert(const uint8_t *buffer, qint64 size, QImage *frame) const
    {
        const PlaneLayout &l = m_layout;
        const QRect crop = m_crop.intersected(QRect(0, 0, std::max(m_crop.right() + 1, 1), std::max(m_crop.bottom() + 1, 1)));
        if (!l.valid || crop.isEmpty()) return false;


        // The last sample that the conversion reads in each plane has to lie
        // inside the buffer, whatever layout the decoder reports.
        const int last[3][2] = {{crop.right(), crop.bottom()}, {crop.right() / 2, crop.bottom() / 2},
                                {crop.right() / 2, crop.bottom() / 2}};
        for (int i = 0; i < 3; ++i) {
            const qint64 end = l.offset[i] + last[i][0] * l.colInc[i] + last[i][1] * l.rowInc[i] + 1;
            if (l.offset[i] < 0 || end > size) {
                dbgFile << "MediaCodec output buffer is smaller than its layout" << i << end << size;
                return false;
            }
        }

        // YUV to sRGB with the matrix and range that the decoder reports.
        double kr = 0.299;
        double kb = 0.114;
        if (m_colorStandard == COLOR_STANDARD_BT709) {
            kr = 0.2126;
            kb = 0.0722;
        } else if (m_colorStandard == COLOR_STANDARD_BT2020) {
            kr = 0.2627;
            kb = 0.0593;
        }
        const double kg = 1.0 - kr - kb;
        const bool full = m_colorRange == COLOR_RANGE_FULL;
        const double yScale = full ? 1.0 : 255.0 / 219.0;
        const double cScale = full ? 1.0 : 255.0 / 224.0;
        const double yOffset = full ? 0.0 : 16.0;
        const double rv = 2.0 * (1.0 - kr) * cScale;
        const double bu = 2.0 * (1.0 - kb) * cScale;
        const double gu = bu * kb / kg;
        const double gv = rv * kr / kg;

        const auto sample = [&](int plane, int x, int y) -> double {
            return buffer[l.offset[plane] + x * l.colInc[plane] + y * l.rowInc[plane]];
        };

        QImage rgb(crop.width(), crop.height(), QImage::Format_RGBX8888);
        if (rgb.isNull()) return false;
        for (int y = 0; y < crop.height(); ++y) {
            const int sy = y + crop.top();
            uchar *out = rgb.scanLine(y);
            for (int x = 0; x < crop.width(); ++x) {
                const int sx = x + crop.left();
                const double luma = (sample(0, sx, sy) - yOffset) * yScale;
                const double u = sample(1, sx / 2, sy / 2) - 128.0;
                const double v = sample(2, sx / 2, sy / 2) - 128.0;
                out[4 * x + 0] = uchar(std::clamp(luma + rv * v, 0.0, 255.0) + 0.5);
                out[4 * x + 1] = uchar(std::clamp(luma - gu * u - gv * v, 0.0, 255.0) + 0.5);
                out[4 * x + 2] = uchar(std::clamp(luma + bu * u, 0.0, 255.0) + 0.5);
                out[4 * x + 3] = 255;
            }
        }
        *frame = m_rotation ? rgb.transformed(QTransform().rotate(m_rotation)) : rgb;
        return true;
    }

    QFile m_file;
    AMediaExtractor *m_extractor = nullptr;
    AMediaFormat *m_format = nullptr;
    AMediaCodec *m_codec = nullptr;
    int m_track = -1;
    int32_t m_width = 0;
    int32_t m_height = 0;
    int32_t m_rotation = 0;
    int32_t m_colorStandard = 0;
    int32_t m_colorRange = 0;
    QRect m_crop;
    PlaneLayout m_layout;
    bool m_inputDone = false;
    bool m_outputDone = false;
    KisBasicVideoInfo m_info;
};

} // namespace

std::unique_ptr<KisVideoDecoder> kisOpenSystemVideoDecoder(const QString &file)
{
    std::unique_ptr<KisAndroidVideoDecoder> decoder(new KisAndroidVideoDecoder());
    if (!decoder->open(file)) return nullptr;
    return decoder;
}
