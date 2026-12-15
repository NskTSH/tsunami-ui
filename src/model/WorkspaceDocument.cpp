#include "WorkspaceDocument.h"
#include "PaletteReference.h"
#include "ParameterSnapshot.h"
#include "WorkspaceScenarioJson_p.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace {

const QRegularExpression kIdentifier(
    QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]{0,127}$"));

bool Fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

bool ExactKeys(const QJsonObject& object, const QSet<QString>& expected,
               const QString& context, QString* error)
{
    const QStringList keys = object.keys();
    const QSet<QString> actual(keys.cbegin(), keys.cend());
    if (actual == expected) return true;
    QStringList missing;
    QStringList unknown;
    for (const QString& key : expected) {
        if (!actual.contains(key)) missing.push_back(key);
    }
    for (const QString& key : actual) {
        if (!expected.contains(key)) unknown.push_back(key);
    }
    missing.sort();
    unknown.sort();
    return Fail(
        error,
        QStringLiteral("%1 field set mismatch; missing=[%2] unknown=[%3]")
            .arg(context, missing.join(','), unknown.join(',')));
}

bool IsIdentifier(const QString& value)
{
    return kIdentifier.match(value).hasMatch();
}

bool ReadString(const QJsonObject& object, const QString& key,
                QString* value, const QString& context, QString* error,
                bool allowEmpty = true)
{
    const QJsonValue json = object.value(key);
    if (!json.isString()) {
        return Fail(error, QStringLiteral("%1.%2 must be a string").arg(context, key));
    }
    *value = json.toString();
    if (!allowEmpty && value->isEmpty()) {
        return Fail(error, QStringLiteral("%1.%2 must not be empty").arg(context, key));
    }
    return true;
}

bool ReadFinite(const QJsonObject& object, const QString& key,
                double* value, const QString& context, QString* error)
{
    const QJsonValue json = object.value(key);
    if (!json.isDouble() || !std::isfinite(json.toDouble())) {
        return Fail(error, QStringLiteral("%1.%2 must be finite").arg(context, key));
    }
    *value = json.toDouble();
    return true;
}

bool DecodeBase64(const QJsonObject& object, const QString& key,
                  QByteArray* value, const QString& context, QString* error)
{
    QString encoded;
    if (!ReadString(object, key, &encoded, context, error)) return false;
    const auto decoded = QByteArray::fromBase64Encoding(
        encoded.toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded) {
        return Fail(error, QStringLiteral("%1.%2 is not canonical base64").arg(context, key));
    }
    if (decoded.decoded.toBase64() != encoded.toLatin1()) {
        return Fail(error, QStringLiteral("%1.%2 is not canonical base64").arg(context, key));
    }
    *value = decoded.decoded;
    return true;
}

QJsonObject EncodeLayer(const WorkspaceLayerData& layer)
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), layer.id);
    object.insert(QStringLiteral("parent_id"), layer.parentId);
    object.insert(QStringLiteral("kind"), WorkspaceLayerKindToString(layer.kind));
    object.insert(QStringLiteral("name"), layer.name);
    object.insert(QStringLiteral("source_path"), layer.sourcePath);
    object.insert(QStringLiteral("dataset_id"), layer.datasetId);
    object.insert(QStringLiteral("raster_source"), layer.rasterSource
        ? QJsonValue(layer.rasterSource->toJson()) : QJsonValue(QJsonValue::Null));
    return object;
}

QJsonObject EncodeLayerState(const WorkspaceLayerState& state)
{
    QJsonObject object;
    object.insert(QStringLiteral("layer_id"), state.layerId);
    object.insert(QStringLiteral("visible"), state.visible);
    object.insert(QStringLiteral("opacity"), state.opacity);
    object.insert(QStringLiteral("palette"), state.palette);
    object.insert(
        QStringLiteral("range_minimum"),
        state.rangeMinimum ? QJsonValue(*state.rangeMinimum) : QJsonValue(QJsonValue::Null));
    object.insert(
        QStringLiteral("range_maximum"),
        state.rangeMaximum ? QJsonValue(*state.rangeMaximum) : QJsonValue(QJsonValue::Null));
    object.insert(QStringLiteral("blend_mode"), state.blendMode);
    object.insert(QStringLiteral("style"), state.style);
    return object;
}

// withStyle: schema 7 and later carry the per-view drawing style.
bool DecodeLayerState(const QJsonObject& object, const QString& context,
                      WorkspaceLayerState* state, bool withStyle, QString* error)
{
    QSet<QString> keys{QStringLiteral("layer_id"), QStringLiteral("visible"),
        QStringLiteral("opacity"), QStringLiteral("palette"),
        QStringLiteral("range_minimum"), QStringLiteral("range_maximum"),
        QStringLiteral("blend_mode")};
    if (withStyle) keys.insert(QStringLiteral("style"));
    if (!ExactKeys(object, keys, context, error)) return false;
    if (withStyle) {
        if (!object.value(QStringLiteral("style")).isObject())
            return Fail(error, context + QStringLiteral(".style must be an object"));
        state->style = object.value(QStringLiteral("style")).toObject();
    }
    if (!ReadString(object, QStringLiteral("layer_id"), &state->layerId,
                    context, error, false) ||
        !ReadFinite(object, QStringLiteral("opacity"), &state->opacity,
                    context, error) ||
        !ReadString(object, QStringLiteral("palette"), &state->palette,
                    context, error, false) ||
        !ReadString(object, QStringLiteral("blend_mode"), &state->blendMode,
                    context, error, false)) return false;
    if (!object.value(QStringLiteral("visible")).isBool()) {
        return Fail(error, context + QStringLiteral(".visible must be boolean"));
    }
    state->visible = object.value(QStringLiteral("visible")).toBool();
    const QJsonValue minimum = object.value(QStringLiteral("range_minimum"));
    const QJsonValue maximum = object.value(QStringLiteral("range_maximum"));
    if (minimum.isNull() != maximum.isNull()) {
        return Fail(error, context + QStringLiteral(" range bounds must both be null or finite"));
    }
    if (!minimum.isNull()) {
        if (!minimum.isDouble() || !maximum.isDouble() ||
            !std::isfinite(minimum.toDouble()) || !std::isfinite(maximum.toDouble())) {
            return Fail(error, context + QStringLiteral(" range bounds must be finite"));
        }
        state->rangeMinimum = minimum.toDouble();
        state->rangeMaximum = maximum.toDouble();
    }
    return true;
}

bool DecodeLayer(const QJsonObject& object, const QString& context,
                 WorkspaceLayerData* layer, bool legacyScenario, bool legacyOverlays, QString* error)
{
    QSet<QString> keys{QStringLiteral("id"), QStringLiteral("parent_id"),
        QStringLiteral("kind"), QStringLiteral("name"),
        QStringLiteral("source_path"), QStringLiteral("dataset_id")};
    if (!legacyScenario) keys.insert(QStringLiteral("raster_source"));
    if (!ExactKeys(object, keys, context, error)) return false;
    QString kind;
    if (!ReadString(object, QStringLiteral("id"), &layer->id, context, error, false) ||
        !ReadString(object, QStringLiteral("parent_id"), &layer->parentId, context, error) ||
        !ReadString(object, QStringLiteral("kind"), &kind, context, error, false) ||
        !ReadString(object, QStringLiteral("name"), &layer->name, context, error, false) ||
        !ReadString(object, QStringLiteral("source_path"), &layer->sourcePath, context, error) ||
        !ReadString(object, QStringLiteral("dataset_id"), &layer->datasetId, context, error)) {
        return false;
    }
    if (!WorkspaceLayerKindFromString(kind, &layer->kind) ||
        (legacyScenario && layer->kind == WorkspaceLayerKind::InputRaster) ||
        (legacyOverlays && layer->kind == WorkspaceLayerKind::MapOverlay)) {
        return Fail(error, context + QStringLiteral(".kind is unsupported"));
    }
    if (!legacyScenario && !object.value(QStringLiteral("raster_source")).isNull()) {
        WorkspaceSourceBinding binding;
        if (!WorkspaceSourceBinding::fromJson(object.value(QStringLiteral("raster_source")), binding, error)) return false;
        layer->rasterSource = std::move(binding);
    }
    return true;
}

WorkspaceLayerData LegacyLayer(WorkspaceLayerKind kind, const QString& id,
                               const QString& name, const QString& path,
                               const QString& datasetId = {})
{
    return WorkspaceLayerData{id, {}, kind, name, path, datasetId, {}};
}

} // namespace

QString WorkspaceLayerKindToString(const WorkspaceLayerKind kind)
{
    switch (kind) {
    case WorkspaceLayerKind::Group: return QStringLiteral("group");
    case WorkspaceLayerKind::Bathymetry: return QStringLiteral("bathymetry");
    case WorkspaceLayerKind::ResultField: return QStringLiteral("result_field");
    case WorkspaceLayerKind::TimeFrame: return QStringLiteral("time_frame");
    case WorkspaceLayerKind::VectorStructures: return QStringLiteral("vector_structures");
    case WorkspaceLayerKind::VectorGauges: return QStringLiteral("vector_gauges");
    case WorkspaceLayerKind::Annotation: return QStringLiteral("annotation");
    case WorkspaceLayerKind::Parameters: return QStringLiteral("parameters");
    case WorkspaceLayerKind::InputRaster: return QStringLiteral("input_raster");
    case WorkspaceLayerKind::MapOverlay: return QStringLiteral("map_overlay");
    }
    return {};
}

const QString WorkspaceDocument::ShorelineLayerId = QStringLiteral("overlay-shoreline");
const QString WorkspaceDocument::SourcesLayerId = QStringLiteral("overlay-sources");
const QString WorkspaceDocument::ComputationMaskLayerId = QStringLiteral("overlay-mask");
const QString WorkspaceDocument::ComputationalGridLayerId = QStringLiteral("overlay-grid");

bool MapOverlayRole::IsKnown(const QString& role)
{
    return role == Shoreline || role == Sources || role == ComputationMask ||
        role == ComputationalGrid || IsHybrid(role);
}

bool MapOverlayRole::IsHybrid(const QString& role)
{
    return role == HybridLines || role == HybridField || role == HybridMesh || role == HybridGrid;
}

