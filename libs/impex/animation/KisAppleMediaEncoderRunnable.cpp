/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "KisAppleMediaEncoderRunnable.h"

#include <QFile>
#include <QFormLayout>
#include <QImage>
#include <QSpinBox>
#include <QTemporaryDir>

#include <cstring>
#include <memory>

#include <klocalizedstring.h>

#include <kis_assert.h>
#include <kis_debug.h>

#include <mlt++/Mlt.h>

#include "KisAppleVideoWriter.h"
#include "KisLibavEncoderContext.h"

namespace
{
// The defaults of the Android encoder for the same format.
constexpr int DefaultVideoBitrate = 6000000;
constexpr int DefaultAudioBitrate = 128000;
constexpr int AudioSampleRate = 44100;
constexpr int AudioChannelCount = 2;

const QString VideoBitrateKey = QStringLiteral("bitrate");
const QString AudioBitrateKey = QStringLiteral("abitrate");

int bitratePreference(const QVariantMap &preferences, const QString &key, int defaultBitrate)
{
    const int bitrate = preferences.value(key).toInt();
    return bitrate > 0 ? bitrate : defaultBitrate;
}

/// The document picker has already created the output file, and iPadOS grants
/// access to it only through QFile, so the finished video replaces its content.
bool copyToOutput(const QString &inputPath, const QString &outputPath, QString &outErrorMessage)
{
    QFile input(inputPath);
    if (!input.open(QIODevice::ReadOnly)) {
        outErrorMessage = input.errorString();
        return false;
    }
    QFile output(outputPath);
    if (!output.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        outErrorMessage = output.errorString();
        return false;
    }
    QByteArray buffer(1 << 20, Qt::Uninitialized);
    while (true) {
        const qint64 size = input.read(buffer.data(), buffer.size());
        if (size < 0) {
            outErrorMessage = input.errorString();
            return false;
        }
        if (size == 0) {
            break;
        }
        if (output.write(buffer.constData(), size) != size) {
            outErrorMessage = output.errorString();
            return false;
        }
    }
    if (!output.flush()) {
        outErrorMessage = output.errorString();
        return false;
    }
    return true;
}
}

class KisAppleMediaEncoderRunnable::Format : public KisMediaEncoderFormat
{
public:
    Type type() const override
    {
        return Type::AppleMediaEncoder;
    }

    QString key() const override
    {
        return QStringLiteral("apple:mp4:h264");
    }

    QString title() const override
    {
        return i18n("iPadOS: %1", QStringLiteral("MP4/H.264"));
    }

    QString extension() const override
    {
        return QStringLiteral("mp4");
    }

    bool supportsAudio() const override
    {
        return true;
    }

    QWidget *createPreferencesWidget(const QVariantMap &preferences) const override
    {
        KisAppleMediaEncoderPreferencesWidget *widget = new KisAppleMediaEncoderPreferencesWidget;
        applyPreferences(widget, preferences);
        return widget;
    }

    void resetPreferencesWidget(QWidget *widget) const override
    {
        applyPreferences(qobject_cast<KisAppleMediaEncoderPreferencesWidget *>(widget), QVariantMap());
    }

    QVariantMap getPreferencesFromWidget(QWidget *widget) const override
    {
        KisAppleMediaEncoderPreferencesWidget *pw = qobject_cast<KisAppleMediaEncoderPreferencesWidget *>(widget);
        KIS_SAFE_ASSERT_RECOVER_RETURN_VALUE(pw, QVariantMap());
        return {{VideoBitrateKey, pw->videoBitrate()}, {AudioBitrateKey, pw->audioBitrate()}};
    }

private:
    static void applyPreferences(KisAppleMediaEncoderPreferencesWidget *widget, const QVariantMap &preferences)
    {
        KIS_SAFE_ASSERT_RECOVER_RETURN(widget);
        widget->setVideoBitrate(bitratePreference(preferences, VideoBitrateKey, DefaultVideoBitrate));
        widget->setAudioBitrate(bitratePreference(preferences, AudioBitrateKey, DefaultAudioBitrate));
    }
};

/// Reads the audio file frame by frame, starting at the first exported frame.
class KisAppleMediaEncoderRunnable::Audio
{
public:
    bool open(const KisMediaEncoderWrapperSettings &settings)
    {
        m_profile.set_frame_rate(settings.outputFps, 1);
        const QByteArray path = settings.audioFile.toUtf8();
        m_producer = std::make_unique<Mlt::Producer>(m_profile, "avformat", path.constData());
        if (!m_producer->is_valid()) {
            warnFile << "Failed to open MLT producer for" << settings.audioFile;
            return false;
        }
        m_filter = std::make_unique<Mlt::Filter>(m_profile, "swresample");
        if (!m_filter->is_valid() || m_producer->attach(*m_filter) != 0) {
            warnFile << "Failed to attach the MLT resampling filter";
            return false;
        }
        m_producer->seek(settings.audioSeekFrame);
        return true;
    }

