/*
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisVideoFrameSampler.h"

#include <QTest>

namespace {

// A decoded frame whose red value names its source frame number.
QImage sourceFrame(int number)
{
    QImage image(8, 8, QImage::Format_RGB32);
    image.fill(qRgb(number % 256, 0, 0));
    return image;
}

QList<int> sample(const KisVideoImportSettings &settings, double sourceFps, int sourceFrames)
{
    QList<int> shown;
    KisVideoFrameSampler sampler(settings, [&](int index, const QImage &frame) {
        if (index != shown.size()) return false;
        shown.append(qRed(frame.pixel(0, 0)));
        return true;
    });
    for (int n = 0; n < sourceFrames; ++n) {
        if (!sampler.push(n / sourceFps, sourceFrame(n))) return shown;
    }
    sampler.finish();
    return shown;
}

} // namespace

class KisVideoFrameSamplerContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void framesFollowTheImportFrameRate();
    void importEndsWithTheVideo();
    void sceneFilterKeepsOnlyChangedFrames();
};

void KisVideoFrameSamplerContractTest::framesFollowTheImportFrameRate()
{
    // Consumer: people importing part of a 30 FPS phone video at 24 FPS on a tablet.
    // Operation: the in-process importer samples the decoded frames from 1 s for 3 s.
    // Observable result: 72 frames, each the source frame nearest to its time.
    // Failure impact: the animation drifts against the video or repeats frames.
    KisVideoImportSettings settings;
    settings.start = 1.0;
    settings.duration = 3.0;
    settings.fps = 24.0;

    const QList<int> shown = sample(settings, 30.0, 150);

    QCOMPARE(shown.size(), 72);
    QCOMPARE(shown.first(), 30);
    for (int k = 0; k < shown.size(); ++k) {
        const int nearest = int(std::lround((1.0 + k / 24.0) * 30.0));
        QVERIFY2(std::abs(shown[k] - nearest) <= 1, qPrintable(QString("frame %1 shows %2").arg(k).arg(shown[k])));
    }
}

void KisVideoFrameSamplerContractTest::importEndsWithTheVideo()
{
    // Consumer: people importing a clip with the duration set past its end.
    // Operation: the decoder runs out of frames before the requested duration.
    // Observable result: the frames stop at the end of the last video frame.
    // Failure impact: the animation ends with copies of the last video frame.
    KisVideoImportSettings settings;
    settings.duration = 10.0;
    settings.fps = 10.0;

    const QList<int> shown = sample(settings, 10.0, 20);

    QCOMPARE(shown.size(), 20);
    QCOMPARE(shown.last(), 19);
}

void KisVideoFrameSamplerContractTest::sceneFilterKeepsOnlyChangedFrames()
{
    // Consumer: people importing a hand-drawn animation with duplicate-frame filtering.
    // Operation: the scene filter sees held drawings and then a new drawing.
    // Observable result: the first frame and the new drawing are kept, the held copies are not.
    // Failure impact: the timeline fills with copies or loses drawings.
    KisVideoSceneFilter filter(0.05);
    QImage first(16, 16, QImage::Format_RGB32);
    first.fill(qRgb(10, 10, 10));
    QImage second(16, 16, QImage::Format_RGB32);
    second.fill(qRgb(200, 200, 200));

    QList<int> kept;
    const QList<QImage> frames {first, first, first, second, second};
    for (int i = 0; i < frames.size(); ++i) {
        if (filter.keep(frames[i])) kept.append(i);
    }

    QCOMPARE(kept, QList<int>({0, 3}));
}

QTEST_APPLESS_MAIN(KisVideoFrameSamplerContractTest)

#include "KisVideoFrameSamplerContractTest.moc"
