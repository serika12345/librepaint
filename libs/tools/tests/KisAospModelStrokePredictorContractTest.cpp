/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisAospModelStrokePredictor.h"
#include "KisStrokePrediction.h"
#include "KisStrokePredictorFactory.h"
#include "KisTfliteMiniModel.h"

#include <KoPointerEvent.h>

#include <QFile>
#include <QMouseEvent>
#include <QPointF>
#include <QStringList>
#include <QTemporaryDir>
#include <QTest>
#include <QTransform>
#include <QVector>
#include <QtGlobal>

#include <cmath>
#include <memory>

namespace
{
QString modelPath()
{
    return QString::fromLatin1(AOSP_MODEL_PATH);
}

KisStrokePredictionSample sampleAt(const QPointF &documentPos, qreal timeMs, qreal pressure = 0.5)
{
    KisStrokePredictionSample sample;
    sample.documentPos = documentPos;
    sample.timeMs = timeMs;
    sample.pressure = pressure;
    sample.tablet = true;
    return sample;
}

QVector<KisStrokePredictionSample> arcSamples(int count = 10,
                                              qreal intervalMs = 4.1667,
                                              qreal radius = 40.0,
                                              qreal angleStep = 0.05)
{
    QVector<KisStrokePredictionSample> samples;
    for (int i = 0; i < count; ++i) {
        const qreal angle = angleStep * i;
        samples.append(sampleAt(QPointF(radius * std::cos(angle), radius * std::sin(angle)),
                                intervalMs * i,
                                0.5));
    }
    return samples;
}

void setBasePredictionEnvironment()
{
    qputenv("LIBREPAINT_AOSP_MODEL_FILE", QByteArray(AOSP_MODEL_PATH));
    qputenv("LIBREPAINT_AOSP_RESAMPLE_HZ", "0");
    qunsetenv("LIBREPAINT_AOSP_JERK_PRUNING");
    qunsetenv("LIBREPAINT_AOSP_PIXEL_SCALE");
}

QStringList capturedMessages;

void captureMessage(QtMsgType, const QMessageLogContext &, const QString &message)
{
    capturedMessages.append(message);
}

class ScopedLogCapture
{
public:
    ScopedLogCapture()
    {
        capturedMessages.clear();
        m_previous = qInstallMessageHandler(captureMessage);
    }

    ~ScopedLogCapture()
    {
        qInstallMessageHandler(m_previous);
    }

    const QStringList &messages() const { return capturedMessages; }

private:
    QtMessageHandler m_previous = nullptr;
};

int intValueAfter(const QStringList &messages, const QString &key)
{
    for (const QString &message : messages) {
        const int position = message.indexOf(key);
        if (position < 0) continue;
        const QString rest = message.mid(position + key.size());
        int end = 0;
        while (end < rest.size()) {
            const QChar character = rest.at(end);
            if (!character.isDigit() && !(end == 0 && character == QLatin1Char('-'))) break;
            ++end;
        }
        if (end > 0) return rest.left(end).toInt();
    }
    return -1;
}

int predictedPointCount(const KisStrokePredictionResult &result)
{
    if (!result.valid || result.latestIndex < 0) return 0;
    return result.polyline.size() - result.latestIndex - 1;
}

bool samePolyline(const KisStrokePredictionResult &first,
                  const KisStrokePredictionResult &second)
{
    if (first.polyline.size() != second.polyline.size()) return false;
    for (int i = 0; i < first.polyline.size(); ++i) {
        const QPointF a = first.polyline.at(i);
        const QPointF b = second.polyline.at(i);
        if (std::abs(a.x() - b.x()) > 1e-9 || std::abs(a.y() - b.y()) > 1e-9) return false;
    }
    return true;
}
} // namespace

class KisAospModelStrokePredictorContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void arcPredictsWithinFivePoints();
    void jerkPruningRemovesHighJerkPrediction();
    void distanceNoiseFloorStopsPrediction();
    void sameTimeSampleReplacesPrevious();
    void resetRestoresState();
    void resamplingZeroAnd240();
    void pixelScaleAndTransform();
    void factorySwitchesToKalmanWithoutModel();
    void factorySelectsPredictorFromEnvironmentAndSetting();
    void resourceSearchFindsModel();
};

void KisAospModelStrokePredictorContractTest::initTestCase()
{
    QVERIFY2(QFile::exists(modelPath()),
             qPrintable(QStringLiteral("model file %1 is missing").arg(modelPath())));
    setBasePredictionEnvironment();
}

