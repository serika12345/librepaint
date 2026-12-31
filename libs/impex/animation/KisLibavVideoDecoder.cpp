/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "KisVideoDecoder.h"

#include <cmath>

#include <QFile>

#include "KisVideoColorCharacteristics.h"
#include "KoColorModelStandardIds.h"
#include "kis_debug.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

namespace {

// The file is read through QFile, which opens the content URIs of Android
// and the files that the iPadOS file dialog grants.
int readPacket(void *opaque, uint8_t *buffer, int size)
{
    QFile *file = static_cast<QFile *>(opaque);
    const qint64 read = file->read(reinterpret_cast<char *>(buffer), size);
    if (read == 0) return AVERROR_EOF;
    return read < 0 ? AVERROR(EIO) : int(read);
}

int64_t seekFile(void *opaque, int64_t offset, int whence)
{
    QFile *file = static_cast<QFile *>(opaque);
    switch (whence & ~AVSEEK_FORCE) {
    case AVSEEK_SIZE:
        return file->size();
    case SEEK_SET:
        break;
    case SEEK_CUR:
        offset += file->pos();
        break;
    case SEEK_END:
        offset += file->size();
        break;
    default:
        return AVERROR(EINVAL);
    }
    return file->seek(offset) ? offset : AVERROR(EIO);
}

class KisLibavVideoDecoder : public KisVideoDecoder
{
public:
    ~KisLibavVideoDecoder() override
    {
        sws_freeContext(m_scaler);
        av_frame_free(&m_frame);
        av_packet_free(&m_packet);
        avcodec_free_context(&m_codec);
        if (m_format) avformat_close_input(&m_format);
        if (m_io) {
            av_freep(&m_io->buffer);
            avio_context_free(&m_io);
        }
    }

