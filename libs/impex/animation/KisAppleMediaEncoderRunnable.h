/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef KISAPPLEMEDIAENCODERRUNNABLE
#define KISAPPLEMEDIAENCODERRUNNABLE

#include "KisMediaEncoderWrapper.h"

#include <QWidget>

class QSpinBox;

/// Encodes MP4 videos through KisAppleVideoWriter. MLT reads the audio and
/// libswscale scales the frames, as in the Android encoder.
class KisAppleMediaEncoderRunnable : public KisMediaEncoderRunnable
{
public:
    static KisAppleMediaEncoderRunnable *create(const KisMediaEncoderWrapperSettings &settings,
                                                QObject *parent = nullptr);

    static void getSupportedFormats(QVector<KisMediaEncoderFormat *> &outSupportedFormats);

protected:
    KisAppleMediaEncoderRunnable(const KisMediaEncoderWrapperSettings &settings, QObject *parent);

    EncodeResult encode(QString &outErrorMessage) override;

private:
    class Format;
    class Audio;
};

class KisAppleMediaEncoderPreferencesWidget : public QWidget
{
    Q_OBJECT
public:
    explicit KisAppleMediaEncoderPreferencesWidget(QWidget *parent = nullptr);

    int videoBitrate() const;
    void setVideoBitrate(int bitrate);

    int audioBitrate() const;
    void setAudioBitrate(int bitrate);

private:
    QSpinBox *m_videoBitrate;
    QSpinBox *m_audioBitrate;
};

#endif
