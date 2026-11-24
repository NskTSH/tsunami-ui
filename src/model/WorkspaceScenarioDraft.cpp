#include "WorkspaceScenarioDraft.h"
#include "WorkspaceScenarioJson_p.h"
#include "ScenarioDocument.h"

#include <QCryptographicHash>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <algorithm>
#include <utility>

using namespace WorkspaceScenarioJson;

namespace {
QString CanonicalRole(const QString& role)
{
    if (role == QStringLiteral("bathymetry")) return QStringLiteral("topobathymetry");
    if (role == QStringLiteral("topobathymetry") || role == QStringLiteral("roughness") || role == QStringLiteral("structures")) return role;
    return {};
}
bool References(const QVector<WorkspaceScenarioRasterInput>& inputs, QString* error)
{
    if (inputs.size() > WorkspaceScenarioDraft::MaximumRasterBindings)
        return Fail(error, QStringLiteral("A scenario supports one terrain, one roughness and one structures binding."));
    QSet<QString> roles;
    for (const auto& input : inputs) {
        if (CanonicalRole(input.role) != input.role || input.role.isEmpty() || !Identifier(input.layerId) || roles.contains(input.role))
            return Fail(error, QStringLiteral("Scenario raster references require unique canonical roles and valid layer IDs."));
        roles.insert(input.role);
    }
    return true;
}
const WorkspaceScenarioAsset* Asset(const QVector<WorkspaceScenarioAsset>& assets, const QString& id)
{
    for (const auto& asset : assets) if (asset.layerId == id) return &asset;
    return nullptr;
}
const WorkspaceScenarioRasterInput* Reference(const QVector<WorkspaceScenarioRasterInput>& inputs, const QString& role)
{
    for (const auto& input : inputs) if (input.role == role) return &input;
    return nullptr;
}
bool Assets(const QVector<WorkspaceScenarioAsset>& assets, QString* error)
{
    if (assets.size() > WorkspaceScenarioDraft::MaximumInputRecords)
        return Fail(error, QStringLiteral("Source projection exceeds the4096-layer bound."));
    QSet<QString> ids;
    for (const auto& asset : assets) {
        if (!Identifier(asset.layerId) || ids.contains(asset.layerId) || !Text(asset.sourcePath, 4096, false))
            return Fail(error, QStringLiteral("Source projection has invalid/duplicate layer IDs or a missing bounded locator."));
        if (!asset.binding.validate(error)) return false;
        ids.insert(asset.layerId);
    }
    return true;
}
enum class Projection { ValidateEmptySlots, ClearImportedAliases, Materialize };

bool Alias(QJsonObject& object, const QString& role, const WorkspaceScenarioRasterInput* reference,
           const QVector<WorkspaceScenarioAsset>& assets, Projection operation, QString* error)
{
    if ((object.contains("path") && !object.value("path").isString()) ||
        (object.contains("sha256") && !object.value("sha256").isString()) ||
        (object.contains("role") && (!object.value("role").isString() || CanonicalRole(object.value("role").toString()) != role)))
        return Fail(error, QStringLiteral("Registered raster alias has invalid role/path/SHA types."));
    const QString path = object.value("path").toString();
    const QString hash = object.value("sha256").toString();
    if (!Text(path, 4096) || !Text(hash, 64) || (!hash.isEmpty() && !Digest(hash.toLower())))
        return Fail(error, QStringLiteral("Registered raster alias locator or SHA-256 is invalid."));
    if (!reference) {
        if (!path.isEmpty() || !hash.isEmpty())
            return Fail(error, QStringLiteral("A raster locator requires its single registered Workspace layer binding."));
        return true;
    }
    if (operation == Projection::ClearImportedAliases) {
        const auto* asset = Asset(assets, reference->layerId);
        if (!asset || (!path.isEmpty() && path != asset->sourcePath) ||
            (!hash.isEmpty() && hash.toLower() != asset->binding.sourceSha256))
            return Fail(error, QStringLiteral("Imported raster aliases disagree with their admitted locator or original byte identity."));
    } else if (!path.isEmpty() || !hash.isEmpty()) {
        return Fail(error, QStringLiteral("A project scenario cannot keep a competing raster locator/SHA alongside its layer reference."));
    }
    if (operation == Projection::Materialize) {
        const auto* asset = Asset(assets, reference->layerId);
        if (!asset) return Fail(error, QStringLiteral("A raster reference has no source projection."));
        object.insert("path", asset->sourcePath);
        object.insert("sha256", asset->binding.sourceSha256);
    } else {
        object.insert("path", QString());
        object.insert("sha256", QString());
    }
    return true;
}

// Registered raster aliases ONLY. Other registered input roles and unexposed
// metadata are preserved, not recursively interpreted as paths.
bool ProjectAliases(QJsonObject& configuration, const QVector<WorkspaceScenarioRasterInput>& references,
                    const QVector<WorkspaceScenarioAsset>& assets, Projection operation, QString* error)
{
    const auto value = configuration.value("inputs");
    if (!value.isArray() || value.toArray().size() > WorkspaceScenarioDraft::MaximumInputRecords)
        return Fail(error, QStringLiteral("Scenario inputs must be a bounded array."));
    auto inputs = value.toArray();
    QSet<QString> literalRoles, projectedRoles;
    for (qsizetype index = 0; index < inputs.size(); ++index) {
        if (!inputs[index].isObject()) return Fail(error, QStringLiteral("A registered scenario input must be an object."));
        auto input = inputs[index].toObject();
        if (!input.value("role").isString() || !Identifier(input.value("role").toString()))
            return Fail(error, QStringLiteral("Scenario input role must be a bounded identifier."));
        const QString literal = input.value("role").toString();
        if (literalRoles.contains(literal)) return Fail(error, QStringLiteral("Scenario input roles must not be duplicated."));
        literalRoles.insert(literal);
        const QString role = CanonicalRole(literal);
        if (role.isEmpty()) continue; // Prepared/other ports keep their own contract.
        const auto* reference = Reference(references, role);
        if (!Alias(input, role, reference, assets, operation, error)) return false;
        if (reference) projectedRoles.insert(role);
        inputs[index] = input;
    }
    for (const auto& reference : references) {
        if (projectedRoles.contains(reference.role)) continue;
        if (operation != Projection::ClearImportedAliases)
            return Fail(error, QStringLiteral("A scenario raster reference requires its registered input projection slot."));
        inputs.append(QJsonObject{{"role", reference.role}, {"path", ""}, {"sha256", ""}});
    }
    configuration.insert("inputs", inputs);
    if (!configuration.contains("coastal_data")) return true;
    auto coastal = configuration.value("coastal_data").toObject();
    for (const auto* name : {"topobathymetry", "roughness", "structures"}) {
        const QString role = QString::fromLatin1(name);
        if (!coastal.contains(role)) continue;
        if (!coastal.value(role).isObject()) return Fail(error, QStringLiteral("Coastal raster declaration must be an object."));
        auto raster = coastal.value(role).toObject();
        const auto* reference = Reference(references, role);
        if (!raster.contains("asset") && !reference) continue;
        if (raster.contains("asset") && !raster.value("asset").isObject())
            return Fail(error, QStringLiteral("Coastal raster asset must be an object."));
        auto alias = raster.value("asset").toObject();
        if (!Alias(alias, role, reference, assets, operation, error)) return false;
        raster.insert("asset", alias);
        coastal.insert(role, raster);
    }
    configuration.insert("coastal_data", coastal);
    return true;
}

QString InterchangeFormat(const WorkspaceSourceBinding& binding)
{
    if (binding.quantity != WorkspaceInputQuantity::BedElevation) return binding.format;
    return binding.format == QStringLiteral("asc") ? QStringLiteral("esri_ascii_grid") : binding.format;
}
}

