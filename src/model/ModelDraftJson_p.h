#pragma once

#include "WorkspaceScenarioJson_p.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <cmath>

// Private bounded compact-size helper; no filesystem/model publication.
namespace ModelDraftJson {
inline bool Fail(QString* error, const QString& text)
{ if (error) *error = text; return false; }

inline bool CountCompact(const QJsonValue& value, qsizetype maximum, qsizetype& size, QString* error,
    qsizetype* aggregateNodes = nullptr)
{
    struct Pending { QJsonValue value; };
    QVector<Pending> pending{{value}};
    qsizetype used = 0, nodes = aggregateNodes ? *aggregateNodes : 0;
    const auto take = [&](qsizetype amount) {
        if (amount < 0 || amount > maximum - used) return false;
        used += amount; return true;
    };
    const auto scalar = [&](const QJsonValue& item) {
        if (item.isString()) {
            const auto text = item.toString();
            // Bound the writer temporary independently of the source leaf.
            // Qt applies the SAME escaping to each chunk; preserve valid
            // surrogate pairs at boundaries and count outer quotes just once.
            if (maximum - used < 2 || text.size() > maximum - used - 2 || !take(2)) return false;
            for (qsizetype offset = 0; offset < text.size();) {
                qsizetype units = qMin<qsizetype>(4096, text.size() - offset);
                if (offset + units < text.size() && text[offset + units - 1].isHighSurrogate() &&
                    text[offset + units].isLowSurrogate()) --units;
                const auto encoded = QJsonDocument(QJsonArray{text.mid(offset, units)}).toJson(QJsonDocument::Compact);
                if (encoded.size() < 4 || !take(encoded.size() - 4)) return false;
                offset += units;
            }
            return true;
        }
        const auto encoded = QJsonDocument(QJsonArray{item}).toJson(QJsonDocument::Compact);
        return encoded.size() >= 2 && take(encoded.size() - 2);
    };
    while (!pending.isEmpty()) {
        const auto item = pending.takeLast().value;
        if (++nodes > WorkspaceScenarioJson::MaximumNodes || item.isUndefined())
            return Fail(error, QStringLiteral("Model JSON exceeds its node bound or contains undefined values."));
        if (item.isObject()) {
            const auto object = item.toObject();
            if (object.size() > WorkspaceScenarioJson::MaximumNodes - nodes - pending.size() ||
                !take(2 + (object.isEmpty() ? 0 : object.size() - 1)))
                return Fail(error, QStringLiteral("Model JSON exceeds its combined4MiB bound before whole-tree writing."));
            for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
                if (!scalar(it.key()) || !take(1))
                    return Fail(error, QStringLiteral("Model JSON key exceeds its combined byte budget."));
                pending.append({it.value()});
            }
        } else if (item.isArray()) {
            const auto array = item.toArray();
            if (array.size() > WorkspaceScenarioJson::MaximumNodes - nodes - pending.size() ||
                !take(2 + (array.isEmpty() ? 0 : array.size() - 1)))
                return Fail(error, QStringLiteral("Model JSON array exceeds its aggregate budget."));
            for (const auto& child : array) pending.append({child});
        } else if ((item.isDouble() && !std::isfinite(item.toDouble())) || !scalar(item)) {
            return Fail(error, QStringLiteral("Model JSON scalar exceeds its combined byte budget or is nonfinite."));
        }
    }
    size = used; if (aggregateNodes) *aggregateNodes = nodes; return true;
}

}
