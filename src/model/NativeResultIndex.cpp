#include "NativeResultIndex.h"
#include "NativeResultData.h"

#include <QMap>
#include <QSet>
#include <exception>

using namespace NativeResultData;

bool NativeResultIndex::load(const TerminalRunManifest& manifest,
    std::shared_ptr<const NativeResultIndex>& output, QString* error, const LoadControl& control)
try
{
    if (error) error->clear();
    if (control.isCancelled()) return Fail(error, QStringLiteral("Native result admission cancelled."));
    if (!manifest.isValid() || !manifest.succeeded() || !manifest.artifactsVerified())
        return Fail(error, QStringLiteral("Native results require a verified completed manifest."));
    const auto* index = Artifact(manifest, QStringLiteral("native_result_index"));
    if (!index) { output.reset(); return true; }
    if (!index->required || index->dtype != QStringLiteral("json") || index->shape != QList<quint64>{1})
        return Fail(error, QStringLiteral("Native result index artifact representation is invalid."));
    ProjectMountLeaseSet sourceLifetime;
    if (!ProjectMountStore::retainPaths({manifest.artifactPath(index->id)}, sourceLifetime, error, control)) return false;
    QByteArray bytes;
    if (!ReadBytes(manifest, *index, MaximumIndexBytes, bytes, error, control)) return false;
    QJsonParseError parse; const auto document = QJsonDocument::fromJson(bytes, &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject())
        return Fail(error, QStringLiteral("Native result index JSON is invalid."));
    const auto object = document.object();
    if (!Keys(object, {"format", "schema_version", "root", "time", "request", "epochs", "fields"}) ||
        object.value("format").toString() != QStringLiteral("nsktsh-native-results") || object.value("schema_version") != QJsonValue(1))
        return Fail(error, QStringLiteral("Native result index schema is unsupported."));
    auto admitted = std::make_shared<NativeResultIndex>(); admitted->manifest_ = manifest;
    const auto root = object.value("root").toObject();
    if (!Keys(root, {"rows", "columns", "xllcorner", "yllcorner", "spacing_x", "spacing_y", "horizontal_crs", "vertical_datum"}) ||
        !Unsigned(root.value("rows"), admitted->rows_, true) || !Unsigned(root.value("columns"), admitted->columns_, true) ||
        admitted->rows_ > MaximumCells / admitted->columns_ ||
        !Number(root.value("xllcorner"), admitted->x_) || !Number(root.value("yllcorner"), admitted->y_) ||
        !Number(root.value("spacing_x"), admitted->dx_) || !Number(root.value("spacing_y"), admitted->dy_) ||
        admitted->dx_ <= 0 || admitted->dy_ <= 0 ||
        !std::isfinite(admitted->x_ + static_cast<double>(admitted->columns_) * admitted->dx_) ||
        !std::isfinite(admitted->y_ + static_cast<double>(admitted->rows_) * admitted->dy_) ||
        !Text(root.value("horizontal_crs").toString(), 128) || !Text(root.value("vertical_datum").toString(), 128))
        return Fail(error, QStringLiteral("Native result root registration is invalid."));
    admitted->crs_ = root.value("horizontal_crs").toString(); admitted->datum_ = root.value("vertical_datum").toString();
    const auto time = object.value("time").toObject();
    if (!Keys(time, {"step_seconds", "steps", "snapshot_interval_steps"}) || !Number(time.value("step_seconds"), admitted->stepSeconds_) ||
        admitted->stepSeconds_ <= 0 || !Unsigned(time.value("steps"), admitted->steps_, true) ||
        admitted->steps_ > static_cast<quint64>(std::numeric_limits<int>::max()) ||
        !Unsigned(time.value("snapshot_interval_steps"), admitted->interval_) ||
        !std::isfinite(admitted->stepSeconds_ * static_cast<double>(admitted->steps_)))
        return Fail(error, QStringLiteral("Native result time policy is invalid."));
    const auto request = object.value("request").toObject();
    if (!Keys(request, {"quantity_mask", "basis_mask", "allow_dynamic_mesh"}) ||
        !Unsigned(request.value("quantity_mask"), admitted->quantityMask_, true) || (admitted->quantityMask_ & ~KnownQuantities) ||
        !(admitted->quantityMask_ & NSKTSH_SOLVER_QUANTITY_BIT(NSKTSH_SOLVER_QUANTITY_ETA)) ||
        !Unsigned(request.value("basis_mask"), admitted->basisMask_, true) || (admitted->basisMask_ & ~KnownBases) ||
        !request.value("allow_dynamic_mesh").isBool()) return Fail(error, QStringLiteral("Native result request is invalid."));
    const auto effective = manifest.effectiveConfig();
    if (effective.contains(QStringLiteral("solver_output"))) {
        const auto outputRequest = effective.value(QStringLiteral("solver_output")).toObject();
        const auto nativeRequest = outputRequest.value(QStringLiteral("native_request")).toObject();
        quint64 quantities = 0, bases = 0, steps = 0, interval = 0, capabilities = 0;
        const auto encodedStep = outputRequest.value(QStringLiteral("step_seconds_f64le")).toString().toLatin1();
        const QByteArray stepBits = QByteArray::fromHex(encodedStep);
        if (!effective.value(QStringLiteral("solver_output")).isObject() ||
            outputRequest.value(QStringLiteral("format")).toString() != QStringLiteral("nsktsh-solver-output-request") ||
            outputRequest.value(QStringLiteral("schema_version")) != QJsonValue(1) ||
            !Unsigned(nativeRequest.value(QStringLiteral("quantity_mask")), quantities, true) || quantities != admitted->quantityMask_ ||
            !Unsigned(nativeRequest.value(QStringLiteral("basis_mask")), bases, true) || bases != admitted->basisMask_ ||
            !nativeRequest.value(QStringLiteral("allow_dynamic_mesh")).isBool() ||
            nativeRequest.value(QStringLiteral("allow_dynamic_mesh")) != request.value(QStringLiteral("allow_dynamic_mesh")) ||
            !nativeRequest.value(QStringLiteral("require_dynamic_mesh")).isBool() ||
            !Unsigned(outputRequest.value(QStringLiteral("required_capabilities")), capabilities, true) ||
            (nativeRequest.value(QStringLiteral("require_dynamic_mesh")).toBool() &&
                (!(capabilities & NSKTSH_SOLVER_CAP_DYNAMIC_MESH) || !request.value(QStringLiteral("allow_dynamic_mesh")).toBool())) ||
            !Unsigned(outputRequest.value(QStringLiteral("steps")), steps, true) || steps != admitted->steps_ ||
            !Unsigned(outputRequest.value(QStringLiteral("snapshot_interval_steps")), interval) || interval != admitted->interval_ ||
            stepBits.size() != 8 || stepBits.toHex() != encodedStep ||
            std::bit_cast<quint64>(admitted->stepSeconds_) != qFromLittleEndian<quint64>(stepBits.constData()))
            return Fail(error, QStringLiteral("Native result policy differs from the effective solver request."));
    }
    const auto epochValues = object.value("epochs").toArray();
    if (!object.value("epochs").isArray() || epochValues.isEmpty() || epochValues.size() > 64 ||
        (!request.value("allow_dynamic_mesh").toBool() && epochValues.size() != 1))
        return Fail(error, QStringLiteral("Native mesh epoch policy is invalid."));
    QSet<QString> artifactIds; QSet<quint64> epochIds; quint64 geometryBytes = 0;
    for (const auto& value : epochValues) {
        if (control.isCancelled()) return Fail(error, QStringLiteral("Native result admission cancelled."));
        const auto record = value.toObject(); NativeResultEpoch epoch;
        if (!value.isObject() || !Keys(record, {"epoch_id", "first_step", "time_seconds", "mesh_artifact_id", "mesh_sha256",
            "depth_artifact_id", "depth_sha256", "node_count", "triangle_count"}) ||
            !Unsigned(record.value("epoch_id"), epoch.epochId) || !Unsigned(record.value("first_step"), epoch.firstStep) ||
            !Number(record.value("time_seconds"), epoch.timeSeconds) || !Time(epoch.firstStep, epoch.timeSeconds, admitted->steps_, admitted->stepSeconds_) ||
            !Unsigned(record.value("node_count"), epoch.nodeCount, true) || !Unsigned(record.value("triangle_count"), epoch.triangleCount, true) ||
            !GeometryBudget(epoch.nodeCount, epoch.triangleCount, 4, MaximumGeometryBytes) || epochIds.contains(epoch.epochId))
            return Fail(error, QStringLiteral("Native geometry epoch fields are invalid."));
        if ((admitted->epochs_.isEmpty() && (epoch.epochId || epoch.firstStep || epoch.timeSeconds != 0)) ||
            (!admitted->epochs_.isEmpty() && (epoch.epochId <= admitted->epochs_.back().epochId ||
                epoch.firstStep <= admitted->epochs_.back().firstStep || epoch.timeSeconds <= admitted->epochs_.back().timeSeconds)))
            return Fail(error, QStringLiteral("Native mesh epochs must begin at zero and increase strictly."));
        epoch.meshArtifactId = record.value("mesh_artifact_id").toString(); epoch.meshSha256 = record.value("mesh_sha256").toString();
        epoch.depthArtifactId = record.value("depth_artifact_id").toString(); epoch.depthSha256 = record.value("depth_sha256").toString();
        const auto* mesh = Artifact(manifest, epoch.meshArtifactId); const auto* depth = Artifact(manifest, epoch.depthArtifactId);
        if (!mesh || !depth || !mesh->required || !depth->required || mesh->dtype != QStringLiteral("gmsh-2.2-triangle-mesh") ||
            mesh->shape != QList<quint64>{epoch.triangleCount, 3} || depth->shape != QList<quint64>{epoch.nodeCount} ||
            !Digest(epoch.meshSha256) || !Digest(epoch.depthSha256) || mesh->sha256 != epoch.meshSha256 || depth->sha256 != epoch.depthSha256 ||
            artifactIds.contains(epoch.meshArtifactId) || artifactIds.contains(epoch.depthArtifactId) || epoch.meshArtifactId == epoch.depthArtifactId ||
            mesh->sizeBytes <= 0 || depth->sizeBytes <= 0 || static_cast<quint64>(mesh->sizeBytes) > MaximumGeometryBytes - geometryBytes)
            return Fail(error, QStringLiteral("Native mesh artifacts are not bound to their epoch."));
        geometryBytes += static_cast<quint64>(mesh->sizeBytes);
        if (static_cast<quint64>(depth->sizeBytes) > MaximumGeometryBytes - geometryBytes)
            return Fail(error, QStringLiteral("Native mesh epochs exceed their aggregate byte limit."));
        geometryBytes += static_cast<quint64>(depth->sizeBytes);
        artifactIds.insert(epoch.meshArtifactId); artifactIds.insert(epoch.depthArtifactId); epochIds.insert(epoch.epochId);
        admitted->epochs_.append(std::move(epoch));
        NativeGeometryData geometry;
        if (!admitted->readGeometry(admitted->epochs_.back().epochId, geometry, error, control)) return false;
    }
    const auto fieldValues = object.value("fields").toArray();
    if (!object.value("fields").isArray() || fieldValues.isEmpty() || fieldValues.size() > 10000)
        return Fail(error, QStringLiteral("Native field count is invalid."));
    QMap<quint32, std::optional<quint64>> next;
    for (quint32 quantity = 1; quantity <= 7; ++quantity) if (admitted->quantityMask_ & NSKTSH_SOLVER_QUANTITY_BIT(quantity))
        next.insert(quantity, First(admitted->steps_, admitted->interval_));
    quint64 previousStep = 0; bool hasField = false;
    for (const auto& value : fieldValues) {
        if (control.isCancelled()) return Fail(error, QStringLiteral("Native result admission cancelled."));
        const auto record = value.toObject(); NativeResultField field;
        if (!value.isObject() || !Keys(record, {"artifact_id", "sha256", "epoch_id", "step", "time_seconds", "quantity", "basis", "element_count", "dofs_per_element", "value_count"}) ||
            !Unsigned(record.value("epoch_id"), field.epochId) || !Unsigned(record.value("step"), field.step) ||
            !Number(record.value("time_seconds"), field.timeSeconds) || !Time(field.step, field.timeSeconds, admitted->steps_, admitted->stepSeconds_) ||
            !Integer(record.value("quantity"), field.quantity, 1, 7) || !Integer(record.value("basis"), field.basis, 1, 3) ||
            !(admitted->basisMask_ & NSKTSH_SOLVER_BASIS_BIT(field.basis)) || !next.contains(field.quantity) ||
            !next.value(field.quantity) || *next.value(field.quantity) != field.step || (hasField && field.step < previousStep) ||
            !Unsigned(record.value("element_count"), field.elementCount, true) ||
            !Unsigned(record.value("dofs_per_element"), field.dofsPerElement, true) || field.dofsPerElement != Dofs(field.basis) ||
            field.elementCount > MaximumFieldBytes / 8 / field.dofsPerElement ||
            !Unsigned(record.value("value_count"), field.valueCount, true) || field.valueCount != field.elementCount * field.dofsPerElement)
            return Fail(error, QStringLiteral("Native field cadence, basis or shape is invalid."));
        const auto epoch = std::find_if(admitted->epochs_.cbegin(), admitted->epochs_.cend(), [&](const auto& e) { return e.epochId == field.epochId; });
        const auto current = std::upper_bound(admitted->epochs_.cbegin(), admitted->epochs_.cend(), field.step,
            [](quint64 step, const auto& e) { return step < e.firstStep; });
        if (epoch == admitted->epochs_.cend() || current == admitted->epochs_.cbegin() || std::prev(current)->epochId != field.epochId ||
            field.elementCount != epoch->triangleCount) return Fail(error, QStringLiteral("Native field refers to the wrong geometry epoch."));
        field.artifactId = record.value("artifact_id").toString(); field.sha256 = record.value("sha256").toString();
        const auto* artifact = Artifact(manifest, field.artifactId);
        if (!artifact || !artifact->required || artifact->dtype != QStringLiteral("triangle-nodal-float64-le-v1") ||
            artifact->shape != QList<quint64>{field.elementCount, field.dofsPerElement} || artifact->sha256 != field.sha256 ||
            !Digest(field.sha256) || artifactIds.contains(field.artifactId))
            return Fail(error, QStringLiteral("Native field artifact binding is invalid."));
        artifactIds.insert(field.artifactId); admitted->fields_.append(field);
        std::vector<double> values;
        if (!admitted->readField(admitted->fields_.size() - 1, values, error, control)) return false;
        next[field.quantity] = Next(field.step, admitted->steps_, admitted->interval_); previousStep = field.step; hasField = true;
    }
    for (auto iterator = next.cbegin(); iterator != next.cend(); ++iterator) if (iterator.value())
        return Fail(error, QStringLiteral("Native result stream is missing a requested terminal sample."));
    const auto* descriptor = Artifact(manifest, QStringLiteral("prepared_result_geometry"));
    QByteArray descriptorBytes;
    if (!descriptor || !descriptor->required || descriptor->shape != QList<quint64>{1} || descriptor->dtype != QStringLiteral("json") ||
        !ReadBytes(manifest, *descriptor, 1024 * 1024, descriptorBytes, error, control))
        return Fail(error, QStringLiteral("Native results require their bound geometry descriptor."));
    QJsonParseError descriptorError;
    const auto descriptorDocument = QJsonDocument::fromJson(descriptorBytes, &descriptorError);
    const auto geometry = descriptorDocument.object(); const auto registered = geometry.value(QStringLiteral("root")).toObject();
    const auto describedEpochs = geometry.value(QStringLiteral("epochs")).toArray();
    if (descriptorError.error != QJsonParseError::NoError || !descriptorDocument.isObject() ||
        !Keys(geometry, {"kind", "schema_version", "projection_method", "projection_edge_rule", "result_orientation",
            "raster_y_direction", "root", "mesh_artifact_id", "mesh_sha256", "epochs"}) ||
        !Keys(registered, {"rows", "columns", "xllcorner", "yllcorner", "spacing_x", "spacing_y", "orientation"}) ||
        geometry.value(QStringLiteral("schema_version")) != QJsonValue(3) ||
        geometry.value(QStringLiteral("kind")).toString() != QStringLiteral("nsktsh-prepared-result-geometry") ||
        geometry.value(QStringLiteral("projection_method")).toString() != QStringLiteral("triangle_nodal_root_cell_center") ||
        geometry.value(QStringLiteral("projection_edge_rule")).toString() != QStringLiteral("lowest_element_index") ||
        geometry.value(QStringLiteral("result_orientation")).toString() != QStringLiteral("x_rows_y_columns") ||
        geometry.value(QStringLiteral("raster_y_direction")).toString() != QStringLiteral("north_to_south") ||
        registered.value(QStringLiteral("rows")).toDouble(-1) != static_cast<double>(admitted->rows_) ||
        registered.value(QStringLiteral("columns")).toDouble(-1) != static_cast<double>(admitted->columns_) ||
        registered.value(QStringLiteral("xllcorner")).toDouble(std::numeric_limits<double>::quiet_NaN()) != admitted->x_ ||
        registered.value(QStringLiteral("yllcorner")).toDouble(std::numeric_limits<double>::quiet_NaN()) != admitted->y_ ||
        registered.value(QStringLiteral("spacing_x")).toDouble(-1) != admitted->dx_ ||
        registered.value(QStringLiteral("spacing_y")).toDouble(-1) != admitted->dy_ ||
        registered.value(QStringLiteral("orientation")).toString() != QStringLiteral("north_to_south") ||
        describedEpochs.size() != admitted->epochs_.size())
        return Fail(error, QStringLiteral("Native index and prepared geometry registration or projection disagree."));
    for (qsizetype epochIndex = 0; epochIndex < admitted->epochs_.size(); ++epochIndex) {
        const auto described = describedEpochs[epochIndex].toObject(); const auto& epoch = admitted->epochs_[epochIndex];
        if (!Keys(described, {"first_step", "time_seconds", "mesh_artifact_id", "mesh_sha256"}) ||
            described.value(QStringLiteral("first_step")).toDouble(-1) != static_cast<double>(epoch.firstStep) ||
            described.value(QStringLiteral("time_seconds")).toDouble(-1) != epoch.timeSeconds ||
            described.value(QStringLiteral("mesh_artifact_id")).toString() != epoch.meshArtifactId ||
            described.value(QStringLiteral("mesh_sha256")).toString() != epoch.meshSha256)
            return Fail(error, QStringLiteral("Native index and prepared geometry epoch bindings disagree."));
    }
    if (geometry.value(QStringLiteral("mesh_artifact_id")).toString() != admitted->epochs_.back().meshArtifactId ||
        geometry.value(QStringLiteral("mesh_sha256")).toString() != admitted->epochs_.back().meshSha256)
        return Fail(error, QStringLiteral("Native result final geometry binding is inconsistent."));
    if (control.isCancelled()) return Fail(error, QStringLiteral("Native result admission cancelled."));
    admitted->sourceLifetime_ = std::move(sourceLifetime);
    output = std::move(admitted); return true;
}
catch (const std::exception& exception) { return Fail(error, QStringLiteral("Native result admission failed: %1").arg(QString::fromUtf8(exception.what()))); }
catch (...) { return Fail(error, QStringLiteral("Native result admission failed.")); }

