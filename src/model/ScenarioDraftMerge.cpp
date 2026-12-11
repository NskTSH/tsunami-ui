#include "ScenarioDraftMerge.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <utility>

namespace {
bool fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

bool shape(const QJsonValue& value, int depth, qsizetype& nodes,
           qsizetype& characters)
{
    if (depth > ScenarioDraftMerge::MaximumDepth ||
        ++nodes > ScenarioDraftMerge::MaximumNodes) return false;
    const auto addText = [&characters](const QString& text) {
        if (text.size() > ScenarioDraftMerge::MaximumDocumentBytes - characters) return false;
        characters += text.size();
        return true;
    };
    if (value.isString()) return addText(value.toString());
    if (value.isDouble()) return std::isfinite(value.toDouble());
    if (value.isArray()) {
        for (const auto& item : value.toArray())
            if (!shape(item, depth + 1, nodes, characters)) return false;
    } else if (value.isObject()) {
        const auto object = value.toObject();
        for (auto it = object.constBegin(); it != object.constEnd(); ++it)
            if (!addText(it.key()) || !shape(it.value(), depth + 1, nodes, characters)) return false;
    }
    return !value.isUndefined();
}

bool bounded(const QJsonObject& object)
{
    qsizetype nodes = 0, characters = 0;
    return shape(object, 0, nodes, characters) &&
        QJsonDocument(object).toJson(QJsonDocument::Compact).size() <= ScenarioDraftMerge::MaximumDocumentBytes;
}

QString pointerToken(QString token)
{
    token.replace(QLatin1Char('~'), QStringLiteral("~0"));
    token.replace(QLatin1Char('/'), QStringLiteral("~1"));
    return token;
}

QJsonValue member(const QJsonObject& object, const QString& key)
{
    const auto found = object.constFind(key);
    return found == object.constEnd() ? QJsonValue(QJsonValue::Undefined) : found.value();
}

struct Delta
{
    QStringList keys;
    QJsonValue proposed;
};

struct Changes
{
    QMap<QString, Delta> fields;
    QSet<QString> conflicts;
    qsizetype pathCharacters = 0;
    ScenarioDraftMerge::Scope scope = ScenarioDraftMerge::Scope::Document;
};

bool samePlanOrder(const QJsonArray& base, const QJsonArray& proposed, const QJsonArray& current)
{
    if (base.size() != proposed.size() || base.size() != current.size()) return false;
    const auto objectId = [](const QJsonValue& plan) {
        return plan.toObject().value(QStringLiteral("object_id")).toString();
    };
    QSet<QString> seen;
    for (qsizetype i = 0; i < base.size(); ++i) {
        const auto id = objectId(base.at(i));
        if (id.isEmpty() || seen.contains(id) || id != objectId(proposed.at(i)) || id != objectId(current.at(i)))
            return false;
        seen.insert(id);
    }
    return true;
}

// Every pending delta is compared with the SAME accepted document. One view's
// pending value can never become another view's synthetic accepted baseline.
bool collect(const QJsonValue& base, const QJsonValue& proposed,
             const QJsonValue& current, const QStringList& keys,
             const QString& path, Changes& changes)
{
    if (base == proposed) return true;
    if (changes.scope == ScenarioDraftMerge::Scope::ModelDraft && path == QStringLiteral("/engineering/plans") &&
        base.isArray() && proposed.isArray() && current.isArray()) {
        const auto before = base.toArray();
        const auto edited = proposed.toArray();
        const auto accepted = current.toArray();
        // A membership or order change still conflicts with edits under the array.
        if (samePlanOrder(before, edited, accepted)) {
            for (qsizetype i = 0; i < before.size(); ++i) {
                const auto index = QString::number(i);
                auto nested = keys;
                nested.append(index);
                if (!collect(before.at(i), edited.at(i), accepted.at(i), nested,
                             path + QLatin1Char('/') + index, changes)) return false;
            }
            return true;
        }
    }
    if (!base.isObject() || !proposed.isObject() || !current.isObject()) {
        if (current != base && current != proposed) changes.conflicts.insert(path);
        const auto found = changes.fields.constFind(path);
        if (found != changes.fields.constEnd()) {
            if (found->proposed != proposed) changes.conflicts.insert(path);
            return true;
        }
        if (changes.fields.size() >= ScenarioDraftMerge::MaximumChangedFields ||
            path.size() > ScenarioDraftMerge::MaximumChangePathCharacters - changes.pathCharacters)
            return false;
        changes.pathCharacters += path.size();
        changes.fields.insert(path, {keys, proposed});
        return true;
    }
    const auto before = base.toObject();
    const auto edited = proposed.toObject();
    const auto accepted = current.toObject();
    QSet<QString> objectKeys;
    for (auto it = before.constBegin(); it != before.constEnd(); ++it) objectKeys.insert(it.key());
    for (auto it = edited.constBegin(); it != edited.constEnd(); ++it) objectKeys.insert(it.key());
    for (auto it = accepted.constBegin(); it != accepted.constEnd(); ++it) objectKeys.insert(it.key());
    auto ordered = objectKeys.values();
    std::sort(ordered.begin(), ordered.end());
    for (const auto& key : ordered) {
        auto nested = keys;
        nested.append(key);
        if (!collect(member(before, key), member(edited, key), member(accepted, key),
                     nested, path + QLatin1Char('/') + pointerToken(key), changes)) return false;
    }
    return true;
}

bool hasAncestor(const QString& path, const auto& paths)
{
    for (qsizetype slash = path.indexOf(QLatin1Char('/'), 1); slash >= 0;
         slash = path.indexOf(QLatin1Char('/'), slash + 1))
        if (paths.contains(path.left(slash))) return true;
    return false;
}

struct Patch
{
    std::optional<QJsonValue> replacement;
    std::map<QString, Patch> children;
};

QJsonValue apply(const QJsonValue& current, const Patch& patch)
{
    if (patch.replacement) return *patch.replacement;
    if (current.isArray()) {
        auto array = current.toArray();
        for (const auto& [key, child] : patch.children) {
            const auto index = static_cast<qsizetype>(key.toLongLong());
            array.replace(index, apply(array.at(index), child));
        }
        return array;
    }
    auto object = current.toObject();
    for (const auto& [key, child] : patch.children) {
        const auto value = apply(member(object, key), child);
        if (value.isUndefined()) object.remove(key);
        else object.insert(key, value);
    }
    return object;
}
} // namespace