bool WorkspaceScenarioDraft::validate(QString* error) const
{
    if (error) error->clear();
    if (!Identifier(scenarioId) || !References(rasterInputs, error))
        return Fail(error, error && !error->isEmpty() ? *error : QStringLiteral("Scenario ID is invalid."));
    if (!Shape(configuration, MaximumConfigurationDepth, error) ||
        !Shape(toJson(), MaximumDepth, error)) return false;
    if (QJsonDocument(toJson()).toJson(QJsonDocument::Compact).size() > MaximumDocumentBytes)
        return Fail(error, QStringLiteral("Scenario draft exceeds the existing16MiB document bound."));
    const QString structure = ScenarioDocument::validateStructure(configuration);
    if (!structure.isEmpty()) return Fail(error, structure);
    auto candidate = configuration;
    if (!ProjectAliases(candidate, rasterInputs, {}, Projection::ValidateEmptySlots, error)) return false;
    // ValidateEmptySlots must not create undocumented persistent fields.
    if (candidate != configuration)
        return Fail(error, QStringLiteral("Stored raster aliases require explicit empty path and SHA projection slots."));
    return true;
}

bool WorkspaceScenarioDraft::validateBindings(const QVector<WorkspaceScenarioAsset>& assets, QString* error) const
{
    if (!validate(error) || !Assets(assets, error)) return false;
    const auto coastal = configuration.value("coastal_data").toObject();
    for (const auto& input : rasterInputs) {
        const auto* source = Asset(assets, input.layerId);
        if (!source || !source->binding.acceptsRole(input.role))
            return Fail(error, QStringLiteral("Scenario input references a missing source or an incompatible physical quantity."));
        if (input.role == QStringLiteral("topobathymetry")) {
            const auto bathymetry = configuration.value("bathymetry").toObject();
            if ((bathymetry.contains("asset_role") && (!bathymetry.value("asset_role").isString() ||
                 CanonicalRole(bathymetry.value("asset_role").toString()) != input.role)) ||
                (bathymetry.contains("format") && bathymetry.value("format") != QJsonValue(InterchangeFormat(source->binding))))
                return Fail(error, QStringLiteral("Main bathymetry role/format differ from its single terrain binding."));
        }
        if (!coastal.contains(input.role)) {
            if (input.role != QStringLiteral("topobathymetry"))
                return Fail(error, QStringLiteral("Auxiliary input requires an explicit coastal quantity/units declaration."));
            continue;
        }
        const auto declaration = coastal.value(input.role).toObject();
        const auto semantics = declaration.value("value_semantics");
        if (!semantics.isObject() || semantics.toObject().value("quantity") != QJsonValue(source->binding.quantityId()) ||
            semantics.toObject().value("units") != QJsonValue(source->binding.units()) ||
            declaration.value("format") != QJsonValue(InterchangeFormat(source->binding)))
            return Fail(error, QStringLiteral("Authored raster quantity/units/format differ from its admitted source interpretation."));
    }
    return true;
}