bool NativeResultIndex::readGeometry(quint64 epochId, NativeGeometryData& output, QString* error, const LoadControl& control) const
try
{
    const auto epoch = std::find_if(epochs_.cbegin(), epochs_.cend(), [&](const auto& e) { return e.epochId == epochId; });
    if (epoch == epochs_.cend()) return Fail(error, QStringLiteral("Unknown native geometry epoch."));
    const auto* mesh = Artifact(manifest_, epoch->meshArtifactId); const auto* depth = Artifact(manifest_, epoch->depthArtifactId);
    if (!mesh || !depth) return Fail(error, QStringLiteral("Native geometry artifacts are unavailable."));
    QByteArray bytes; NativeGeometryData candidate;
    if (!ReadBytes(manifest_, *mesh, MaximumGeometryBytes, bytes, error, control) ||
        !ParseGeometry(bytes, x_, y_, static_cast<double>(columns_) * dx_, static_cast<double>(rows_) * dy_, epoch->nodeCount, epoch->triangleCount, candidate, error, control) ||
        !ReadF64(manifest_, *depth, epoch->nodeCount, candidate.nodeDepth, error, control)) return false;
    output = std::move(candidate); return true;
}
catch (...) { return Fail(error, QStringLiteral("Native geometry could not be allocated or decoded.")); }

