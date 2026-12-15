/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisStrokePredictionReplay.h"

#include "KisAospModelStrokePredictor.h"
#include "KisKalmanStrokePredictor.h"
#include "KisLinearStrokePredictor.h"
#include "KisStrokePrediction.h"
#include "KisStrokePredictionCap.h"

#include <QFile>
#include <QJsonObject>
#include <QStringList>
#include <QTextStream>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <memory>

namespace
{
constexpr qreal MinimumGapDeadlineMs = 8.0;
constexpr int GapIntervalCount = 8;
constexpr qreal GapDeadlineFactor = 2.5;
constexpr qreal StopDirectionWindowMs = 12.0;
constexpr qreal StopWindowMs = 200.0;

qreal medianOf(QVector<qreal> values)
{
    if (values.isEmpty()) return 0.0;
    std::sort(values.begin(), values.end());
    const int size = values.size();
    if (size % 2 == 1) return values.at(size / 2);
    return (values.at(size / 2 - 1) + values.at(size / 2)) / 2.0;
}

/// Deadline of the display timer after a sample: the fixed gap reset or the
/// median of the recent arrival intervals. The timer bounds the wait for a
/// pointer event, so it has to stay above the floor.
qreal expiryDeadlineMs(const QVector<qreal> &intervals,
                       const KisStrokePredictionReplaySettings &settings)
{
    if (!settings.gapExpiry) return settings.expiryMs;

    QVector<qreal> recent;
    const int first = std::max(0, int(intervals.size()) - GapIntervalCount);
    for (int i = first; i < intervals.size(); ++i) {
        recent.append(intervals.at(i));
    }
    return std::max(GapDeadlineFactor * medianOf(recent), MinimumGapDeadlineMs);
}

/// One change of the displayed state. The line end is a prediction tip while
/// the predictor is valid and the last reflected real point otherwise.
struct DisplayStep {
    qreal timeMs = 0.0;
    QPointF lastReal;
    QPointF end;
    bool predicted = false;
};

/// Frames collected after the last sample arrived, in frame order.
struct StrokeTimeline {
    QVector<DisplayStep> steps;
    QVector<QPointF> predictionAtSample;
    QVector<bool> predictionValid;
    QVector<qreal> speedAtSample;
    QVector<qreal> confidenceAtSample;
    int midStrokeExpiry = 0;
};

StrokeTimeline buildTimeline(const QVector<KisStrokePredictionReplaySample> &ordered,
                             const KisStrokePredictionReplaySettings &settings)
{
    StrokeTimeline timeline;
    timeline.predictionAtSample.resize(ordered.size());
    timeline.predictionValid.fill(false, ordered.size());
    timeline.speedAtSample.fill(0.0, ordered.size());
    timeline.confidenceAtSample.fill(0.0, ordered.size());

    KisStrokePredictionSettings predictorSettings;
    predictorSettings.horizonMs = settings.horizonMs;
    predictorSettings.anchorMs = settings.anchorMs;
    if (!settings.decel) {
        predictorSettings.decelRatioZero = 0.0;
        predictorSettings.decelRatioFull = 0.01;
    }
    std::unique_ptr<KisStrokePredictor> predictor;
    if (settings.predictor == QStringLiteral("aosp-model")) {
        predictor = std::make_unique<KisAospModelStrokePredictor>(
            predictorSettings, QTransform(), settings.pixelScale);
    } else if (settings.predictor == QStringLiteral("kalman-jerk")) {
        predictor = std::make_unique<KisKalmanStrokePredictor>(predictorSettings, true);
    } else if (settings.predictor == QStringLiteral("kalman")) {
        predictor = std::make_unique<KisKalmanStrokePredictor>(predictorSettings);
    } else {
        predictor = std::make_unique<KisLinearStrokePredictor>(predictorSettings);
    }
    const qreal maxMovePx =
        settings.capDiameters > 0.0 ? settings.capDiameters * settings.diameter : 0.0;

    const qreal lastArrivalMs = ordered.constLast().arrivalMs;

    QVector<qreal> intervals;
    qreal pendingExpiryMs = -1.0;
    QPointF lastReal;

    for (int i = 0; i < ordered.size(); ++i) {
        const KisStrokePredictionReplaySample &sample = ordered.at(i);

        if (pendingExpiryMs >= 0.0 && pendingExpiryMs < sample.arrivalMs) {
            DisplayStep step;
            step.timeMs = pendingExpiryMs;
            step.lastReal = lastReal;
            step.end = lastReal;
            timeline.steps.append(step);
            if (pendingExpiryMs < lastArrivalMs) {
                ++timeline.midStrokeExpiry;
            }
            pendingExpiryMs = -1.0;
        }

        KisStrokePredictionSample predictionSample;
        predictionSample.documentPos = sample.position;
        predictionSample.timeMs = sample.eventMs;
        predictionSample.pressure = sample.pressure;
        predictor->addSample(predictionSample);

        KisStrokePredictionResult result = predictor->predict(settings.horizonMs);
        // The dump keeps the values of predict(); the cap only shortens the
        // move from the latest real point.
        timeline.speedAtSample[i] = result.speed;
        timeline.confidenceAtSample[i] = result.confidence;

        KisStrokePredictionCap::apply(result, maxMovePx);
        const bool valid = result.valid && !result.polyline.isEmpty();

        timeline.predictionValid[i] = valid;
        if (valid) {
            timeline.predictionAtSample[i] = result.polyline.constLast();
        }

        DisplayStep step;
        step.timeMs = sample.arrivalMs;
        step.lastReal = sample.position;
        step.end = valid ? result.polyline.constLast() : sample.position;
        step.predicted = valid;
        timeline.steps.append(step);

        lastReal = sample.position;

        if (i > 0) {
            intervals.append(sample.arrivalMs - ordered.at(i - 1).arrivalMs);
        }
        pendingExpiryMs = sample.arrivalMs + expiryDeadlineMs(intervals, settings);
    }

    if (pendingExpiryMs >= 0.0) {
        DisplayStep step;
        step.timeMs = pendingExpiryMs;
        step.lastReal = lastReal;
        step.end = lastReal;
        timeline.steps.append(step);
    }

    return timeline;
}

/// Direction of travel at the end of the stroke: from the real point 12 ms
/// before the last one to the last one.
QPointF stopDirection(const QVector<KisStrokePredictionReplaySample> &ordered)
{
    const KisStrokePredictionReplaySample &last = ordered.constLast();
    int start = 0;
    for (int i = 0; i < ordered.size(); ++i) {
        if (ordered.at(i).eventMs <= last.eventMs - StopDirectionWindowMs) {
            start = i;
        }
    }

    QPointF direction = last.position - ordered.at(start).position;
    const qreal length = std::hypot(direction.x(), direction.y());
    return length > 0.0 ? direction / length : QPointF(0.0, 0.0);
}

qreal projectOn(const QPointF &value, const QPointF &direction)
{
    return value.x() * direction.x() + value.y() * direction.y();
}

KisStrokePredictionReplayStat summarize(QVector<qreal> values)
{
    KisStrokePredictionReplayStat stat;

    if (values.isEmpty()) return stat;

    std::sort(values.begin(), values.end());
    const int size = values.size();

    stat.n = size;
    stat.p50 = size % 2 == 1
        ? values.at(size / 2)
        : (values.at(size / 2 - 1) + values.at(size / 2)) / 2.0;
    stat.p95 = values.at(std::min(size - 1, int(0.95 * size)));
    stat.max = values.constLast();
    stat.sum = 0.0;
    for (qreal value : values) {
        stat.sum += value;
    }

    return stat;
}

QJsonObject statJson(const KisStrokePredictionReplayStat &stat)
{
    QJsonObject object;
    object.insert(QStringLiteral("n"), stat.n);
    if (stat.n > 0) {
        object.insert(QStringLiteral("p50"), stat.p50);
        object.insert(QStringLiteral("p95"), stat.p95);
        object.insert(QStringLiteral("max"), stat.max);
        object.insert(QStringLiteral("sum"), stat.sum);
    }
    return object;
}

/// One frame after the last sample arrived: when the frame is drawn, the line
/// end projected on the stop direction, and whether it shows a prediction.
struct StopFrame {
    qreal timeMs = 0.0;
    qreal projection = 0.0;
    bool predicted = false;
};

/// Value of the line end after the last sample arrived, per frame. The frame
/// shows the state that the samples and the expiries reached pipelineMs
/// earlier.
QVector<StopFrame> stopFrames(const QVector<KisStrokePredictionReplaySample> &ordered,
                              const StrokeTimeline &timeline,
                              const QPointF &direction,
                              const KisStrokePredictionReplaySettings &settings)
{
    QVector<StopFrame> frames;

    const qreal firstArrivalMs = ordered.constFirst().arrivalMs;
    const qreal lastArrivalMs = ordered.constLast().arrivalMs;
    const QPointF lastPosition = ordered.constLast().position;

    int stepIndex = 0;
    const DisplayStep *current = nullptr;

    for (int frame = 0;; ++frame) {
        const qreal frameMs = firstArrivalMs + frame * settings.frameMs;
        if (frameMs > lastArrivalMs + StopWindowMs) break;

        const qreal shownMs = frameMs - settings.pipelineMs;
        while (stepIndex < timeline.steps.size()
               && timeline.steps.at(stepIndex).timeMs <= shownMs) {
            current = &timeline.steps.at(stepIndex);
            ++stepIndex;
        }

        if (shownMs < lastArrivalMs) continue;

        StopFrame stopFrame;
        stopFrame.timeMs = frameMs;
        stopFrame.projection = projectOn((current ? current->end : lastPosition) - lastPosition,
                                         direction);
        stopFrame.predicted = current && current->predicted;
        frames.append(stopFrame);
    }

    return frames;
}

/// Real position at @p targetMs interpolated between the two samples that
/// bracket the time. Returns false when the time is outside the sampled span.
bool actualPositionAt(const QVector<KisStrokePredictionReplaySample> &ordered,
                      qreal targetMs,
                      QPointF *actual)
{
    for (int j = 0; j + 1 < ordered.size(); ++j) {
        const qreal fromMs = ordered.at(j).eventMs;
        const qreal toMs = ordered.at(j + 1).eventMs;
        if (toMs > fromMs && fromMs <= targetMs && targetMs <= toMs) {
            const qreal fraction = (targetMs - fromMs) / (toMs - fromMs);
            *actual = ordered.at(j).position
                + fraction * (ordered.at(j + 1).position - ordered.at(j).position);
            return true;
        }
    }
    return false;
}

/// Projection and distance of the predicted point against the real position
/// one horizon later, for every sample whose prediction is valid and whose
/// horizon stays inside the sampled times.
void sampleDistances(const QVector<KisStrokePredictionReplaySample> &ordered,
                     const StrokeTimeline &timeline,
                     const QPointF &direction,
                     qreal horizonMs,
                     QVector<qreal> *ahead,
                     QVector<qreal> *error)
{
    for (int i = 0; i < ordered.size(); ++i) {
        if (!timeline.predictionValid.at(i)) continue;

        QPointF actual;
        if (!actualPositionAt(ordered, ordered.at(i).eventMs + horizonMs, &actual)) continue;

        const QPointF difference = timeline.predictionAtSample.at(i) - actual;

        ahead->append(projectOn(difference, direction));
        error->append(std::hypot(difference.x(), difference.y()));
    }
}

/// One sample of the curve metrics: its absolute curvature and the error of
/// the predicted tip in the outward normal and the tangent of the curve.
struct CurveErrorSample {
    qreal curvature = 0.0;
    qreal outwardPx = 0.0;
    qreal alongPx = 0.0;
};

/// Difference between the predicted tip and the actual position one horizon
/// later, split into the outward normal and the tangent of the curve at the
/// sample. The tangent and the curvature come from the two neighbouring real
/// samples. A collinear sample has no outward normal, so its outward error is
/// zero.
QVector<CurveErrorSample> curveErrorSamples(
    const QVector<KisStrokePredictionReplaySample> &ordered,
    const StrokeTimeline &timeline,
    qreal horizonMs)
{
    QVector<CurveErrorSample> result;

    for (int i = 1; i + 1 < ordered.size(); ++i) {
        if (!timeline.predictionValid.at(i)) continue;

        QPointF actual;
        if (!actualPositionAt(ordered, ordered.at(i).eventMs + horizonMs, &actual)) continue;

        const QPointF before = ordered.at(i - 1).position;
        const QPointF current = ordered.at(i).position;
        const QPointF after = ordered.at(i + 1).position;

        const QPointF chord = after - before;
        const qreal chordLength = std::hypot(chord.x(), chord.y());
        const QPointF first = current - before;
        const QPointF second = after - current;
        const qreal firstLength = std::hypot(first.x(), first.y());
        const qreal secondLength = std::hypot(second.x(), second.y());
        if (chordLength <= 0.0 || firstLength <= 0.0 || secondLength <= 0.0) continue;

        const qreal cross = first.x() * second.y() - first.y() * second.x();
        const qreal curvature =
            2.0 * std::abs(cross) / (firstLength * secondLength * chordLength);

        const QPointF tangent = chord / chordLength;
        const QPointF left(-tangent.y(), tangent.x());
        const QPointF outward = cross > 0.0 ? -left : left;

        const QPointF difference = timeline.predictionAtSample.at(i) - actual;
        CurveErrorSample sample;
        sample.curvature = curvature;
        sample.outwardPx = cross == 0.0 ? 0.0 : projectOn(difference, outward);
        sample.alongPx = projectOn(difference, tangent);
        result.append(sample);
    }

    return result;
}
} // namespace

