/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "KisStrokeRecordFormat.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>

namespace
{

const char *const kFormatName = "librepaint-stroke-record";

const char *const kColumns[] = {
    "event_ms", "mono_ns", "kind", "x", "y", "pressure", "x_tilt",
    "y_tilt", "rotation", "tangential", "buttons", "pointer_type",
    "device_type",
};
const int kColumnCount = int(sizeof(kColumns) / sizeof(kColumns[0]));

const char *kindName(KisStrokeRecordKind kind)
{
    switch (kind) {
    case KisStrokeRecordKind::TabletPress: return "tablet_press";
    case KisStrokeRecordKind::TabletMove: return "tablet_move";
    case KisStrokeRecordKind::TabletRelease: return "tablet_release";
    case KisStrokeRecordKind::TabletEnterProximity: return "tablet_enter";
    case KisStrokeRecordKind::TabletLeaveProximity: return "tablet_leave";
    case KisStrokeRecordKind::MousePress: return "mouse_press";
    case KisStrokeRecordKind::MouseMove: return "mouse_move";
    case KisStrokeRecordKind::MouseRelease: return "mouse_release";
    }
    return "";
}

bool kindFromName(const QString &name, KisStrokeRecordKind *kind)
{
    for (int i = 0; i <= int(KisStrokeRecordKind::MouseRelease); ++i) {
        const KisStrokeRecordKind candidate = KisStrokeRecordKind(i);
        if (name == QLatin1String(kindName(candidate))) {
            *kind = candidate;
            return true;
        }
    }
    return false;
}

QString jsonString(const QString &value)
{
    QString out;
    out.reserve(value.size() + 2);
    out += QLatin1Char('"');
    for (const QChar ch : value) {
        switch (ch.unicode()) {
        case '"': out += QLatin1String("\\\""); break;
        case '\\': out += QLatin1String("\\\\"); break;
        case '\n': out += QLatin1String("\\n"); break;
        case '\r': out += QLatin1String("\\r"); break;
        case '\t': out += QLatin1String("\\t"); break;
        default:
            if (ch.unicode() < 0x20) {
                out += QStringLiteral("\\u%1").arg(int(ch.unicode()), 4, 16, QLatin1Char('0'));
            } else {
                out += ch;
            }
            break;
        }
    }
    out += QLatin1Char('"');
    return out;
}

QString number(double value)
{
    return QString::number(value, 'g', 8);
}

bool fail(QString *error, const QString &reason)
{
    if (error) *error = reason;
    return false;
}

} // namespace

QByteArray toJson(const KisStrokeRecordInfo &info,
                  const QVector<KisStrokeRecordSample> &samples)
{
    QByteArray out;
    out += "{\n";
    out += QByteArray("\"format\": \"") + kFormatName + "\",\n";
    out += "\"version\": 1,\n";
    out += "\"recorded_at\": " + jsonString(info.recordedAt).toUtf8() + ",\n";
    out += "\"source\": {\"os\": " + jsonString(info.os).toUtf8()
        + ", \"commit\": " + jsonString(info.commit).toUtf8()
        + ", \"view_width\": " + number(info.viewWidth).toUtf8()
        + ", \"view_height\": " + number(info.viewHeight).toUtf8()
        + ", \"device_pixel_ratio\": " + number(info.devicePixelRatio).toUtf8()
        + ", \"zoom\": " + number(info.zoom).toUtf8()
        + ", \"brush_size\": " + number(info.brushSize).toUtf8()
        + "},\n";
    out += "\"columns\": [";
    for (int i = 0; i < kColumnCount; ++i) {
        if (i) out += ", ";
        out += QByteArray("\"") + kColumns[i] + "\"";
    }
    out += "],\n";
    out += "\"rows\": [\n";
    for (int i = 0; i < samples.size(); ++i) {
        const KisStrokeRecordSample &sample = samples.at(i);
        out += "[";
        out += QByteArray::number(qlonglong(sample.eventMs));
        out += ", " + QByteArray::number(qlonglong(sample.monotonicNs));
        out += QByteArray(", \"") + kindName(sample.kind) + "\"";
        out += ", " + number(sample.x).toUtf8();
        out += ", " + number(sample.y).toUtf8();
        out += ", " + number(sample.pressure).toUtf8();
        out += ", " + number(sample.xTilt).toUtf8();
        out += ", " + number(sample.yTilt).toUtf8();
        out += ", " + number(sample.rotation).toUtf8();
        out += ", " + number(sample.tangentialPressure).toUtf8();
        out += ", " + QByteArray::number(sample.buttons);
        out += ", " + QByteArray::number(sample.pointerType);
        out += ", " + QByteArray::number(sample.deviceType);
        out += "]";
        if (i + 1 < samples.size()) out += ",";
        out += "\n";
    }
    out += "]\n";
    out += "}\n";
    return out;
}

