/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisTfliteMiniModel.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QFile>
#include <QString>
#include <QStringList>
#include <QTest>
#include <QTextStream>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

namespace
{
constexpr int kLength = KisTfliteMiniModel::Length;
constexpr int kColumnCount = 2 + 5 * kLength + 4 * kLength;

QString modelPath()
{
    return QString::fromLatin1(AOSP_MODEL_PATH);
}

QString referencePath()
{
    return QString::fromLatin1(AOSP_MODEL_REFERENCE_CSV);
}

struct ReferenceCase {
    QString name;
    QString kind;
    KisTfliteMiniModel::Input input;
    KisTfliteMiniModel::Output output;
};

std::vector<ReferenceCase> readReferenceCases()
{
    std::vector<ReferenceCase> cases;
    QFile file(referencePath());
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) return cases;

    QTextStream stream(&file);
    const QString header = stream.readLine();
    if (header.isEmpty()) return cases;

    while (!stream.atEnd()) {
        const QString line = stream.readLine();
        if (line.trimmed().isEmpty()) continue;
        const QStringList columns = line.split(QLatin1Char(','));
        if (columns.size() != kColumnCount) continue;

        ReferenceCase item;
        item.name = columns.at(0);
        item.kind = columns.at(1);
        int index = 2;
        const auto readArray = [&columns, &index](std::array<float, kLength> &values) {
            for (int i = 0; i < kLength; ++i) {
                values[i] = columns.at(index++).toFloat();
            }
        };
        readArray(item.input.r);
        readArray(item.input.phi);
        readArray(item.input.pressure);
        readArray(item.input.tilt);
        readArray(item.input.orientation);
        readArray(item.output.r);
        readArray(item.output.phi);
        readArray(item.output.pressure);
        readArray(item.output.z);
        cases.push_back(item);
    }
    return cases;
}

QByteArray readFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return QByteArray();
    return file.readAll();
}

quint32 readU32At(const QByteArray &data, int pos)
{
    return quint32(quint8(data.at(pos)))
        | (quint32(quint8(data.at(pos + 1))) << 8)
        | (quint32(quint8(data.at(pos + 2))) << 16)
        | (quint32(quint8(data.at(pos + 3))) << 24);
}

quint16 readU16At(const QByteArray &data, int pos)
{
    return quint16(quint8(data.at(pos)))
        | (quint16(quint8(data.at(pos + 1))) << 8);
}

qint32 readI32At(const QByteArray &data, int pos)
{
    const quint32 raw = readU32At(data, pos);
    qint32 value = 0;
    std::memcpy(&value, &raw, sizeof(value));
    return value;
}

void writeU8At(QByteArray &data, int pos, quint8 value)
{
    data[pos] = char(value);
}

void writeI32At(QByteArray &data, int pos, qint32 value)
{
    quint32 raw = 0;
    std::memcpy(&raw, &value, sizeof(raw));
    for (int i = 0; i < 4; ++i) {
        data[pos + i] = char((raw >> (8 * i)) & 0xff);
    }
}

int fieldPosOf(const QByteArray &data, int table, int index)
{
    const int vtable = table - readI32At(data, table);
    if (vtable < 0 || vtable + 4 > data.size()) return -1;
    const int vtableSize = readU16At(data, vtable);
    const int slot = 4 + 2 * index;
    if (slot + 2 > vtableSize || vtable + slot + 2 > data.size()) return -1;
    const int offset = readU16At(data, vtable + slot);
    if (offset == 0) return -1;
    const int position = table + offset;
    return position < data.size() ? position : -1;
}

template<typename Visitor>
void forEachTableInField(const QByteArray &data, int fieldPosition, Visitor visitor)
{
    if (fieldPosition < 0) return;
    const int vectorPosition = fieldPosition + int(readU32At(data, fieldPosition));
    if (vectorPosition + 4 > data.size()) return;
    const quint32 count = readU32At(data, vectorPosition);
    const int start = vectorPosition + 4;
    for (quint32 k = 0; k < count; ++k) {
        const int element = start + 4 * int(k);
        if (element + 4 > data.size()) return;
        const int table = element + int(readU32At(data, element));
        if (table >= 0 && table < data.size()) visitor(int(k), table);
    }
}

bool patchOperatorCode(QByteArray &data, qint32 from, qint32 to)
{
    bool patched = false;
    const int root = int(readU32At(data, 0));
    const int codesField = fieldPosOf(data, root, 1);
    forEachTableInField(data, codesField, [&](int, int table) {
        const int newCodeField = fieldPosOf(data, table, 3);
        if (newCodeField >= 0) {
            if (readI32At(data, newCodeField) == from) {
                writeI32At(data, newCodeField, to);
                patched = true;
            }
            return;
        }
        const int oldCodeField = fieldPosOf(data, table, 0);
        if (oldCodeField >= 0 && qint32(qint8(data.at(oldCodeField))) == from) {
            writeU8At(data, oldCodeField, quint8(to));
            patched = true;
        }
    });
    return patched;
}