bool loadKisStrokePredictionReplayInput(const QString &path,
                                        QVector<KisStrokePredictionReplayStroke> *strokes,
                                        QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        *error = QStringLiteral("cannot open %1").arg(path);
        return false;
    }

    QTextStream stream(&file);
    int lineNumber = 0;
    QString currentStroke;

    while (!stream.atEnd()) {
        const QString line = stream.readLine().trimmed();
        ++lineNumber;
        if (line.isEmpty()) continue;
        if (lineNumber == 1 && line.startsWith(QStringLiteral("stroke"))) continue;

        const QStringList fields = line.split(QLatin1Char(','));
        if (fields.size() < 6) {
            *error = QStringLiteral("%1:%2: expected 6 columns").arg(path).arg(lineNumber);
            return false;
        }

        bool arrivalOk = false;
        bool eventOk = false;
        bool xOk = false;
        bool yOk = false;
        bool pressureOk = false;

        const double arrivalNs = fields.at(1).toDouble(&arrivalOk);
        const double eventMs = fields.at(2).toDouble(&eventOk);
        const double x = fields.at(3).toDouble(&xOk);
        const double y = fields.at(4).toDouble(&yOk);
        const double pressure = fields.at(5).toDouble(&pressureOk);

        if (!arrivalOk || !eventOk || !xOk || !yOk || !pressureOk) {
            *error = QStringLiteral("%1:%2: a field is not a number").arg(path).arg(lineNumber);
            return false;
        }

        if (fields.at(0) != currentStroke) {
            currentStroke = fields.at(0);
            strokes->append(KisStrokePredictionReplayStroke());
        }
        if (strokes->isEmpty()) {
            *error = QStringLiteral("%1:%2: a row came before its stroke").arg(path).arg(lineNumber);
            return false;
        }

        KisStrokePredictionReplaySample sample;
        sample.arrivalMs = arrivalNs / 1e6;
        sample.eventMs = eventMs;
        sample.position = QPointF(x, y);
        sample.pressure = pressure;

        strokes->last().samples.append(sample);
    }

    return true;
}