bool fromJson(const QByteArray &json,
              KisStrokeRecordInfo *info,
              QVector<KisStrokeRecordSample> *samples,
              QString *error)
{
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        return fail(error, QStringLiteral("json parse error: %1").arg(parseError.errorString()));
    }
    if (!document.isObject()) {
        return fail(error, QStringLiteral("the root is not an object"));
    }

    const QJsonObject root = document.object();
    if (root.value(QStringLiteral("format")).toString() != QLatin1String(kFormatName)) {
        return fail(error, QStringLiteral("format is not librepaint-stroke-record"));
    }
    if (root.value(QStringLiteral("version")).toInt(-1) != 1) {
        return fail(error, QStringLiteral("version is not 1"));
    }

    const QJsonArray columns = root.value(QStringLiteral("columns")).toArray();
    if (columns.size() != kColumnCount) {
        return fail(error, QStringLiteral("columns do not match"));
    }
    for (int i = 0; i < kColumnCount; ++i) {
        if (columns.at(i).toString() != QLatin1String(kColumns[i])) {
            return fail(error, QStringLiteral("columns do not match"));
        }
    }

    const QJsonValue rowsValue = root.value(QStringLiteral("rows"));
    if (!rowsValue.isArray()) {
        return fail(error, QStringLiteral("rows is not an array"));
    }
    const QJsonArray rows = rowsValue.toArray();

    KisStrokeRecordInfo parsedInfo;
    parsedInfo.recordedAt = root.value(QStringLiteral("recorded_at")).toString();
    const QJsonObject source = root.value(QStringLiteral("source")).toObject();
    parsedInfo.os = source.value(QStringLiteral("os")).toString();
    parsedInfo.commit = source.value(QStringLiteral("commit")).toString();
    parsedInfo.viewWidth = source.value(QStringLiteral("view_width")).toDouble();
    parsedInfo.viewHeight = source.value(QStringLiteral("view_height")).toDouble();
    parsedInfo.devicePixelRatio = source.value(QStringLiteral("device_pixel_ratio")).toDouble();
    parsedInfo.zoom = source.value(QStringLiteral("zoom")).toDouble();
    parsedInfo.brushSize = source.value(QStringLiteral("brush_size")).toDouble();

    QVector<KisStrokeRecordSample> parsedSamples;
    parsedSamples.reserve(rows.size());
    for (int r = 0; r < rows.size(); ++r) {
        const QJsonArray row = rows.at(r).toArray();
        if (row.size() != kColumnCount) {
            return fail(error, QStringLiteral("row %1 has %2 columns").arg(r).arg(row.size()));
        }

        KisStrokeRecordSample sample;
        sample.eventMs = qint64(row.at(0).toDouble());
        sample.monotonicNs = qint64(row.at(1).toDouble());
        if (!kindFromName(row.at(2).toString(), &sample.kind)) {
            return fail(error, QStringLiteral("row %1 has an unknown kind").arg(r));
        }
        sample.x = row.at(3).toDouble();
        sample.y = row.at(4).toDouble();
        sample.pressure = row.at(5).toDouble();
        sample.xTilt = row.at(6).toDouble();
        sample.yTilt = row.at(7).toDouble();
        sample.rotation = row.at(8).toDouble();
        sample.tangentialPressure = row.at(9).toDouble();
        sample.buttons = row.at(10).toInt();
        sample.pointerType = row.at(11).toInt();
        sample.deviceType = row.at(12).toInt();
        parsedSamples.append(sample);
    }

    if (info) *info = parsedInfo;
    if (samples) *samples = parsedSamples;
    return true;
}