void KisAospModelStrokePredictorContractTest::arcPredictsWithinFivePoints()
{
    setBasePredictionEnvironment();
    KisStrokePredictionSettings settings;
    KisAospModelStrokePredictor predictor(settings, QTransform(), 1.0);
    QCOMPARE(predictor.source(), KisStrokePredictionSource::AospModel);

    const QVector<KisStrokePredictionSample> samples = arcSamples();
    for (const KisStrokePredictionSample &sample : samples) {
        predictor.addSample(sample);
    }

    const KisStrokePredictionResult result = predictor.predict(16.7);
    QVERIFY(result.valid);
    QCOMPARE(result.source, KisStrokePredictionSource::AospModel);
    QVERIFY(result.latestIndex >= 0);
    QVERIFY(result.latestIndex < result.polyline.size());
    QVERIFY(result.polyline.at(result.latestIndex) == samples.constLast().documentPos);

    const int predicted = predictedPointCount(result);
    QVERIFY2(predicted > 0, "no predicted point");
    QVERIFY2(predicted <= 5, qPrintable(QStringLiteral("%1 predicted points").arg(predicted)));
    QVERIFY(result.moveLength > 0.0);
    QCOMPARE(result.latestPressure, 0.5);
    QCOMPARE(result.predictedPressure, 0.5);
    QCOMPARE(result.confidence, 1.0);
}

void KisAospModelStrokePredictorContractTest::jerkPruningRemovesHighJerkPrediction()
{
    setBasePredictionEnvironment();

    const QVector<QPointF> positions = {
        QPointF(0.0, 0.0), QPointF(10.0, 0.0), QPointF(0.0, 0.0), QPointF(10.0, 0.0),
        QPointF(0.0, 0.0), QPointF(10.0, 0.0), QPointF(0.0, 0.0), QPointF(10.0, 0.0)
    };
    QVector<KisStrokePredictionSample> samples;
    for (int i = 0; i < positions.size(); ++i) {
        samples.append(sampleAt(positions.at(i), 4.1667 * i, 0.5));
    }

    KisStrokePredictionSettings settings;

    qputenv("LIBREPAINT_AOSP_JERK_PRUNING", "0");
    KisAospModelStrokePredictor withoutPruning(settings, QTransform(), 1.0);
    for (const KisStrokePredictionSample &sample : samples) {
        withoutPruning.addSample(sample);
    }
    const KisStrokePredictionResult withoutPruningResult = withoutPruning.predict(16.7);
    QVERIFY2(withoutPruningResult.valid, "a high jerk history did not predict with pruning disabled");
    QVERIFY(predictedPointCount(withoutPruningResult) <= 5);

    qunsetenv("LIBREPAINT_AOSP_JERK_PRUNING");
    KisAospModelStrokePredictor withPruning(settings, QTransform(), 1.0);
    for (const KisStrokePredictionSample &sample : samples) {
        withPruning.addSample(sample);
    }
    const KisStrokePredictionResult withPruningResult = withPruning.predict(16.7);
    QVERIFY2(!withPruningResult.valid, "a high jerk history predicted with pruning enabled");
    QVERIFY(withPruningResult.polyline.isEmpty());

    ScopedLogCapture capture;
    withPruning.reset();
    QVERIFY2(intValueAfter(capture.messages(), QStringLiteral("pruned=")) > 0,
             "no prediction was pruned");
}

void KisAospModelStrokePredictorContractTest::distanceNoiseFloorStopsPrediction()
{
    setBasePredictionEnvironment();

    QVector<KisStrokePredictionSample> samples;
    for (int i = 0; i < 10; ++i) {
        samples.append(sampleAt(QPointF(0.5 * i, 0.0), 4.1667 * i, 0.5));
    }

    KisStrokePredictionSettings settings;
    KisAospModelStrokePredictor predictor(settings, QTransform(), 1.0);
    for (const KisStrokePredictionSample &sample : samples) {
        predictor.addSample(sample);
    }
    const KisStrokePredictionResult result = predictor.predict(16.7);
    QVERIFY2(!result.valid, "a history below the distance noise floor predicted");
    QVERIFY(result.polyline.isEmpty());

    ScopedLogCapture capture;
    predictor.reset();
    QVERIFY2(intValueAfter(capture.messages(), QStringLiteral("noise_cut=")) > 0,
             "the distance noise floor did not cut a prediction");
}

