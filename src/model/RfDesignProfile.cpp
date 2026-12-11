#include "RfDesignProfile.h"

#include <QCoreApplication>
#include <QDate>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>

#include <cmath>

namespace {
bool Fail(QString* error, const QString& text)
{
    if (error) *error = text;
    return false;
}
bool Text(const QString& value, qsizetype maximum, bool multiline = false)
{
    if (value.size() > maximum) return false;
    for (const auto c : value)
        if ((c.unicode() < 32 && !(multiline && (c == '\n' || c == '\r' || c == '\t'))) || c.unicode() == 127) return false;
    return true;
}
bool Identifier(const QString& value)
{
    static const QRegularExpression id(QStringLiteral("\\A[a-z0-9][a-z0-9._-]{0,127}\\z"));
    return id.match(value).hasMatch();
}
QString UnsupportedObjectKind(const QString& code)
{
    if (Identifier(code))
        return QCoreApplication::translate("RfDesignProfile", "Unsupported RF object kind: %1.").arg(code);
    return QCoreApplication::translate("RfDesignProfile", "The RF object kind code is invalid.");
}
bool Date(const QString& value)
{
    return value.isEmpty() || (QDate::fromString(value, Qt::ISODate).isValid() &&
                               QDate::fromString(value, Qt::ISODate).toString(Qt::ISODate) == value);
}
bool ExactKeys(const QJsonObject& value, const QSet<QString>& expected)
{
    if (value.size() != expected.size()) return false;
    for (auto it = value.constBegin(); it != value.constEnd(); ++it)
        if (!expected.contains(it.key())) return false;
    return true;
}
bool Strings(const QJsonValue& value, QStringList& output)
{
    if (!value.isArray() || value.toArray().size() > 128) return false;
    QStringList candidate;
    for (const auto& item : value.toArray()) {
        if (!item.isString() || !Text(item.toString(), 1024)) return false;
        candidate.append(item.toString());
    }
    output = std::move(candidate);
    return true;
}
bool StringFields(const QJsonObject& value, const QStringList& keys)
{
    for (const auto& key : keys) if (!value.value(key).isString()) return false;
    return true;
}
}

bool RfNormativeReference::validate(QString* error) const
{
    if (error) error->clear();
    if (!Identifier(id) || designation.isEmpty() || !Text(designation, 512) || !Text(edition, 512) ||
        !Text(sourceUrl, 4096) || !Text(justification, 8192, true))
        return Fail(error, QStringLiteral("RF reference needs a stable ID, designation and bounded text."));
    if (amendments.size() > 128 || clauses.size() > 128)
        return Fail(error, QStringLiteral("RF reference amendment/clause count exceeds 128."));
    for (const auto& items : {amendments, clauses})
        for (const auto& item : items)
            if (!Text(item, 1024)) return Fail(error, QStringLiteral("RF amendment/clause text is oversized or malformed."));
    if (!sourceUrl.isEmpty()) {
        const QUrl url(sourceUrl, QUrl::StrictMode);
        if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty() ||
            (url.scheme() != QStringLiteral("https") && url.scheme() != QStringLiteral("http")))
            return Fail(error, QStringLiteral("RF source URL must be an explicit HTTP(S) reference without credentials."));
    }
    static const QRegularExpression sha(QStringLiteral("\\A[0-9a-fA-F]{64}\\z"));
    if (!sourceSha256.isEmpty() && !sha.match(sourceSha256).hasMatch())
        return Fail(error, QStringLiteral("RF source SHA-256 must contain 64 hexadecimal digits."));
    if (!QStringList{"needs_review", "applicable", "not_applicable"}.contains(applicability))
        return Fail(error, QStringLiteral("RF applicability must be needs_review, applicable or not_applicable; it is not a compliance result."));
    if (applicability == QStringLiteral("not_applicable") && justification.trimmed().isEmpty())
        return Fail(error, QStringLiteral("Excluding an RF reference requires a justification."));
    return true;
}

QJsonObject RfNormativeReference::toJson() const
{
    return {{"id", id}, {"designation", designation}, {"edition", edition},
            {"amendments", QJsonArray::fromStringList(amendments)}, {"clauses", QJsonArray::fromStringList(clauses)},
            {"source_url", sourceUrl}, {"source_sha256", sourceSha256}, {"applicability", applicability}, {"justification", justification}};
}