QJsonObject WorkspaceScenarioDraft::toJson() const
{
    auto references = rasterInputs;
    std::sort(references.begin(), references.end(), [](const auto& first, const auto& second) { return first.role < second.role; });
    QJsonArray inputs;
    for (const auto& input : references) inputs.append(QJsonObject{{"role", input.role}, {"layer_id", input.layerId}});
    return {{"schema_version", SchemaVersion}, {"scenario_id", scenarioId},
        {"configuration", configuration}, {"raster_inputs", inputs}};
}

bool WorkspaceScenarioDraft::fromJson(const QJsonValue& value, WorkspaceScenarioDraft& output, QString* error)
{
    if (error) error->clear();
    if (!value.isObject()) return Fail(error, QStringLiteral("Scenario draft must be an object."));
    if (!Shape(value, MaximumDepth, error)) return false;
    const auto object = value.toObject();
    if (QJsonDocument(object).toJson(QJsonDocument::Compact).size() > MaximumDocumentBytes ||
        !Keys(object, {"schema_version", "scenario_id", "configuration", "raster_inputs"}) ||
        object.value("schema_version") != QJsonValue(SchemaVersion) || !object.value("scenario_id").isString() ||
        !object.value("configuration").isObject() || !object.value("raster_inputs").isArray() ||
        object.value("raster_inputs").toArray().size() > MaximumRasterBindings)
        return Fail(error, QStringLiteral("Scenario draft requires the exact bounded version1 schema."));
    WorkspaceScenarioDraft candidate;
    candidate.scenarioId = object.value("scenario_id").toString();
    candidate.configuration = object.value("configuration").toObject();
    for (const auto& reference : object.value("raster_inputs").toArray()) {
        if (!reference.isObject() || !Keys(reference.toObject(), {"role", "layer_id"}) ||
            !reference.toObject().value("role").isString() || !reference.toObject().value("layer_id").isString())
            return Fail(error, QStringLiteral("Scenario raster reference has invalid fields."));
        candidate.rasterInputs.append({reference.toObject().value("role").toString(), reference.toObject().value("layer_id").toString()});
    }
    if (!candidate.validate(error)) return false;
    output = std::move(candidate);
    return true;
}

QByteArray WorkspaceScenarioDraft::fingerprint() const
{
    if (!validate()) return {};
    return QCryptographicHash::hash(QJsonDocument(toJson()).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex();
}
bool WorkspaceScenarioDraft::operator==(const WorkspaceScenarioDraft& other) const { return toJson() == other.toJson(); }

bool WorkspaceScenarioDraft::adoptCanonical(const QString& id, const QJsonObject& canonical,
    const QVector<WorkspaceScenarioRasterInput>& inputs, const QVector<WorkspaceScenarioAsset>& assets,
    WorkspaceScenarioDraft& output, QString* error)
{
    if (error) error->clear();
    if (!Shape(canonical, MaximumConfigurationDepth, error)) return false;
    if (QJsonDocument(canonical).toJson(QJsonDocument::Compact).size() > MaximumDocumentBytes)
        return Fail(error, QStringLiteral("Imported scenario exceeds16MiB."));
    const QString structure = ScenarioDocument::validateStructure(canonical);
    if (!structure.isEmpty()) return Fail(error, structure);
    if (!References(inputs, error) || !Assets(assets, error)) return false;
    WorkspaceScenarioDraft candidate;
    candidate.scenarioId = id; candidate.configuration = canonical; candidate.rasterInputs = inputs;
    if (!ProjectAliases(candidate.configuration, inputs, assets, Projection::ClearImportedAliases, error) ||
        !candidate.validateBindings(assets, error)) return false;
    output = std::move(candidate);
    return true;
}

bool WorkspaceScenarioDraft::materialize(const QVector<WorkspaceScenarioAsset>& assets, QJsonObject& output, QString* error) const
{
    if (!validateBindings(assets, error)) return false;
    if (!Reference(rasterInputs, QStringLiteral("topobathymetry")))
        return Fail(error, QStringLiteral("Execution materialization requires one bound terrain input; this authoring draft is incomplete."));
    auto candidate = configuration;
    if (!ProjectAliases(candidate, rasterInputs, assets, Projection::Materialize, error)) return false;
    if (!Shape(candidate, MaximumConfigurationDepth, error)) return false;
    if (QJsonDocument(candidate).toJson(QJsonDocument::Compact).size() > MaximumDocumentBytes)
        return Fail(error, QStringLiteral("Materialized scenario exceeds16MiB; narrower runner envelope limits also remain mandatory."));
    output = std::move(candidate);
    return true;
}