bool NativeResultIndex::readField(qsizetype fieldIndex, std::vector<double>& output, QString* error, const LoadControl& control) const
try
{
    if (fieldIndex < 0 || fieldIndex >= fields_.size()) return Fail(error, QStringLiteral("Unknown native field index."));
    const auto& field = fields_[fieldIndex]; const auto* artifact = Artifact(manifest_, field.artifactId);
    return artifact && ReadF64(manifest_, *artifact, field.valueCount, output, error, control, QStringLiteral("triangle-nodal-float64-le-v1"));
}
catch (...) { return Fail(error, QStringLiteral("Native field could not be allocated or decoded.")); }

bool NativeResultIndex::projectField(qsizetype fieldIndex, std::vector<double>& output, QString* error, const LoadControl& control) const
try
{
    if (fieldIndex < 0 || fieldIndex >= fields_.size()) return Fail(error, QStringLiteral("Unknown native field index."));
    NativeGeometryData geometry; std::vector<double> values; std::vector<CellLocator> cells;
    const auto& field = fields_[fieldIndex];
    return readGeometry(field.epochId, geometry, error, control) && readField(fieldIndex, values, error, control) &&
        Locate(geometry, rows_, columns_, x_, y_, dx_, dy_, cells, error, control) &&
        Project(cells, values.data(), static_cast<quint64>(values.size()), field.basis, output, error, control);
}
catch (...) { return Fail(error, QStringLiteral("Native field projection could not be allocated or decoded.")); }