QString arrayText(const std::array<float, kLength> &values)
{
    QStringList parts;
    for (float value : values) {
        parts.append(QString::number(double(value), 'g', 9));
    }
    return parts.join(QLatin1Char(' '));
}

QString errorForRejected(const QByteArray &data)
{
    KisTfliteMiniModel model;
    QString error;
    const bool loaded = model.load(data, &error);
    if (loaded) return QStringLiteral("<accepted>");
    return error;
}
} // namespace

class KisTfliteMiniModelContractTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void matchesReference();
    void rejectsInvalidModels();
    void straightLineIsFinite();
    void measuresRunTime();
};

void KisTfliteMiniModelContractTest::matchesReference()
{
    const std::vector<ReferenceCase> cases = readReferenceCases();
    QVERIFY2(!cases.empty(), qPrintable(QStringLiteral("no reference cases in %1").arg(referencePath())));
    QVERIFY2(cases.size() >= 40, qPrintable(QStringLiteral("only %1 reference cases").arg(cases.size())));

    bool hasLine = false;
    bool hasCircle = false;
    bool hasSine = false;
    for (const ReferenceCase &item : cases) {
        hasLine = hasLine || item.kind == QStringLiteral("line");
        hasCircle = hasCircle || item.kind == QStringLiteral("circle");
        hasSine = hasSine || item.kind == QStringLiteral("sine");
    }
    QVERIFY(hasLine);
    QVERIFY(hasCircle);
    QVERIFY(hasSine);

    KisTfliteMiniModel model;
    QString error;
    QVERIFY2(model.loadFile(modelPath(), &error), qPrintable(error));

    double maximumAbsolute = 0.0;
    double maximumRelative = 0.0;
    double maximumRelativeWithLargeAbsolute = 0.0;
    double maximumAbsoluteWithLargeRelative = 0.0;
    const QStringList outputNames = {
        QStringLiteral("r"),
        QStringLiteral("phi"),
        QStringLiteral("pressure"),
        QStringLiteral("z")
    };

    for (const ReferenceCase &item : cases) {
        KisTfliteMiniModel::Output actual;
        model.run(item.input, actual);

        const std::array<const std::array<float, kLength> *, 4> actualArrays = {
            &actual.r, &actual.phi, &actual.pressure, &actual.z
        };
        const std::array<const std::array<float, kLength> *, 4> expectedArrays = {
            &item.output.r, &item.output.phi, &item.output.pressure, &item.output.z
        };
        for (int arrayIndex = 0; arrayIndex < 4; ++arrayIndex) {
            for (int i = 0; i < kLength; ++i) {
                const double got = double((*actualArrays[size_t(arrayIndex)])[size_t(i)]);
                const double expected = double((*expectedArrays[size_t(arrayIndex)])[size_t(i)]);
                const double difference = std::abs(got - expected);
                const double relative = std::abs(expected) > 1e-4
                    ? difference / std::abs(expected)
                    : 0.0;
                maximumAbsolute = std::max(maximumAbsolute, difference);
                maximumRelative = std::max(maximumRelative, relative);
                if (difference > 1e-5) {
                    maximumRelativeWithLargeAbsolute =
                        std::max(maximumRelativeWithLargeAbsolute, relative);
                }
                if (relative > 1e-4) {
                    maximumAbsoluteWithLargeRelative =
                        std::max(maximumAbsoluteWithLargeRelative, difference);
                }
                const bool accepted = difference <= 1e-5
                    || difference <= 1e-4 * std::abs(expected);
                QVERIFY2(accepted,
                         qPrintable(QStringLiteral("%1 %2[%3]: actual %4 expected %5 difference %6 relative %7")
                                        .arg(item.name, outputNames.at(arrayIndex))
                                        .arg(i)
                                        .arg(got, 0, 'g', 12)
                                        .arg(expected, 0, 'g', 12)
                                        .arg(difference, 0, 'g', 6)
                                        .arg(relative, 0, 'g', 6)));
            }
        }

        if (item.kind == QStringLiteral("line") || item.kind == QStringLiteral("circle")) {
            qInfo().noquote()
                << QStringLiteral("AOSP model reference case=%1 output_r=%2 output_phi=%3")
                       .arg(item.name, arrayText(actual.r), arrayText(actual.phi));
        }
    }

    qInfo().noquote()
        << QStringLiteral("AOSP model reference: cases=%1 max_relative_error=%2 max_absolute_error=%3 "
                          "max_relative_with_abs_over_1e-5=%4 max_absolute_with_rel_over_1e-4=%5")
               .arg(cases.size())
               .arg(maximumRelative, 0, 'g', 6)
               .arg(maximumAbsolute, 0, 'g', 6)
               .arg(maximumRelativeWithLargeAbsolute, 0, 'g', 6)
               .arg(maximumAbsoluteWithLargeRelative, 0, 'g', 6);
}