bool WorkspaceLayerStyle::Validate(const QJsonObject& style, QString* error)
{
    if (style.size() > MaximumKeys)
        return Fail(error, QStringLiteral("layer style has too many entries"));
    const auto colour = [](const QJsonValue& value) {
        static const QRegularExpression pattern(QStringLiteral("^#([0-9a-fA-F]{6}|[0-9a-fA-F]{8})$"));
        return value.isString() && pattern.match(value.toString()).hasMatch();
    };
    for (auto it = style.constBegin(); it != style.constEnd(); ++it) {
        const QString& key = it.key();
        const QJsonValue& value = it.value();
        bool valid = false;
        if (key == Legend || key == Isolines) valid = value.isBool();
        else if (key == LegendCorner)
            valid = value.isString() && QStringList{QStringLiteral("top_left"), QStringLiteral("top_right"),
                QStringLiteral("bottom_left"), QStringLiteral("bottom_right")}.contains(value.toString());
        else if (key == LineColor || key == IsolineColor) valid = colour(value);
        else if (key == LineWidth)
            valid = value.isDouble() && std::isfinite(value.toDouble()) && value.toDouble() >= 0.5 && value.toDouble() <= 10.0;
        else if (key == IsolineCount)
            valid = value.isDouble() && value.toDouble() == std::floor(value.toDouble()) &&
                value.toDouble() >= 2 && value.toDouble() <= 50;
        if (!valid) return Fail(error, QStringLiteral("layer style entry is unknown or invalid: %1").arg(key));
    }
    return true;
}

bool WorkspaceLayerKindFromString(const QString& value, WorkspaceLayerKind* kind)
{
    const struct { const char* name; WorkspaceLayerKind kind; } values[] = {
        {"group", WorkspaceLayerKind::Group},
        {"bathymetry", WorkspaceLayerKind::Bathymetry},
        {"result_field", WorkspaceLayerKind::ResultField},
        {"time_frame", WorkspaceLayerKind::TimeFrame},
        {"vector_structures", WorkspaceLayerKind::VectorStructures},
        {"vector_gauges", WorkspaceLayerKind::VectorGauges},
        {"annotation", WorkspaceLayerKind::Annotation},
        {"parameters", WorkspaceLayerKind::Parameters},
        {"input_raster", WorkspaceLayerKind::InputRaster},
        {"map_overlay", WorkspaceLayerKind::MapOverlay},
    };
    for (const auto& candidate : values) {
        if (value == QLatin1String(candidate.name)) {
            *kind = candidate.kind;
            return true;
        }
    }
    return false;
}

bool WorkspaceAnalysisRecipe::validate(QString* error) const
{
    if (error) error->clear();
    for (const auto& source : {sourceA, sourceB}) {
        if ((!source.layerId.isEmpty() && !IsIdentifier(source.layerId)) || source.datasetId.size() > 512 ||
            (source.layerId.isEmpty() && !source.datasetId.isEmpty()))
            return Fail(error, QStringLiteral("Analysis source requires a bounded stable layer/dataset identity."));
        for (const auto ch : source.datasetId) if (ch.unicode() < 32 || ch.unicode() == 127)
            return Fail(error, QStringLiteral("Analysis dataset identity contains control characters."));
    }
    if ((!referenceEnabled && (!sourceB.layerId.isEmpty() || !sourceB.datasetId.isEmpty())) ||
        sampleCount < 2 || sampleCount > 100000 ||
        (interpolation != QStringLiteral("nearest") && interpolation != QStringLiteral("bilinear")) ||
        profilePolyline.size() > WorkspaceDocument::MaximumProfileVertices || profilePolyline.size() == 1)
        return Fail(error, QStringLiteral("Analysis recipe has an invalid reference policy, interpolation, sample count or polyline."));
    for (const auto& point : profilePolyline)
        if (!std::isfinite(point.x()) || !std::isfinite(point.y()) || point.x() < 0 || point.y() < 0 ||
            point.x() > 1e9 || point.y() > 1e9)
            return Fail(error, QStringLiteral("Analysis polyline sample coordinates must be finite, nonnegative and bounded."));
    return true;
}

QJsonObject WorkspaceAnalysisRecipe::toJson() const
{
    const auto source = [](const WorkspaceResultSelection& value) {
        return QJsonObject{{"layer_id", value.layerId}, {"dataset_id", value.datasetId}};
    };
    QJsonArray points;
    for (const auto& point : profilePolyline) points.append(QJsonObject{{"x", point.x()}, {"y", point.y()}});
    return {{"schema_version", 1}, {"source_a", source(sourceA)}, {"source_b", source(sourceB)},
        {"reference_enabled", referenceEnabled}, {"profile_polyline_grid", points},
        {"sample_count", sampleCount}, {"interpolation", interpolation}};
}

bool WorkspaceAnalysisRecipe::fromJson(const QJsonObject& json, WorkspaceAnalysisRecipe& output, QString* error)
{
    if (!ExactKeys(json, {"schema_version", "source_a", "source_b", "reference_enabled", "profile_polyline_grid",
            "sample_count", "interpolation"}, QStringLiteral("analysis recipe"), error) ||
        json.value("schema_version") != QJsonValue(1) || !json.value("reference_enabled").isBool() ||
        !json.value("sample_count").isDouble() || !json.value("interpolation").isString() ||
        !json.value("profile_polyline_grid").isArray() ||
        json.value("profile_polyline_grid").toArray().size() > WorkspaceDocument::MaximumProfileVertices)
        return Fail(error, QStringLiteral("Analysis recipe schema, field types or bounds are invalid."));
    const double count = json.value("sample_count").toDouble();
    if (!std::isfinite(count) || count < 2 || count > 100000 || std::floor(count) != count)
        return Fail(error, QStringLiteral("Analysis sample count must be an integer in 2..100000."));
    WorkspaceAnalysisRecipe candidate;
    candidate.sampleCount = static_cast<int>(count); candidate.referenceEnabled = json.value("reference_enabled").toBool();
    candidate.interpolation = json.value("interpolation").toString();
    for (const auto& key : {QStringLiteral("source_a"), QStringLiteral("source_b")}) {
        if (!json.value(key).isObject()) return Fail(error, QStringLiteral("Analysis source must be an object."));
        const auto object = json.value(key).toObject();
        auto& source = key == QStringLiteral("source_a") ? candidate.sourceA : candidate.sourceB;
        if (!ExactKeys(object, {"layer_id", "dataset_id"}, QStringLiteral("analysis source"), error) ||
            !ReadString(object, "layer_id", &source.layerId, "analysis source", error) ||
            !ReadString(object, "dataset_id", &source.datasetId, "analysis source", error)) return false;
    }
    for (const auto& value : json.value("profile_polyline_grid").toArray()) {
        double x = 0, y = 0;
        if (!value.isObject() || !ExactKeys(value.toObject(), {"x", "y"}, "analysis vertex", error) ||
            !ReadFinite(value.toObject(), "x", &x, "analysis vertex", error) ||
            !ReadFinite(value.toObject(), "y", &y, "analysis vertex", error)) return false;
        candidate.profilePolyline.append({x, y});
    }
    if (!candidate.validate(error)) return false;
    output = std::move(candidate); return true;
}

QJsonObject WorkspaceNativeAnalysisRecipe::defaultQuery()
{
    return {{"schema_version", 1}, {"operation", "point"}, {"field_artifact_id", ""},
        {"point", QJsonArray{0.0, 0.0}}, {"element_index", "0"}, {"element_epoch_id", QJsonValue(QJsonValue::Null)},
        {"boundary_policy", 0}, {"polyline", QJsonArray{}}, {"sample_count", 200}};
}

bool WorkspaceNativeAnalysisRecipe::validate(QString* error) const
{
    if (error) error->clear();
    WorkspaceAnalysisRecipe sourceCheck; sourceCheck.sourceA = source;
    if (!sourceCheck.validate(error)) return false;
    const auto text = [](const QString& value, qsizetype maximum) {
        if (value.size() > maximum) return false;
        for (const auto ch : value) if (ch.unicode() < 32 || ch.unicode() == 127) return false;
        return true;
    };
    if (!text(runId, 256) || runId.isEmpty() != manifestSha256.isEmpty() ||
        (!manifestSha256.isEmpty() && !QRegularExpression(QStringLiteral("\\A[0-9a-f]{64}\\z")).match(manifestSha256).hasMatch()))
        return Fail(error, QStringLiteral("Native analysis requires a bounded run identity and exact manifest SHA together."));
    if (!ExactKeys(query, {"schema_version", "operation", "field_artifact_id", "point", "element_index", "element_epoch_id",
            "boundary_policy", "polyline", "sample_count"}, QStringLiteral("native analysis query"), error) ||
        query.value("schema_version") != QJsonValue(1) || !query.value("operation").isString() ||
        !query.value("field_artifact_id").isString() || !text(query.value("field_artifact_id").toString(), 256) ||
        !query.value("point").isArray() || !query.value("polyline").isArray() ||
        !query.value("element_index").isString() || !query.value("boundary_policy").isDouble() || !query.value("sample_count").isDouble())
        return Fail(error, QStringLiteral("Native analysis query schema or field types are invalid."));
    const auto decimal = [](const QJsonValue& value) {
        bool ok = false; const auto string = value.toString(); (void)string.toULongLong(&ok);
        return value.isString() && ok && QRegularExpression(QStringLiteral("\\A(?:0|[1-9][0-9]*)\\z")).match(string).hasMatch();
    };
    const auto finitePoint = [](const QJsonValue& value) {
        const auto point = value.toArray(); return value.isArray() && point.size() == 2 && point[0].isDouble() && point[1].isDouble() &&
            std::isfinite(point[0].toDouble()) && std::isfinite(point[1].toDouble());
    };
    const auto operation = query.value("operation").toString();
    const double policy = query.value("boundary_policy").toDouble(), count = query.value("sample_count").toDouble();
    const auto vertices = query.value("polyline").toArray(); const auto epoch = query.value("element_epoch_id");
    if ((operation != "point" && operation != "element" && operation != "profile" && operation != "time_series") ||
        !finitePoint(query.value("point")) || !decimal(query.value("element_index")) || (!epoch.isNull() && !decimal(epoch)) ||
        !std::isfinite(policy) || policy < 0 || policy > 2 || std::floor(policy) != policy ||
        !std::isfinite(count) || count < 2 || count > 1000000 || std::floor(count) != count ||
        vertices.size() > WorkspaceDocument::MaximumProfileVertices || vertices.size() == 1 || (operation == "profile" && (vertices.size() < 2 || policy == 2)) ||
        ((policy == 2 || operation == "element") && epoch.isNull()))
        return Fail(error, QStringLiteral("Native analysis query has invalid coordinates, operation, element epoch, boundary policy or sample bounds."));
    for (const auto& vertex : vertices) if (!finitePoint(vertex)) return Fail(error, QStringLiteral("Native analysis polyline contains a nonfinite coordinate."));
    return true;
}