bool RfNormativeReference::fromJson(const QJsonValue& value, RfNormativeReference& output, QString* error)
{
    if (!value.isObject()) return Fail(error, QStringLiteral("RF reference must be an object."));
    const auto object = value.toObject();
    if (!ExactKeys(object, {"id", "designation", "edition", "amendments", "clauses", "source_url", "source_sha256", "applicability", "justification"}) ||
        !StringFields(object, {"id", "designation", "edition", "source_url", "source_sha256", "applicability", "justification"}))
        return Fail(error, QStringLiteral("RF reference has missing/unknown fields or invalid types."));
    RfNormativeReference candidate;
    candidate.id = object.value("id").toString(); candidate.designation = object.value("designation").toString();
    candidate.edition = object.value("edition").toString(); candidate.sourceUrl = object.value("source_url").toString();
    candidate.sourceSha256 = object.value("source_sha256").toString(); candidate.applicability = object.value("applicability").toString();
    candidate.justification = object.value("justification").toString();
    if (!Strings(object.value("amendments"), candidate.amendments) || !Strings(object.value("clauses"), candidate.clauses))
        return Fail(error, QStringLiteral("RF amendments and clauses must be bounded string arrays."));
    if (!candidate.validate(error)) return false;
    output = std::move(candidate);
    return true;
}

bool RfDesignCase::validate(QString* error) const
{
    if (error) error->clear();
    if (!Identifier(id) || !Text(name, 512) || !Text(description, 8192, true))
        return Fail(error, QStringLiteral("RF case needs a stable ID and bounded descriptive text."));
    if ((directionDegrees && (!std::isfinite(*directionDegrees) || *directionDegrees < 0 || *directionDegrees > 360)) ||
        (waterLevel && (!std::isfinite(*waterLevel) || std::abs(*waterLevel) > 1e7)))
        return Fail(error, QStringLiteral("RF case direction 0..360 and water level must be finite and bounded."));
    return true;
}

QJsonObject RfDesignCase::toJson() const
{
    return {{"id", id}, {"name", name}, {"description", description},
            {"direction_degrees", directionDegrees ? QJsonValue(*directionDegrees) : QJsonValue(QJsonValue::Null)},
            {"water_level", waterLevel ? QJsonValue(*waterLevel) : QJsonValue(QJsonValue::Null)}};
}

bool RfDesignCase::fromJson(const QJsonValue& value, RfDesignCase& output, QString* error)
{
    if (!value.isObject()) return Fail(error, QStringLiteral("RF case must be an object."));
    const auto object = value.toObject();
    if (!ExactKeys(object, {"id", "name", "description", "direction_degrees", "water_level"}) ||
        !StringFields(object, {"id", "name", "description"}) ||
        (!object.value("direction_degrees").isNull() && !object.value("direction_degrees").isDouble()) ||
        (!object.value("water_level").isNull() && !object.value("water_level").isDouble()))
        return Fail(error, QStringLiteral("RF case has missing/unknown fields or invalid types."));
    RfDesignCase candidate;
    candidate.id = object.value("id").toString(); candidate.name = object.value("name").toString();
    candidate.description = object.value("description").toString();
    if (!object.value("direction_degrees").isNull()) candidate.directionDegrees = object.value("direction_degrees").toDouble();
    if (!object.value("water_level").isNull()) candidate.waterLevel = object.value("water_level").toDouble();
    if (!candidate.validate(error)) return false;
    output = std::move(candidate);
    return true;
}

RfDesignProfile::RfDesignProfile()
{
    RfNormativeReference tsunami;
    tsunami.id = QStringLiteral("sp292"); tsunami.designation = QStringLiteral("СП 292.1325800.2017");
    tsunami.edition = QStringLiteral("2017; редакция 16.07.2021");
    tsunami.amendments = {QStringLiteral("Изменение №1; введено 17.01.2022")};
    tsunami.sourceUrl = QStringLiteral("https://protect.gost.ru/sp/details/7d4d73b7-8ea3-481e-b2e7-ef1111cc7ecb");
    RfNormativeReference loads;
    loads.id = QStringLiteral("sp20"); loads.designation = QStringLiteral("СП 20.13330.2016");
    loads.edition = QStringLiteral("2016");
    loads.sourceUrl = QStringLiteral("https://protect.gost.ru/sp/details/bac9e1fe-45f1-401b-8e32-949f4ee27821");
    RfNormativeReference reliability;
    reliability.id = QStringLiteral("gost27751"); reliability.designation = QStringLiteral("ГОСТ 27751-2014");
    reliability.edition = QStringLiteral("2014");
    reliability.amendments = {QStringLiteral("Изменение №1, ИУС 4-2023"), QStringLiteral("Поправка, ИУС 4-2026")};
    reliability.sourceUrl = QStringLiteral("https://protect.gost.ru/gost/details/e4eba4be-53ab-4df2-ac3e-2bf10c2bea35");
    references = {tsunami, loads, reliability};
}