void KisTfliteMiniModelContractTest::rejectsInvalidModels()
{
    const QByteArray data = readFile(modelPath());
    QVERIFY2(!data.isEmpty(), qPrintable(QStringLiteral("cannot read %1").arg(modelPath())));

    {
        KisTfliteMiniModel model;
        QString error;
        QVERIFY2(model.load(data, &error), qPrintable(error));
        QVERIFY(model.isLoaded());
        QCOMPARE(model.operationCount(), 88);
        QCOMPARE(model.inputLength(), 5);
        QCOMPARE(model.outputLength(), 5);
        QCOMPARE(model.sha256(),
                 QStringLiteral("66dd372bbbc7717cf64067c1257117d35d6a2c727506ea39cb1cb51b83d03bd7"));
    }

    {
        QByteArray changedType = data;
        QVERIFY(patchOperatorCode(changedType, 150, 28));
        const QString reason = errorForRejected(changedType);
        QVERIFY2(reason != QStringLiteral("<accepted>"),
                 "a model with a changed operator type was accepted");
        QVERIFY(!reason.isEmpty());
    }

    {
        const QString reason = errorForRejected(data.left(64));
        QVERIFY2(reason != QStringLiteral("<accepted>"), "a truncated model was accepted");
        QVERIFY(!reason.isEmpty());
    }

    {
        const QString reason = errorForRejected(data.left(data.size() - 100));
        QVERIFY2(reason != QStringLiteral("<accepted>"), "a cut model was accepted");
        QVERIFY(!reason.isEmpty());
    }

    {
        QByteArray wrongIdentifier = data;
        wrongIdentifier[4] = 'X';
        const QString reason = errorForRejected(wrongIdentifier);
        QVERIFY2(reason != QStringLiteral("<accepted>"), "a model without TFL3 was accepted");
    }
}

void KisTfliteMiniModelContractTest::straightLineIsFinite()
{
    KisTfliteMiniModel model;
    QString error;
    QVERIFY2(model.loadFile(modelPath(), &error), qPrintable(error));

    // A straight line at a constant velocity of 4 px per sample: r is 4, phi
    // is 0 and the direction is the x axis, so orientation is pi/2.
    KisTfliteMiniModel::Input input;
    for (int i = 0; i < kLength; ++i) {
        input.r[size_t(i)] = 4.0f;
        input.phi[size_t(i)] = 0.0f;
        input.pressure[size_t(i)] = 0.5f;
        input.tilt[size_t(i)] = 0.0f;
        input.orientation[size_t(i)] = 1.5707963267948966f;
    }

    KisTfliteMiniModel::Output output;
    model.run(input, output);
    const std::array<const std::array<float, kLength> *, 4> arrays = {
        &output.r, &output.phi, &output.pressure, &output.z
    };
    for (const std::array<float, kLength> *values : arrays) {
        for (float value : *values) {
            QVERIFY2(std::isfinite(value),
                     qPrintable(QStringLiteral("non-finite output %1").arg(double(value))));
        }
    }
    qInfo().noquote()
        << QStringLiteral("AOSP model line constant velocity: output_r=%1 output_phi=%2")
               .arg(arrayText(output.r), arrayText(output.phi));
}

void KisTfliteMiniModelContractTest::measuresRunTime()
{
    KisTfliteMiniModel model;
    QString error;
    QVERIFY2(model.loadFile(modelPath(), &error), qPrintable(error));

    KisTfliteMiniModel::Input input;
    for (int i = 0; i < kLength; ++i) {
        input.r[size_t(i)] = 4.0f;
        input.phi[size_t(i)] = 0.0f;
        input.pressure[size_t(i)] = 0.5f;
        input.tilt[size_t(i)] = 0.0f;
        input.orientation[size_t(i)] = 1.5707963267948966f;
    }

    KisTfliteMiniModel::Output output;
    float checksum = 0.0f;
    for (int i = 0; i < 100; ++i) {
        model.run(input, output);
        checksum += output.r[0];
    }

    constexpr int Runs = 10000;
    std::vector<qint64> nanoseconds;
    nanoseconds.reserve(Runs);
    QElapsedTimer timer;
    for (int i = 0; i < Runs; ++i) {
        timer.start();
        model.run(input, output);
        nanoseconds.push_back(timer.nsecsElapsed());
        checksum += output.r[0];
    }
    std::sort(nanoseconds.begin(), nanoseconds.end());

    const double medianNs = 0.5 * double(nanoseconds[Runs / 2 - 1] + nanoseconds[Runs / 2]);
    const int p95Index = std::min(Runs - 1, int(std::ceil(0.95 * Runs)) - 1);
    const double p95Ns = double(nanoseconds[size_t(p95Index)]);
    const double maxNs = double(nanoseconds.back());

    QVERIFY(std::isfinite(checksum));
    qInfo().noquote()
        << QStringLiteral("AOSP model timing: runs=%1 median_us=%2 p95_us=%3 max_us=%4")
               .arg(Runs)
               .arg(medianNs / 1000.0, 0, 'f', 2)
               .arg(p95Ns / 1000.0, 0, 'f', 2)
               .arg(maxNs / 1000.0, 0, 'f', 2);
}

QTEST_GUILESS_MAIN(KisTfliteMiniModelContractTest)

#include "KisTfliteMiniModelContractTest.moc"
