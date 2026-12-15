/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef KIS_TFLITE_MINI_MODEL_H
#define KIS_TFLITE_MINI_MODEL_H

#include <QByteArray>
#include <QString>

#include <array>
#include <memory>

#include <kritatools_export.h>

/**
 * Minimal executor of the AOSP motion prediction TensorFlow Lite model.
 *
 * The executor reads the FlatBuffer itself and supports only the three
 * operations the model uses: CONCATENATION on the last axis, FULLY_CONNECTED
 * without a fused activation or quantization, and the exact GELU computed with
 * erf. load() rejects any other model with a short reason.
 *
 * The workspace is allocated once in load(). run() does not allocate and
 * rewrites the activation tensors, so one instance must not run on two threads
 * at the same time.
 */
class KRITATOOLS_EXPORT KisTfliteMiniModel
{
public:
    static constexpr int Length = 5;

    struct Input {
        std::array<float, Length> r{};
        std::array<float, Length> phi{};
        std::array<float, Length> pressure{};
        std::array<float, Length> tilt{};
        std::array<float, Length> orientation{};
    };

    struct Output {
        std::array<float, Length> r{};
        std::array<float, Length> phi{};
        std::array<float, Length> pressure{};
        std::array<float, Length> z{};
    };

    KisTfliteMiniModel();
    ~KisTfliteMiniModel();

    KisTfliteMiniModel(const KisTfliteMiniModel &) = delete;
    KisTfliteMiniModel &operator=(const KisTfliteMiniModel &) = delete;

    /// Reads and validates a model from memory. Returns false and sets error
    /// when the model is not supported.
    bool load(const QByteArray &data, QString *error = nullptr);

    /// Reads and validates a model file.
    bool loadFile(const QString &filePath, QString *error = nullptr);

    /// Runs the graph for one five-sample history.
    void run(const Input &input, Output &output) const;

    bool isLoaded() const;
    int operationCount() const;
    int inputLength() const;
    int outputLength() const;
    /// Lowercase hexadecimal SHA-256 of the loaded model bytes.
    QString sha256() const;

private:
    struct Private;
    std::unique_ptr<Private> m_d;
};

#endif // KIS_TFLITE_MINI_MODEL_H
