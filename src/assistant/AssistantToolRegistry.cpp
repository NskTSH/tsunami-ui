#include "assistant/AssistantToolRegistry.h"

#include <QJsonArray>

#include <cmath>
#include <utility>

namespace assistant {
namespace {

bool fail(QString* error, const QString& message)
{
    if (error)
        *error = message;
    return false;
}

QString argument(const QString& path)
{
    return path.isEmpty() ? QStringLiteral("arguments") : QStringLiteral("argument '%1'").arg(path);
}

QString memberPath(const QString& parent, const QString& name)
{
    return parent.isEmpty() ? name : parent + QLatin1Char('.') + name;
}

QString typeError(const QJsonValue& value, const QString& type)
{
    using namespace Qt::StringLiterals;
    if (type == "string"_L1)
        return value.isString() ? QString{} : u"a string"_s;
    if (type == "number"_L1)
        return value.isDouble() ? QString{} : u"a number"_s;
    if (type == "integer"_L1) {
        const double number = value.toDouble();
        return value.isDouble() && std::trunc(number) == number ? QString{} : u"an integer"_s;
    }
    if (type == "boolean"_L1)
        return value.isBool() ? QString{} : u"a boolean"_s;
    if (type == "array"_L1)
        return value.isArray() ? QString{} : u"an array"_s;
    if (type == "object"_L1)
        return value.isObject() ? QString{} : u"an object"_s;
    return {};
}

bool validateValue(const QJsonObject& schema, const QJsonValue& value, const QString& path,
                   int depth, QString* error)
{
    using namespace Qt::StringLiterals;
    if (depth > 64)
        return fail(error, u"%1 is nested too deeply"_s.arg(argument(path)));

    const QString type = schema.value("type"_L1).toString();
    const QString expected = typeError(value, type);
    if (!expected.isEmpty())
        return fail(error, u"%1 must be %2"_s.arg(argument(path), expected));
    if (!type.isEmpty() && type != "string"_L1 && type != "number"_L1 && type != "integer"_L1
        && type != "boolean"_L1 && type != "array"_L1 && type != "object"_L1) {
        return fail(error, u"%1 has an unsupported schema type '%2'"_s.arg(argument(path), type));
    }

    const QJsonValue allowed = schema.value("enum"_L1);
    if (allowed.isArray() && !allowed.toArray().contains(value))
        return fail(error, u"%1 must be one of the allowed values"_s.arg(argument(path)));

    if (value.isDouble()) {
        const QJsonValue minimum = schema.value("minimum"_L1);
        const QJsonValue maximum = schema.value("maximum"_L1);
        if (minimum.isDouble() && value.toDouble() < minimum.toDouble())
            return fail(error, u"%1 must be at least %2"_s.arg(argument(path), QString::number(minimum.toDouble(), 'g', 16)));
        if (maximum.isDouble() && value.toDouble() > maximum.toDouble())
            return fail(error, u"%1 must be at most %2"_s.arg(argument(path), QString::number(maximum.toDouble(), 'g', 16)));
    }

    if (value.isString()) {
        const qint64 limit = schema.value("maxLength"_L1).toInteger(-1);
        const QString string = value.toString();
        // A surrogate pair is a single Unicode code point.
        if (limit >= 0 && string.size() > limit && string.toUcs4().size() > limit)
            return fail(error, u"%1 must contain at most %2 characters"_s.arg(argument(path)).arg(limit));
    }

    if (value.isArray()) {
        const QJsonArray array = value.toArray();
        const qint64 limit = schema.value("maxItems"_L1).toInteger(-1);
        if (limit >= 0 && array.size() > limit)
            return fail(error, u"%1 must contain at most %2 items"_s.arg(argument(path)).arg(limit));
        const auto items = schema.value("items"_L1);
        if (items.isObject()) {
            const auto itemSchema = items.toObject();
            for (qsizetype i = 0; i < array.size(); ++i) {
                if (!validateValue(itemSchema, array.at(i), u"%1[%2]"_s.arg(path).arg(i), depth + 1, error))
                    return false;
            }
        }
    }

    if (value.isObject()) {
        const auto object = value.toObject();
        const auto properties = schema.value("properties"_L1).toObject();
        const auto required = schema.value("required"_L1).toArray();
        for (const auto& entry : required) {
            const QString name = entry.toString();
            if (!object.contains(name))
                return fail(error, u"%1 is required"_s.arg(argument(memberPath(path, name))));
        }
        for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
            const QString name = it.key();
            const QString child = memberPath(path, name);
            const auto property = properties.value(name);
            if (property.isUndefined())
                return fail(error, u"unknown %1"_s.arg(argument(child)));
            if (!property.isObject())
                return fail(error, u"%1 has an invalid schema"_s.arg(argument(child)));
            if (!validateValue(property.toObject(), it.value(), child, depth + 1, error))
                return false;
        }
    }
    return true;
}

} // namespace

bool AssistantToolRegistry::add(AssistantTool tool, QString* error)
{
    if (error)
        error->clear();
    const QString name = tool.spec.name;
    if (name.trimmed().isEmpty())
        return fail(error, QStringLiteral("tool name is required"));
    if (tools_.contains(name))
        return fail(error, QStringLiteral("tool '%1' is already registered").arg(name));
    if (!tool.execute)
        return fail(error, QStringLiteral("tool '%1' has no executor").arg(name));
    if (tool.spec.effect == ToolEffect::Change && !tool.preview)
        return fail(error, QStringLiteral("change tool '%1' has no preview").arg(name));

    tools_.insert(name, std::move(tool));
    order_.append(name);
    return true;
}

const AssistantTool* AssistantToolRegistry::find(const QString& name) const
{
    const auto it = tools_.constFind(name);
    return it == tools_.cend() ? nullptr : &it.value();
}

QVector<ToolSpec> AssistantToolRegistry::specs() const
{
    QVector<ToolSpec> result;
    result.reserve(order_.size());
    for (const auto& name : order_)
        result.append(tools_.constFind(name).value().spec);
    return result;
}

bool AssistantToolRegistry::validate(const QJsonObject& schema, const QJsonObject& arguments, QString* error)
{
    if (error)
        error->clear();
    return validateValue(schema, arguments, {}, 0, error);
}

} // namespace assistant