void KisAospModelStrokePredictorContractTest::sameTimeSampleReplacesPrevious()
{
    setBasePredictionEnvironment();
    KisStrokePredictionSettings settings;

    for (const char *rate : {"0", "240"}) {
        qputenv("LIBREPAINT_AOSP_RESAMPLE_HZ", rate);

        const QVector<KisStrokePredictionSample> samples = arcSamples();
        const KisStrokePredictionSample original = samples.constLast();
        const KisStrokePredictionSample replacement =
            sampleAt(original.documentPos + QPointF(1.5, -0.75), original.timeMs, 0.7);

        QVector<KisStrokePredictionSample> prefix;
        for (int i = 0; i + 1 < samples.size(); ++i) {
            prefix.append(samples.at(i));
        }

        KisAospModelStrokePredictor replaced(settings, QTransform(), 1.0);
        for (const KisStrokePredictionSample &sample : prefix) {
            replaced.addSample(sample);
        }
        replaced.addSample(original);
        replaced.addSample(replacement);

        KisAospModelStrokePredictor direct(settings, QTransform(), 1.0);
        for (const KisStrokePredictionSample &sample : prefix) {
            direct.addSample(sample);
        }
        direct.addSample(replacement);

        const KisStrokePredictionResult replacedResult = replaced.predict(16.7);
        const KisStrokePredictionResult directResult = direct.predict(16.7);
        QVERIFY2(replacedResult.valid, qPrintable(QStringLiteral("rate %1: replaced result").arg(QString::fromLatin1(rate))));
        QVERIFY2(directResult.valid, qPrintable(QStringLiteral("rate %1: direct result").arg(QString::fromLatin1(rate))));
        QVERIFY2(samePolyline(replacedResult, directResult),
                 qPrintable(QStringLiteral("rate %1: the replaced sample was kept").arg(QString::fromLatin1(rate))));
        QVERIFY(replacedResult.polyline.at(replacedResult.latestIndex) == replacement.documentPos);
        QCOMPARE(replacedResult.latestPressure, 0.7);
    }
}

void KisAospModelStrokePredictorContractTest::resetRestoresState()
{
    setBasePredictionEnvironment();
    KisStrokePredictionSettings settings;

    KisAospModelStrokePredictor predictor(settings, QTransform(), 1.0);
    const QVector<KisStrokePredictionSample> first = arcSamples();
    for (const KisStrokePredictionSample &sample : first) {
        predictor.addSample(sample);
    }
    QVERIFY(predictor.predict(16.7).valid);

    predictor.reset();
    const KisStrokePredictionResult afterReset = predictor.predict(16.7);
    QVERIFY(!afterReset.valid);
    QVERIFY(afterReset.polyline.isEmpty());
    QCOMPARE(predictor.source(), KisStrokePredictionSource::AospModel);

    const QVector<KisStrokePredictionSample> second = arcSamples(10, 4.1667, 30.0, 0.04);
    for (const KisStrokePredictionSample &sample : second) {
        predictor.addSample(sample);
    }
    KisAospModelStrokePredictor fresh(settings, QTransform(), 1.0);
    for (const KisStrokePredictionSample &sample : second) {
        fresh.addSample(sample);
    }

    const KisStrokePredictionResult resetResult = predictor.predict(16.7);
    const KisStrokePredictionResult freshResult = fresh.predict(16.7);
    QVERIFY(resetResult.valid);
    QVERIFY(freshResult.valid);
    QVERIFY2(samePolyline(resetResult, freshResult),
             "the state after reset differs from a fresh predictor");
}