    bool open(const QString &path)
    {
        m_file.setFileName(path);
        if (!m_file.open(QIODevice::ReadOnly)) return false;

        const int bufferSize = 1 << 16;
        unsigned char *buffer = static_cast<unsigned char *>(av_malloc(bufferSize));
        m_io = avio_alloc_context(buffer, bufferSize, 0, &m_file, readPacket, nullptr, seekFile);
        m_format = avformat_alloc_context();
        if (!m_io || !m_format) return false;
        m_format->pb = m_io;
        if (avformat_open_input(&m_format, nullptr, nullptr, nullptr) < 0) {
            m_format = nullptr;
            return false;
        }
        if (avformat_find_stream_info(m_format, nullptr) < 0) return false;

        const AVCodec *codec = nullptr;
        m_streamIndex = av_find_best_stream(m_format, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
        if (m_streamIndex < 0 || !codec) {
            dbgFile << "FFmpeg has no decoder for the video stream of" << path;
            return false;
        }
        m_stream = m_format->streams[m_streamIndex];

        m_codec = avcodec_alloc_context3(codec);
        if (!m_codec || avcodec_parameters_to_context(m_codec, m_stream->codecpar) < 0) return false;
        if (avcodec_open2(m_codec, codec, nullptr) < 0) return false;

        m_frame = av_frame_alloc();
        m_packet = av_packet_alloc();
        if (!m_frame || !m_packet) return false;

        m_info.file = path;
        m_info.stream = m_streamIndex;
        m_info.width = m_codec->width;
        m_info.height = m_codec->height;
        m_info.encoding = QString::fromLatin1(codec->name);
        m_info.colorDepth = Integer8BitsColorDepthID.id();
        m_info.colorPrimaries = kisVideoColorPrimariesFromCodePoint(m_stream->codecpar->color_primaries);
        m_info.colorTransfer = kisVideoTransferCharacteristicsFromCodePoint(m_stream->codecpar->color_trc);

        const AVRational rate = av_guess_frame_rate(m_format, m_stream, nullptr);
        m_info.fps = rate.num > 0 && rate.den > 0 ? float(av_q2d(rate)) : 0.0f;
        if (m_stream->duration > 0) {
            m_info.duration = float(m_stream->duration * av_q2d(m_stream->time_base));
        } else if (m_format->duration > 0) {
            m_info.duration = float(double(m_format->duration) / AV_TIME_BASE);
        }
        m_info.frames = m_stream->nb_frames > 0 ? int(m_stream->nb_frames)
                                                : int(std::ceil(m_info.fps * m_info.duration));
        return m_info.width > 0 && m_info.height > 0;
    }

    KisBasicVideoInfo info() const override
    {
        return m_info;
    }

    bool seek(double seconds) override
    {
        const int64_t timestamp = int64_t(seconds / av_q2d(m_stream->time_base))
            + (m_stream->start_time != AV_NOPTS_VALUE ? m_stream->start_time : 0);
        if (av_seek_frame(m_format, m_streamIndex, timestamp, AVSEEK_FLAG_BACKWARD) < 0
            && av_seek_frame(m_format, m_streamIndex, 0, AVSEEK_FLAG_BACKWARD) < 0) {
            return false;
        }
        avcodec_flush_buffers(m_codec);
        m_draining = false;
        return true;
    }

    bool next(QImage *image, double *seconds) override
    {
        while (true) {
            const int received = avcodec_receive_frame(m_codec, m_frame);
            if (received == 0) {
                const bool converted = convert(image);
                const int64_t pts = m_frame->best_effort_timestamp != AV_NOPTS_VALUE ? m_frame->best_effort_timestamp : 0;
                const int64_t start = m_stream->start_time != AV_NOPTS_VALUE ? m_stream->start_time : 0;
                *seconds = (pts - start) * av_q2d(m_stream->time_base);
                av_frame_unref(m_frame);
                return converted;
            }
            if (received != AVERROR(EAGAIN) || m_draining) return false;

            const int read = av_read_frame(m_format, m_packet);
            if (read < 0) {
                // The end of the file: the decoder gives out the frames it holds.
                m_draining = true;
                avcodec_send_packet(m_codec, nullptr);
                continue;
            }
            if (m_packet->stream_index == m_streamIndex) {
                avcodec_send_packet(m_codec, m_packet);
            }
            av_packet_unref(m_packet);
        }
    }

private:
    bool convert(QImage *image)
    {
        m_scaler = sws_getCachedContext(m_scaler, m_frame->width, m_frame->height, AVPixelFormat(m_frame->format),
                                        m_frame->width, m_frame->height, AV_PIX_FMT_RGBA,
                                        SWS_BICUBIC, nullptr, nullptr, nullptr);
        if (!m_scaler) return false;

        // The matrix and range of the video decide how YUV becomes RGB.
        const int colorspace = m_frame->colorspace != AVCOL_SPC_UNSPECIFIED ? m_frame->colorspace
                               : (m_frame->height >= 720 ? SWS_CS_ITU709 : SWS_CS_ITU601);
        const int *coefficients = sws_getCoefficients(colorspace);
        const int fullRange = m_frame->color_range == AVCOL_RANGE_JPEG ? 1 : 0;
        sws_setColorspaceDetails(m_scaler, coefficients, fullRange, sws_getCoefficients(SWS_CS_DEFAULT), 1,
                                 0, 1 << 16, 1 << 16);

        QImage rgba(m_frame->width, m_frame->height, QImage::Format_RGBA8888);
        if (rgba.isNull()) return false;
        uint8_t *planes[4] = {rgba.bits(), nullptr, nullptr, nullptr};
        int strides[4] = {int(rgba.bytesPerLine()), 0, 0, 0};
        sws_scale(m_scaler, m_frame->data, m_frame->linesize, 0, m_frame->height, planes, strides);
        *image = rgba;
        return true;
    }

    QFile m_file;
    AVIOContext *m_io = nullptr;
    AVFormatContext *m_format = nullptr;
    AVCodecContext *m_codec = nullptr;
    AVStream *m_stream = nullptr;
    AVFrame *m_frame = nullptr;
    AVPacket *m_packet = nullptr;
    SwsContext *m_scaler = nullptr;
    int m_streamIndex = -1;
    bool m_draining = false;
    KisBasicVideoInfo m_info;
};

} // namespace

std::unique_ptr<KisVideoDecoder> kisOpenLibavVideoDecoder(const QString &file)
{
    std::unique_ptr<KisLibavVideoDecoder> decoder(new KisLibavVideoDecoder());
    if (!decoder->open(file)) return nullptr;
    return decoder;
}

// ffprobe on the desktop reports these code points by the same names.
ColorPrimaries kisVideoColorPrimariesFromCodePoint(int codePoint)
{
    const char *name = av_color_primaries_name(AVColorPrimaries(codePoint));
    return name ? KisVideoColorCharacteristics::colorPrimariesFromName(QString::fromLatin1(name))
                : PRIMARIES_UNSPECIFIED;
}

TransferCharacteristics kisVideoTransferCharacteristicsFromCodePoint(int codePoint)
{
    const char *name = av_color_transfer_name(AVColorTransferCharacteristic(codePoint));
    return name ? KisVideoColorCharacteristics::transferCharacteristicsFromName(QString::fromLatin1(name))
                : TRC_UNSPECIFIED;
}
