/*
 * Portions of this file are derived from AOSP frameworks/native
 * (libs/input/MotionPredictor.cpp, libs/input/TfLiteMotionPredictor.cpp and
 * include/input/TfLiteMotionPredictor.h).
 * Copyright (C) The Android Open Source Project
 * Licensed under the Apache License, Version 2.0.
 *
 * SPDX-FileCopyrightText: 2026 LibrePaint contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisAospModelStrokePredictor.h"

#include "KisStrokeSampleHistory.h"
#include "KisTfliteMiniModel.h"

#include <KoResourcePaths.h>

#include <QDebug>
#include <QElapsedTimer>
#include <QFile>
#include <QHash>
#include <QSet>
#include <QStringList>
#include <QtGlobal>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace
{
constexpr qreal kPredictionIntervalMs = 4.1667;
constexpr qreal kDistanceNoiseFloor = 0.2;
constexpr qreal kLowJerk = 1.5;
constexpr qreal kHighJerk = 2.0;
constexpr qreal kJerkAlpha = 0.25;
constexpr int kDefaultResampleHz = 240;
constexpr qreal kHalfPi = 1.57079632679489661923;

qreal clampValue(qreal value, qreal minimum, qreal maximum)
{
    return std::min(std::max(value, minimum), maximum);
}

qreal medianValue(std::vector<qreal> values)
{
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    const size_t count = values.size();
    if (count % 2 == 1) return values[count / 2];
    return 0.5 * (values[count / 2 - 1] + values[count / 2]);
}

QString pathReason(const QString &reason)
{
    return reason.simplified();
}
} // namespace

struct KisAospModelStrokePredictor::Private
{
    struct AxisPoint {
        bool valid = false;
        QPointF position;
        qreal pressure = 0.0;
    };

    struct JerkTracker {
        struct Entry {
            qreal timeMs = 0.0;
            qreal x = 0.0;
            qreal y = 0.0;
        };

        std::array<Entry, 4> history{};
        int count = 0;
        qreal jerk = 0.0;
        bool hasJerk = false;

        void push(qreal timeMs, qreal x, qreal y)
        {
            const bool smooth = count == 4;
            if (count < 4) {
                history[size_t(count)] = {timeMs, x, y};
                ++count;
            } else {
                for (int i = 0; i < 3; ++i) {
                    history[size_t(i)] = history[size_t(i + 1)];
                }
                history[3] = {timeMs, x, y};
            }

            if (count == 4) {
                const Entry &e0 = history[0];
                const Entry &e1 = history[1];
                const Entry &e2 = history[2];
                const Entry &e3 = history[3];
                const qreal dx = e3.x - 3.0 * e2.x + 3.0 * e1.x - e0.x;
                const qreal dy = e3.y - 3.0 * e2.y + 3.0 * e1.y - e0.y;
                const qreal raw = std::hypot(dx, dy);
                if (smooth) {
                    jerk = jerk + kJerkAlpha * (raw - jerk);
                } else {
                    jerk = raw;
                }
                hasJerk = true;
            } else {
                jerk = 0.0;
                hasJerk = false;
            }
        }

        qreal value() const
        {
            return hasJerk ? jerk : 0.0;
        }

        void reset()
        {
            count = 0;
            jerk = 0.0;
            hasJerk = false;
        }
    };

    struct RealSample {
        bool valid = false;
        qreal timeMs = 0.0;
        QPointF position;
        qreal pressure = 0.0;
    };

    struct ModelState {
        AxisPoint axisFrom;
        AxisPoint axisTo;
        std::array<float, KisTfliteMiniModel::Length> r{};
        std::array<float, KisTfliteMiniModel::Length> phi{};
        std::array<float, KisTfliteMiniModel::Length> pressure{};
        std::array<float, KisTfliteMiniModel::Length> tilt{};
        std::array<float, KisTfliteMiniModel::Length> orientation{};
        qreal lastModelTimeMs = 0.0;
        bool hasModelSample = false;
        JerkTracker jerk;
        RealSample lastReal;
        qreal nextGridTimeMs = 0.0;
        int resampledCount = 0;
    };

    Private(const KisStrokePredictionSettings &settings,
            const QTransform &inputWidgetToDocument,
            qreal devicePixelRatio)
        : history(std::max(settings.velocityWindowMs, settings.decelLongWindowMs),
                  settings.anchorMs,
                  settings.gapResetMs)
        , widgetToDocument(inputWidgetToDocument.m11(),
                           inputWidgetToDocument.m12(),
                           inputWidgetToDocument.m21(),
                           inputWidgetToDocument.m22(),
                           0.0,
                           0.0)
        , documentToWidget(widgetToDocument.inverted())
        , pixelScale(devicePixelRatio > 0.0 ? devicePixelRatio : 1.0)
    {
        const QString scaleText = qEnvironmentVariable("LIBREPAINT_AOSP_PIXEL_SCALE").trimmed();
        if (!scaleText.isEmpty()) {
            bool ok = false;
            const qreal value = scaleText.toDouble(&ok);
            if (ok && value > 0.0) {
                pixelScale = value;
            }
        }

        const QString resampleText = qEnvironmentVariable("LIBREPAINT_AOSP_RESAMPLE_HZ").trimmed();
        if (!resampleText.isEmpty()) {
            bool ok = false;
            const int value = resampleText.toInt(&ok);
            if (ok && value >= 0) {
                resampleHz = value;
            }
        }
        if (resampleHz > 0) {
            resampleIntervalMs = resampleHz == kDefaultResampleHz
                ? kPredictionIntervalMs
                : 1000.0 / qreal(resampleHz);
        }

        const QString pruningText = qEnvironmentVariable("LIBREPAINT_AOSP_JERK_PRUNING").trimmed();
        jerkPruningEnabled = pruningText != QStringLiteral("0");

        model = KisAospModelStrokePredictor::sharedModel();
    }

    static void recordModelSample(ModelState &state,
                                  qreal timeMs,
                                  const QPointF &position,
                                  qreal pressure)
    {
        state.lastModelTimeMs = timeMs;
        state.hasModelSample = true;

        if (!state.axisTo.valid) {
            state.axisTo.valid = true;
            state.axisTo.position = position;
            state.axisTo.pressure = pressure;
            state.jerk.push(timeMs, position.x(), position.y());
            return;
        }

        const QPointF v = position - state.axisTo.position;
        const qreal r = std::hypot(v.x(), v.y());
        qreal phi = 0.0;
        qreal orientation = 0.0;

        if (!state.axisFrom.valid) {
            if (r > 0.0) {
                const qreal axisPhi = std::atan2(v.y(), v.x());
                orientation = kHalfPi - axisPhi;
            }
        } else {
            const QPointF a = state.axisTo.position - state.axisFrom.position;
            const qreal axisPhi = std::atan2(a.y(), a.x());
            phi = std::atan2(v.y(), v.x()) - axisPhi;
            if (std::hypot(a.x(), a.y()) > 0.0) {
                orientation = kHalfPi - axisPhi;
            }
        }

        if (r > 0.0) {
            state.axisFrom = state.axisTo;
            state.axisTo.valid = true;
            state.axisTo.position = position;
            state.axisTo.pressure = pressure;
        }

        for (int i = 0; i + 1 < KisTfliteMiniModel::Length; ++i) {
            state.r[size_t(i)] = state.r[size_t(i + 1)];
            state.phi[size_t(i)] = state.phi[size_t(i + 1)];
            state.pressure[size_t(i)] = state.pressure[size_t(i + 1)];
            state.tilt[size_t(i)] = state.tilt[size_t(i + 1)];
            state.orientation[size_t(i)] = state.orientation[size_t(i + 1)];
        }
        const int last = KisTfliteMiniModel::Length - 1;
        state.r[size_t(last)] = float(r);
        state.phi[size_t(last)] = float(phi);
        state.pressure[size_t(last)] = float(pressure);
        state.tilt[size_t(last)] = 0.0f;
        state.orientation[size_t(last)] = float(orientation);

        state.jerk.push(timeMs, position.x(), position.y());
    }

    ModelState processRealSample(const ModelState &before,
                                 qreal timeMs,
                                 const QPointF &position,
                                 qreal pressure) const
    {
        ModelState next = before;

        if (resampleHz == 0) {
            recordModelSample(next, timeMs, position, pressure);
            next.lastReal = {true, timeMs, position, pressure};
            return next;
        }

        if (!before.lastReal.valid) {
            recordModelSample(next, timeMs, position, pressure);
            next.lastReal = {true, timeMs, position, pressure};
            next.nextGridTimeMs = timeMs + resampleIntervalMs;
            return next;
        }

        const RealSample &previous = before.lastReal;
        const qreal interval = timeMs - previous.timeMs;
        qreal nextGridTime = before.nextGridTimeMs;
        if (interval > 0.0) {
            while (nextGridTime <= timeMs) {
                const qreal fraction = clampValue((nextGridTime - previous.timeMs) / interval,
                                                  0.0, 1.0);
                const QPointF point = previous.position + (position - previous.position) * fraction;
                const qreal samplePressure =
                    previous.pressure + (pressure - previous.pressure) * fraction;
                recordModelSample(next, nextGridTime, point, samplePressure);
                ++next.resampledCount;
                nextGridTime += resampleIntervalMs;
            }
        }

        next.lastReal = {true, timeMs, position, pressure};
        next.nextGridTimeMs = nextGridTime;
        return next;
    }

    static QPointF convertPrediction(const AxisPoint &from,
                                     const AxisPoint &to,
                                     qreal r,
                                     qreal phi)
    {
        const QPointF axis = to.position - from.position;
        const qreal base = std::atan2(axis.y(), axis.x());
        return to.position + QPointF(r * std::cos(base + phi), r * std::sin(base + phi));
    }

    void logStroke() const
    {
        const qreal intervalMedian = medianValue(realIntervals);
        qreal inferenceMedian = 0.0;
        qreal inferenceP95 = 0.0;
        qreal inferenceMax = 0.0;
        if (!inferenceTimesUs.empty()) {
            std::vector<qreal> sorted = inferenceTimesUs;
            std::sort(sorted.begin(), sorted.end());
            const size_t count = sorted.size();
            inferenceMedian = count % 2 == 1
                ? sorted[count / 2]
                : 0.5 * (sorted[count / 2 - 1] + sorted[count / 2]);
            const size_t p95Index = std::min(
                count - 1, size_t(std::ceil(0.95 * qreal(count))) - 1);
            inferenceP95 = sorted[p95Index];
            inferenceMax = sorted.back();
        }

        const qreal predictionsMean = predictCalls > 0
            ? predictedPointsTotal / qreal(predictCalls)
            : 0.0;

        qInfo().noquote().nospace()
            << "AOSP model stroke: samples=" << sampleCount
            << " resampled=" << state.resampledCount
            << " interval_ms_median=" << QString::number(intervalMedian, 'f', 3)
            << " predictions_mean=" << QString::number(predictionsMean, 'f', 2)
            << " pruned=" << prunedCount
            << " noise_cut=" << noiseCutCount
            << " infer_us_median=" << QString::number(inferenceMedian, 'f', 1)
            << " infer_us_p95=" << QString::number(inferenceP95, 'f', 1)
            << " infer_us_max=" << QString::number(inferenceMax, 'f', 1)
            << " pixel_scale=" << QString::number(pixelScale, 'g', 6)
            << " resample_hz=" << resampleHz;
    }

    std::shared_ptr<KisTfliteMiniModel> model;
    KisStrokeSampleHistory history;
    QTransform widgetToDocument;
    QTransform documentToWidget;
    qreal pixelScale = 1.0;
    int resampleHz = kDefaultResampleHz;
    qreal resampleIntervalMs = kPredictionIntervalMs;
    bool jerkPruningEnabled = true;

    ModelState state;
    ModelState snapshot;
    int sampleCount = 0;
    std::vector<qreal> realIntervals;

    int predictCalls = 0;
    qreal predictedPointsTotal = 0.0;
    int prunedCount = 0;
    int noiseCutCount = 0;
    std::vector<qreal> inferenceTimesUs;
};

std::shared_ptr<KisTfliteMiniModel> KisAospModelStrokePredictor::sharedModel()
{
    static QHash<QString, std::shared_ptr<KisTfliteMiniModel>> cache;
    static QSet<QString> logged;

    const QString overridePath = qEnvironmentVariable("LIBREPAINT_AOSP_MODEL_FILE").trimmed();
    const QString cacheKey = overridePath.isEmpty()
        ? QStringLiteral("<default>")
        : overridePath;
    if (cache.contains(cacheKey)) {
        return cache.value(cacheKey);
    }

    QString path = overridePath;
    if (path.isEmpty()) {
        KoResourcePaths::addAssetType("aosp_predictor_model", "data", "/predictor/");
        const QStringList found = KoResourcePaths::findAllAssets(
            QStringLiteral("aosp_predictor_model"),
            QStringLiteral("motion_predictor_model.tflite"));
        if (!found.isEmpty()) {
            path = found.first();
        }
    }

    std::shared_ptr<KisTfliteMiniModel> model;
    QString reason;
    if (path.isEmpty()) {
        reason = QStringLiteral("model file not found");
    } else {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            reason = QStringLiteral("cannot open %1").arg(path);
        } else {
            const QByteArray data = file.readAll();
            if (file.error() != QFileDevice::NoError) {
                reason = QStringLiteral("cannot read %1").arg(path);
            } else {
                std::shared_ptr<KisTfliteMiniModel> candidate = std::make_shared<KisTfliteMiniModel>();
                QString loadError;
                if (!candidate->load(data, &loadError)) {
                    reason = QStringLiteral("rejected: %1").arg(loadError);
                } else {
                    model = candidate;
                }
            }
        }
    }

    if (model) {
        const QString logKey = QStringLiteral("loaded|") + path;
        if (!logged.contains(logKey)) {
            logged.insert(logKey);
            qInfo().noquote().nospace()
                << "AOSP model: loaded sha256=" << model->sha256().left(16)
                << " ops=" << model->operationCount()
                << " inputLength=" << model->inputLength()
                << " outputLength=" << model->outputLength()
                << " file=" << path;
        }
    } else {
        reason = pathReason(reason);
        const QString logKey = QStringLiteral("unavailable|") + cacheKey + QStringLiteral("|") + reason;
        if (!logged.contains(logKey)) {
            logged.insert(logKey);
            qInfo().noquote().nospace() << "AOSP model: unavailable reason=" << reason;
        }
    }

    cache.insert(cacheKey, model);
    return model;
}

qreal KisAospModelStrokePredictor::maximumHorizonMs()
{
    const std::shared_ptr<KisTfliteMiniModel> model = sharedModel();
    if (!model || !model->isLoaded() || model->outputLength() <= 0) return 0.0;
    return qreal(model->outputLength()) * kPredictionIntervalMs;
}

KisAospModelStrokePredictor::KisAospModelStrokePredictor(
    const KisStrokePredictionSettings &settings,
    const QTransform &widgetToDocument,
    qreal devicePixelRatio)
    : m_d(new Private(settings, widgetToDocument, devicePixelRatio))
{
}

KisAospModelStrokePredictor::~KisAospModelStrokePredictor() = default;

void KisAospModelStrokePredictor::reset()
{
    Private &d = *m_d;
    if (d.sampleCount > 0) {
        d.logStroke();
    }

    d.state = Private::ModelState();
    d.snapshot = Private::ModelState();
    d.sampleCount = 0;
    d.realIntervals.clear();
    d.predictCalls = 0;
    d.predictedPointsTotal = 0.0;
    d.prunedCount = 0;
    d.noiseCutCount = 0;
    d.inferenceTimesUs.clear();
    d.history.reset();
}

void KisAospModelStrokePredictor::addSample(const KisStrokePredictionSample &sample)
{
    Private &d = *m_d;
    d.history.add(sample.documentPos, sample.timeMs, sample.pressure);

    const QPointF widgetPoint = d.documentToWidget.map(sample.documentPos);
    const QPointF modelPoint(widgetPoint.x() * d.pixelScale,
                             widgetPoint.y() * d.pixelScale);

    Private::ModelState before;
    bool newSample = true;

    if (d.state.lastReal.valid) {
        if (sample.timeMs == d.state.lastReal.timeMs) {
            before = d.snapshot;
            newSample = false;
        } else if (sample.timeMs < d.state.lastReal.timeMs) {
            d.state = Private::ModelState();
            before = d.state;
        } else {
            d.realIntervals.push_back(sample.timeMs - d.state.lastReal.timeMs);
            before = d.state;
        }
    } else {
        before = d.state;
    }

    if (newSample) {
        ++d.sampleCount;
    }

    const Private::ModelState after =
        d.processRealSample(before, sample.timeMs, modelPoint, sample.pressure);
    d.snapshot = before;
    d.state = after;
}

KisStrokePredictionResult KisAospModelStrokePredictor::predict(qreal horizonMs) const
{
    Private &d = *m_d;
    KisStrokePredictionResult result;
    ++d.predictCalls;

    if (!d.model || !d.model->isLoaded()) return result;
    if (horizonMs <= 0.0) return result;

    const Private::ModelState &state = d.state;
    if (!state.axisFrom.valid || !state.axisTo.valid) return result;
    if (!state.lastReal.valid) return result;

    const int outputLength = d.model->outputLength();
    if (outputLength <= 0) return result;

    KisTfliteMiniModel::Input input;
    for (int i = 0; i < KisTfliteMiniModel::Length; ++i) {
        input.r[size_t(i)] = state.r[size_t(i)];
        input.phi[size_t(i)] = state.phi[size_t(i)];
        input.pressure[size_t(i)] = state.pressure[size_t(i)];
        input.tilt[size_t(i)] = state.tilt[size_t(i)];
        input.orientation[size_t(i)] = state.orientation[size_t(i)];
    }

    KisTfliteMiniModel::Output output;
    QElapsedTimer timer;
    timer.start();
    d.model->run(input, output);
    d.inferenceTimesUs.push_back(qreal(timer.nsecsElapsed()) / 1000.0);

    Private::AxisPoint axisFrom = state.axisFrom;
    Private::AxisPoint axisTo = state.axisTo;
    qreal predictionTime = state.lastModelTimeMs;
    const qreal latestRealTime = state.lastReal.timeMs;
    const qreal horizonLimit = std::min(horizonMs, qreal(outputLength) * kPredictionIntervalMs);
    const qreal futureTime = latestRealTime + horizonLimit;

    const qreal jerk = state.jerk.value();
    const qreal fractionKept = 1.0
        - clampValue((jerk - kLowJerk) / (kHighJerk - kLowJerk), 0.0, 1.0);
    const qreal W = futureTime - predictionTime;
    const qreal maxNum = std::ceil(W / kPredictionIntervalMs * fractionKept);

    QVector<QPointF> predictedDocumentPoints;
    predictedDocumentPoints.reserve(outputLength);
    QVector<qreal> predictedTimesMs;
    predictedTimesMs.reserve(outputLength);

    for (int i = 0; i < outputLength && predictionTime <= futureTime; ++i) {
        if (output.r[size_t(i)] < kDistanceNoiseFloor) {
            d.noiseCutCount += outputLength - i;
            break;
        }
        if (d.jerkPruningEnabled && qreal(i) >= maxNum) {
            d.prunedCount += outputLength - i;
            break;
        }

        const QPointF point = Private::convertPrediction(axisFrom, axisTo,
                                                         output.r[size_t(i)],
                                                         output.phi[size_t(i)]);
        predictionTime += kPredictionIntervalMs;
        predictedDocumentPoints.append(
            d.widgetToDocument.map(point / d.pixelScale));
        predictedTimesMs.append(predictionTime);

        axisFrom = axisTo;
        axisTo.valid = true;
        axisTo.position = point;
        axisTo.pressure = state.lastReal.pressure;
    }

    if (predictedDocumentPoints.isEmpty()) return result;

    d.predictedPointsTotal += qreal(predictedDocumentPoints.size());

    result.polyline = d.history.anchorPolyline();
    if (result.polyline.isEmpty()) {
        result.polyline.append(d.widgetToDocument.map(
            state.lastReal.position / d.pixelScale));
    }
    result.latestIndex = result.polyline.size() - 1;
    const QPointF latestRealPoint = result.polyline.at(result.latestIndex);
    for (const QPointF &point : predictedDocumentPoints) {
        result.polyline.append(point);
    }

    qreal moveLength = 0.0;
    QPointF previous = latestRealPoint;
    for (const QPointF &point : predictedDocumentPoints) {
        moveLength += std::hypot(point.x() - previous.x(), point.y() - previous.y());
        previous = point;
    }
    result.moveLength = moveLength;

    const qreal totalMs = predictedTimesMs.constLast() - latestRealTime;
    if (totalMs > 0.0) {
        result.velocity = (predictedDocumentPoints.constLast() - latestRealPoint) / totalMs;
        result.speed = std::hypot(result.velocity.x(), result.velocity.y());
    }

    result.confidence = 1.0;
    result.latestPressure = state.lastReal.pressure;
    result.predictedPressure = state.lastReal.pressure;
    result.valid = true;
    result.source = KisStrokePredictionSource::AospModel;
    return result;
}

KisStrokePredictionSource KisAospModelStrokePredictor::source() const
{
    return KisStrokePredictionSource::AospModel;
}
