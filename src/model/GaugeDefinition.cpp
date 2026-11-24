#include "GaugeDefinition.h"

#include <QFile>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStringDecoder>

#include <cmath>

namespace {
bool Fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}
}

QString GaugeDefinitions::validate(const QList<GaugeDefinition>& points)
{
    if (points.size() > MaximumCount)
        return QStringLiteral("At most %1 observation points are supported.").arg(MaximumCount);
    static const QRegularExpression stableId(QStringLiteral("^[a-z0-9._-]+$"));
    QSet<QString> ids;
    for (const GaugeDefinition& point : points) {
        if (point.id.size() > 256 || !stableId.match(point.id).hasMatch())
            return QStringLiteral("Gauge IDs must contain 1–256 lowercase letters, digits, '.', '_' or '-'.");
        if (ids.contains(point.id))
            return QStringLiteral("Duplicate gauge ID: %1").arg(point.id);
        if (!std::isfinite(point.x) || !std::isfinite(point.y))
            return QStringLiteral("Gauge %1 coordinates must be finite.").arg(point.id);
        ids.insert(point.id);
    }
    return {};
}

QJsonArray GaugeDefinitions::toJson(const QList<GaugeDefinition>& points)
{
    QJsonArray values;
    for (const GaugeDefinition& point : points)
        values.append(QJsonObject{{QStringLiteral("id"), point.id},
                                  {QStringLiteral("x"), point.x},
                                  {QStringLiteral("y"), point.y}});
    return values;
}

bool GaugeDefinitions::fromJson(const QJsonValue& value,
                                QList<GaugeDefinition>& points, QString* error)
{
    if (!value.isArray() || value.toArray().size() > MaximumCount)
        return Fail(error, QStringLiteral("Gauges must be an array of at most 1024 points."));
    QList<GaugeDefinition> candidate;
    for (const QJsonValue& item : value.toArray()) {
        const QJsonObject object = item.toObject();
        if (!item.isObject() || object.size() != 3 ||
            !object.value(QStringLiteral("id")).isString() ||
            !object.value(QStringLiteral("x")).isDouble() ||
            !object.value(QStringLiteral("y")).isDouble())
            return Fail(error, QStringLiteral("Each gauge must contain exactly id, x and y."));
        candidate.append({object.value(QStringLiteral("id")).toString(),
                          object.value(QStringLiteral("x")).toDouble(),
                          object.value(QStringLiteral("y")).toDouble()});
    }
    const QString problem = validate(candidate);
    if (!problem.isEmpty()) return Fail(error, problem);
    points = std::move(candidate);
    if (error) error->clear();
    return true;
}

bool GaugeDefinitions::importCsv(const QString& path,
                                 QList<GaugeDefinition>& points, QString* error)
{
    constexpr qint64 maximumBytes = 1024 * 1024;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return Fail(error, file.errorString());
    const QByteArray bytes = file.read(maximumBytes + 1);
    if (bytes.size() > maximumBytes || file.error() != QFile::NoError)
        return Fail(error, QStringLiteral("Gauge CSV is oversized or could not be read."));
    QStringDecoder decoder(QStringDecoder::Utf8);
    QString document = decoder.decode(bytes);
    if (decoder.hasError()) return Fail(error, QStringLiteral("Gauge CSV must be UTF-8."));
    if (document.startsWith(QChar::ByteOrderMark)) document.remove(0, 1);
    document.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    QStringList lines = document.split(QLatin1Char('\n'), Qt::KeepEmptyParts);
    if (!lines.isEmpty() && lines.last().isEmpty()) lines.removeLast();
    if (lines.isEmpty() || lines.takeFirst() != QStringLiteral("id,x,y"))
        return Fail(error, QStringLiteral("Gauge CSV header must be id,x,y."));
    QList<GaugeDefinition> candidate;
    for (const QString& line : lines) {
        const auto fields = line.split(QLatin1Char(','), Qt::KeepEmptyParts);
        if (fields.size() != 3 || candidate.size() >= MaximumCount)
            return Fail(error, QStringLiteral("Gauge CSV row width or point count is invalid."));
        bool xOk = false, yOk = false;
        const double x = fields.at(1).toDouble(&xOk);
        const double y = fields.at(2).toDouble(&yOk);
        if (!xOk || !yOk)
            return Fail(error, QStringLiteral("Gauge CSV contains an invalid coordinate."));
        candidate.append({fields.at(0), x, y});
    }
    const QString problem = validate(candidate);
    if (!problem.isEmpty()) return Fail(error, problem);
    points = std::move(candidate);
    if (error) error->clear();
    return true;
}

bool GaugeDefinitions::exportCsv(const QString& path,
                                 const QList<GaugeDefinition>& points, QString* error)
{
    const QString problem = validate(points);
    if (!problem.isEmpty()) return Fail(error, problem);
    QByteArray bytes("id,x,y\n");
    for (const GaugeDefinition& point : points) {
        bytes += point.id.toUtf8() + ',' + QByteArray::number(point.x, 'g', 17) + ',' +
            QByteArray::number(point.y, 'g', 17) + '\n';
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        return Fail(error, file.errorString());
    if (error) error->clear();
    return true;
}