bool ScenarioDraftMerge::merge(const QJsonObject& current,
                               const QVector<ScenarioDraftEdit>& edits,
                               QJsonObject& output, QStringList* conflicts,
                               QString* error, Scope scope)
{
    if (error) error->clear();
    if (conflicts) conflicts->clear();
    if (edits.size() > MaximumEditors || !bounded(current))
        return fail(error, QStringLiteral("Scenario merge exceeds its document, nesting or editor limit."));
    // Admit every pending view before calculating any candidate.
    for (const auto& edit : edits)
        if (!bounded(edit.base) || !bounded(edit.proposed))
            return fail(error, QStringLiteral("A pending scenario exceeds its document or nesting limit."));
    Changes changes;
    changes.scope = scope;
    for (const auto& edit : edits) {
        if (!collect(edit.base, edit.proposed, current, {}, QString(), changes))
            return fail(error, QStringLiteral("Pending scenario changes exceed their field or path limit."));
    }
    // An atomic parent edit and a child edit cannot silently absorb each other.
    for (auto it = changes.fields.constBegin(); it != changes.fields.constEnd(); ++it) {
        const auto& path = it.key();
        for (qsizetype slash = path.indexOf(QLatin1Char('/'), 1); slash >= 0;
             slash = path.indexOf(QLatin1Char('/'), slash + 1))
            if (changes.fields.contains(path.left(slash))) changes.conflicts.insert(path.left(slash));
    }
    if (!changes.conflicts.isEmpty()) {
        QStringList paths;
        for (const auto& path : changes.conflicts)
            if (!hasAncestor(path, changes.conflicts)) paths.append(path);
        std::sort(paths.begin(), paths.end());
        if (conflicts) *conflicts = paths;
        return fail(error, QStringLiteral("Pending scenario fields conflict: %1").arg(paths.join(QStringLiteral(", "))));
    }

    // Disjoint proposed values are all present in the final document, so this
    // aggregate bound cannot reject an otherwise size-valid merged document.
    // Encoded value payload during assembly is bounded by current16MiB plus
    // proposed16MiB; no editors*16MiB intermediate candidate is constructed.
    qsizetype proposedBytes = 0;
    Patch patch;
    for (const auto& delta : changes.fields) {
        if (!delta.proposed.isUndefined()) {
            const auto bytes = QJsonDocument(QJsonArray{delta.proposed}).toJson(QJsonDocument::Compact).size() - 2;
            if (bytes > MaximumDocumentBytes - proposedBytes)
                return fail(error, QStringLiteral("Combined scenario exceeds its document limit."));
            proposedBytes += bytes;
        }
        auto* node = &patch;
        for (const auto& key : delta.keys) node = &node->children[key];
        node->replacement = delta.proposed;
    }
    auto candidate = apply(current, patch).toObject();
    if (!bounded(candidate))
        return fail(error, QStringLiteral("Combined scenario exceeds its document or nesting limit."));
    output = std::move(candidate);
    return true;
}