KisStrokePredictionReplayReport runKisStrokePredictionReplay(
    const QVector<KisStrokePredictionReplayStroke> &strokes,
    const KisStrokePredictionReplaySettings &settings)
{
    QVector<qreal> stopOvershoot;
    QVector<qreal> stopRetract;
    QVector<qreal> stopVisible;
    QVector<qreal> stopExcessArea;
    QVector<qreal> ahead;
    QVector<qreal> error;
    QVector<qreal> midStrokeExpiry;
    QVector<qreal> curveOutward;
    QVector<qreal> curveAlong;
    QVector<qreal> curvePeakOutward;
    QVector<qreal> curvePeakAlong;
    QVector<KisStrokePredictionReplaySampleRecord> samples;
    int validPredictions = 0;
    int predictionSamples = 0;

    for (int strokeIndex = 0; strokeIndex < strokes.size(); ++strokeIndex) {
        const KisStrokePredictionReplayStroke &stroke = strokes.at(strokeIndex);
        if (stroke.samples.isEmpty()) continue;

        QVector<KisStrokePredictionReplaySample> ordered = stroke.samples;
        std::sort(ordered.begin(), ordered.end(),
                  [](const KisStrokePredictionReplaySample &a,
                     const KisStrokePredictionReplaySample &b) {
                      return a.arrivalMs < b.arrivalMs;
                  });

        const StrokeTimeline timeline = buildTimeline(ordered, settings);

        if (settings.dumpSamples || settings.dumpPredictions) {
            for (int i = 0; i < ordered.size(); ++i) {
                KisStrokePredictionReplaySampleRecord record;
                record.stroke = strokeIndex;
                record.index = i;
                record.eventMs = ordered.at(i).eventMs;
                record.arrivalMs = ordered.at(i).arrivalMs;
                record.position = ordered.at(i).position;
                record.valid = timeline.predictionValid.at(i);
                record.speed = timeline.speedAtSample.at(i);
                record.confidence = timeline.confidenceAtSample.at(i);
                if (record.valid) {
                    record.predictedPosition = timeline.predictionAtSample.at(i);
                }
                samples.append(record);
            }
        }

        const QPointF direction = stopDirection(ordered);
        const QVector<StopFrame> frames =
            stopFrames(ordered, timeline, direction, settings);
        const qreal lastArrivalMs = ordered.constLast().arrivalMs;

        qreal overshoot = 0.0;
        qreal retract = 0.0;
        if (!frames.isEmpty()) {
            int peak = 0;
            for (int i = 1; i < frames.size(); ++i) {
                if (frames.at(i).projection > frames.at(peak).projection) {
                    peak = i;
                }
            }
            overshoot = std::max(0.0, frames.at(peak).projection);
            for (int i = peak; i + 1 < frames.size(); ++i) {
                retract = std::max(retract,
                                   frames.at(i).projection - frames.at(i + 1).projection);
            }
        }

        qreal visibleMs = StopWindowMs;
        qreal excessAreaPxMs = 0.0;
        bool visibleFound = false;
        for (const StopFrame &frame : frames) {
            excessAreaPxMs += std::max(0.0, frame.projection) * settings.frameMs;
            if (!visibleFound && !frame.predicted) {
                visibleMs = frame.timeMs - lastArrivalMs;
                visibleFound = true;
            }
        }

        stopOvershoot.append(overshoot);
        stopRetract.append(retract);
        stopVisible.append(visibleMs);
        stopExcessArea.append(excessAreaPxMs);
        midStrokeExpiry.append(timeline.midStrokeExpiry);

        predictionSamples += timeline.predictionValid.size();
        for (bool valid : timeline.predictionValid) {
            if (valid) {
                ++validPredictions;
            }
        }

        sampleDistances(ordered, timeline, direction, settings.horizonMs, &ahead, &error);

        const QVector<CurveErrorSample> curveSamples =
            curveErrorSamples(ordered, timeline, settings.horizonMs);
        if (!curveSamples.isEmpty()) {
            QVector<qreal> curvatures;
            curvatures.reserve(curveSamples.size());
            for (const CurveErrorSample &sample : curveSamples) {
                curvatures.append(sample.curvature);
            }
            std::sort(curvatures.begin(), curvatures.end());
            const int count = int(curvatures.size());
            const qreal threshold = curvatures.at(std::min(count - 1, int(0.90 * count)));
            for (const CurveErrorSample &sample : curveSamples) {
                // The tolerance keeps the equal curvature of a constant turn
                // in one group despite the rounding of the sample positions.
                const bool peak = sample.curvature > 0.0
                    && sample.curvature >= threshold * (1.0 - 1e-9);
                if (peak) {
                    curvePeakOutward.append(sample.outwardPx);
                    curvePeakAlong.append(sample.alongPx);
                } else {
                    curveOutward.append(sample.outwardPx);
                    curveAlong.append(sample.alongPx);
                }
            }
        }
    }

    KisStrokePredictionReplayReport report;
    report.stopOvershootPx = summarize(stopOvershoot);
    report.stopRetractPx = summarize(stopRetract);
    report.stopVisibleMs = summarize(stopVisible);
    report.stopExcessAreaPxMs = summarize(stopExcessArea);
    report.aheadPx = summarize(ahead);
    report.predictionErrorPx = summarize(error);
    report.midStrokeExpiry = summarize(midStrokeExpiry);
    report.curveOutwardPx = summarize(curveOutward);
    report.curveAlongPx = summarize(curveAlong);
    report.curvePeakOutwardPx = summarize(curvePeakOutward);
    report.curvePeakAlongPx = summarize(curvePeakAlong);
    report.validPredictions = validPredictions;
    report.predictionSamples = predictionSamples;
    report.samples = samples;

    return report;
}