QJsonObject WorkspaceNativeAnalysisRecipe::toJson() const
{
    return {{"schema_version", 1}, {"source", QJsonObject{{"layer_id", source.layerId}, {"dataset_id", source.datasetId}}},
        {"run_id", runId}, {"manifest_sha256", manifestSha256}, {"query", query}};
}
bool WorkspaceNativeAnalysisRecipe::fromJson(const QJsonObject& json, WorkspaceNativeAnalysisRecipe& output, QString* error)
{
    if (!ExactKeys(json, {"schema_version", "source", "run_id", "manifest_sha256", "query"}, QStringLiteral("native analysis recipe"), error) ||
        json.value("schema_version") != QJsonValue(1) || !json.value("source").isObject() || !json.value("query").isObject() ||
        !json.value("run_id").isString() || !json.value("manifest_sha256").isString())
        return Fail(error, QStringLiteral("Native analysis recipe schema or field types are invalid."));
    const auto source = json.value("source").toObject();
    if (!ExactKeys(source, {"layer_id", "dataset_id"}, QStringLiteral("native analysis source"), error)) return false;
    if (!source.value("layer_id").isString() || !source.value("dataset_id").isString())
        return Fail(error, QStringLiteral("Native analysis source identities must be strings."));
    WorkspaceNativeAnalysisRecipe candidate;
    candidate.source = {source.value("layer_id").toString(), source.value("dataset_id").toString()};
    candidate.runId = json.value("run_id").toString(); candidate.manifestSha256 = json.value("manifest_sha256").toString(); candidate.query = json.value("query").toObject();
    if (!candidate.validate(error)) return false;
    output = std::move(candidate); return true;
}

WorkspaceDocument::WorkspaceDocument()
    : parameterSnapshot_(DefaultParameterSnapshot())
{
    WorkspaceModel first;
    first.id = QStringLiteral("workspace-model-1");
    first.name = QStringLiteral("Model 1");
    first.defaultNumber = 1;
    models_.append(std::move(first));
    WorkspaceViewState view;
    view.id = QStringLiteral("view-1");
    view.name = QStringLiteral("View 1");
    views_.push_back(view);
}

bool WorkspaceDocument::setParameterSnapshot(const QJsonObject& snapshot, QString* error)
{
    if (!ValidateParameterSnapshot(snapshot, error)) return false;
    parameterSnapshot_ = snapshot;
    return true;
}

const WorkspaceModel* WorkspaceDocument::model(const QString& id) const
{
    const auto found = std::find_if(models_.cbegin(), models_.cend(), [&](const WorkspaceModel& value) {
        return value.id == id;
    });
    return found == models_.cend() ? nullptr : &*found;
}

bool WorkspaceDocument::setCurrentModel(const QString& id)
{
    if (id == currentModelId()) return true;
    const auto* target = model(id);
    if (!target) return false;
    const auto index = target - models_.constData();
    editCurrentModel().bathymetryPath = execution_.bathymetryFile;
    currentModelIndex_ = index;
    execution_.bathymetryFile = currentModel().bathymetryPath;
    return true;
}

bool WorkspaceDocument::replaceModels(QVector<WorkspaceModel> models, QString* error)
{
    if (models.isEmpty() || models.size() > MaximumModels)
        return Fail(error, QCoreApplication::translate("WorkspaceDocument", "A project must contain 1 to %1 models.").arg(MaximumModels));
    const auto found = std::find_if(models.cbegin(), models.cend(), [&](const WorkspaceModel& value) {
        return value.id == currentModelId();
    });
    auto candidate = *this;
    candidate.currentModelIndex_ = found == models.cend() ? 0 : found - models.cbegin();
    if (found == models.cend())
        candidate.execution_.bathymetryFile = models.front().bathymetryPath;
    candidate.models_ = std::move(models);
    if (!candidate.syncGaugeLayer(error)) return false;
    // The total JSON budget also applies to an in-memory collection edit.
    if (candidate.hasParameterSnapshot() ? candidate.encode(error).isEmpty() : !candidate.validate(error)) return false;
    *this = std::move(candidate);
    return true;
}

bool WorkspaceDocument::setRunProfile(const RunProfile& profile, QString* error)
{
    const auto validation = profile.validate();
    if (!validation.isEmpty()) return Fail(error, validation);
    editCurrentModel().runProfile = profile;
    return true;
}

bool WorkspaceDocument::setModelDraft(const ModelDraft& draft, QString* error)
{
    if (!WorkspaceScenarioJson::Shape(draft.domainPreparation, WorkspaceScenarioJson::MaximumConfigurationDepth,
            error, ModelDraft::MaximumDocumentBytes) || !draft.validate(error)) return false;
    editCurrentModel().draft = draft;
    return true;
}

QVector<WorkspaceScenarioAsset> WorkspaceDocument::scenarioAssets() const
{
    QVector<WorkspaceScenarioAsset> assets;
    for (const auto& layerValue : layers_)
        if (layerValue.rasterSource) assets.append({layerValue.id, layerValue.sourcePath, *layerValue.rasterSource});
    return assets;
}

bool WorkspaceDocument::setScenarioDraft(const std::optional<WorkspaceScenarioDraft>& draft, QString* error)
{
    return applyScenarioInputs(draft, {}, error);
}

bool WorkspaceDocument::applyScenarioInputs(const std::optional<WorkspaceScenarioDraft>& draft,
    const QVector<WorkspaceLayerData>& inputs, QString* error)
{
    if (error) error->clear();
    if (inputs.size() > MaximumLayers) return Fail(error, QStringLiteral("Too many scenario input layers."));
    auto candidate = *this;
    QSet<QString> updated;
    for (const auto& input : inputs) {
        if (updated.contains(input.id) || !input.rasterSource ||
            (input.kind != WorkspaceLayerKind::Bathymetry && input.kind != WorkspaceLayerKind::InputRaster))
            return Fail(error, QStringLiteral("Scenario source updates require unique typed input layers."));
        const auto* previous = layer(input.id);
        if (previous && previous->sourcePath != input.sourcePath &&
            std::any_of(models_.cbegin(), models_.cend(), [&](const WorkspaceModel& model) {
                return model.id != currentModelId() && model.scenario &&
                    std::any_of(model.scenario->rasterInputs.cbegin(), model.scenario->rasterInputs.cend(),
                        [&](const WorkspaceScenarioRasterInput& reference) { return reference.layerId == input.id; });
            })) return Fail(error, QCoreApplication::translate("WorkspaceDocument",
                "Register a separate source for this model. Another model uses the existing source."));
        updated.insert(input.id);
        const auto found = std::find_if(candidate.layers_.begin(), candidate.layers_.end(),
            [&](const auto& value) { return value.id == input.id; });
        if (found == candidate.layers_.end()) candidate.layers_.append(input);
        else {
            if (found->kind != input.kind)
                return Fail(error, QStringLiteral("A scenario source cannot replace another kind of layer."));
            *found = input;
        }
        candidate.ensureLayerStates(input);
    }
    candidate.syncDerivedOverlays();
    candidate.editCurrentModel().scenario = draft;
    // encode also enforces the AGGREGATE16MiB cap; legacy unresolved parameter
    // snapshots must be resolved before adopting a new scenario transaction.
    if (candidate.encode(error).isEmpty()) return false;
    *this = std::move(candidate);
    return true;
}

bool WorkspaceDocument::setGauges(const QList<GaugeDefinition>& gauges, QString* error)
{
    auto models = models_;
    models[currentModelIndex_].gauges = gauges;
    return replaceModels(std::move(models), error);
}

bool WorkspaceDocument::syncGaugeLayer(QString* error)
{
    const QString id = QStringLiteral("gauges");
    const auto* existing = layer(id);
    if (existing && existing->kind != WorkspaceLayerKind::VectorGauges)
        return Fail(error, QStringLiteral("reserved gauges layer id is already in use"));
    const bool present = std::any_of(models_.cbegin(), models_.cend(), [](const WorkspaceModel& model) {
        return !model.gauges.isEmpty();
    });
    if (existing && !present) return removeLayer(id, error);
    if (!existing && present)
        return upsertLayer({id, {}, WorkspaceLayerKind::VectorGauges, QStringLiteral("Gauges"), {}, {}}, error);
    return true;
}

bool WorkspaceDocument::setAnnotations(const QList<WorkspaceAnnotation>& annotations, QString* error)
{
    auto candidate = *this;
    const QString id = QStringLiteral("annotations");
    const auto* existing = candidate.layer(id);
    if (existing && existing->kind != WorkspaceLayerKind::Annotation)
        return Fail(error, QStringLiteral("reserved annotations layer id is already in use"));
    candidate.annotations_ = annotations;
    if (annotations.isEmpty()) {
        if (existing && !candidate.removeLayer(id, error)) return false;
    } else if (!existing && !candidate.upsertLayer(
                   {id, {}, WorkspaceLayerKind::Annotation, QStringLiteral("Annotations"), {}, {}}, error)) {
        return false;
    }
    if (!candidate.validate(error)) return false;
    *this = std::move(candidate);
    return true;
}

const WorkspaceLayerData* WorkspaceDocument::layer(const QString& id) const
{
    const auto found = std::find_if(
        layers_.cbegin(), layers_.cend(),
        [&id](const WorkspaceLayerData& value) { return value.id == id; });
    return found == layers_.cend() ? nullptr : &*found;
}

const WorkspaceViewState* WorkspaceDocument::view(const QString& id) const
{
    const auto found = std::find_if(
        views_.cbegin(), views_.cend(),
        [&id](const WorkspaceViewState& value) { return value.id == id; });
    return found == views_.cend() ? nullptr : &*found;
}