    /// Returns 0 at the end of the audio and -1 on an error.
    int read(int16_t *samples, int capacity)
    {
        if (m_position == m_sampleCount) {
            const int result = nextFrame();
            if (result <= 0) {
                return result;
            }
        }
        const int count = qMin(capacity, m_sampleCount - m_position);
        std::memcpy(samples,
                    m_samples + size_t(m_position) * AudioChannelCount,
                    size_t(count) * AudioChannelCount * sizeof(int16_t));
        m_position += count;
        return count;
    }

private:
    int nextFrame()
    {
        m_sampleCount = 0;
        m_position = 0;
        m_frame.reset(m_producer->get_frame());
        if (!m_frame || !m_frame->is_valid()) {
            return 0;
        }
        mlt_audio_format format = mlt_audio_s16;
        int sampleRate = AudioSampleRate;
        int channelCount = AudioChannelCount;
        int sampleCount =
            mlt_audio_calculate_frame_samples(float(m_profile.fps()), sampleRate, m_frame->get_position());
        const void *samples = m_frame->get_audio(format, sampleRate, channelCount, sampleCount);
        if (!samples || sampleCount <= 0) {
            return 0;
        }
        if (format != mlt_audio_s16 || sampleRate != AudioSampleRate || channelCount != AudioChannelCount) {
            warnFile << "Unexpected MLT audio format" << int(format) << sampleRate << channelCount;
            return -1;
        }
        m_samples = static_cast<const int16_t *>(samples);
        m_sampleCount = sampleCount;
        return sampleCount;
    }

    Mlt::Profile m_profile;
    std::unique_ptr<Mlt::Producer> m_producer;
    std::unique_ptr<Mlt::Filter> m_filter;
    std::unique_ptr<Mlt::Frame> m_frame;
    const int16_t *m_samples = nullptr;
    int m_sampleCount = 0;
    int m_position = 0;
};

KisAppleMediaEncoderRunnable *KisAppleMediaEncoderRunnable::create(const KisMediaEncoderWrapperSettings &settings,
                                                                   QObject *parent)
{
    if (settings.format->type() != KisMediaEncoderFormat::Type::AppleMediaEncoder) {
        return nullptr;
    }
    return new KisAppleMediaEncoderRunnable(settings, parent);
}

void KisAppleMediaEncoderRunnable::getSupportedFormats(QVector<KisMediaEncoderFormat *> &outSupportedFormats)
{
    outSupportedFormats.append(new Format);
}

KisAppleMediaEncoderRunnable::KisAppleMediaEncoderRunnable(const KisMediaEncoderWrapperSettings &settings,
                                                           QObject *parent)
    : KisMediaEncoderRunnable(settings, parent)
{
}

