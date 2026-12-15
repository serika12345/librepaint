/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_STROKE_PREDICTION_REPLAY_H
#define KIS_STROKE_PREDICTION_REPLAY_H

#include <QPointF>
#include <QString>
#include <QVector>

class QJsonObject;

/**
 * Input settings of the prediction replay. The names follow the command line
 * arguments of KisStrokePredictionReplay.
 */
struct KisStrokePredictionReplaySettings {
    QString predictor = QStringLiteral("linear"); // the predictor under test
    qreal horizonMs = 16.7;
    qreal anchorMs = 24.0;
    qreal diameter = 10.0;
    qreal capDiameters = 3.0;        // 0 = no cap
    bool decel = true;               // false = deceleration factor off
    bool gapExpiry = false;          // false = fixed expiry, true = gap expiry
    qreal gapResetMs = 20.0;         // --gap-reset-ms, reported as an argument
    qreal expiryMs = 20.0;           // deadline of the fixed expiry
    qreal frameMs = 16.667;
    qreal pipelineMs = 0.0;
    qreal pixelScale = 2.0;          // pixel ratio passed to the AOSP model predictor
    bool dumpSamples = false;        // --dump-samples: record every predicted sample
    bool dumpPredictions = false;    // --dump-predictions: record the predicted tip
};

/**
 * One pointer event of a stroke. arrivalMs is when the tool saw the event,
 * eventMs is the event time the tool recorded for it.
 */
struct KisStrokePredictionReplaySample {
    qreal arrivalMs = 0.0;
    qreal eventMs = 0.0;
    QPointF position;
    qreal pressure = 1.0;
};

struct KisStrokePredictionReplayStroke {
    QVector<KisStrokePredictionReplaySample> samples;
};

/// Distribution of one metric over the strokes or samples of a replay.
struct KisStrokePredictionReplayStat {
    int n = 0;
    qreal p50 = 0.0;
    qreal p95 = 0.0;
    qreal max = 0.0;
    qreal sum = 0.0;
};

/// One sample of the replay on which the predictor was asked for a prediction.
/// speed and confidence are the values that predict() returned, before the cap
/// shortened the move.
struct KisStrokePredictionReplaySampleRecord {
    int stroke = 0;                  // position of the stroke in the input
    int index = 0;                   // position of the sample in its stroke
    qreal eventMs = 0.0;
    qreal arrivalMs = 0.0;
    QPointF position;
    bool valid = false;
    qreal speed = 0.0;
    qreal confidence = 0.0;
    /// The predicted tip of a valid prediction.
    QPointF predictedPosition;
};

struct KisStrokePredictionReplayReport {
    KisStrokePredictionReplayStat stopOvershootPx;
    KisStrokePredictionReplayStat stopRetractPx;
    /// From the arrival of the last sample to the frame that shows no
    /// prediction, capped at the 200 ms window after the last sample.
    KisStrokePredictionReplayStat stopVisibleMs;
    /// Sum over the frames after the last sample of the positive part of the
    /// stop projection times the frame interval.
    KisStrokePredictionReplayStat stopExcessAreaPxMs;
    KisStrokePredictionReplayStat aheadPx;
    KisStrokePredictionReplayStat predictionErrorPx;
    KisStrokePredictionReplayStat midStrokeExpiry;
    /// Difference between the predicted tip and the actual position one
    /// horizon later, split into the outward normal of the curve at the
    /// sample and its tangent. Outward is positive away from the centre of
    /// curvature and along is positive in the travel direction. The peak
    /// metrics cover the samples whose absolute curvature is in the top 10%
    /// of their stroke; the curve metrics cover the rest.
    KisStrokePredictionReplayStat curveOutwardPx;
    KisStrokePredictionReplayStat curveAlongPx;
    KisStrokePredictionReplayStat curvePeakOutwardPx;
    KisStrokePredictionReplayStat curvePeakAlongPx;
    /// Valid predictions and samples of every stroke, summed over the replay.
    int validPredictions = 0;
    int predictionSamples = 0;
    /// One record per predicted sample, filled only when the settings ask for
    /// the sample dump.
    QVector<KisStrokePredictionReplaySampleRecord> samples;
};

/**
 * Read the rows "stroke,arrival_ns,event_ms,x,y,pressure" written by
 * scripts/perf/pen-latency/prediction_replay_input.py. The header row is
 * skipped. Returns false and fills @p error when a row is malformed.
 */
bool loadKisStrokePredictionReplayInput(const QString &path,
                                        QVector<KisStrokePredictionReplayStroke> *strokes,
                                        QString *error);

/**
 * Run the predictor on every stroke with the expiry timer and the frame clock
 * of the tool and measure the line end after the stroke stops. The report
 * also counts the samples that produced a valid prediction.
 */
KisStrokePredictionReplayReport runKisStrokePredictionReplay(
    const QVector<KisStrokePredictionReplayStroke> &strokes,
    const KisStrokePredictionReplaySettings &settings);

/// JSON object of the report: one member per metric name and the arguments.
QJsonObject kisStrokePredictionReplayReportJson(
    const KisStrokePredictionReplayReport &report,
    const KisStrokePredictionReplaySettings &settings);

/**
 * Write the sample dump as CSV with the header row
 * "stroke,index,event_ms,arrival_ms,x,y,valid,speed,confidence", one row per
 * record. Returns false and fills @p error when the file cannot be written.
 */
bool writeKisStrokePredictionReplaySamples(
    const QString &path,
    const QVector<KisStrokePredictionReplaySampleRecord> &samples,
    QString *error);

/**
 * Write the valid predictions as CSV with the header row
 * "stroke,index,event_ms,x,y,predicted_x,predicted_y", one row per valid
 * prediction. Returns false and fills @p error when the file cannot be
 * written.
 */
bool writeKisStrokePredictionReplayPredictions(
    const QString &path,
    const QVector<KisStrokePredictionReplaySampleRecord> &samples,
    QString *error);

#endif // KIS_STROKE_PREDICTION_REPLAY_H