void WorkspaceDocument::ensureLayerStates(const WorkspaceLayerData& layerValue)
{
    for (WorkspaceViewState& viewValue : views_) {
        const bool exists = std::any_of(
            viewValue.layers.cbegin(), viewValue.layers.cend(),
            [&layerValue](const WorkspaceLayerState& value) {
                return value.layerId == layerValue.id;
            });
        if (!exists) {
            WorkspaceLayerState state;
            state.layerId = layerValue.id;
            state.visible = !layerValue.isObjectFolder();
            // Bathymetry layers show water depth (positive down): blues.
            state.palette = layerValue.kind == WorkspaceLayerKind::Bathymetry
                ? QStringLiteral("ocean_blue") : QStringLiteral("ocean");
            // Overlays shown at first: shoreline, sources, subdomain boundaries and the element field.
            if (layerValue.kind == WorkspaceLayerKind::MapOverlay) {
                const QString& role = layerValue.datasetId;
                state.visible = role == MapOverlayRole::Shoreline || role == MapOverlayRole::Sources ||
                    role == MapOverlayRole::HybridLines || role == MapOverlayRole::HybridField;
                viewValue.layers.push_back(state);
                continue;
            }
            // A new field or terrain goes under the overlays (shoreline, lines,
            // meshes): they stay readable over it until the user reorders.
            const auto overlay = std::find_if(viewValue.layers.begin(), viewValue.layers.end(),
                [this](const WorkspaceLayerState& existing) {
                    const WorkspaceLayerData* other = layer(existing.layerId);
                    return other && other->kind == WorkspaceLayerKind::MapOverlay;
                });
            viewValue.layers.insert(overlay, state);
        }
    }
}

void WorkspaceDocument::syncDerivedOverlays()
{
    const auto has = [this](WorkspaceLayerKind kind) {
        return std::any_of(layers_.cbegin(), layers_.cend(),
            [kind](const WorkspaceLayerData& value) { return value.kind == kind; });
    };
    const struct { const QString& id; const QString& role; const char* name; bool wanted; } derived[] = {
        {ShorelineLayerId, MapOverlayRole::Shoreline, "Shoreline", has(WorkspaceLayerKind::Bathymetry)},
        {SourcesLayerId, MapOverlayRole::Sources, "Sources", has(WorkspaceLayerKind::Parameters)},
        {ComputationMaskLayerId, MapOverlayRole::ComputationMask, "Computation mask", has(WorkspaceLayerKind::Parameters)},
        {ComputationalGridLayerId, MapOverlayRole::ComputationalGrid, "Computational grid", has(WorkspaceLayerKind::Parameters)},
    };
    for (const auto& overlay : derived) {
        const WorkspaceLayerData* existing = layer(overlay.id);
        if (overlay.wanted && !existing) {
            const WorkspaceLayerData added{overlay.id, {}, WorkspaceLayerKind::MapOverlay,
                QString::fromLatin1(overlay.name), {}, overlay.role, {}};
            layers_.push_back(added);
            ensureLayerStates(added);
        } else if (!overlay.wanted && existing && existing->kind == WorkspaceLayerKind::MapOverlay) {
            const QString id = overlay.id;
            layers_.erase(std::remove_if(layers_.begin(), layers_.end(),
                [&id](const WorkspaceLayerData& value) { return value.id == id; }), layers_.end());
            for (WorkspaceViewState& viewValue : views_)
                viewValue.layers.erase(std::remove_if(viewValue.layers.begin(), viewValue.layers.end(),
                    [&id](const WorkspaceLayerState& state) { return state.layerId == id; }), viewValue.layers.end());
        }
    }
}

bool WorkspaceDocument::upsertLayer(const WorkspaceLayerData& layerValue, QString* error)
{
    auto candidate = *this;
    const auto found = std::find_if(
        candidate.layers_.begin(), candidate.layers_.end(),
        [&layerValue](const WorkspaceLayerData& value) { return value.id == layerValue.id; });
    if (found == candidate.layers_.end()) candidate.layers_.push_back(layerValue);
    else *found = layerValue;
    candidate.ensureLayerStates(layerValue);
    candidate.syncDerivedOverlays();
    if (!candidate.validate(error)) return false;
    *this = std::move(candidate);
    return true;
}

bool WorkspaceDocument::removeLayer(const QString& id, QString* error)
{
    auto candidate = *this;
    if (!candidate.layer(id)) {
        return Fail(error, QStringLiteral("layer does not exist: %1").arg(id));
    }
    QSet<QString> removed{id};
    bool expanded = true;
    while (expanded) {
        expanded = false;
        for (const WorkspaceLayerData& value : candidate.layers_) {
            if (!removed.contains(value.id) && removed.contains(value.parentId)) {
                removed.insert(value.id);
                expanded = true;
            }
        }
    }
    const auto first = std::remove_if(
        candidate.layers_.begin(), candidate.layers_.end(),
        [&removed](const WorkspaceLayerData& value) {
            return removed.contains(value.id);
        });
    candidate.layers_.erase(first, candidate.layers_.end());
    if (removed.contains(QStringLiteral("gauges"))) candidate.editCurrentModel().gauges.clear();
    if (removed.contains(QStringLiteral("annotations"))) candidate.annotations_.clear();
    for (WorkspaceViewState& viewValue : candidate.views_) {
        viewValue.layers.erase(
            std::remove_if(
                viewValue.layers.begin(), viewValue.layers.end(),
                [&removed](const WorkspaceLayerState& state) {
                    return removed.contains(state.layerId);
                }),
            viewValue.layers.end());
        if (removed.contains(viewValue.resultSelection.layerId)) {
            viewValue.resultSelection = {};
        }
    }
    candidate.syncDerivedOverlays();
    if (!candidate.validate(error)) return false;
    *this = std::move(candidate);
    return true;
}

bool WorkspaceDocument::moveLayerInView(const QString& viewId, const QString& layerId,
                                        const int destinationIndex, QString* error)
{
    auto candidate = *this;
    auto viewIt = std::find_if(
        candidate.views_.begin(), candidate.views_.end(),
        [&viewId](const WorkspaceViewState& value) { return value.id == viewId; });
    if (viewIt == candidate.views_.end()) return Fail(error, QStringLiteral("view does not exist"));
    auto layerIt = std::find_if(
        viewIt->layers.begin(), viewIt->layers.end(),
        [&layerId](const WorkspaceLayerState& value) { return value.layerId == layerId; });
    if (layerIt == viewIt->layers.end()) return Fail(error, QStringLiteral("layer state does not exist"));
    if (destinationIndex < 0 || destinationIndex >= viewIt->layers.size()) {
        return Fail(error, QStringLiteral("destination layer index is outside the view"));
    }
    const WorkspaceLayerState state = *layerIt;
    const int sourceIndex = static_cast<int>(std::distance(viewIt->layers.begin(), layerIt));
    viewIt->layers.removeAt(sourceIndex);
    viewIt->layers.insert(destinationIndex, state);
    if (!candidate.validate(error)) return false;
    *this = std::move(candidate);
    return true;
}

bool WorkspaceDocument::setLayerOrderInView(const QString& viewId, const QStringList& order, QString* error)
{
    auto candidate = *this;
    auto viewIt = std::find_if(candidate.views_.begin(), candidate.views_.end(),
        [&viewId](const WorkspaceViewState& value) { return value.id == viewId; });
    if (viewIt == candidate.views_.end()) return Fail(error, QStringLiteral("view does not exist"));
    if (order.size() != viewIt->layers.size())
        return Fail(error, QStringLiteral("the layer order must name every layer of the view once"));
    QVector<WorkspaceLayerState> reordered;
    reordered.reserve(order.size());
    for (const QString& id : order) {
        const auto found = std::find_if(viewIt->layers.cbegin(), viewIt->layers.cend(),
            [&id](const WorkspaceLayerState& state) { return state.layerId == id; });
        if (found == viewIt->layers.cend() || std::any_of(reordered.cbegin(), reordered.cend(),
                [&id](const WorkspaceLayerState& state) { return state.layerId == id; }))
            return Fail(error, QStringLiteral("the layer order must name every layer of the view once"));
        reordered.push_back(*found);
    }
    viewIt->layers = std::move(reordered);
    if (!candidate.validate(error)) return false;
    *this = std::move(candidate);
    return true;
}

bool WorkspaceDocument::setLayerState(const QString& viewId,
                                      const WorkspaceLayerState& state,
                                      QString* error)
{
    auto candidate = *this;
    auto viewIt = std::find_if(
        candidate.views_.begin(), candidate.views_.end(),
        [&viewId](const WorkspaceViewState& value) { return value.id == viewId; });
    if (viewIt == candidate.views_.end()) return Fail(error, QStringLiteral("view does not exist"));
    auto stateIt = std::find_if(
        viewIt->layers.begin(), viewIt->layers.end(),
        [&state](const WorkspaceLayerState& value) { return value.layerId == state.layerId; });
    if (stateIt == viewIt->layers.end()) return Fail(error, QStringLiteral("layer state does not exist"));
    *stateIt = state;
    if (!candidate.validate(error)) return false;
    *this = std::move(candidate);
    return true;
}

bool WorkspacePlaybackSettings::validate(QString* error) const
{
    if ((mode != QStringLiteral("frame_index") && mode != QStringLiteral("physical_time")) ||
        !std::isfinite(speed) || speed < 0.5 || speed > 10.0)
        return Fail(error, QStringLiteral("Playback requires a known mode and a finite speed from 0.5 to 10."));
    return true;
}

QJsonObject WorkspacePlaybackSettings::toJson() const
{
    return {{QStringLiteral("mode"), mode}, {QStringLiteral("speed"), speed}, {QStringLiteral("loop"), loop}};
}

bool WorkspacePlaybackSettings::fromJson(const QJsonObject& json, WorkspacePlaybackSettings& output, QString* error)
{
    WorkspacePlaybackSettings candidate;
    if (!ExactKeys(json, {QStringLiteral("mode"), QStringLiteral("speed"), QStringLiteral("loop")},
                   QStringLiteral("playback"), error) ||
        !json.value(QStringLiteral("mode")).isString() || !json.value(QStringLiteral("speed")).isDouble() ||
        !json.value(QStringLiteral("loop")).isBool())
        return Fail(error, QStringLiteral("Playback settings must contain only mode, numeric speed and boolean loop."));
    candidate.mode = json.value(QStringLiteral("mode")).toString();
    candidate.speed = json.value(QStringLiteral("speed")).toDouble();
    candidate.loop = json.value(QStringLiteral("loop")).toBool();
    if (!candidate.validate(error)) return false;
    output = std::move(candidate);
    return true;
}

bool WorkspaceDocument::setPlaybackSettings(const QString& viewId, const WorkspacePlaybackSettings& settings, QString* error)
{
    if (!settings.validate(error)) return false;
    auto found = std::find_if(views_.begin(), views_.end(),
        [&viewId](const WorkspaceViewState& view) { return view.id == viewId; });
    if (found == views_.end()) return Fail(error, QStringLiteral("view does not exist"));
    found->playback = settings;
    return true;
}