void KisAospModelStrokePredictorContractTest::resamplingZeroAnd240()
{
    setBasePredictionEnvironment();
    KisStrokePredictionSettings settings;

    const QVector<qreal> times = {0.0, 5.0, 9.0, 14.0, 19.0, 23.0, 28.0, 33.0, 37.0, 42.0};
    QVector<KisStrokePredictionSample> samples;
    for (int i = 0; i < times.size(); ++i) {
        const qreal angle = 0.05 * i;
        samples.append(sampleAt(QPointF(40.0 * std::cos(angle), 40.0 * std::sin(angle)),
                                times.at(i),
                                0.5));
    }

    const auto runWithLog = [&samples, &settings](const char *rate,
                                                  bool *valid,
                                                  int *predicted,
                                                  int *resampled,
                                                  int *sampleCount) {
        qputenv("LIBREPAINT_AOSP_RESAMPLE_HZ", rate);
        KisAospModelStrokePredictor predictor(settings, QTransform(), 1.0);
        for (const KisStrokePredictionSample &sample : samples) {
            predictor.addSample(sample);
        }
        const KisStrokePredictionResult result = predictor.predict(16.7);
        *valid = result.valid;
        *predicted = predictedPointCount(result);
        ScopedLogCapture capture;
        predictor.reset();
        *resampled = intValueAfter(capture.messages(), QStringLiteral("resampled="));
        *sampleCount = intValueAfter(capture.messages(), QStringLiteral("samples="));
    };

    bool validZero = false;
    bool valid240 = false;
    int predictedZero = 0;
    int predicted240 = 0;
    int resampledZero = -1;
    int resampled240 = -1;
    int samplesZero = -1;
    int samples240 = -1;
    runWithLog("0", &validZero, &predictedZero, &resampledZero, &samplesZero);
    runWithLog("240", &valid240, &predicted240, &resampled240, &samples240);

    QVERIFY(validZero);
    QVERIFY(valid240);
    QVERIFY(predictedZero > 0 && predictedZero <= 5);
    QVERIFY(predicted240 > 0 && predicted240 <= 5);
    QCOMPARE(samplesZero, samples.size());
    QCOMPARE(samples240, samples.size());
    QCOMPARE(resampledZero, 0);
    QVERIFY2(resampled240 > 0,
             qPrintable(QStringLiteral("resampled=%1 at 240 Hz").arg(resampled240)));
}

void KisAospModelStrokePredictorContractTest::pixelScaleAndTransform()
{
    setBasePredictionEnvironment();
    KisStrokePredictionSettings settings;
    const QVector<KisStrokePredictionSample> samples = arcSamples();

    qunsetenv("LIBREPAINT_AOSP_PIXEL_SCALE");
    KisAospModelStrokePredictor base(settings, QTransform(), 1.0);
    KisAospModelStrokePredictor transformed(settings, QTransform::fromScale(2.0, 2.0), 2.0);
    KisAospModelStrokePredictor scaledArgument(settings, QTransform(), 2.0);

    qputenv("LIBREPAINT_AOSP_PIXEL_SCALE", "2");
    KisAospModelStrokePredictor scaledEnvironment(settings, QTransform(), 1.0);
    qunsetenv("LIBREPAINT_AOSP_PIXEL_SCALE");

    for (KisStrokePredictor *predictor : {static_cast<KisStrokePredictor *>(&base),
                                          static_cast<KisStrokePredictor *>(&transformed),
                                          static_cast<KisStrokePredictor *>(&scaledArgument),
                                          static_cast<KisStrokePredictor *>(&scaledEnvironment)}) {
        for (const KisStrokePredictionSample &sample : samples) {
            predictor->addSample(sample);
        }
    }

    const KisStrokePredictionResult baseResult = base.predict(16.7);
    const KisStrokePredictionResult transformedResult = transformed.predict(16.7);
    const KisStrokePredictionResult argumentResult = scaledArgument.predict(16.7);
    const KisStrokePredictionResult environmentResult = scaledEnvironment.predict(16.7);

    QVERIFY(baseResult.valid);
    QVERIFY(transformedResult.valid);
    QVERIFY(argumentResult.valid);
    QVERIFY(environmentResult.valid);
    QVERIFY2(samePolyline(baseResult, transformedResult),
             "the inverse transform and the pixel ratio do not cancel");
    QVERIFY2(samePolyline(argumentResult, environmentResult),
             "LIBREPAINT_AOSP_PIXEL_SCALE does not override the device pixel ratio");
}

void KisAospModelStrokePredictorContractTest::factorySwitchesToKalmanWithoutModel()
{
    setBasePredictionEnvironment();
    qputenv("LIBREPAINT_STROKE_PREDICTOR", "aosp-model");

    QMouseEvent mouseEvent(QEvent::MouseButtonPress,
                           QPointF(10.0, 10.0),
                           QPointF(10.0, 10.0),
                           Qt::LeftButton,
                           Qt::LeftButton,
                           Qt::NoModifier);
    KoPointerEvent press(&mouseEvent, QPointF(10.0, 10.0));
    KisStrokePredictionSettings settings;

    {
        std::unique_ptr<KisStrokePredictor> predictor = KisStrokePredictorFactory::create(
            press, settings, QStringLiteral("kalman"), QTransform());
        QVERIFY(predictor);
        QCOMPARE(predictor->source(), KisStrokePredictionSource::AospModel);
    }

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString missing = directory.path() + QStringLiteral("/missing.tflite");
    qputenv("LIBREPAINT_AOSP_MODEL_FILE", missing.toUtf8());

    bool sawUnavailable = false;
    {
        ScopedLogCapture capture;
        std::unique_ptr<KisStrokePredictor> predictor = KisStrokePredictorFactory::create(
            press, settings, QStringLiteral("kalman"), QTransform());
        QVERIFY(predictor);
        QCOMPARE(predictor->source(), KisStrokePredictionSource::Kalman);
        for (const QString &message : capture.messages()) {
            if (message.startsWith(QStringLiteral("AOSP model: unavailable reason="))) {
                sawUnavailable = true;
            }
        }
    }
    QVERIFY2(sawUnavailable, "the unavailable model was not logged");

    qputenv("LIBREPAINT_AOSP_MODEL_FILE", QByteArray(AOSP_MODEL_PATH));
    qunsetenv("LIBREPAINT_STROKE_PREDICTOR");
}