bool RfDesignProfile::validate(QString* error) const
{
    if (error) error->clear();
    if (!Identifier(profileId) || profileVersion.isEmpty() || !Text(profileVersion, 64) || jurisdiction != QStringLiteral("RU"))
        return Fail(error, QStringLiteral("RF draft requires a stable profile ID/version, jurisdiction RU and a supported object kind."));
    if (!QStringList{"ordinary_coastal_building", "hydraulic_structure", "bridge", "special_structure", "evacuation_structure"}.contains(objectKind))
        return Fail(error, UnsupportedObjectKind(objectKind));
    if (!Text(projectStage, 256) || !Text(applicationBasis, 8192, true) ||
        !Text(classificationSystem, 1024) || !Text(objectClass, 256) || !Text(reviewedBy, 1024) || !Text(notes, 8192, true) ||
        !Date(projectDate) || !Date(reviewedOn) || !Date(catalogCheckedOn))
        return Fail(error, QStringLiteral("RF draft text or date is invalid; dates must be empty or YYYY-MM-DD."));
    if (references.size() > MaximumReferences || cases.size() > MaximumCases)
        return Fail(error, QStringLiteral("RF draft supports at most 64 references and 128 design cases."));
    QSet<QString> ids;
    for (const auto& reference : references) {
        if (!reference.validate(error)) return false;
        if (ids.contains(reference.id)) return Fail(error, QStringLiteral("RF reference IDs must be unique."));
        ids.insert(reference.id);
    }
    ids.clear();
    for (const auto& item : cases) {
        if (!item.validate(error)) return false;
        if (ids.contains(item.id)) return Fail(error, QStringLiteral("RF case IDs must be unique."));
        ids.insert(item.id);
    }
    return true;
}

QJsonObject RfDesignProfile::toJson() const
{
    QJsonArray norms, designCases;
    for (const auto& reference : references) norms.append(reference.toJson());
    for (const auto& item : cases) designCases.append(item.toJson());
    return {{"schema_version", 1}, {"status", "draft"}, {"profile_id", profileId}, {"profile_version", profileVersion},
            {"jurisdiction", jurisdiction}, {"object_kind", objectKind}, {"project_stage", projectStage}, {"project_date", projectDate},
            {"application_basis", applicationBasis}, {"classification_system", classificationSystem}, {"object_class", objectClass},
            {"reviewed_by", reviewedBy}, {"reviewed_on", reviewedOn}, {"catalog_checked_on", catalogCheckedOn},
            {"notes", notes}, {"references", norms}, {"cases", designCases}};
}

bool RfDesignProfile::fromJson(const QJsonValue& value, RfDesignProfile& output, QString* error)
{
    if (!value.isObject()) return Fail(error, QStringLiteral("RF draft must be an object."));
    const auto object = value.toObject();
    if (!ExactKeys(object, {"schema_version", "status", "profile_id", "profile_version", "jurisdiction", "object_kind", "project_stage",
            "project_date", "application_basis", "classification_system", "object_class", "reviewed_by", "reviewed_on", "catalog_checked_on",
            "notes", "references", "cases"}) || !object.value("schema_version").isDouble() || object.value("schema_version").toDouble() != 1 ||
        object.value("status") != QJsonValue(QStringLiteral("draft")) ||
        !StringFields(object, {"profile_id", "profile_version", "jurisdiction", "object_kind", "project_stage", "project_date",
            "application_basis", "classification_system", "object_class", "reviewed_by", "reviewed_on", "catalog_checked_on", "notes"}) ||
        !object.value("references").isArray() || object.value("references").toArray().size() > MaximumReferences ||
        !object.value("cases").isArray() || object.value("cases").toArray().size() > MaximumCases)
        return Fail(error, QStringLiteral("RF profile requires the complete version-1 draft schema; compliance statuses are not accepted."));
    RfDesignProfile candidate;
    candidate.profileId = object.value("profile_id").toString(); candidate.profileVersion = object.value("profile_version").toString();
    candidate.jurisdiction = object.value("jurisdiction").toString(); candidate.objectKind = object.value("object_kind").toString();
    candidate.projectStage = object.value("project_stage").toString(); candidate.projectDate = object.value("project_date").toString();
    candidate.applicationBasis = object.value("application_basis").toString(); candidate.classificationSystem = object.value("classification_system").toString();
    candidate.objectClass = object.value("object_class").toString(); candidate.reviewedBy = object.value("reviewed_by").toString();
    candidate.reviewedOn = object.value("reviewed_on").toString(); candidate.catalogCheckedOn = object.value("catalog_checked_on").toString();
    candidate.notes = object.value("notes").toString(); candidate.references.clear(); candidate.cases.clear();
    for (const auto& entry : object.value("references").toArray()) {
        RfNormativeReference reference;
        if (!RfNormativeReference::fromJson(entry, reference, error)) return false;
        candidate.references.append(std::move(reference));
    }
    for (const auto& entry : object.value("cases").toArray()) {
        RfDesignCase item;
        if (!RfDesignCase::fromJson(entry, item, error)) return false;
        candidate.cases.append(std::move(item));
    }
    if (!candidate.validate(error)) return false;
    output = std::move(candidate);
    return true;
}