bool writeKisStrokePredictionReplayPredictions(
    const QString &path,
    const QVector<KisStrokePredictionReplaySampleRecord> &samples,
    QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        *error = QStringLiteral("cannot write %1").arg(path);
        return false;
    }

    QTextStream stream(&file);
    stream << QStringLiteral("stroke,index,event_ms,x,y,predicted_x,predicted_y\n");

    for (const KisStrokePredictionReplaySampleRecord &sample : samples) {
        if (!sample.valid) continue;
        stream << sample.stroke << QLatin1Char(',') << sample.index << QLatin1Char(',')
               << QString::number(sample.eventMs, 'g', 10) << QLatin1Char(',')
               << QString::number(sample.position.x(), 'g', 10) << QLatin1Char(',')
               << QString::number(sample.position.y(), 'g', 10) << QLatin1Char(',')
               << QString::number(sample.predictedPosition.x(), 'g', 10) << QLatin1Char(',')
               << QString::number(sample.predictedPosition.y(), 'g', 10) << QLatin1Char('\n');
    }

    if (stream.status() != QTextStream::Ok) {
        *error = QStringLiteral("cannot write %1").arg(path);
        return false;
    }

    return true;
}

bool writeKisStrokePredictionReplaySamples(
    const QString &path,
    const QVector<KisStrokePredictionReplaySampleRecord> &samples,
    QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        *error = QStringLiteral("cannot write %1").arg(path);
        return false;
    }

    QTextStream stream(&file);
    stream << QStringLiteral("stroke,index,event_ms,arrival_ms,x,y,valid,speed,confidence\n");

    for (const KisStrokePredictionReplaySampleRecord &sample : samples) {
        stream << sample.stroke << QLatin1Char(',') << sample.index << QLatin1Char(',')
               << QString::number(sample.eventMs, 'g', 10) << QLatin1Char(',')
               << QString::number(sample.arrivalMs, 'g', 10) << QLatin1Char(',')
               << QString::number(sample.position.x(), 'g', 10) << QLatin1Char(',')
               << QString::number(sample.position.y(), 'g', 10) << QLatin1Char(',')
               << (sample.valid ? 1 : 0) << QLatin1Char(',')
               << QString::number(sample.speed, 'g', 10) << QLatin1Char(',')
               << QString::number(sample.confidence, 'g', 10) << QLatin1Char('\n');
    }

    if (stream.status() != QTextStream::Ok) {
        *error = QStringLiteral("cannot write %1").arg(path);
        return false;
    }

    return true;
}

