#include "WorkspaceDocument.h"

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
    return object;
}

bool DecodeLayerState(const QJsonObject& object, const QString& context,
                      WorkspaceLayerState* state, QString* error)
{
    if (!ExactKeys(
            object,
            {QStringLiteral("layer_id"), QStringLiteral("visible"),
             QStringLiteral("opacity"), QStringLiteral("palette"),
             QStringLiteral("range_minimum"), QStringLiteral("range_maximum"),
             QStringLiteral("blend_mode")},
            context, error)) return false;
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
                 WorkspaceLayerData* layer, QString* error)
{
    if (!ExactKeys(
            object,
            {QStringLiteral("id"), QStringLiteral("parent_id"),
             QStringLiteral("kind"), QStringLiteral("name"),
             QStringLiteral("source_path"), QStringLiteral("dataset_id")},
            context, error)) return false;
    QString kind;
    if (!ReadString(object, QStringLiteral("id"), &layer->id, context, error, false) ||
        !ReadString(object, QStringLiteral("parent_id"), &layer->parentId, context, error) ||
        !ReadString(object, QStringLiteral("kind"), &kind, context, error, false) ||
        !ReadString(object, QStringLiteral("name"), &layer->name, context, error, false) ||
        !ReadString(object, QStringLiteral("source_path"), &layer->sourcePath, context, error) ||
        !ReadString(object, QStringLiteral("dataset_id"), &layer->datasetId, context, error)) {
        return false;
    }
    if (!WorkspaceLayerKindFromString(kind, &layer->kind)) {
        return Fail(error, context + QStringLiteral(".kind is unsupported"));
    }
    return true;
}

WorkspaceLayerData LegacyLayer(WorkspaceLayerKind kind, const QString& id,
                               const QString& name, const QString& path,
                               const QString& datasetId = {})
{
    return WorkspaceLayerData{id, {}, kind, name, path, datasetId};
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
    }
    return {};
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
    };
    for (const auto& candidate : values) {
        if (value == QLatin1String(candidate.name)) {
            *kind = candidate.kind;
            return true;
        }
    }
    return false;
}

WorkspaceDocument::WorkspaceDocument()
{
    WorkspaceViewState view;
    view.id = QStringLiteral("view-1");
    view.name = QStringLiteral("View 1");
    views_.push_back(view);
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
            state.palette = layerValue.kind == WorkspaceLayerKind::Bathymetry
                ? QStringLiteral("terrain") : QStringLiteral("ocean");
            viewValue.layers.push_back(state);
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
    for (WorkspaceViewState& viewValue : candidate.views_) {
        viewValue.layers.erase(
            std::remove_if(
                viewValue.layers.begin(), viewValue.layers.end(),
                [&removed](const WorkspaceLayerState& state) {
                    return removed.contains(state.layerId);
                }),
            viewValue.layers.end());
    }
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
    } else {
        for (const WorkspaceLayerData& layerValue : layers_) {
            WorkspaceLayerState state;
            state.layerId = layerValue.id;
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
            if (state.palette != QStringLiteral("ocean") &&
                state.palette != QStringLiteral("terrain") &&
                state.palette != QStringLiteral("diverging") &&
                state.palette != QStringLiteral("hot")) {
                return Fail(error, QStringLiteral("layer palette is unsupported"));
            }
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
        viewIds.insert(viewValue.id);
    }
    return true;
}

QByteArray WorkspaceDocument::encode(QString* error) const
{
    if (!validate(error)) return {};
    QJsonObject root;
    root.insert(QStringLiteral("schema_version"), CurrentSchemaVersion);
    root.insert(QStringLiteral("name"), name_);
    QJsonObject execution;
    execution.insert(QStringLiteral("parameter_file"), execution_.parameterFile);
    execution.insert(QStringLiteral("bathymetry_file"), execution_.bathymetryFile);
    execution.insert(QStringLiteral("result_directory"), execution_.resultDirectory);
    execution.insert(QStringLiteral("simulator_executable"), execution_.simulatorExecutable);
    root.insert(QStringLiteral("execution"), execution);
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
        QJsonArray layerStates;
        for (const WorkspaceLayerState& state : viewValue.layers) layerStates.append(EncodeLayerState(state));
        view.insert(QStringLiteral("layer_states"), layerStates);
        views.append(view);
    }
    root.insert(QStringLiteral("views"), views);
    return QJsonDocument(root).toJson(QJsonDocument::Compact) + '\n';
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

    if (!ExactKeys(
            root,
            {QStringLiteral("schema_version"), QStringLiteral("name"),
             QStringLiteral("execution"), QStringLiteral("layers"),
             QStringLiteral("views")},
            QStringLiteral("workspace"), error)) return false;
    if (!root.value(QStringLiteral("schema_version")).isDouble() ||
        root.value(QStringLiteral("schema_version")).toInt(-1) != CurrentSchemaVersion) {
        return Fail(error, QStringLiteral("workspace schema_version is unsupported"));
    }

    WorkspaceDocument decoded;
    decoded.layers_.clear();
    decoded.views_.clear();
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
                &layerValue, error)) return false;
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
        if (!ExactKeys(
                object,
                {QStringLiteral("id"), QStringLiteral("name"),
                 QStringLiteral("geometry_base64"), QStringLiteral("window_state_base64"),
                 QStringLiteral("camera"), QStringLiteral("layer_states")},
                context, error)) return false;
        WorkspaceViewState viewValue;
        if (!ReadString(object, QStringLiteral("id"), &viewValue.id, context, error, false) ||
            !ReadString(object, QStringLiteral("name"), &viewValue.name, context, error, false) ||
            !DecodeBase64(object, QStringLiteral("geometry_base64"), &viewValue.geometry, context, error) ||
            !DecodeBase64(object, QStringLiteral("window_state_base64"), &viewValue.windowState, context, error)) {
            return false;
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
                    &state, error)) return false;
            viewValue.layers.push_back(state);
        }
        decoded.views_.push_back(viewValue);
    }
    if (!decoded.validate(error)) return false;
    *output = std::move(decoded);
    return true;
}
