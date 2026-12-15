#pragma once

#include <QJsonObject>
#include <QJsonArray>
#include <QJsonValue>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QVector>
#include <cmath>

namespace WorkspaceScenarioJson {
inline constexpr int MaximumDepth = 64;
inline constexpr int MaximumConfigurationDepth = 60; // Reserve enclosing draft/workspace levels.
inline constexpr qsizetype MaximumNodes = 262144;
inline constexpr qsizetype MaximumCharacters = 16 * 1024 * 1024;
inline bool Fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}
// Call BEFORE any JSON writer/recursive validator. QJsonObject APIs can create
// deeper trees than Qt's parser will later accept. This iterative walk also
// bounds pending stack growth before appending a container's children.
inline bool Shape(const QJsonValue& value, int maximumDepth, QString* error = nullptr,
                  qsizetype maximumCharacters = MaximumCharacters)
{
    if (maximumDepth < 0 || maximumDepth > MaximumDepth + 2 || maximumCharacters < 0)
        return Fail(error, QStringLiteral("JSON shape admission has invalid bounds."));
    struct Pending { QJsonValue value; int depth; };
    QVector<Pending> pending{{value, 0}};
    qsizetype visited = 0, characters = 0;
    const auto text = [&](const QString& string) {
        if (string.size() > maximumCharacters - characters) return false;
        characters += string.size();
        return true;
    };
    while (!pending.isEmpty()) {
        auto item = pending.takeLast();
        if (item.depth > maximumDepth || ++visited > MaximumNodes || item.value.isUndefined())
            return Fail(error, QStringLiteral("JSON shape exceeds its depth/node bound or contains undefined values."));
        if (item.value.isString()) {
            if (!text(item.value.toString())) return Fail(error, QStringLiteral("JSON text exceeds its aggregate character bound."));
        } else if (item.value.isDouble()) {
            if (!std::isfinite(item.value.toDouble())) return Fail(error, QStringLiteral("JSON contains a non-finite number."));
        } else if (item.value.isArray()) {
            const auto array = item.value.toArray();
            if (array.size() > MaximumNodes - visited - pending.size())
                return Fail(error, QStringLiteral("JSON container exceeds its aggregate node bound."));
            for (const auto& child : array) pending.append({child, item.depth + 1});
        } else if (item.value.isObject()) {
            const auto object = item.value.toObject();
            if (object.size() > MaximumNodes - visited - pending.size())
                return Fail(error, QStringLiteral("JSON container exceeds its aggregate node bound."));
            for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
                if (!text(it.key())) return Fail(error, QStringLiteral("JSON keys exceed its aggregate character bound."));
                pending.append({it.value(), item.depth + 1});
            }
        }
    }
    return true;
}
inline bool Keys(const QJsonObject& value, const QSet<QString>& expected)
{
    if (value.size() != expected.size()) return false;
    for (auto it = value.constBegin(); it != value.constEnd(); ++it)
        if (!expected.contains(it.key())) return false;
    return true;
}
inline bool Text(const QString& value, qsizetype maximum, bool empty = true)
{
    if (value.size() > maximum || (!empty && value.isEmpty())) return false;
    for (qsizetype index = 0; index < value.size(); ++index) {
        const auto code = value[index].unicode();
        if (code < 32 || code == 127) return false;
        if (QChar::isHighSurrogate(code)) {
            if (++index == value.size() || !value[index].isLowSurrogate()) return false;
        } else if (QChar::isLowSurrogate(code)) return false;
    }
    return true;
}
inline bool Identifier(const QString& value)
{
    static const QRegularExpression expression(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._-]{0,127}\\z"));
    return expression.match(value).hasMatch();
}
inline bool Digest(const QString& value)
{
    static const QRegularExpression expression(QStringLiteral("\\A[0-9a-f]{64}\\z"));
    return expression.match(value).hasMatch();
}
inline bool Decimal(const QJsonValue& value, quint64& result)
{
    if (!value.isString()) return false;
    bool ok = false;
    const QString text = value.toString();
    const quint64 parsed = text.toULongLong(&ok);
    if (!ok || QString::number(parsed) != text) return false;
    result = parsed;
    return true;
}
inline bool PositiveInt(const QJsonValue& value, int& result)
{
    if (!value.isDouble()) return false;
    const double number = value.toDouble();
    if (!std::isfinite(number) || number < 1 || number > 2147483647.0 || std::floor(number) != number)
        return false;
    result = static_cast<int>(number);
    return true;
}
}