QJsonObject kisStrokePredictionReplayReportJson(
    const KisStrokePredictionReplayReport &report,
    const KisStrokePredictionReplaySettings &settings)
{
    QJsonObject arguments;
    arguments.insert(QStringLiteral("predictor"), settings.predictor);
    arguments.insert(QStringLiteral("horizon_ms"), settings.horizonMs);
    arguments.insert(QStringLiteral("anchor_ms"), settings.anchorMs);
    arguments.insert(QStringLiteral("diameter"), settings.diameter);
    arguments.insert(QStringLiteral("cap_diameters"), settings.capDiameters);
    arguments.insert(QStringLiteral("decel"), settings.decel ? QStringLiteral("on")
                                                            : QStringLiteral("off"));
    arguments.insert(QStringLiteral("expiry"), settings.gapExpiry ? QStringLiteral("gap")
                                                                 : QStringLiteral("fixed"));
    arguments.insert(QStringLiteral("gap_reset_ms"), settings.gapResetMs);
    arguments.insert(QStringLiteral("expiry_ms"), settings.expiryMs);
    arguments.insert(QStringLiteral("frame_ms"), settings.frameMs);
    arguments.insert(QStringLiteral("pipeline_ms"), settings.pipelineMs);
    arguments.insert(QStringLiteral("pixel_scale"), settings.pixelScale);

    QJsonObject root;
    root.insert(QStringLiteral("arguments"), arguments);
    root.insert(QStringLiteral("replay.stop_overshoot_px"), statJson(report.stopOvershootPx));
    root.insert(QStringLiteral("replay.stop_retract_px"), statJson(report.stopRetractPx));
    root.insert(QStringLiteral("replay.stop_visible_ms"), statJson(report.stopVisibleMs));
    root.insert(QStringLiteral("replay.stop_excess_area_px_ms"),
                statJson(report.stopExcessAreaPxMs));
    root.insert(QStringLiteral("replay.ahead_px"), statJson(report.aheadPx));
    root.insert(QStringLiteral("replay.pred_error_px"), statJson(report.predictionErrorPx));
    root.insert(QStringLiteral("replay.mid_stroke_expiry"), statJson(report.midStrokeExpiry));
    root.insert(QStringLiteral("replay.curve_outward_px"), statJson(report.curveOutwardPx));
    root.insert(QStringLiteral("replay.curve_along_px"), statJson(report.curveAlongPx));
    root.insert(QStringLiteral("replay.curve_peak_outward_px"),
                statJson(report.curvePeakOutwardPx));
    root.insert(QStringLiteral("replay.curve_peak_along_px"),
                statJson(report.curvePeakAlongPx));

    QJsonObject validPredictions;
    validPredictions.insert(QStringLiteral("valid"), report.validPredictions);
    validPredictions.insert(QStringLiteral("samples"), report.predictionSamples);
    root.insert(QStringLiteral("replay.valid_predictions"), validPredictions);

    return root;
}