bool WorkspaceDocument::setResultSelection(
    const QString& viewId, const WorkspaceResultSelection& selection, QString* error)
{
    auto candidate = *this;
    auto found = std::find_if(
        candidate.views_.begin(), candidate.views_.end(),
        [&viewId](const WorkspaceViewState& value) { return value.id == viewId; });
    if (found == candidate.views_.end()) return Fail(error, QStringLiteral("view does not exist"));
    found->resultSelection = selection;
    if (!candidate.validate(error)) return false;
    *this = std::move(candidate);
    return true;
}

bool WorkspaceDocument::setProfilePolyline(
    const QString& viewId, const QList<QPointF>& vertices, QString* error)
{
    auto candidate = *this;
    auto found = std::find_if(candidate.views_.begin(), candidate.views_.end(),
        [&viewId](const WorkspaceViewState& value) { return value.id == viewId; });
    if (found == candidate.views_.end()) return Fail(error, QStringLiteral("view does not exist"));
    found->profilePolyline = vertices;
    if (found->analysisRecipe) found->analysisRecipe->profilePolyline = vertices;
    if (!candidate.validate(error)) return false;
    *this = std::move(candidate);
    return true;
}

bool WorkspaceDocument::setAnalysisRecipe(const QString& viewId, const WorkspaceAnalysisRecipe& recipe, QString* error)
{
    if (!recipe.validate(error)) return false;
    auto candidate = *this;
    auto found = std::find_if(candidate.views_.begin(), candidate.views_.end(),
        [&viewId](const auto& view) { return view.id == viewId; });
    if (found == candidate.views_.end()) return Fail(error, QStringLiteral("view does not exist"));
    found->analysisRecipe = recipe; found->profilePolyline = recipe.profilePolyline;
    if (!candidate.validate(error)) return false;
    *this = std::move(candidate); return true;
}

bool WorkspaceDocument::setNativeAnalysisRecipe(const QString& viewId, const WorkspaceNativeAnalysisRecipe& recipe, QString* error)
{
    if (!recipe.validate(error)) return false;
    auto candidate = *this; auto found = std::find_if(candidate.views_.begin(), candidate.views_.end(), [&](const auto& view) { return view.id == viewId; });
    if (found == candidate.views_.end()) return Fail(error, QStringLiteral("view does not exist"));
    found->nativeAnalysisRecipe = recipe;
    if (!candidate.validate(error)) return false;
    *this = std::move(candidate); return true;
}

QString WorkspaceDocument::nextViewId(const QVector<WorkspaceViewState>& views)
{
    for (int index = 1; index <= 10000; ++index) {
        const QString candidate = QStringLiteral("view-%1").arg(index);
        if (std::none_of(
                views.cbegin(), views.cend(),
                [&candidate](const WorkspaceViewState& view) { return view.id == candidate; })) {
            return candidate;
        }
    }
    return {};
}

QString WorkspaceDocument::addView(const QString& preferredId, const QString& name)
{
    if (views_.size() >= MaximumViews) return {};
    QString id = preferredId;
    if (!IsIdentifier(id) || view(id)) id = nextViewId(views_);
    if (id.isEmpty()) return {};
    WorkspaceViewState added;
    added.id = id;
    added.name = name.isEmpty()
        ? QStringLiteral("View %1").arg(views_.size() + 1)
        : name;
    if (!views_.isEmpty()) {
        added.layers = views_.front().layers;
        added.camera = views_.front().camera;
        added.resultSelection = views_.front().resultSelection;
        added.profilePolyline = views_.front().profilePolyline;
        added.analysisRecipe = views_.front().analysisRecipe;
        added.nativeAnalysisRecipe = views_.front().nativeAnalysisRecipe;
        added.playback = views_.front().playback;
    } else {
        for (const WorkspaceLayerData& layerValue : layers_) {
            WorkspaceLayerState state;
            state.layerId = layerValue.id;
            state.visible = !layerValue.isObjectFolder();
            added.layers.push_back(state);
        }
    }
    views_.push_back(added);
    return id;
}

bool WorkspaceDocument::removeView(const QString& id, QString* error)
{
    if (views_.size() <= 1) return Fail(error, QStringLiteral("document must retain one view"));
    const auto found = std::find_if(
        views_.begin(), views_.end(),
        [&id](const WorkspaceViewState& viewValue) { return viewValue.id == id; });
    if (found == views_.end()) return Fail(error, QStringLiteral("view does not exist"));
    views_.erase(found);
    return true;
}

bool WorkspaceDocument::setViewLayout(const QString& id, const QByteArray& geometry,
                                      const QByteArray& windowState,
                                      const WorkspaceCameraState& camera,
                                      QString* error)
{
    auto candidate = *this;
    auto found = std::find_if(
        candidate.views_.begin(), candidate.views_.end(),
        [&id](const WorkspaceViewState& viewValue) { return viewValue.id == id; });
    if (found == candidate.views_.end()) return Fail(error, QStringLiteral("view does not exist"));
    found->geometry = geometry;
    found->windowState = windowState;
    found->camera = camera;
    if (!candidate.validate(error)) return false;
    *this = std::move(candidate);
    return true;
}