void KisAospModelStrokePredictorContractTest::factorySelectsPredictorFromEnvironmentAndSetting()
{
    setBasePredictionEnvironment();
    qunsetenv("LIBREPAINT_STROKE_PREDICTOR");

    QMouseEvent mouseEvent(QEvent::MouseButtonPress,
                           QPointF(10.0, 10.0),
                           QPointF(10.0, 10.0),
                           Qt::LeftButton,
                           Qt::LeftButton,
                           Qt::NoModifier);
    KoPointerEvent press(&mouseEvent, QPointF(10.0, 10.0));
    KisStrokePredictionSettings settings;

    {
        std::unique_ptr<KisStrokePredictor> predictor = KisStrokePredictorFactory::create(
            press, settings, QStringLiteral("aosp-model"), QTransform());
        QVERIFY(predictor);
        QCOMPARE(predictor->source(), KisStrokePredictionSource::AospModel);
    }

    {
        std::unique_ptr<KisStrokePredictor> predictor = KisStrokePredictorFactory::create(
            press, settings, QStringLiteral("kalman"), QTransform());
        QVERIFY(predictor);
        QCOMPARE(predictor->source(), KisStrokePredictionSource::Kalman);
    }

    qputenv("LIBREPAINT_STROKE_PREDICTOR", "kalman");
    {
        std::unique_ptr<KisStrokePredictor> predictor = KisStrokePredictorFactory::create(
            press, settings, QStringLiteral("aosp-model"), QTransform());
        QVERIFY(predictor);
        QCOMPARE(predictor->source(), KisStrokePredictionSource::Kalman);
    }
    qunsetenv("LIBREPAINT_STROKE_PREDICTOR");

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString missing = directory.path() + QStringLiteral("/missing.tflite");
    qputenv("LIBREPAINT_AOSP_MODEL_FILE", missing.toUtf8());
    {
        std::unique_ptr<KisStrokePredictor> predictor = KisStrokePredictorFactory::create(
            press, settings, QStringLiteral("aosp-model"), QTransform());
        QVERIFY(predictor);
        QCOMPARE(predictor->source(), KisStrokePredictionSource::Kalman);
    }
    qputenv("LIBREPAINT_AOSP_MODEL_FILE", QByteArray(AOSP_MODEL_PATH));
}

void KisAospModelStrokePredictorContractTest::resourceSearchFindsModel()
{
    const QString sourceModel =
        QString::fromLatin1(AOSP_SOURCE_DATA_DIR) + QStringLiteral("/predictor/motion_predictor_model.tflite");
    if (!QFile::exists(sourceModel)) {
        QSKIP("the model is not in the source data directory");
    }

    qunsetenv("LIBREPAINT_AOSP_MODEL_FILE");
    qputenv("EXTRA_RESOURCE_DIRS", QByteArray(AOSP_SOURCE_DATA_DIR));
    qputenv("KIS_TEST_PREFIX_PATH", QByteArray(AOSP_BUILD_DIR));

    const std::shared_ptr<KisTfliteMiniModel> model = KisAospModelStrokePredictor::sharedModel();
    QVERIFY2(model, "the resource search did not find the model");
    QVERIFY(model->isLoaded());
    QCOMPARE(model->operationCount(), 88);
    QCOMPARE(model->sha256(),
             QStringLiteral("66dd372bbbc7717cf64067c1257117d35d6a2c727506ea39cb1cb51b83d03bd7"));
}

QTEST_GUILESS_MAIN(KisAospModelStrokePredictorContractTest)

#include "KisAospModelStrokePredictorContractTest.moc"