KisMediaEncoderRunnable::EncodeResult KisAppleMediaEncoderRunnable::encode(QString &outErrorMessage)
{
    const KisMediaEncoderWrapperSettings &settings = this->settings();
    KisLibavEncoderContext ctx(&outErrorMessage);

    QTemporaryDir directory;
    if (!directory.isValid()) {
        ctx.setErrorMessage(directory.errorString());
        return EncodeResult::Failed;
    }

    std::unique_ptr<Audio> audio;
    if (!settings.audioFile.isEmpty()) {
        audio = std::make_unique<Audio>();
        if (!audio->open(settings)) {
            ctx.setInternalErrorMessage(QStringLiteral("failed to open the audio file"));
            return EncodeResult::Failed;
        }
    }

    // H.264 stores the colors of 2x2 pixels together, so both sides are even.
    const int outputWidth = qMax(2, settings.outputSize.width() & ~1);
    const int outputHeight = qMax(2, settings.outputSize.height() & ~1);

    KisAppleVideoWriter::Settings writerSettings;
    const QString videoPath = directory.filePath(QStringLiteral("video.mp4"));
    writerSettings.outputPath = QFile::encodeName(videoPath).toStdString();
    writerSettings.width = outputWidth;
    writerSettings.height = outputHeight;
    writerSettings.framesPerSecond = settings.outputFps;
    writerSettings.videoBitrate = bitratePreference(settings.formatPreferences, VideoBitrateKey, DefaultVideoBitrate);
    if (audio) {
        writerSettings.audioSampleRate = AudioSampleRate;
        writerSettings.audioChannelCount = AudioChannelCount;
        writerSettings.audioBitrate =
            bitratePreference(settings.formatPreferences, AudioBitrateKey, DefaultAudioBitrate);
    }

    KisAppleVideoWriter writer(
        writerSettings,
        [this] {
            return isCancelled();
        },
        [&audio](int16_t *samples, int capacity) {
            return audio->read(samples, capacity);
        });

    const auto resultFor = [&](KisAppleVideoWriter::Status status) {
        switch (status) {
        case KisAppleVideoWriter::Status::Ok:
            return EncodeResult::Completed;
        case KisAppleVideoWriter::Status::Cancelled:
            return EncodeResult::Cancelled;
        case KisAppleVideoWriter::Status::UnsupportedVideo:
            warnFile << "Media encoder error:" << writer.errorMessage().c_str();
            ctx.setErrorMessage(i18n("The video encoder does not support this size, frame rate or bitrate."));
            return EncodeResult::Failed;
        case KisAppleVideoWriter::Status::UnsupportedAudio:
            warnFile << "Media encoder error:" << writer.errorMessage().c_str();
            ctx.setErrorMessage(i18n("The audio encoder does not support this bitrate."));
            return EncodeResult::Failed;
        case KisAppleVideoWriter::Status::Failed:
            break;
        }
        ctx.setInternalErrorMessage(QString::fromStdString(writer.errorMessage()));
        return EncodeResult::Failed;
    };

    EncodeResult result = resultFor(writer.start());
    if (result != EncodeResult::Completed) {
        return result;
    }

    const int swsFlags = ctx.getSwsFlags(settings.scaleFilter);
    Frame frame;
    while (nextFrame(frame)) {
        if (isCancelled()) {
            return EncodeResult::Cancelled;
        }

        QImage image;
        AVPixelFormat imageFormat;
        if (!frame.readImage(image) || !ctx.convertFrame(image, imageFormat)) {
            // A timelapse survives a missing frame; an animation would lose
            // the synchronization with its audio.
            if (audio) {
                ctx.setInternalErrorMessage(QStringLiteral("failed to read frame %1").arg(frame.path()));
                return EncodeResult::Failed;
            }
            continue;
        }

        KisAppleVideoWriter::Frame output;
        result = resultFor(writer.beginFrame(output));
        if (result != EncodeResult::Completed) {
            return result;
        }

        SwsContext *swsContext = ctx.getSwsContextFor(image.width(),
                                                      image.height(),
                                                      imageFormat,
                                                      outputWidth,
                                                      outputHeight,
                                                      AV_PIX_FMT_BGR0,
                                                      swsFlags);
        if (!swsContext) {
            ctx.setInternalErrorMessage(QStringLiteral("sws_getCachedContext"));
            return EncodeResult::Failed;
        }
        const uint8_t *sourceData[4] = {image.constBits(), nullptr, nullptr, nullptr};
        const int sourceStrides[4] = {int(image.bytesPerLine()), 0, 0, 0};
        uint8_t *outputData[4] = {output.data, nullptr, nullptr, nullptr};
        const int outputStrides[4] = {output.bytesPerLine, 0, 0, 0};
        sws_scale(swsContext, sourceData, sourceStrides, 0, image.height(), outputData, outputStrides);

        for (int i = 0; i < frame.instances(); ++i) {
            if (isCancelled()) {
                return EncodeResult::Cancelled;
            }
            result = resultFor(writer.commitFrame());
            if (result != EncodeResult::Completed) {
                return result;
            }
        }
    }

    result = resultFor(writer.finish());
    if (result != EncodeResult::Completed) {
        return result;
    }
    if (isCancelled()) {
        return EncodeResult::Cancelled;
    }

    QString copyError;
    if (!copyToOutput(videoPath, settings.outputFile, copyError)) {
        ctx.setErrorMessage(i18n("Could not write the video file: %1", copyError));
        return EncodeResult::Failed;
    }
    return EncodeResult::Completed;
}

KisAppleMediaEncoderPreferencesWidget::KisAppleMediaEncoderPreferencesWidget(QWidget *parent)
    : QWidget(parent)
    , m_videoBitrate(new QSpinBox)
    , m_audioBitrate(new QSpinBox)
{
    QFormLayout *form = new QFormLayout(this);
    m_videoBitrate->setRange(1, 999999999);
    form->addRow(i18n("Video bitrate:"), m_videoBitrate);
    m_audioBitrate->setRange(1, 999999999);
    form->addRow(i18n("Audio bitrate:"), m_audioBitrate);
}

int KisAppleMediaEncoderPreferencesWidget::videoBitrate() const
{
    return m_videoBitrate->value();
}

void KisAppleMediaEncoderPreferencesWidget::setVideoBitrate(int bitrate)
{
    m_videoBitrate->setValue(bitrate);
}

int KisAppleMediaEncoderPreferencesWidget::audioBitrate() const
{
    return m_audioBitrate->value();
}

void KisAppleMediaEncoderPreferencesWidget::setAudioBitrate(int bitrate)
{
    m_audioBitrate->setValue(bitrate);
}