bool WorkspaceDocument::validate(QString* error) const
{
    if (!WorkspaceScenarioJson::Shape(parameterSnapshot_, WorkspaceScenarioJson::MaximumConfigurationDepth, error))
        return false;
    if (models_.isEmpty() || models_.size() > MaximumModels ||
        currentModelIndex_ < 0 || currentModelIndex_ >= models_.size())
        return Fail(error, QCoreApplication::translate("WorkspaceDocument", "Workspace model count or current model is invalid."));
    QSet<QString> modelIds, modelNames;
    const auto assets = scenarioAssets();
    for (const WorkspaceModel& model : models_) {
        const auto* parent = layer(model.parentId);
        if (!IsIdentifier(model.id) || model.id == QLatin1String("model") || layer(model.id) || modelIds.contains(model.id) ||
            !WorkspaceScenarioJson::Text(model.name, 256, false) || model.name.trimmed().isEmpty() ||
            modelNames.contains(model.name.toCaseFolded()) || model.defaultNumber < 0 ||
            (model.defaultNumber && model.name != QStringLiteral("Model %1").arg(model.defaultNumber)) ||
            (!model.parentId.isEmpty() && (!parent ||
                parent->datasetId != QString(WorkspaceLayerData::ObjectFolderMarker) + QStringLiteral("model") || !parent->isObjectFolder())) ||
            !WorkspaceScenarioJson::Text(model.bathymetryPath, 4096))
            return Fail(error, QCoreApplication::translate("WorkspaceDocument", "Workspace model name, identity, terrain or folder is invalid."));
        modelIds.insert(model.id);
        modelNames.insert(model.name.toCaseFolded());
        if (!WorkspaceScenarioJson::Shape(model.draft.domainPreparation,
                WorkspaceScenarioJson::MaximumConfigurationDepth, error, ModelDraft::MaximumDocumentBytes) ||
            !model.draft.validate(error) ||
            (model.scenario && (!model.scenario->validate(error) || !model.scenario->validateBindings(assets, error)))) return false;
        const auto profileError = model.runProfile.validate();
        if (!profileError.isEmpty()) return Fail(error, profileError);
        const auto gaugeError = GaugeDefinitions::validate(model.gauges);
        if (!gaugeError.isEmpty()) return Fail(error, gaugeError);
        if (!model.gauges.isEmpty() && (!layer(QStringLiteral("gauges")) ||
            layer(QStringLiteral("gauges"))->kind != WorkspaceLayerKind::VectorGauges))
            return Fail(error, QStringLiteral("gauge definitions require their vector layer"));
    }
    if (views_.size() > MaximumViews || layers_.size() > MaximumLayers)
        return Fail(error, QStringLiteral("Workspace view/layer count exceeds its bound."));
    for (const auto& viewValue : views_)
        if (viewValue.nativeAnalysisRecipe && !WorkspaceScenarioJson::Shape(viewValue.nativeAnalysisRecipe->query,
                WorkspaceScenarioJson::MaximumConfigurationDepth, error)) return false;
    // A missing snapshot exists only while migrating a legacy document.
    if (hasParameterSnapshot() && !ValidateParameterSnapshot(parameterSnapshot_, error)) return false;
    if (annotations_.size() > MaximumAnnotations)
        return Fail(error, QStringLiteral("too many annotations"));
    QSet<QString> annotationIds;
    for (const auto& annotation : annotations_) {
        if (!IsIdentifier(annotation.id) || annotationIds.contains(annotation.id) ||
            annotation.text.trimmed().isEmpty() || annotation.text.size() > 4096 ||
            !std::isfinite(annotation.x) || !std::isfinite(annotation.y))
            return Fail(error, QStringLiteral("annotation identity, text, or grid coordinates are invalid"));
        annotationIds.insert(annotation.id);
    }
    if (!annotations_.isEmpty() && (!layer(QStringLiteral("annotations")) ||
        layer(QStringLiteral("annotations"))->kind != WorkspaceLayerKind::Annotation))
        return Fail(error, QStringLiteral("annotations require their document layer"));
    if (name_.trimmed().isEmpty() || name_.size() > 256) {
        return Fail(error, QStringLiteral("document name must contain 1..256 characters"));
    }
    if (layers_.size() > MaximumLayers) return Fail(error, QStringLiteral("too many layers"));
    if (views_.isEmpty() || views_.size() > MaximumViews) {
        return Fail(error, QStringLiteral("document must contain 1..64 views"));
    }

    QSet<QString> layerIds;
    for (const WorkspaceLayerData& layerValue : layers_) {
        if (!IsIdentifier(layerValue.id) || layerIds.contains(layerValue.id)) {
            return Fail(error, QStringLiteral("layer id is invalid or duplicate: %1").arg(layerValue.id));
        }
        if (!layerValue.parentId.isEmpty() && !IsIdentifier(layerValue.parentId)) {
            return Fail(error, QStringLiteral("layer parent id is invalid"));
        }
        if (layerValue.name.trimmed().isEmpty() || layerValue.name.size() > 256) {
            return Fail(error, QStringLiteral("layer name must contain 1..256 characters"));
        }
        if (layerValue.kind == WorkspaceLayerKind::MapOverlay &&
            (!MapOverlayRole::IsKnown(layerValue.datasetId) ||
             MapOverlayRole::IsHybrid(layerValue.datasetId) == layerValue.sourcePath.isEmpty() ||
             layerValue.rasterSource)) {
            return Fail(error, QStringLiteral("map overlay layer has an unknown role or a wrong source: %1").arg(layerValue.id));
        }
        if (layerValue.rasterSource) {
            const auto& binding = *layerValue.rasterSource;
            const bool terrain = binding.quantity == WorkspaceInputQuantity::BedElevation;
            if (!WorkspaceScenarioJson::Text(layerValue.sourcePath, 4096, false) ||
                (terrain ? layerValue.kind != WorkspaceLayerKind::Bathymetry : layerValue.kind != WorkspaceLayerKind::InputRaster) ||
                !binding.validate(error))
                return Fail(error, error && !error->isEmpty() ? *error : QStringLiteral("Typed source binding requires its matching input layer and locator."));
        }
        layerIds.insert(layerValue.id);
    }
    for (const WorkspaceLayerData& layerValue : layers_) {
        if (!layerValue.parentId.isEmpty() && !layerIds.contains(layerValue.parentId)) {
            return Fail(error, QStringLiteral("layer parent does not exist: %1").arg(layerValue.parentId));
        }
        QSet<QString> ancestry;
        QString parent = layerValue.parentId;
        while (!parent.isEmpty()) {
            if (ancestry.contains(parent) || parent == layerValue.id) {
                return Fail(error, QStringLiteral("layer tree contains a cycle"));
            }
            ancestry.insert(parent);
            const WorkspaceLayerData* parentLayer = layer(parent);
            if (!parentLayer || parentLayer->kind != WorkspaceLayerKind::Group) {
                return Fail(error, QStringLiteral("layer parent must be a group"));
            }
            parent = parentLayer->parentId;
        }
    }

    QSet<QString> viewIds;
    for (const WorkspaceViewState& viewValue : views_) {
        if (!viewValue.playback.validate(error)) return false;
        if (viewValue.analysisRecipe && (!viewValue.analysisRecipe->validate(error) ||
            viewValue.analysisRecipe->profilePolyline != viewValue.profilePolyline))
            return Fail(error, QStringLiteral("Analysis recipe is invalid or disagrees with the view polyline."));
        if (viewValue.nativeAnalysisRecipe && !viewValue.nativeAnalysisRecipe->validate(error)) return false;
        if (viewValue.profilePolyline.size() > MaximumProfileVertices || viewValue.profilePolyline.size() == 1)
            return Fail(error, QStringLiteral("profile must be empty or contain 2..4096 vertices"));
        for (const auto& vertex : viewValue.profilePolyline) {
            if (!std::isfinite(vertex.x()) || !std::isfinite(vertex.y()))
                return Fail(error, QStringLiteral("profile grid sample coordinates must be finite"));
        }
        if (!IsIdentifier(viewValue.id) || viewIds.contains(viewValue.id)) {
            return Fail(error, QStringLiteral("view id is invalid or duplicate: %1").arg(viewValue.id));
        }
        if (viewValue.name.trimmed().isEmpty() || viewValue.name.size() > 256) {
            return Fail(error, QStringLiteral("view name must contain 1..256 characters"));
        }
        if (!std::isfinite(viewValue.camera.centerX) ||
            !std::isfinite(viewValue.camera.centerY) ||
            !std::isfinite(viewValue.camera.zoom) || viewValue.camera.zoom <= 0.0) {
            return Fail(error, QStringLiteral("view camera is invalid"));
        }
        if (viewValue.camera.synchronized &&
            !IsIdentifier(viewValue.camera.synchronizationGroup)) {
            return Fail(error, QStringLiteral("synchronized view requires a valid synchronization group"));
        }
        if (!viewValue.camera.synchronized &&
            !viewValue.camera.synchronizationGroup.isEmpty()) {
            return Fail(error, QStringLiteral("unsynchronized view must not name a synchronization group"));
        }
        if (viewValue.layers.size() != layers_.size()) {
            return Fail(error, QStringLiteral("every view must contain one state per layer"));
        }
        QSet<QString> stateIds;
        for (const WorkspaceLayerState& state : viewValue.layers) {
            if (!layerIds.contains(state.layerId) || stateIds.contains(state.layerId)) {
                return Fail(error, QStringLiteral("view layer state is missing, unknown, or duplicate"));
            }
            if (!std::isfinite(state.opacity) || state.opacity < 0.0 || state.opacity > 1.0) {
                return Fail(error, QStringLiteral("layer opacity must be in [0,1]"));
            }
            // A standard scheme name or an inline scheme saved with the layer.
            if (!PaletteReference::Validate(state.palette)) {
                return Fail(error, QStringLiteral("layer palette is unsupported"));
            }
            if (!WorkspaceLayerStyle::Validate(state.style, error)) return false;
            if (state.blendMode != QStringLiteral("normal") &&
                state.blendMode != QStringLiteral("multiply") &&
                state.blendMode != QStringLiteral("screen")) {
                return Fail(error, QStringLiteral("layer blend mode is unsupported"));
            }
            if (state.rangeMinimum.has_value() != state.rangeMaximum.has_value() ||
                (state.rangeMinimum &&
                 (!std::isfinite(*state.rangeMinimum) ||
                  !std::isfinite(*state.rangeMaximum) ||
                  *state.rangeMinimum >= *state.rangeMaximum))) {
                return Fail(error, QStringLiteral("layer palette range is invalid"));
            }
            stateIds.insert(state.layerId);
        }
        const WorkspaceResultSelection& selection = viewValue.resultSelection;
        if (selection.layerId.isEmpty() != selection.datasetId.isEmpty()) {
            return Fail(error, QStringLiteral("result selection requires both layer and dataset ids"));
        }
        if (!selection.layerId.isEmpty()) {
            const WorkspaceLayerData* selected = layer(selection.layerId);
            if (!selected || !stateIds.contains(selection.layerId) ||
                (selected->kind != WorkspaceLayerKind::ResultField &&
                 selected->kind != WorkspaceLayerKind::TimeFrame)) {
                return Fail(error, QStringLiteral("result selection must reference a result layer in the view"));
            }
        }
        viewIds.insert(viewValue.id);
    }
    return true;
}

QByteArray WorkspaceDocument::encode(QString* error) const
{
    if (!validate(error)) return {};
    if (!hasParameterSnapshot()) {
        Fail(error, QStringLiteral("legacy project parameters must be resolved before saving"));
        return {};
    }
    QJsonObject root;
    root.insert(QStringLiteral("schema_version"), CurrentSchemaVersion);
    root.insert(QStringLiteral("name"), name_);
    QJsonObject execution;
    execution.insert(QStringLiteral("parameter_file"), execution_.parameterFile);
    execution.insert(QStringLiteral("bathymetry_file"), execution_.bathymetryFile);
    execution.insert(QStringLiteral("result_directory"), execution_.resultDirectory);
    execution.insert(QStringLiteral("simulator_executable"), execution_.simulatorExecutable);
    root.insert(QStringLiteral("execution"), execution);
    root.insert(QStringLiteral("parameter_snapshot"), parameterSnapshot_);
    QJsonArray models;
    for (const auto& model : models_) {
        models.append(QJsonObject{
            {"id", model.id}, {"name", model.name}, {"parent_id", model.parentId}, {"default_number", model.defaultNumber},
            {"bathymetry_path", model.id == currentModelId() ? execution_.bathymetryFile : model.bathymetryPath},
            {"run_profile", model.runProfile.toJson()}, {"model_draft", model.draft.toJson()},
            {"scenario_draft", model.scenario ? QJsonValue(model.scenario->toJson()) : QJsonValue(QJsonValue::Null)},
            {"gauges", GaugeDefinitions::toJson(model.gauges)}});
    }
    root.insert(QStringLiteral("models"), models);
    root.insert(QStringLiteral("current_model_id"), currentModelId());
    QJsonArray annotations;
    for (const auto& annotation : annotations_) {
        annotations.append(QJsonObject{{QStringLiteral("id"), annotation.id},
            {QStringLiteral("text"), annotation.text}, {QStringLiteral("x"), annotation.x},
            {QStringLiteral("y"), annotation.y}});
    }
    root.insert(QStringLiteral("annotations_grid"), annotations);
    QJsonArray layers;
    for (const WorkspaceLayerData& layerValue : layers_) layers.append(EncodeLayer(layerValue));
    root.insert(QStringLiteral("layers"), layers);
    QJsonArray views;
    for (const WorkspaceViewState& viewValue : views_) {
        QJsonObject view;
        view.insert(QStringLiteral("id"), viewValue.id);
        view.insert(QStringLiteral("name"), viewValue.name);
        view.insert(QStringLiteral("geometry_base64"), QString::fromLatin1(viewValue.geometry.toBase64()));
        view.insert(QStringLiteral("window_state_base64"), QString::fromLatin1(viewValue.windowState.toBase64()));
        QJsonObject camera;
        camera.insert(QStringLiteral("center_x"), viewValue.camera.centerX);
        camera.insert(QStringLiteral("center_y"), viewValue.camera.centerY);
        camera.insert(QStringLiteral("zoom"), viewValue.camera.zoom);
        camera.insert(QStringLiteral("synchronized"), viewValue.camera.synchronized);
        camera.insert(QStringLiteral("synchronization_group"), viewValue.camera.synchronizationGroup);
        view.insert(QStringLiteral("camera"), camera);
        QJsonArray profile;
        for (const auto& vertex : viewValue.profilePolyline)
            profile.append(QJsonObject{{QStringLiteral("x"), vertex.x()}, {QStringLiteral("y"), vertex.y()}});
        view.insert(QStringLiteral("profile_polyline_grid"), profile);
        if (viewValue.analysisRecipe) view.insert(QStringLiteral("analysis_recipe"), viewValue.analysisRecipe->toJson());
        if (viewValue.nativeAnalysisRecipe) view.insert(QStringLiteral("native_analysis_recipe"), viewValue.nativeAnalysisRecipe->toJson());
        if (!(viewValue.playback == WorkspacePlaybackSettings{}))
            view.insert(QStringLiteral("playback"), viewValue.playback.toJson());
        QJsonArray layerStates;
        for (const WorkspaceLayerState& state : viewValue.layers) layerStates.append(EncodeLayerState(state));
        view.insert(QStringLiteral("layer_states"), layerStates);
        view.insert(QStringLiteral("result_selection"), QJsonObject{
            {QStringLiteral("layer_id"), viewValue.resultSelection.layerId},
            {QStringLiteral("dataset_id"), viewValue.resultSelection.datasetId}});
        views.append(view);
    }
    root.insert(QStringLiteral("views"), views);
    if (!WorkspaceScenarioJson::Shape(root, WorkspaceScenarioJson::MaximumDepth + 2, error)) return {};
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Compact) + '\n';
    if (bytes.size() > MaximumDocumentBytes) {
        Fail(error, QStringLiteral("workspace document exceeds the supported size"));
        return {};
    }
    return bytes;
}

bool WorkspaceDocument::decode(const QByteArray& bytes, WorkspaceDocument* output,
                               bool* migratedLegacy, QString* error)
{
    if (!output) return Fail(error, QStringLiteral("output document is null"));
    if (migratedLegacy) *migratedLegacy = false;
    if (bytes.isEmpty() || bytes.size() > MaximumDocumentBytes) {
        return Fail(error, QStringLiteral("workspace document is empty or oversized"));
    }
    QJsonParseError parseError;
    const QJsonDocument json = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !json.isObject()) {
        return Fail(error, QStringLiteral("workspace document is not a JSON object: %1")
            .arg(parseError.errorString()));
    }
    const QJsonObject root = json.object();
    if (!WorkspaceScenarioJson::Shape(root, WorkspaceScenarioJson::MaximumDepth + 2, error)) return false;

    if (!root.contains(QStringLiteral("schema_version"))) {
        const QSet<QString> allowed = {
            QStringLiteral("parFile"), QStringLiteral("bathymetry"),
            QStringLiteral("resultDir"), QStringLiteral("simulator")};
        for (const QString& key : root.keys()) {
            if (!allowed.contains(key)) {
                return Fail(error, QStringLiteral("legacy project has unknown field: %1").arg(key));
            }
            if (!root.value(key).isString()) {
                return Fail(error, QStringLiteral("legacy project field %1 must be a string").arg(key));
            }
        }
        WorkspaceDocument migrated;
        migrated.editCurrentModel().runProfile.engine = RunEngine::CommandLine;
        migrated.parameterSnapshot_ = {};
        migrated.execution_.parameterFile = root.value(QStringLiteral("parFile")).toString();
        migrated.execution_.bathymetryFile = root.value(QStringLiteral("bathymetry")).toString();
        migrated.execution_.resultDirectory = root.value(QStringLiteral("resultDir")).toString();
        migrated.execution_.simulatorExecutable = root.value(QStringLiteral("simulator")).toString();
        if (!migrated.execution_.parameterFile.isEmpty()) {
            migrated.upsertLayer(LegacyLayer(
                WorkspaceLayerKind::Parameters, QStringLiteral("parameters"),
                QStringLiteral("Parameters"), migrated.execution_.parameterFile));
        }
        if (!migrated.execution_.bathymetryFile.isEmpty()) {
            migrated.upsertLayer(LegacyLayer(
                WorkspaceLayerKind::Bathymetry, QStringLiteral("bathymetry"),
                QStringLiteral("Bathymetry"), migrated.execution_.bathymetryFile));
        }
        if (!migrated.execution_.resultDirectory.isEmpty()) {
            migrated.upsertLayer(LegacyLayer(
                WorkspaceLayerKind::ResultField, QStringLiteral("result-current"),
                QStringLiteral("Result"), migrated.execution_.resultDirectory,
                QStringLiteral("state_eta_max")));
        }
        if (!migrated.validate(error)) return false;
        *output = std::move(migrated);
        if (migratedLegacy) *migratedLegacy = true;
        return true;
    }

    const QJsonValue version = root.value(QStringLiteral("schema_version"));
    if (!version.isDouble() ||
        (version.toDouble() != 1.0 && version.toDouble() != 2.0 &&
         version.toDouble() != 3.0 && version.toDouble() != 4.0 &&
         version.toDouble() != 5.0 && version.toDouble() != 6.0 && version.toDouble() != 7.0 &&
         version.toDouble() != CurrentSchemaVersion)) {
        return Fail(error, QStringLiteral("workspace schema_version is unsupported"));
    }
    const bool legacyV1 = version.toInt() == 1;
    const bool legacyOverlays = version.toInt() < 7;
    const bool legacySelection = version.toInt() < 3;
    const bool legacyTools = version.toInt() < 4;
    const bool legacyModels = version.toInt() < 8;
    const bool legacyModelDraft = version.toInt() < 5;
    const bool legacyScenario = version.toInt() < 6;
    const bool legacyRunProfile = !legacyTools && root.value(QStringLiteral("run_profile")).toObject()
        .value(QStringLiteral("schema_version")).toInt() == 1;
    QSet<QString> rootKeys{
        QStringLiteral("schema_version"), QStringLiteral("name"),
        QStringLiteral("execution"), QStringLiteral("layers"), QStringLiteral("views")};
    if (!legacyV1) rootKeys.insert(QStringLiteral("parameter_snapshot"));
    if (legacyModels) {
        if (!legacyModelDraft) rootKeys.insert(QStringLiteral("model_draft"));
        if (!legacyScenario) rootKeys.insert(QStringLiteral("scenario_draft"));
        if (!legacyTools) {
            rootKeys.insert(QStringLiteral("run_profile"));
            rootKeys.insert(QStringLiteral("gauges"));
        }
    } else {
        rootKeys.insert(QStringLiteral("models"));
        rootKeys.insert(QStringLiteral("current_model_id"));
    }
    if (!legacyTools) rootKeys.insert(QStringLiteral("annotations_grid"));
    if (!ExactKeys(root, rootKeys, QStringLiteral("workspace"), error)) return false;

    const auto decodeValues = [error](const QJsonObject& value, WorkspaceModel& model, bool draft, bool scenario, bool tools) {
        if (draft && !ModelDraft::fromJson(value.value(QStringLiteral("model_draft")), model.draft, error)) return false;
        if (scenario && !value.value(QStringLiteral("scenario_draft")).isNull()) {
            WorkspaceScenarioDraft decodedScenario;
            if (!WorkspaceScenarioDraft::fromJson(value.value(QStringLiteral("scenario_draft")), decodedScenario, error)) return false;
            model.scenario = std::move(decodedScenario);
        }
        if (!tools) {
            model.runProfile.engine = RunEngine::CommandLine;
            return true;
        }
        return value.value(QStringLiteral("run_profile")).isObject() &&
            RunProfile::fromJson(value.value(QStringLiteral("run_profile")).toObject(), &model.runProfile, error) &&
            GaugeDefinitions::fromJson(value.value(QStringLiteral("gauges")), model.gauges, error);
    };
    WorkspaceDocument decoded;
    if (legacyModels) {
        if (!decodeValues(root, decoded.editCurrentModel(), !legacyModelDraft, !legacyScenario, !legacyTools))
            return false;
    } else {
        const auto entries = root.value(QStringLiteral("models"));
        const auto array = entries.toArray();
        const auto current = root.value(QStringLiteral("current_model_id")).toString();
        if (!entries.isArray() || array.isEmpty() || array.size() > MaximumModels || current.isEmpty())
            return Fail(error, QCoreApplication::translate("WorkspaceDocument", "workspace.models or current_model_id is invalid"));
        decoded.models_.clear();
        decoded.currentModelIndex_ = -1;
        for (const auto& entry : array) {
            const auto value = entry.toObject();
            const auto context = QStringLiteral("workspace.models");
            WorkspaceModel model;
            model.defaultNumber = value.value(QStringLiteral("default_number")).toInt(-1);
            if (!ExactKeys(value, {"id", "name", "parent_id", "default_number", "bathymetry_path",
                           "run_profile", "model_draft", "scenario_draft", "gauges"}, context, error) ||
                !ReadString(value, QStringLiteral("id"), &model.id, context, error, false) ||
                !ReadString(value, QStringLiteral("name"), &model.name, context, error, false) ||
                !ReadString(value, QStringLiteral("parent_id"), &model.parentId, context, error) ||
                !ReadString(value, QStringLiteral("bathymetry_path"), &model.bathymetryPath, context, error) ||
                !decodeValues(value, model, true, true, true)) return false;
            if (model.id == current) decoded.currentModelIndex_ = decoded.models_.size();
            decoded.models_.append(std::move(model));
        }
        if (decoded.currentModelIndex_ < 0)
            return Fail(error, QCoreApplication::translate("WorkspaceDocument", "workspace.current_model_id does not identify a model"));
    }
    decoded.parameterSnapshot_ = {};
    if (!legacyV1) {
        if (!root.value(QStringLiteral("parameter_snapshot")).isObject() ||
            !decoded.setParameterSnapshot(
                root.value(QStringLiteral("parameter_snapshot")).toObject(), error)) {
            return Fail(error, QStringLiteral("workspace.parameter_snapshot is invalid: %1")
                .arg(error ? *error : QString()));
        }
    }
    decoded.layers_.clear();
    decoded.views_.clear();
    if (!legacyTools) {
        const auto annotations = root.value(QStringLiteral("annotations_grid"));
        if (!annotations.isArray() || annotations.toArray().size() > MaximumAnnotations)
            return Fail(error, QStringLiteral("annotations_grid must be a bounded array"));
        for (const auto& value : annotations.toArray()) {
            if (!value.isObject()) return Fail(error, QStringLiteral("annotation must be an object"));
            const auto object = value.toObject();
            WorkspaceAnnotation annotation;
            if (!ExactKeys(object, {QStringLiteral("id"), QStringLiteral("text"),
                    QStringLiteral("x"), QStringLiteral("y")}, QStringLiteral("annotation"), error) ||
                !ReadString(object, QStringLiteral("id"), &annotation.id, QStringLiteral("annotation"), error, false) ||
                !ReadString(object, QStringLiteral("text"), &annotation.text, QStringLiteral("annotation"), error, false) ||
                !ReadFinite(object, QStringLiteral("x"), &annotation.x, QStringLiteral("annotation"), error) ||
                !ReadFinite(object, QStringLiteral("y"), &annotation.y, QStringLiteral("annotation"), error))
                return false;
            decoded.annotations_.append(annotation);
        }
    }
    if (!ReadString(root, QStringLiteral("name"), &decoded.name_,
                    QStringLiteral("workspace"), error, false)) return false;
    if (!root.value(QStringLiteral("execution")).isObject()) {
        return Fail(error, QStringLiteral("workspace.execution must be an object"));
    }
    const QJsonObject execution = root.value(QStringLiteral("execution")).toObject();
    if (!ExactKeys(
            execution,
            {QStringLiteral("parameter_file"), QStringLiteral("bathymetry_file"),
             QStringLiteral("result_directory"), QStringLiteral("simulator_executable")},
            QStringLiteral("workspace.execution"), error) ||
        !ReadString(execution, QStringLiteral("parameter_file"),
                    &decoded.execution_.parameterFile, QStringLiteral("workspace.execution"), error) ||
        !ReadString(execution, QStringLiteral("bathymetry_file"),
                    &decoded.execution_.bathymetryFile, QStringLiteral("workspace.execution"), error) ||
        !ReadString(execution, QStringLiteral("result_directory"),
                    &decoded.execution_.resultDirectory, QStringLiteral("workspace.execution"), error) ||
        !ReadString(execution, QStringLiteral("simulator_executable"),
                    &decoded.execution_.simulatorExecutable, QStringLiteral("workspace.execution"), error)) {
        return false;
    }

    if (!legacyModels && decoded.currentModel().bathymetryPath != decoded.execution_.bathymetryFile)
        return Fail(error, QCoreApplication::translate("WorkspaceDocument", "workspace current model and execution terrain locators disagree"));
    decoded.editCurrentModel().bathymetryPath = decoded.execution_.bathymetryFile;

    const QJsonValue layersValue = root.value(QStringLiteral("layers"));
    if (!layersValue.isArray() || layersValue.toArray().size() > MaximumLayers) {
        return Fail(error, QStringLiteral("workspace.layers must be a bounded array"));
    }
    const QJsonArray layers = layersValue.toArray();
    for (qsizetype index = 0; index < layers.size(); ++index) {
        if (!layers.at(index).isObject()) return Fail(error, QStringLiteral("workspace layer must be an object"));
        WorkspaceLayerData layerValue;
        if (!DecodeLayer(
                layers.at(index).toObject(),
                QStringLiteral("workspace.layers[%1]").arg(index),
                &layerValue, legacyScenario, legacyOverlays, error)) return false;
        if (legacyModels && layerValue.kind == WorkspaceLayerKind::Group &&
            layerValue.id.startsWith(QLatin1String("mcdg-group-")) &&
            layerValue.name.startsWith(QLatin1String("MC/DG: ")) && layerValue.name.size() > 7)
            layerValue.name.remove(0, 7);
        if (layerValue.kind == WorkspaceLayerKind::MapOverlay &&
            layerValue.parentId.startsWith(QLatin1String("mcdg-group-"))) {
            if (layerValue.datasetId == MapOverlayRole::HybridLines) layerValue.name = QStringLiteral("Subdomain boundaries");
            if (layerValue.datasetId == MapOverlayRole::HybridField) layerValue.name = QStringLiteral("Field on the unstructured mesh");
            if (layerValue.datasetId == MapOverlayRole::HybridMesh) layerValue.name = QStringLiteral("Unstructured mesh");
            if (layerValue.datasetId == MapOverlayRole::HybridGrid) layerValue.name = QStringLiteral("Structured grid");
        }
        decoded.layers_.push_back(layerValue);
    }

    const QJsonValue viewsValue = root.value(QStringLiteral("views"));
    if (!viewsValue.isArray() || viewsValue.toArray().isEmpty() ||
        viewsValue.toArray().size() > MaximumViews) {
        return Fail(error, QStringLiteral("workspace.views must contain 1..64 entries"));
    }
    const QJsonArray views = viewsValue.toArray();
    for (qsizetype index = 0; index < views.size(); ++index) {
        if (!views.at(index).isObject()) return Fail(error, QStringLiteral("workspace view must be an object"));
        const QJsonObject object = views.at(index).toObject();
        const QString context = QStringLiteral("workspace.views[%1]").arg(index);
        QSet<QString> viewKeys{
            QStringLiteral("id"), QStringLiteral("name"),
            QStringLiteral("geometry_base64"), QStringLiteral("window_state_base64"),
            QStringLiteral("camera"), QStringLiteral("layer_states")};
        if (!legacySelection) viewKeys.insert(QStringLiteral("result_selection"));
        if (!legacyTools) viewKeys.insert(QStringLiteral("profile_polyline_grid"));
        if (version.toInt() >= 5 && object.contains(QStringLiteral("analysis_recipe"))) viewKeys.insert(QStringLiteral("analysis_recipe"));
        if (version.toInt() >= 5 && object.contains(QStringLiteral("native_analysis_recipe"))) viewKeys.insert(QStringLiteral("native_analysis_recipe"));
        if (version.toInt() >= 5 && object.contains(QStringLiteral("playback"))) viewKeys.insert(QStringLiteral("playback"));
        if (!ExactKeys(object, viewKeys, context, error)) return false;
        WorkspaceViewState viewValue;
        if (object.contains(QStringLiteral("playback")) &&
            (!object.value(QStringLiteral("playback")).isObject() ||
             !WorkspacePlaybackSettings::fromJson(object.value(QStringLiteral("playback")).toObject(), viewValue.playback, error))) return false;
        if (object.contains(QStringLiteral("analysis_recipe"))) {
            WorkspaceAnalysisRecipe recipe;
            if (!object.value(QStringLiteral("analysis_recipe")).isObject() ||
                !WorkspaceAnalysisRecipe::fromJson(object.value(QStringLiteral("analysis_recipe")).toObject(), recipe, error)) return false;
            viewValue.analysisRecipe = std::move(recipe);
        }
        if (object.contains(QStringLiteral("native_analysis_recipe"))) {
            WorkspaceNativeAnalysisRecipe recipe;
            if (!object.value(QStringLiteral("native_analysis_recipe")).isObject() ||
                !WorkspaceNativeAnalysisRecipe::fromJson(object.value(QStringLiteral("native_analysis_recipe")).toObject(), recipe, error)) return false;
            viewValue.nativeAnalysisRecipe = std::move(recipe);
        }
        if (!legacyTools) {
            const auto profile = object.value(QStringLiteral("profile_polyline_grid"));
            if (!profile.isArray() || profile.toArray().size() > MaximumProfileVertices)
                return Fail(error, context + QStringLiteral(".profile_polyline_grid must be a bounded array"));
            for (const auto& point : profile.toArray()) {
                if (!point.isObject()) return Fail(error, QStringLiteral("profile vertex must be an object"));
                const auto vertex = point.toObject();
                double x = 0.0;
                double y = 0.0;
                if (!ExactKeys(vertex, {QStringLiteral("x"), QStringLiteral("y")}, QStringLiteral("profile vertex"), error) ||
                    !ReadFinite(vertex, QStringLiteral("x"), &x, QStringLiteral("profile vertex"), error) ||
                    !ReadFinite(vertex, QStringLiteral("y"), &y, QStringLiteral("profile vertex"), error)) return false;
                viewValue.profilePolyline.append(QPointF(x, y));
            }
        }
        if (!ReadString(object, QStringLiteral("id"), &viewValue.id, context, error, false) ||
            !ReadString(object, QStringLiteral("name"), &viewValue.name, context, error, false) ||
            !DecodeBase64(object, QStringLiteral("geometry_base64"), &viewValue.geometry, context, error) ||
            !DecodeBase64(object, QStringLiteral("window_state_base64"), &viewValue.windowState, context, error)) {
            return false;
        }
        if (!legacySelection) {
            if (!object.value(QStringLiteral("result_selection")).isObject()) {
                return Fail(error, context + QStringLiteral(".result_selection must be an object"));
            }
            const QJsonObject selection = object.value(QStringLiteral("result_selection")).toObject();
            const QString selectionContext = context + QStringLiteral(".result_selection");
            if (!ExactKeys(selection, {QStringLiteral("layer_id"), QStringLiteral("dataset_id")},
                           selectionContext, error) ||
                !ReadString(selection, QStringLiteral("layer_id"), &viewValue.resultSelection.layerId,
                            selectionContext, error) ||
                !ReadString(selection, QStringLiteral("dataset_id"), &viewValue.resultSelection.datasetId,
                            selectionContext, error)) return false;
        }
        if (!object.value(QStringLiteral("camera")).isObject()) {
            return Fail(error, context + QStringLiteral(".camera must be an object"));
        }
        const QJsonObject camera = object.value(QStringLiteral("camera")).toObject();
        const QString cameraContext = context + QStringLiteral(".camera");
        if (!ExactKeys(
                camera,
                {QStringLiteral("center_x"), QStringLiteral("center_y"),
                 QStringLiteral("zoom"), QStringLiteral("synchronized"),
                 QStringLiteral("synchronization_group")},
                cameraContext, error) ||
            !ReadFinite(camera, QStringLiteral("center_x"), &viewValue.camera.centerX, cameraContext, error) ||
            !ReadFinite(camera, QStringLiteral("center_y"), &viewValue.camera.centerY, cameraContext, error) ||
            !ReadFinite(camera, QStringLiteral("zoom"), &viewValue.camera.zoom, cameraContext, error) ||
            !ReadString(camera, QStringLiteral("synchronization_group"),
                        &viewValue.camera.synchronizationGroup, cameraContext, error)) {
            return false;
        }
        if (!camera.value(QStringLiteral("synchronized")).isBool()) {
            return Fail(error, cameraContext + QStringLiteral(".synchronized must be boolean"));
        }
        viewValue.camera.synchronized = camera.value(QStringLiteral("synchronized")).toBool();

        const QJsonValue statesValue = object.value(QStringLiteral("layer_states"));
        if (!statesValue.isArray() || statesValue.toArray().size() > MaximumLayers) {
            return Fail(error, context + QStringLiteral(".layer_states must be a bounded array"));
        }
        const QJsonArray states = statesValue.toArray();
        for (qsizetype stateIndex = 0; stateIndex < states.size(); ++stateIndex) {
            if (!states.at(stateIndex).isObject()) {
                return Fail(error, context + QStringLiteral(" layer state must be an object"));
            }
            WorkspaceLayerState state;
            if (!DecodeLayerState(
                    states.at(stateIndex).toObject(),
                    context + QStringLiteral(".layer_states[%1]").arg(stateIndex),
                    &state, !legacyOverlays, error)) return false;
            viewValue.layers.push_back(state);
        }
        decoded.views_.push_back(viewValue);
    }
    // Older documents gain the overlays derived from their terrain/parameters.
    decoded.syncDerivedOverlays();
    if (!decoded.validate(error)) return false;
    *output = std::move(decoded);
    if (migratedLegacy) *migratedLegacy = legacyModels || legacyRunProfile;
    return true;
}
